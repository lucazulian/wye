// assistant: the inline assistant (inline-assist, Ctrl+Enter). In a file, the selection (or the
// cursor's line) is rewritten as the person describes it; the new text is proposed as the
// agent's changes are, to be accepted or rejected, or put in directly in a file with no name.
// In a terminal, a command is written from a description and typed at the prompt, not run.
#include "app.h"

#include "ai/inline_assist.h"
#include "ai/provider.h"
#include "base/utf8.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct InlineAssist {
    ModelCall *call;
    bool terminal;
    Tab *tab;    // where the answer goes
    OpenDoc *od; // a file: its document, and the part as anchors
    Anchor start, end;
    Str part; // the part as it was sent, owned
    char *prompt;
} InlineAssist;

static InlineAssist g_ia;

static void wake(void *user) {
    window_wake(((App *)user)->window);
}

static void ia_reset(void) {
    if (g_ia.call) model_call_free(g_ia.call);
    free((void *)g_ia.part.ptr);
    free(g_ia.prompt);
    memset(&g_ia, 0, sizeof g_ia);
}

static Tab *g_seek;
static bool g_found;
static void seek_tab(App *app, Tab *t) {
    UNUSED(app);
    g_found |= t == g_seek;
}

// Whether a tab is still open, in the editors or in the dock.
static bool tab_open(App *app, Tab *t) {
    g_seek = t;
    g_found = false;
    app_each_tab(app, app->root_pane, seek_tab);
    if (!g_found && app->dock) app_each_tab(app, app->dock, seek_tab);
    return g_found;
}

static bool doc_alive_in(App *app, const OpenDoc *od) {
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i] == od) return true;
    return false;
}

bool inline_assist_busy(App *app) {
    UNUSED(app);
    return g_ia.call != NULL;
}

static bool start(App *app, Str prompt) {
    const AiConfig *config = agent_config(app);
    if (!config || !ai_config_usable(config)) {
        app_set_status(app, "inline assist needs a model: see the \"ai\" settings and its key");
        return false;
    }
    ArenaMark scratch = scratch_begin(NULL);
    AiConversation conv = {0};
    AiMessage *m = ai_add_message(&conv, false);
    Str system;
    if (g_ia.terminal) {
        system = inline_assist_command_system();
        Str screen = terminal_screen_text(g_ia.tab, scratch.arena);
        if (screen.len > INLINE_ASSIST_CONTEXT)
            screen = str_sub(screen, screen.len - INLINE_ASSIST_CONTEXT, screen.len);
        while (screen.len && !utf8_valid(screen)) screen = str_sub(screen, 1, screen.len);
        const char *shell = getenv("SHELL");
        ai_add_block(m, AI_TEXT,
                     inline_assist_command_message(scratch.arena, screen,
                                                   str_from_cstr(shell ? shell : ""), prompt),
                     S(""), S(""), false);
    } else {
        system = inline_assist_system();
        const Rope *rope = buf_text(g_ia.od->doc->buf);
        Str text = rope_to_str(rope, scratch.arena);
        u32 a = buf_anchor_offset(g_ia.od->doc->buf, g_ia.start);
        u32 z = buf_anchor_offset(g_ia.od->doc->buf, g_ia.end);
        u32 from, to;
        inline_assist_context(text, a, z, &from, &to);
        const Language *lang = app_doc_language(app, g_ia.od);
        InlineAssistFile f = {app_display_path(app, g_ia.od, scratch.arena),
                              lang ? language_name(lang) : S(""), str_sub(text, from, a),
                              str_sub(text, a, z), str_sub(text, z, to)};
        ai_add_block(m, AI_TEXT, inline_assist_message(scratch.arena, &f, prompt), S(""), S(""),
                     false);
    }
    AiRequest r = {.config = config,
                   .model = config->model,
                   .system = system,
                   .conversation = &conv,
                   .max_tokens = config->max_tokens ? config->max_tokens : 8192};
    g_ia.call = model_call_start(&r, wake, app);
    ai_conversation_free(&conv);
    scratch_end(scratch);
    app_set_status(app, "inline assist: asking the model...");
    return g_ia.call != NULL;
}

static void prompt_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    text = str_trim(text);
    if (!text.len || (!g_ia.tab && !g_ia.od)) {
        ia_reset();
        return;
    }
    g_ia.prompt = strndup(text.ptr, text.len);
    if (!start(app, text)) ia_reset();
}

