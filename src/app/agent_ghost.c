// Inline completions (agent.h): what the model would write at the cursor, shown as ghost text
// while the person is not typing, taken with Tab and dropped by anything else.
#include "app/agent.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void wake(void *user) {
    UNUSED(user);
    platform_wake();
}

static bool tab_alive(App *app, Tab *t) {
    return app_tab_open(app, t, false);
}

bool agent_ghost_shown(App *app) {
    return app->agent && app->agent->ghost.text != NULL;
}

void agent_inlays_replaced(App *app, Tab *t) {
    if (app->agent && app->agent->ghost.tab == t) app->agent->ghost.stale = true;
}

void agent_ghost_drop(App *app) {
    Ghost *g = &app->agent->ghost;
    if (!g->text) return;
    if (tab_alive(app, g->tab) && editor_buffer(g->tab->ed) == g->buf) {
        dmap_set_inlays(editor_display(g->tab->ed), NULL, 0);
        g->tab->hint_last = 0; // the language server's hints are asked for again
    }
    free(g->text);
    g->text = NULL;
    g->tab = NULL;
    app->dirty = true;
}

void agent_ghost_cancel(Ghost *g) {
    if (g->call) model_call_free(g->call);
    g->call = NULL;
}

// What is left of the suggestion after what was typed of it, or NULL when
// the text no longer leads to it.
static const char *ghost_rest(App *app, Tab *t, u32 *at) {
    Ghost *g = &app->agent->ghost;
    if (t != g->tab || editor_buffer(t->ed) != g->buf) return NULL;
    u32 start = buf_anchor_offset(g->buf, g->start), head = sel_head(editor_primary(t->ed));
    usize len = strlen(g->text);
    if (head < start || head - start >= len) return NULL;
    ArenaMark scratch = scratch_begin(NULL);
    Str typed = editor_text(t->ed, scratch.arena, start, head);
    bool leads = typed.len == head - start && !memcmp(typed.ptr, g->text, typed.len);
    scratch_end(scratch);
    *at = head;
    return leads ? g->text + (head - start) : NULL;
}

static void ghost_show(App *app, Tab *t, const char *rest, u32 at) {
    Ghost *g = &app->agent->ghost;
    InlaySpec in = {at, str_from_cstr(rest)};
    dmap_set_inlays(editor_display(t->ed), &in, 1);
    g->shown_at = at;
    g->stale = false;
    app->dirty = true;
}

// Whether the file's text may go to the provider: a file of the project that
// its ignore rules do not leave out.
static bool ghost_allowed(App *app, Tab *t) {
    Agent *a = app->agent;
    if (!t->od->path || app->no_project) return false;
    ArenaMark scratch = scratch_begin(NULL);
    const char *why = NULL;
    Str rel = str_from_cstr(t->od->path), text;
    bool exists, ok = tool_resolve(app->root, rel, scratch.arena, &why) != NULL &&
                      tool_file_text(&a->env, t->od->path, scratch.arena, &text, &exists) == NULL;
    scratch_end(scratch);
    return ok;
}

static void ghost_ask(App *app, Tab *t) {
    Agent *a = app->agent;
    Ghost *g = &a->ghost;
    if (!ghost_allowed(app, t)) return;
    ArenaMark scratch = scratch_begin(NULL);
    const Rope *rope = buf_text(editor_buffer(t->ed));
    u32 len = rope_len(rope), head = sel_head(editor_primary(t->ed));
    // Whole lines before, and nothing after the end of a line the cursor is not at.
    u32 from = head > GHOST_BEFORE ? head - GHOST_BEFORE : 0;
    if (from) from = rope_line_start(rope, rope_offset_to_point(rope, from).row + 1);
    from = MIN(from, head);
    u32 to = MIN(len, head + GHOST_AFTER);
    if (to < len) to = MAX(head, rope_line_start(rope, rope_offset_to_point(rope, to).row));
    Str before = editor_text(t->ed, scratch.arena, from, head);
    Str after = editor_text(t->ed, scratch.arena, head, to);
    Str path = app_display_path(app, t->od, scratch.arena);
    Str system = S("You complete text in an editor. The message is a part of a file, with the "
                   "marker <|cursor|> where the cursor is. Answer with only the text to insert at "
                   "the cursor, at most the rest of that line: no explanation, no code fence, and "
                   "nothing that is already before the cursor. Answer with nothing at all when "
                   "nothing fits.");
    AiConversation conv = {0};
    AiMessage *m = ai_add_message(&conv, false);
    ai_add_block(m, AI_TEXT,
                 str_fmt(scratch.arena, "File: %.*s\n\n%.*s<|cursor|>%.*s", STR_ARG(path),
                         STR_ARG(before), STR_ARG(after)),
                 S(""), S(""), false);
    AiRequest r = {.config = &a->config,
                   .model = a->config.completion_model,
                   .system = system,
                   .conversation = &conv,
                   .max_tokens = 256,
                   .completion = true};
    g->call = model_call_start(&r, wake, app);
    g->call_tab = t;
    g->call_edits = buf_text_edit_count(editor_buffer(t->ed));
    g->call_head = head;
    ai_conversation_free(&conv);
    scratch_end(scratch);
}