void act_inline_assist(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    ia_reset();
    Tab *t = app_active_tab(app);
    if (t && t->kind == TAB_TERMINAL) {
        g_ia.terminal = true;
        g_ia.tab = t;
        picker_open(app, PICK_INPUT, "Inline assist: describe the command to write", prompt_answer);
        return;
    }
    t = app_text_tab(app);
    if (!t || t->od->multi || t->od->title || t->od->load) {
        app_set_status(app, "inline assist works in a file or a terminal");
        return;
    }
    if (t->od->large & LARGE_FILE_READ_ONLY) {
        app_set_status(app, "this file is read-only");
        return;
    }
    // The selection, or the cursor's line when nothing is selected.
    SelRange sel = editor_primary(t->ed);
    u32 a0 = MIN(sel.start, sel.end), z0 = MAX(sel.start, sel.end);
    Buffer *buf = t->od->doc->buf;
    const Rope *rope = buf_text(buf);
    if (a0 == z0) {
        u32 row = rope_offset_to_point(rope, a0).row;
        a0 = rope_line_start(rope, row);
        z0 = rope_line_end(rope, row);
        if (z0 < rope_len(rope)) z0++; // with its line break
    }
    g_ia.tab = t;
    g_ia.od = t->od;
    g_ia.start = buf_anchor_at(buf, a0, BIAS_LEFT);
    g_ia.end = buf_anchor_at(buf, z0, BIAS_RIGHT);
    ArenaMark scratch = scratch_begin(NULL);
    Str part = editor_text(t->ed, scratch.arena, a0, z0);
    g_ia.part = (Str){strndup(part.ptr, part.len), part.len};
    scratch_end(scratch);
    picker_open(app, PICK_INPUT, "Inline assist: describe how to change the selection",
                prompt_answer);
}

static void put_in_file(App *app, Str answer) {
    OpenDoc *od = g_ia.od;
    if (!doc_alive_in(app, od)) {
        app_set_status(app, "inline assist: the file was closed");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    if (!inline_assist_answer(scratch.arena, answer, g_ia.part, &text)) {
        app_set_status(app, "inline assist: the answer is not text that can be put in");
        scratch_end(scratch);
        return;
    }
    Buffer *buf = od->doc->buf;
    u32 a = buf_anchor_offset(buf, g_ia.start), z = buf_anchor_offset(buf, g_ia.end);
    Str now = rope_to_str(buf_text(buf), scratch.arena);
    Str whole = str_fmt(scratch.arena, "%.*s%.*s%.*s", STR_ARG(str_sub(now, 0, a)),
                        STR_ARG(text), STR_ARG(str_sub(now, z, now.len)));
    const char *why = od->path ? agent_propose_file(app, od->path, whole) : "no name";
    if (!why) {
        app_set_status(app, "inline assist: Alt+Cmd+Y accepts the change, Alt+Cmd+N rejects it");
    } else {
        // A file with no name yet: the text goes in as an edit, which undo takes back.
        Replacement r = {a, z, text};
        app_edit_doc(app, od, &r, 1);
        app_set_status(app, "inline assist: changed; undo takes it back");
    }
    scratch_end(scratch);
}

static void put_in_terminal(App *app, Str answer) {
    if (!tab_open(app, g_ia.tab) || g_ia.tab->kind != TAB_TERMINAL) {
        app_set_status(app, "inline assist: the terminal was closed");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str command;
    bool more;
    if (!inline_assist_command(scratch.arena, answer, &command, &more)) {
        app_set_status(app, "inline assist: the answer has no command");
    } else {
        terminal_text(g_ia.tab, command);
        app_set_status(app, more ? "inline assist: the first line is typed; Enter runs it"
                                 : "inline assist: typed; Enter runs it");
    }
    scratch_end(scratch);
}

void inline_assist_tick(App *app) {
    if (!g_ia.call || model_call_poll(g_ia.call)) return;
    const char *error = model_call_error(g_ia.call);
    if (error) {
        app_set_status(app, "inline assist: %s", error);
    } else {
        ModelStream *s = model_call_stream(g_ia.call);
        ByteBuf out = {0};
        for (usize i = 0; i < s->message.blocks.len; i++) {
            const AiBlock *blk = &s->message.blocks.items[i];
            if (blk->kind == AI_TEXT) array_append(&out, (const u8 *)blk->text, strlen(blk->text));
        }
        Str answer = {(const char *)out.items, out.len};
        if (g_ia.terminal)
            put_in_terminal(app, answer);
        else
            put_in_file(app, answer);
        array_free(&out);
    }
    ia_reset();
    app->dirty = true;
}

void act_inline_assist_cancel(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    if (!g_ia.call) return;
    ia_reset();
    app_set_status(app, "inline assist stopped");
}

void inline_assist_shutdown(void) {
    ia_reset();
}