// The answer, made into one line that can be shown and inserted.
static void ghost_answer(App *app, Tab *t) {
    Agent *a = app->agent;
    Ghost *g = &a->ghost;
    ModelStream *s = model_call_stream(g->call);
    const char *error = model_call_error(g->call);
    if (error) {
        g->quiet_until_ns = app->now_ns + GHOST_QUIET_NS;
        app_set_status(app, "inline completions paused for a minute: %s", error);
        agent_ghost_cancel(g);
        return;
    }
    ByteBuf out = {0};
    for (usize i = 0; i < s->message.blocks.len; i++) {
        const AiBlock *b = &s->message.blocks.items[i];
        if (b->kind == AI_TEXT) array_append(&out, (const u8 *)b->text, strlen(b->text));
    }
    Str text = {(const char *)out.items, out.len};
    if (str_starts_with(text, S("```"))) { // a fence in spite of what was asked
        usize eol = MIN(str_find_char(text, '\n'), text.len);
        text = str_sub(text, MIN(eol + 1, text.len), text.len);
    }
    text = str_sub(text, 0, MIN(str_find_char(text, '\n'), text.len));
    while (text.len && (text.ptr[text.len - 1] == ' ' || text.ptr[text.len - 1] == '\r'))
        text.len--;
    bool fine = text.len > 0 && text.len <= GHOST_MAX && utf8_valid(text) &&
                str_find(text, S("<|cursor|>")) == STR_NPOS;
    for (usize i = 0; fine && i < text.len; i++)
        if ((u8)text.ptr[i] < 0x20 || text.ptr[i] == 0x7f) fine = text.ptr[i] == '\t';
    agent_ghost_cancel(g);
    if (fine) {
        agent_ghost_drop(app);
        g->text = strndup(text.ptr, text.len);
        for (char *c = g->text; *c; c++)
            if (*c == '\t') *c = ' ';
        g->tab = t;
        g->buf = editor_buffer(t->ed);
        g->start = buf_anchor_at(g->buf, sel_head(editor_primary(t->ed)), BIAS_LEFT);
        ghost_show(app, t, g->text, sel_head(editor_primary(t->ed)));
    }
    array_free(&out);
}

bool agent_completions_usable(const Agent *a) {
    return a->completions && a->config.completion_model[0] && ai_config_usable(&a->config);
}

void agent_ghost_tick(App *app) {
    Agent *a = app->agent;
    Ghost *g = &a->ghost;
    Tab *t = app->win->focus == FOCUS_EDITOR && !app->win->picker.open && !app->win->ctx.open
                 ? app_text_tab(app)
                 : NULL;
    if (t && (t->od->multi || t->od->title || editor_sel_count(t->ed) != 1 ||
              editor_primary(t->ed).start != editor_primary(t->ed).end || app->assist.menu.open ||
              !agent_completions_usable(a) || predict_enabled(app)))
        t = NULL;
    if (g->text) {
        u32 at = 0;
        const char *rest = t ? ghost_rest(app, t, &at) : NULL;
        if (!rest)
            agent_ghost_drop(app);
        else if (g->stale || at != g->shown_at)
            ghost_show(app, t, rest, at);
    }
    usize edits = t ? buf_text_edit_count(editor_buffer(t->ed)) : 0;
    u32 head = t ? sel_head(editor_primary(t->ed)) : 0;
    if (g->call) {
        if (t != g->call_tab || edits != g->call_edits || head != g->call_head)
            agent_ghost_cancel(g);
        else if (!model_call_poll(g->call))
            ghost_answer(app, t);
    }
    if (!t || t != g->watch) {
        g->watch = t;
        g->edits = edits;
        g->head = head;
        g->armed = false;
        return;
    }
    if (edits != g->edits) {
        // Typing, as long as it is not the suggestion being typed out.
        g->armed = !g->text;
        g->since = app->now_ns;
    } else if (head != g->head) {
        g->armed = false;
    }
    g->edits = edits;
    g->head = head;
    if (g->armed && !g->call && !g->text && app->now_ns - g->since >= GHOST_REST_NS &&
        app->now_ns >= g->quiet_until_ns) {
        g->armed = false;
        ghost_ask(app, t);
    }
}

void agent_ghost_accept(App *app) {
    Ghost *g = &app->agent->ghost;
    Tab *t = app_text_tab(app);
    u32 at = 0;
    const char *rest = g->text && t ? ghost_rest(app, t, &at) : NULL;
    if (!rest) {
        agent_ghost_drop(app);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str text = str_dup(scratch.arena, str_from_cstr(rest));
    agent_ghost_drop(app);
    editor_insert(t->ed, text);
    scratch_end(scratch);
    // Not the start of another one: the next comes after the next typing.
    g->watch = t;
    g->edits = buf_text_edit_count(editor_buffer(t->ed));
    g->head = sel_head(editor_primary(t->ed));
    g->armed = false;
}
