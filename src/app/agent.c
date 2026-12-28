// Inline completions and the agent panel.
//
// The thinking is in src/ai, which knows nothing of windows: this file gives
// it the project (a ToolEnv over the open documents), shows the conversation,
// and keeps what an agent proposes apart from what the person has accepted.
//
// A proposed edit is applied to the file's buffer, never to the disk. For
// every file an agent touched, the text from before is kept as its baseline:
// the changes to review are the difference between the two. Accepting a change
// moves it into the baseline, rejecting it puts the baseline's lines back.
#include "app/agent.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static void meta_new(ThreadMeta *m);
static void where_seen(App *app, const char *id, const char *abs);
static void save_slot(App *app, u32 k, bool archived);

static void wake(void *user) {
    platform_wake();
}

// --- the project, as the tools see it ------------------------------------------------------

Change *agent_change_for(Agent *a, const char *path) {
    for (usize i = 0; i < a->changes.len; i++)
        if (!strcmp(a->changes.items[i].path, path)) return &a->changes.items[i];
    return NULL;
}

// The change whose new name is this path, if one is proposed.
static Change *change_to(Agent *a, const char *path) {
    for (usize i = 0; i < a->changes.len; i++)
        if (a->changes.items[i].to && !strcmp(a->changes.items[i].to, path))
            return &a->changes.items[i];
    return NULL;
}

static void change_remove(Agent *a, usize index) {
    free(a->changes.items[index].path);
    free(a->changes.items[index].base);
    free(a->changes.items[index].to);
    array_remove(&a->changes, index);
    a->review_stale = true;
}

// A file proposed under a new name is the agent's under both until the rename is accepted.
static const char *own_name(App *app, const char *abs) {
    Change *c = app->agent ? change_to(app->agent, abs) : NULL;
    return c ? c->path : abs;
}

static bool open_text(void *user, const char *abs, Arena *arena, Str *out) {
    App *app = ((ThreadCtx *)user)->app;
    OpenDoc *od = app_find_doc(app, own_name(app, abs));
    if (!od || od->multi || od->title) return false;
    *out = rope_to_str(buf_text(od->doc->buf), arena);
    return true;
}

static u32 open_texts(void *user, Arena *arena, OpenText **out) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    // The thread's own folder: the project's, or its worktree's.
    Str root = str_from_cstr(app->root);
    for (u32 k = 0; app->agent && k < app->agent->slots.len; k++) {
        ThreadMeta *m =
            k == app->agent->current ? &app->agent->meta : &app->agent->slots.items[k].meta;
        if (m->env && m->env->user == user && m->root[0]) root = str_from_cstr(m->env->root);
    }
    OpenText *open = arena_alloc_n(arena, OpenText, app->docs.len + 1);
    u32 n = 0;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        Str path = str_from_cstr(od->path ? od->path : "");
        if (od->multi || od->title || !str_starts_with(path, root) || path.len <= root.len + 1 ||
            path.ptr[root.len] != '/')
            continue;
        open[n++] = (OpenText){str_sub(path, root.len + 1, path.len), *buf_text(od->doc->buf)};
    }
    *out = open;
    return n;
}

// Replaces the whole text of a document as one undo step that touches only what differs:
// bytes [*at, *end) of the new text. False when nothing does.
bool agent_set_text(App *app, OpenDoc *od, Str text, u32 *at, u32 *end) {
    ArenaMark scratch = scratch_begin(NULL);
    Str now = rope_to_str(buf_text(od->doc->buf), scratch.arena);
    FollowSpan span = follow_span(now, text);
    bool differs = span.start != now.len || span.start != text.len;
    if (differs) {
        Replacement r = {(u32)span.start, (u32)span.old_end,
                         str_sub(text, span.start, span.new_end)};
        app_edit_doc(app, od, &r, 1);
    }
    *at = (u32)span.start;
    *end = (u32)span.new_end;
    scratch_end(scratch);
    return differs;
}

// The file gets a tab, so that it can be seen, saved and closed like any
// other; in the background, and never among the terminals.
static void show_in_background(App *app, OpenDoc *od) {
    Pane *keep = app->win->active_pane;
    if (keep == app->win->dock && app->win->last_pane) app->win->active_pane = app->win->last_pane;
    if (app->win->active_pane != app->win->dock) app_view_of(app, od);
    app->win->active_pane = keep;
}

// Whether the editors follow this thread: following is on and it is the thread shown.
static bool followed(const Agent *a, const ThreadCtx *ctx) {
    return a->following && !strcmp(ctx->id, a->meta.id);
}

// Brings the tab of a document to the front of the editors, with the cursor at `offset` when
// `place` says so. The keyboard stays where it is: in the message, or in a terminal.
static void follow_to(App *app, OpenDoc *od, bool place, u32 offset) {
    Pane *keep = app->win->active_pane;
    Focus focus = app->win->focus;
    if (keep == app->win->dock && app->win->last_pane) app->win->active_pane = app->win->last_pane;
    if (app->win->active_pane != app->win->dock) {
        Tab *t = app_view_of(app, od);
        app_reveal_tab(app, t);
        if (place && t->kind == TAB_TEXT)
            editor_set_cursor(t->ed, MIN(offset, buf_len(od->doc->buf)));
        app->win->focus = focus;
    }
    if (keep == app->win->dock) app->win->active_pane = keep;
    app->dirty = true;
}

// What an agent did at bytes [at, end) of a document, for agent_mark.
typedef enum MarkKind {
    MARK_READ,     // read
    MARK_PROPOSED, // written through Wye: a change to review
    MARK_ON_DISK,  // written on disk by the agent itself
} MarkKind;

// Bytes [at, end) of a document are where an agent last was in it: tinted for a while, and
// what it proposed marked in the gutter until the change is accepted or rejected. Anchors, so
// that the place stays the same text whatever is typed around it.
static void mark_place(App *app, OpenDoc *od, u32 at, u32 end, MarkKind kind) {
    Agent *a = app->agent;
    Buffer *buf = od->doc->buf;
    od->agent_mark = true;
    od->agent_read = kind == MARK_READ;
    od->agent_bar = kind == MARK_PROPOSED;
    od->agent_from = buf_anchor_at(buf, at, BIAS_RIGHT);
    od->agent_to = buf_anchor_at(buf, end, BIAS_LEFT);
    od->agent_ns = app->now_ns;
    od->agent_fade_ns = a->tint_ns;
    a->here_ns = app->now_ns;
    a->tint_until_ns = MAX(a->tint_until_ns, app->now_ns + a->tint_ns);
    app->dirty = true;
}

void agent_mark_written(App *app, OpenDoc *od, u32 at, u32 end) {
    mark_place(app, od, at, end, MARK_PROPOSED);
}

// The bars of files with no change left to review are taken away.
static void marks_settle(App *app) {
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->agent_bar && !(od->path && agent_change_for(app->agent, od->path)))
            od->agent_bar = false;
    }
}


bool agent_mark_of(App *app, const OpenDoc *od, AgentMark *out) {
    Agent *a = app->agent;
    *out = (AgentMark){0};
    if (!a || !od || !od->agent_mark || od->multi) return false;
    const Buffer *buf = od->doc->buf;
    follow_lines(buf_text(buf), buf_anchor_offset(buf, od->agent_from),
                 buf_anchor_offset(buf, od->agent_to), &out->first, &out->last);
    f32 fade = follow_fade(od->agent_ns, app->now_ns, od->agent_fade_ns);
    // The last place of an agent at work stays lit, more faintly, until it goes elsewhere.
    bool here = od->agent_ns == a->here_ns && agent_busy(a);
    out->read = od->agent_read;
    out->tint = here ? MAX(fade, 0.35f) : fade;
    out->bar = od->agent_bar || (!od->agent_read && fade > 0);
    if (here || fade > 0)
        snprintf(out->label, sizeof out->label, "AGENT \xc2\xb7 %s",
                 od->agent_read ? "reading" : "writing");
    out->shown = out->bar || out->tint > 0 || out->label[0];
    return out->shown;
}

void agent_label_draw(App *app, const EditorView *view, RectF clip) {
    if (!view->agent_label_shown || !view->agent.label[0]) return;
    FontMetrics m = fontset_metrics(app->win->fonts);
    Str label = str_from_cstr(view->agent.label);
    f32 h = MIN(m.line_height, ceilf(fontset_metrics(app->win->ui_fonts).line_height + px(app, 4)));
    f32 w = ui_badge_width(app, label);
    // After the end of the line, or against the right edge when the line reaches it.
    f32 x = MIN(view->agent_label_x + 2 * px(app, UI_PAD),
                view->agent_label_right - w - px(app, UI_PAD));
    RectF box = {roundf(x), roundf(view->agent_label_y + (m.line_height - h) * 0.5f), w, h};
    gfx_clip(app->win->renderer, &clip);
    // Opaque under the badge's light fill, so that the text of a long line does not show.
    gfx_rect_styled(app->win->renderer, box, g_theme.background, box.h * 0.5f, 0,
                    g_theme.background);
    ui_badge(app, box, label, g_theme.accent, true);
}

void agent_disk_changed(App *app, OpenDoc *od, const Rope *before) {
    Agent *a = app->agent;
    if (!a || !a->wrote_path[0] || !od->path || strcmp(od->path, a->wrote_path)) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str was = rope_to_str(before, scratch.arena),
        now = rope_to_str(buf_text(od->doc->buf), scratch.arena);
    FollowSpan span = follow_span(was, now);
    if (span.start != was.len || span.start != now.len) {
        mark_place(app, od, (u32)span.start, (u32)span.new_end, MARK_ON_DISK);
        if (a->wrote_follow && a->following) follow_to(app, od, true, (u32)span.start);
    }
    scratch_end(scratch);
}

// The agent is at a file (ToolEnv.visit). An external agent that writes on disk by itself
// says which file it changes: what changes there while it works is marked as its doing, now
// if the file was written already, or when Wye sees it change. When it is followed, the file
// comes to the front at that line, and what it reads is marked. A file that is not text is
// left alone. A folder where it runs a command only says where the thread works.
static void visit(void *user, const char *abs, u32 line, u32 lines, ToolVisit how) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    Agent *a = app->agent;
    where_seen(app, ctx->id, abs);
    if (how == TOOL_VISIT_RUN) return;
    bool follow = followed(a, ctx);
    abs = own_name(app, abs);
    OpenDoc *od = app_find_doc(app, abs);
    if (how == TOOL_VISIT_WRITE || how == TOOL_VISIT_WROTE) {
        snprintf(a->wrote_path, sizeof a->wrote_path, "%s", abs);
        a->wrote_follow = follow;
        u64 marked = od ? od->agent_ns : 0;
        // Marked and gone to by agent_disk_changed, at what changed.
        if (od && app_follow_disk(app, od) && od->agent_ns != marked) return;
    }
    if (!follow) return;
    bool loaded = false;
    if (!od) {
        loaded = true;
        FileInfo info = os_file_info(abs);
        if (!info.exists || info.is_dir) return;
        od = app_load_doc(app, abs);
        if (od && od->doc->lossy) {
            app_drop_doc(app, od);
            return;
        }
    }
    if (!od || od->doc->lossy || od->multi || od->title) return;
    const Rope *text = buf_text(od->doc->buf);
    u32 at = follow_line_offset(text, line);
    if (how == TOOL_VISIT_READ) {
        u32 from = MAX(line, 1);
        u32 end = lines && from + lines <= rope_line_count(text)
                      ? follow_line_offset(text, from + lines)
                      : rope_len(text);
        mark_place(app, od, at, end, MARK_READ);
    } else if (how == TOOL_VISIT_WROTE && loaded) {
        // Not open until it was written: a file the agent has just made, all of it its own.
        mark_place(app, od, 0, rope_len(text), MARK_ON_DISK);
    }
    follow_to(app, od, true, at);
}

// The document of a file an agent changes, opened or made, and its record, which keeps the
// text from before the first change. NULL, and why, when it cannot be.
static Change *change_open(ThreadCtx *ctx, const char *abs, bool may_create, OpenDoc **out,
                           const char **why) {
    App *app = ctx->app;
    Agent *a = app->agent;
    OpenDoc *od = app_find_doc(app, abs);
    bool created = false;
    *why = NULL;
    where_seen(app, ctx->id, abs);
    if (!od && os_file_info(abs).exists) {
        od = app_load_doc(app, abs);
    } else if (!od && may_create) {
        Document *doc = doc_new(1);
        doc->path = strdup(abs);
        od = app_adopt_doc(app, doc);
        od->missing = true; // not on disk until it is saved
        created = true;
    } else if (!od) {
        *why = "there is no such file";
        return NULL;
    }
    if (!od)
        *why = "this file cannot be opened as text";
    else if (od->doc->lossy || od->multi || od->title)
        *why = "this file is not UTF-8 text";
    if (*why) return NULL;
    Change *c = agent_change_for(a, abs);
    if (!c) {
        ArenaMark scratch = scratch_begin(NULL);
        Change n = {
            strdup(abs),
            strdup(str_cstr(scratch.arena, rope_to_str(buf_text(od->doc->buf), scratch.arena))),
            created,
            false,
            NULL,
            {0}};
        scratch_end(scratch);
        memcpy(n.thread, ctx->id, sizeof n.thread);
        array_push(&a->changes, n);
        c = &array_last(&a->changes);
    }
    // What the file is before this change, for the thread's checkpoints.
    if (ctx->id[0]) {
        ArenaMark scratch = scratch_begin(NULL);
        Str now = rope_to_str(buf_text(od->doc->buf), scratch.arena);
        agent_checkpoint_touch(app, ctx->id, abs, !created, now, c->deleting, c->to);
        scratch_end(scratch);
    }
    show_in_background(app, od);
    *out = od;
    a->review_stale = true;
    app->dirty = true;
    return c;
}

static const char *propose(void *user, const char *abs, Str text) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    if (!utf8_valid(text) || memchr(text.ptr ? text.ptr : "", 0, text.len))
        return "the new text is not valid UTF-8";
    OpenDoc *od;
    const char *why;
    Change *c = change_open(ctx, own_name(app, abs), true, &od, &why);
    if (!c) return why;
    c->deleting = false; // written again: it stays
    ArenaMark scratch = scratch_begin(NULL);
    u32 at, end;
    if (agent_set_text(app, od, text_normalize_newlines(scratch.arena, text), &at, &end)) {
        agent_mark_written(app, od, at, end);
        if (followed(app->agent, ctx)) follow_to(app, od, true, at);
    }
    scratch_end(scratch);
    return NULL;
}

const char *agent_propose_file(App *app, const char *abs, Str text) {
    if (!app->agent) return "the agent is not running";
    return propose(&app->agent->ctx, abs, text);
}

static const char *propose_delete(void *user, const char *abs) {
    ThreadCtx *ctx = user;
    OpenDoc *od;
    const char *why;
    Change *c = change_open(ctx, own_name(ctx->app, abs), false, &od, &why);
    if (!c) return why;
    if (c->deleting) return "this file is proposed for deletion already";
    c->deleting = true;
    free(c->to); // the new name of a file that goes is no more
    c->to = NULL;
    if (followed(ctx->app->agent, ctx)) follow_to(ctx->app, od, false, 0);
    return NULL;
}

static const char *propose_rename(void *user, const char *from, const char *to) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    if (app_find_doc(app, to) || change_to(app->agent, to))
        return "there is already a file at new_path";
    OpenDoc *od;
    const char *why;
    Change *c = change_open(ctx, own_name(app, from), false, &od, &why);
    if (!c) return why;
    if (c->deleting) return "this file is proposed for deletion";
    // A second rename replaces the first: the file moves once, from where it is on disk.
    free(c->to);
    c->to = strdup(to);
    if (followed(app->agent, ctx)) follow_to(app, od, false, 0);
    return NULL;
}

// --- settings --------------------------------------------------------------------------------

static void free_words(char **words) {
    for (char **w = words; w && *w; w++) free(*w);
    free(words);
}

// ["program", "argument"...] as an argv; NULL when it is not one.
static char **words_of(const JsonValue *v) {
    if (!v || v->type != JSON_ARRAY || !v->item_count || v->item_count > 64) return NULL;
    char **out = calloc(v->item_count + 1, sizeof *out);
    ASSERT(out);
    for (u32 i = 0; i < v->item_count; i++) {
        Str s = json_str(v->items[i], S(""));
        if (v->items[i]->type != JSON_STRING || memchr(s.ptr ? s.ptr : "", 0, s.len) ||
            (i == 0 && !s.len)) {
            free_words(out);
            return NULL;
        }
        out[i] = strndup(s.ptr ? s.ptr : "", s.len);
    }
    return out;
}

// { "NAME": "value" } as NAME=value. A value "$OTHER" is taken from Wye's own
// environment, so that a secret need not be written in the settings.
static char **env_of(const JsonValue *v) {
    u32 count = v && v->type == JSON_OBJECT ? MIN(v->member_count, 64) : 0;
    char **out = calloc(count + 1, sizeof *out);
    ASSERT(out);
    u32 n = 0;
    for (u32 i = 0; i < count; i++) {
        Str key = v->members[i].key, value = json_str(v->members[i].value, S(""));
        if (!key.len || memchr(key.ptr, '=', key.len) || memchr(key.ptr, 0, key.len) ||
            memchr(value.ptr ? value.ptr : "", 0, value.len))
            continue;
        ArenaMark scratch = scratch_begin(NULL);
        const char *text = str_cstr(scratch.arena, value);
        if (text[0] == '$') text = getenv(text + 1);
        if (text) {
            Str line = str_fmt(scratch.arena, "%.*s=%s", STR_ARG(key), text);
            out[n++] = strndup(line.ptr, line.len);
        }
        scratch_end(scratch);
    }
    return out;
}

static char *written(const JsonValue *v) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    if (v)
        json_write_value(&w, v);
    else
        json_write_null(&w);
    array_push(&out, 0);
    return (char *)out.items;
}

static void end_thread(App *app) {
    Agent *a = app->agent;
    ai_agent_free(a->thread);
    a->thread = NULL;
    if (a->thread_config) {
        ai_config_free(a->thread_config);
        free(a->thread_config);
        a->thread_config = NULL;
    }
    acp_stop(a->acp);
    a->acp = NULL;
    a->asked = 0;
    a->asked_ai = 0;
    if (a->asking && app->win->picker.open) picker_close(app);
    a->asking = false;
    a->scroll = 0;
    a->follow = true;
    a->rows_of = NULL;
    array_clear(&a->rows);
    a->selected = a->selecting = false;
}

static void attachments_free(Attachments *list) {
    for (usize i = 0; i < list->len; i++) {
        free(list->items[i].name);
        free(list->items[i].block);
        free(list->items[i].data);
    }
    array_free(list);
}

// The field of a thread set aside.
static void slot_free_input(Slot *s) {
    editor_free(s->input);
    buf_free(s->input_buf);
    s->input = NULL;
    s->input_buf = NULL;
    attachments_free(&s->attached);
    s->attached_bytes = 0;
}

static void meta_free(ThreadMeta *m);

static void slot_free(Slot *s) {
    slot_free_input(s);
    ai_agent_free(s->thread);
    s->thread = NULL;
    if (s->thread_config) {
        ai_config_free(s->thread_config);
        free(s->thread_config);
        s->thread_config = NULL;
    }
    acp_stop(s->acp);
    s->acp = NULL;
    meta_free(&s->meta); // after the agents, which use what it holds
}

static void stop_servers(App *app) {
    Agent *a = app->agent;
    if (a->thread) ai_agent_stop(a->thread); // a call of theirs may be under way
    if (a->thread) ai_agent_set_mcp(a->thread, a->servers, 0);
    for (u32 i = 0; i < a->slots.len; i++) {
        if (i == a->current || !a->slots.items[i].thread) continue;
        ai_agent_stop(a->slots.items[i].thread);
        ai_agent_set_mcp(a->slots.items[i].thread, a->servers, 0);
    }
    for (u32 i = 0; i < a->server_count; i++) {
        if (a->apps) mcp_apps_forget_server(a->apps, a->servers[i]);
        mcp_stop(a->servers[i]);
    }
    a->server_count = 0;
    free(a->servers);
    a->servers = NULL;
    free(a->signin_opened);
    a->signin_opened = NULL;
}

// A value of the settings that may be "$NAME", read from Wye's own environment; NULL when that
// variable is not set (in arena).
static const char *setting_secret(Arena *arena, const JsonValue *v) {
    Str s = json_str(v, S(""));
    if (!s.len || memchr(s.ptr, 0, s.len)) return NULL;
    const char *text = str_cstr(arena, s);
    return text[0] == '$' ? getenv(text + 1) : text;
}

// One server of "mcp_servers": a program ("command") or an address ("url").
static McpServer *start_server(App *app, Str key, const JsonValue *v, bool apps, Arena *arena) {
    McpConfig cfg = {.name = str_cstr(arena, key),
                     .apps = apps && json_bool(json_get(v, "apps"), true)};
    bool ok;
    cfg.permission = mcp_permission_parse(json_str(json_get(v, "permission"), S("ask")), &ok);
    if (!ok)
        app_set_status(app, "mcp_servers.%s.permission: \"ask\", \"allow\" or \"deny\"", cfg.name);
    const JsonValue *tools = json_get(v, "tools");
    u32 rules = tools && tools->type == JSON_OBJECT ? MIN(tools->member_count, 512) : 0;
    McpToolRule *rule = arena_alloc_n(arena, McpToolRule, rules + 1);
    for (u32 i = 0; i < rules; i++) {
        McpPermission perm = mcp_permission_parse(json_str(tools->members[i].value, S("")), &ok);
        if (!ok) {
            app_set_status(app, "mcp_servers.%s.tools.%.*s: \"ask\", \"allow\" or \"deny\"",
                           cfg.name, STR_ARG(tools->members[i].key));
            continue;
        }
        rule[cfg.rule_count++] = (McpToolRule){str_cstr(arena, tools->members[i].key), perm};
    }
    cfg.rules = rule;
    Str url = json_str(json_get(v, "url"), S(""));
    if (url.len) {
        cfg.url = str_cstr(arena, url);
        const JsonValue *headers = json_get(v, "headers");
        u32 count = headers && headers->type == JSON_OBJECT ? MIN(headers->member_count, 32) : 0;
        HttpHeader *h = arena_alloc_n(arena, HttpHeader, count + 1);
        for (u32 i = 0; i < count; i++) {
            const char *value = setting_secret(arena, headers->members[i].value);
            if (value)
                h[cfg.header_count++] = (HttpHeader){headers->members[i].key, str_from_cstr(value)};
        }
        cfg.headers = h;
        const JsonValue *oauth = json_get(v, "oauth");
        const char *client_id = setting_secret(arena, json_get(oauth, "client_id"));
        const char *secret = setting_secret(arena, json_get(oauth, "client_secret"));
        cfg.client_id = client_id ? client_id : "";
        cfg.client_secret = secret ? secret : "";
        cfg.scope = str_cstr(arena, json_str(json_get(oauth, "scope"), S("")));
        i64 port = json_int(json_get(oauth, "callback_port"), 0);
        cfg.callback_port = port > 0 && port < 65536 ? (u16)port : 0;
        cfg.auth_dir =
            str_cstr(arena, str_fmt(arena, "%.*s/mcp-auth", STR_ARG(config_data_dir(arena))));
        return mcp_open(&cfg, wake, app);
    }
    char **argv = words_of(json_get(v, "command")), **env = env_of(json_get(v, "env"));
    if (!argv) {
        app_set_status(app,
                       "mcp_servers.%s: \"command\" must be a list of words, or \"url\" an address",
                       cfg.name);
        free_words(env);
        return NULL;
    }
    cfg.argv = argv;
    cfg.env = env;
    cfg.cwd = app->no_project ? NULL : app->root;
    McpServer *server = mcp_open(&cfg, wake, app);
    free_words(argv);
    free_words(env);
    return server;
}

static void free_externals(Agent *a) {
    for (u32 i = 0; i < a->externals.len; i++) {
        free_words(a->externals.items[i].argv);
        free_words(a->externals.items[i].env);
        if (a->externals.items[i].installer) install_free(a->externals.items[i].installer);
    }
    a->externals.len = 0;
}

// Where the projects' allow rules are kept: in the configuration folder, never in the project,
// which an agent can write.
char *agent_rules_file(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/command_rules.json", STR_ARG(config_dir(arena))));
}

// The person chose to always run commands that start as this one does, in this project.
static void keep_rule(App *app, Str rule) {
    Agent *a = app->agent;
    ArenaMark scratch = scratch_begin(NULL);
    Str why = S("");
    if (app->no_project || !cmdrules_save_project(scratch.arena, agent_rules_file(scratch.arena),
                                                  str_from_cstr(app->root), rule, &why)) {
        app_set_status(app, "the rule is not kept: %.*s", STR_ARG(why));
    } else {
        cmdrules_add(&a->command_rules, false, rule);
        app_set_status(app,
                       "commands starting with \"%.*s\" now run without asking in this "
                       "project",
                       STR_ARG(rule));
    }
    scratch_end(scratch);
}

void agent_configure(App *app, const JsonValue *settings) {
    Agent *a = app->agent;
    ai_config_load(&a->config, json_get(settings, "ai"));
    if (a->model[0]) snprintf(a->config.model, sizeof a->config.model, "%s", a->model);
    a->keep_threads = json_bool(json_path(settings, "ai.keep_threads"), true);
    a->project_rules = json_bool(json_path(settings, "ai.project_rules"), true);
    // Turning ai.follow on starts following; turning it off leaves what the person chose.
    bool follow = json_bool(json_path(settings, "ai.follow"), false);
    if (follow && !a->follow_always) a->following = true;
    a->follow_always = follow;
    a->tint_ns = (u64)CLAMP(json_int(json_path(settings, "ai.change_highlight_ms"), TINT_MS), 0,
                            TINT_MAX_MS) *
                 1000000;
    a->rules_ns = 0; // named again
    ToolMode mode = TOOL_MODE_ASK;
    if (!tool_mode_parse(json_str(json_path(settings, "ai.permission_mode"), S("ask")), &mode))
        app_set_status(app, "ai.permission_mode is \"ask\", \"auto\" or \"plan\"");
    a->default_mode = (u8)mode;
    a->command_network = json_bool(json_path(settings, "ai.command_network"), false);
    a->max_delegates = (u32)CLAMP(
        json_int(json_path(settings, "ai.max_delegates"), AGENT_DELEGATES), 0, AGENT_DELEGATES_MAX);
    a->command_timeout =
        (u32)CLAMP(json_int(json_path(settings, "ai.command_timeout"), TOOL_COMMAND_TIMEOUT), 1,
                   TOOL_COMMAND_TIMEOUT);
    cmdrules_clear(&a->command_rules);
    u32 bad =
        cmdrules_add_json(&a->command_rules, false, json_path(settings, "ai.allowed_commands")) +
        cmdrules_add_json(&a->command_rules, true, json_path(settings, "ai.denied_commands"));
    if (bad)
        app_set_status(app,
                       "ai.allowed_commands and ai.denied_commands are lists of words, such "
                       "as \"make test\": %u left out",
                       bad);
    if (!app->no_project) {
        ArenaMark scratch = scratch_begin(NULL);
        if (!cmdrules_load_project(&a->command_rules, agent_rules_file(scratch.arena),
                                   str_from_cstr(app->root)))
            app_set_status(app, "%s is not a JSON object of folders and lists of commands",
                           agent_rules_file(scratch.arena));
        scratch_end(scratch);
    }
    a->env.command_rules = &a->command_rules;
    a->trusted = !app->no_project && config_is_trusted(str_from_cstr(app->root));
    free_words(a->notify_command);
    a->notify_command = words_of(json_path(settings, "ai.notify_command"));
    a->completions = json_bool(json_get(settings, "inline_completions"), true);

    // MCP servers: programs and addresses of the person's choosing, from their own settings.
    a->env.images = &a->config;
    if (!a->apps) a->apps = mcp_apps_new(wake, app);
    const JsonValue *servers = json_get(settings, "mcp_servers");
    // The setting of the views is part of what the servers are started with.
    a->open_apps = a->config.mcp_apps == AI_MCP_APPS_OPEN;
    char *config;
    {
        ByteBuf both = {0};
        JsonWriter w = json_writer(&both);
        json_begin_array(&w);
        json_write_int(&w, a->config.mcp_apps);
        if (servers) json_write_value(&w, servers);
        json_end_array(&w);
        array_push(&both, 0);
        config = (char *)both.items;
    }
    if (!a->server_config || strcmp(config, a->server_config) != 0) {
        stop_servers(app);
        u32 count = servers && servers->type == JSON_OBJECT ? servers->member_count : 0;
        a->servers = calloc(count + 1, sizeof *a->servers);
        a->signin_opened = calloc(count + 1, sizeof *a->signin_opened);
        ASSERT(a->servers && a->signin_opened);
        for (u32 i = 0; i < count; i++) {
            ArenaMark scratch = scratch_begin(NULL);
            McpServer *server =
                start_server(app, servers->members[i].key, servers->members[i].value,
                             a->config.mcp_apps != AI_MCP_APPS_OFF, scratch.arena);
            if (server) a->servers[a->server_count++] = server;
            scratch_end(scratch);
        }
        if (a->thread) ai_agent_set_mcp(a->thread, a->servers, a->server_count);
        for (u32 i = 0; i < a->slots.len; i++)
            if (i != a->current && a->slots.items[i].thread)
                ai_agent_set_mcp(a->slots.items[i].thread, a->servers, a->server_count);
    }
    free(a->server_config);
    a->server_config = config;

    // External agents.
    const JsonValue *agents = json_get(settings, "agents");
    config = written(agents);
    if (!a->external_config || strcmp(config, a->external_config) != 0) {
        if (a->chosen >= 0) {
            end_thread(app);
            a->chosen = -1;
        }
        for (u32 i = 0; i < a->slots.len; i++) {
            Slot *s = &a->slots.items[i];
            if (i == a->current || s->chosen < 0) continue;
            acp_stop(s->acp);
            s->acp = NULL;
            s->chosen = -1;
        }
        free_externals(a);
        for (u32 i = 0; agents && agents->type == JSON_OBJECT && i < agents->member_count; i++) {
            const JsonValue *v = agents->members[i].value;
            External e = {.argv = words_of(json_get(v, "command"))};
            Str name = agents->members[i].key;
            if (!e.argv || !name.len) {
                free_words(e.argv);
                continue;
            }
            e.env = env_of(json_get(v, "env"));
            snprintf(e.name, sizeof e.name, "%.*s", (int)MIN(name.len, sizeof e.name - 1),
                     name.ptr);
            // The adapter published under that name is frozen with the models of its day.
            for (char **w = e.argv; *w; w++)
                if (strstr(*w, "/claude-code-acp"))
                    app_set_status(app,
                                   "agents.%s runs the old claude-code-acp adapter, "
                                   "whose models are out of date: remove it and choose "
                                   "Claude Agent",
                                   e.name);
            array_push(&a->externals, e);
        }
        // Claude Agent, unless the settings define one of that name.
        bool named = false;
        for (u32 i = 0; i < a->externals.len; i++)
            named |= !strcmp(a->externals.items[i].name, BUILTIN_CLAUDE);
        if (!named) {
            External e = {.builtin = true};
            snprintf(e.name, sizeof e.name, "%s", BUILTIN_CLAUDE);
            array_push(&a->externals, e);
        }
    }
    free(a->external_config);
    a->external_config = config;
    app->dirty = true;
}

// An empty field, for a thread that has none yet.
static void input_open(App *app, Agent *a) {
    a->input_buf = buf_new(1, S(""));
    a->input = editor_new(a->input_buf);
    eview_init(app, &a->input_view, a->input);
    a->input_view.plain = a->input_view.wrap = true;
}

void agent_init(App *app) {
    Agent *a = calloc(1, sizeof *a);
    ASSERT(a);
    a->hovered = -1;
    app->agent = a;
    ai_config_load(&a->config, NULL);
    a->completions = true;
    a->chosen = -1;
    a->follow = true;
    array_push(&a->slots, (Slot){0});
    meta_new(&a->meta);
    a->keep_threads = true;
    a->project_rules = true;
    a->command_timeout = TOOL_COMMAND_TIMEOUT;
    a->max_delegates = AGENT_DELEGATES;
    a->sandbox = command_sandbox_available();
    a->trusted = !app->no_project && config_is_trusted(str_from_cstr(app->root));
    if (!app->no_project) {
        ArenaMark scratch = scratch_begin(NULL);
        a->threads_dir = strdup(
            str_cstr(scratch.arena, config_threads_dir(scratch.arena, str_from_cstr(app->root))));
        scratch_end(scratch);
    }
    a->ctx.app = app;
    a->env = (ToolEnv){.root = app->root,
                       .pool = app->pool,
                       .project = app->project,
                       .user = &a->ctx,
                       .open_text = open_text,
                       .propose = propose,
                       .propose_delete = propose_delete,
                       .propose_rename = propose_rename,
                       .open_texts = open_texts,
                       .visit = visit};
    a->tint_ns = (u64)TINT_MS * 1000000;
    input_open(app, a);
}

void agent_attached_remove(Agent *a, usize index) {
    Attachment *at = &a->attached.items[index];
    a->attached_bytes -= strlen(at->block);
    free(at->name);
    free(at->block);
    free(at->data);
    free(at->path);
    array_remove(&a->attached, index);
}

static void clear_attached(Agent *a) {
    while (a->attached.len) agent_attached_remove(a, a->attached.len - 1);
}

void agent_attached_add(Agent *a, Str name, Str block) {
    Attachment at = {.name = strndup(name.ptr, name.len), .block = strndup(block.ptr, block.len)};
    ASSERT(at.name && at.block);
    array_push(&a->attached, at);
    a->attached_bytes += block.len;
}

static void copied_forget(Agent *a) {
    free(a->copied_text);
    free(a->copied_name);
    free(a->copied_block);
    free(a->copied_path);
    a->copied_text = a->copied_name = a->copied_block = a->copied_path = NULL;
}

// Where the attachment added last comes from.
void agent_attached_place(Agent *a, const char *path, u32 first, u32 last) {
    Attachment *at = &array_last(&a->attached);
    at->path = path ? strdup(path) : NULL;
    at->first = first;
    at->last = last;
}

const AiConfig *agent_config(App *app) {
    return app->agent ? &app->agent->config : NULL;
}

void agent_attach_text(App *app, Str name, Str block) {
    Agent *a = app->agent;
    if (!a) return;
    agent_attached_add(a, name, block);
    app_show_side(app, SIDE_AGENT);
    app->win->focus = FOCUS_AGENT;
    app->dirty = true;
}

bool agent_trusted(App *app) {
    return app->agent && app->agent->trusted;
}

void agent_shutdown(App *app) {
    Agent *a = app->agent;
    if (!a) return;
    if (a->ghost.call) model_call_free(a->ghost.call);
    free(a->ghost.text);
    for (u32 k = 0; k < a->slots.len; k++) save_slot(app, k, false);
    end_thread(app);
    meta_free(&a->meta);
    array_free(&a->listed);
    free(a->threads_dir);
    free_words(a->notify_command);
    cmdrules_free(&a->command_rules);
    for (u32 i = 0; i < a->slots.len; i++)
        if (i != a->current) slot_free(&a->slots.items[i]);
    stop_servers(app);
    free_externals(a);
    array_free(&a->externals);
    free(a->server_config);
    free(a->external_config);
    while (a->changes.len) change_remove(a, a->changes.len - 1);
    array_free(&a->changes);
    array_free(&a->rows);
    array_free(&a->laid);
    if (a->rows_arena) arena_free(a->rows_arena);
    array_free(&a->slots);
    // After the threads, whose calls under way give their delegations up as they go.
    while (a->delegations.len) agent_delegation_remove(a, a->delegations.len - 1);
    array_free(&a->delegations);
    array_free(&a->watch);
    array_free(&a->watched);
    array_free(&a->slot_tabs);
    clear_attached(a);
    array_free(&a->attached);
    array_free(&a->logins);
    copied_forget(a);
    editor_free(a->input);
    buf_free(a->input_buf);
    mcp_apps_free(a->apps); // after the threads, which forget their apps
    ai_config_free(&a->config);
    free(a);
    app->agent = NULL;
}

// --- the conversation -----------------------------------------------------------------------

Transcript *agent_transcript(Agent *a) {
    // A thread from an earlier run shows what it had until its agent starts.
    if (a->chosen >= 0)
        return a->acp                      ? acp_transcript(a->acp)
               : a->meta.history.notes.len ? &a->meta.history
                                           : NULL;
    return a->thread ? ai_agent_transcript(a->thread) : NULL;
}

bool agent_busy(const Agent *a) {
    if (a->chosen >= 0) return a->acp && acp_state(a->acp) == ACP_WORKING;
    return a->thread && ai_agent_busy(a->thread);
}

// The messages agent_waiting in the thread shown, or NULL when it has not begun.
MessageQueue *agent_waiting(Agent *a) {
    if (a->chosen >= 0) return a->acp ? acp_queue(a->acp) : &a->meta.held;
    return a->thread ? ai_agent_queue(a->thread) : NULL;
}

u32 agent_waiting_count(Agent *a) {
    MessageQueue *q = agent_waiting(a);
    return q ? (u32)q->items.len : 0;
}

const char *agent_name(const Agent *a) {
    return a->chosen >= 0       ? a->externals.items[a->chosen].name
           : a->config.model[0] ? a->config.model
                                : "no model";
}

// --- threads -----------------------------------------------------------------------------------

// The thread shown, as a slot.
Slot agent_live(const Agent *a) {
    Slot s = {.chosen = a->chosen,
              .thread = a->thread,
              .thread_config = a->thread_config,
              .acp = a->acp,
              .scroll = a->scroll,
              .follow = a->follow,
              .editing = a->editing,
              .meta = a->meta};
    snprintf(s.model, sizeof s.model, "%s", a->model);
    snprintf(s.config_model, sizeof s.config_model, "%s", a->config.model);
    snprintf(s.name, sizeof s.name, "%s", a->thread_name);
    return s;
}

Slot agent_slot_at(const Agent *a, u32 k) {
    return k == a->current ? agent_live(a) : a->slots.items[k];
}

const Transcript *agent_slot_transcript(const Slot *s) {
    if (s->chosen >= 0)
        return s->acp                      ? acp_transcript(s->acp)
               : s->meta.history.notes.len ? &s->meta.history
                                           : NULL;
    return s->thread ? ai_agent_transcript(s->thread) : NULL;
}

usize agent_memory(App *app) {
    Agent *a = app->agent;
    if (!a) return 0;
    usize n = sizeof *a + (a->rows_arena ? arena_used(a->rows_arena) : 0) +
              a->rows.cap * sizeof *a->rows.items + a->laid.cap * sizeof *a->laid.items;
    if (!a->slots.len) {
        const Transcript *t = agent_transcript(a);
        return n + (t ? transcript_memory(t) : 0);
    }
    for (u32 k = 0; k < a->slots.len; k++) {
        Slot s = agent_slot_at(a, k);
        const Transcript *t = agent_slot_transcript(&s);
        n += sizeof s + (t ? transcript_memory(t) : 0);
    }
    return n;
}

bool agent_slot_busy(const Slot *s) {
    if (s->chosen >= 0) return s->acp && acp_state(s->acp) == ACP_WORKING;
    return s->thread && ai_agent_busy(s->thread);
}

bool agent_slot_asking(const Slot *s) {
    if (s->chosen < 0) return s->thread && ai_agent_question(s->thread)->request;
    const AcpQuestion *q = s->acp ? acp_question(s->acp) : NULL;
    return q && q->request;
}

// What a thread is called: the start of its first message, or what it talks to.
// The same as the list of closed threads gives it (thread_title).
void agent_slot_title(const Slot *s, char *out, usize cap) {
    thread_title(str_from_cstr(s->name), agent_slot_transcript(s), out, cap);
}

// What a thread is doing, as its marks show it. A thread that asks is also at
// work; the question is what the person has to see.
AgentActivity agent_slot_activity(const Slot *s) {
    return agent_slot_asking(s) ? AGENT_ASKING : agent_slot_busy(s) ? AGENT_WORKING : AGENT_IDLE;
}

// --- threads kept on disk ------------------------------------------------------------------------

static void slot_load(App *app, u32 k);
static void input_drop(Agent *a);
static void input_stash(Agent *a, Slot *s);

static void meta_new(ThreadMeta *m) {
    *m = (ThreadMeta){0};
    thread_new_id(m->id, sizeof m->id);
    m->created = m->active = (i64)time(NULL);
}

static void meta_free(ThreadMeta *m) {
    agent_plan_free(&m->plan);
    free(m->start_prompt);
    m->start_prompt = NULL;
    transcript_clear(&m->history);
    queue_clear(&m->held);
    if (m->env) {
        free(m->env->user);
        if (m->root[0]) free((char *)m->env->root);
        free(m->env);
        m->env = NULL;
    }
    if (m->web) {
        web_thread_free(m->web->thread);
        free(m->web);
        m->web = NULL;
    }
    project_snapshot_free(m->project);
    project_snapshot_free(m->next_project);
    m->project = m->next_project = NULL;
    if (m->git_arena) arena_free(m->git_arena);
    m->git_arena = NULL;
    m->git_for[0] = 0;
}


// WYE_DATA_DIR/browser/<thread>: the profile, downloads, pictures and recordings of a thread's
// browser. False when the name does not fit.
static bool thread_browser_dir(const ThreadMeta *m, char *out, usize cap) {
    ArenaMark scratch = scratch_begin(NULL);
    Str data = config_data_dir(scratch.arena);
    int n = snprintf(out, cap, "%.*s/browser/%s", STR_ARG(data), m->id);
    scratch_end(scratch);
    return n > 0 && (usize)n < cap && thread_id_valid(str_from_cstr(m->id));
}

// What the thread's tools see. Made on first use: the project's folder and files, or those of
// the thread's worktree.
ToolEnv *agent_meta_env(App *app, ThreadMeta *m) {
    Agent *a = app->agent;
    if (!m->env) {
        m->env = malloc(sizeof *m->env);
        ASSERT(m->env);
        *m->env = a->env;
        ThreadCtx *ctx = calloc(1, sizeof *ctx);
        ASSERT(ctx);
        ctx->app = app;
        memcpy(ctx->id, m->id, sizeof ctx->id);
        m->env->user = ctx;
        if (m->root[0]) {
            m->env->root = strdup(m->root);
            ASSERT(m->env->root);
            m->env->project = m->project;
        }
        // With the folder of its browser, whose name the environment points at.
        ThreadWeb *web = calloc(1, sizeof *web);
        ASSERT(web);
        m->web = &web->env;
        m->web->thread = web_thread_new();
        m->env->web = m->web;
        agent_env_apply(app, m);
    }
    return m->env;
}

ThreadMeta *agent_meta_at(Agent *a, u32 k) {
    return k == a->current ? &a->meta : &a->slots.items[k].meta;
}

// The thread's permission mode: its own, or the settings' default.
ToolMode agent_thread_mode(App *app, const ThreadMeta *m) {
    ToolMode mode;
    if (m->mode[0] && tool_mode_parse(str_from_cstr(m->mode), &mode)) return mode;
    return (ToolMode)app->agent->default_mode;
}

const char *agent_mode_label(App *app, const ThreadMeta *m) {
    ToolMode mode = agent_thread_mode(app, m);
    if (mode == TOOL_MODE_PLAN) return "Plan";
    if (!app->agent->trusted) return "No commands";
    return mode == TOOL_MODE_AUTO ? "Auto commands" : "Ask before commands";
}

// --- where a thread works ------------------------------------------------------------------


// Where a thread works, as the person is told: the branch checked out there (empty when the
// project is not a repository) and the folder.
WhereKind agent_thread_where(App *app, const ThreadMeta *m, char *branch, usize cap,
                             const char **folder) {
    if (m->seen[0]) {
        snprintf(branch, cap, "%s", m->seen_branch);
        *folder = m->seen;
        return WHERE_SEEN;
    }
    if (m->root[0]) {
        snprintf(branch, cap, "%s", m->branch);
        *folder = m->worktree[0] ? m->worktree : m->root;
        return WHERE_OWN;
    }
    // The project's folder: its branch only when git is looking at that folder.
    const GitStatus *g = &app->git.status;
    if (app->git.repo && git_on_project(app) && g->branch.len)
        snprintf(branch, cap, "%.*s", (int)MIN(g->branch.len, cap - 1), g->branch.ptr);
    else
        branch[0] = 0;
    *folder = app->root;
    return WHERE_PROJECT;
}

// The same in a sentence: "On screen-recording, in a worktree its agent made:
// .claude/worktrees/screen-recording". A folder inside the project is named from its top.
void agent_where_text(App *app, const ThreadMeta *m, char *out, usize cap) {
    char branch[160];
    const char *folder;
    WhereKind kind = agent_thread_where(app, m, branch, sizeof branch, &folder);
    usize root_len = app->root ? strlen(app->root) : 0;
    if (root_len && !strncmp(folder, app->root, root_len) && folder[root_len] == '/')
        folder += root_len + 1;
    int n = branch[0] ? snprintf(out, cap, "On %s, in ", branch) : snprintf(out, cap, "In ");
    if (n < 0 || (usize)n >= cap) return;
    snprintf(out + n, cap - (usize)n, "%s%s",
             kind == WHERE_SEEN  ? "a worktree its agent made: "
             : kind == WHERE_OWN ? "its worktree: "
                                 : "the project's folder",
             kind == WHERE_PROJECT ? "" : folder);
}

// The thread whose id this is, wherever it is kept.
ThreadMeta *agent_meta_of_id(Agent *a, const char *id) {
    if (!id[0]) return NULL;
    if (!strcmp(a->meta.id, id)) return &a->meta;
    for (u32 k = 0; k < a->slots.len; k++)
        if (!strcmp(agent_meta_at(a, k)->id, id)) return agent_meta_at(a, k);
    return NULL;
}

// The git folder the worktrees of the project's repository share; "" when there is none.
// Before git has said where the repository's top is (threads are opened again at the start),
// the project's folder is taken for it, and nothing is kept.
static const char *repo_common(App *app) {
    Agent *a = app->agent;
    if (a->common_read) return a->common;
    ArenaMark scratch = scratch_begin(NULL);
    Str common = S("");
    bool known = app->git.repo && git_on_project(app);
    if (!worktree_common_dir(scratch.arena, known ? app->git.top : app->root, &common) ||
        common.len >= sizeof a->common)
        common = S("");
    snprintf(a->common, sizeof a->common, "%.*s", STR_ARG(common));
    a->common_read = known;
    scratch_end(scratch);
    return a->common;
}

// Where the agent of thread `id` is at a file, or at a folder where it runs a command. One in
// another worktree of the repository than the thread's own folder (one the agent made by
// itself, with git) says the thread works there now, on the branch checked out there; one of
// its own folder that it is back. One in neither, outside the repository, changes nothing.
static void where_seen(App *app, const char *id, const char *abs) {
    ThreadMeta *m = agent_meta_of_id(app->agent, id);
    const char *common = repo_common(app);
    if (!m || !common[0] || !abs) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str top, branch;
    char own[PATH_MAX];
    bool has_own = m->worktree[0] && realpath(m->worktree, own);
    // Git may be looking at a folder added to the project; the agent works in the project's.
    Str repo = str_from_cstr(git_on_project(app) ? app->git.top : app->root);
    Str path = str_from_cstr(abs);
    // The repository's folder itself is where a command that goes back with `cd` is.
    bool in_repo = str_starts_with(path, repo) && (path.len == repo.len || abs[repo.len] == '/');
    if (worktree_containing(scratch.arena, abs, common, &top, &branch)) {
        if (has_own && str_eq(top, str_from_cstr(own))) {
            m->seen[0] = m->seen_branch[0] = 0;
        } else if (top.len < sizeof m->seen && branch.len < sizeof m->seen_branch) {
            snprintf(m->seen, sizeof m->seen, "%.*s", STR_ARG(top));
            snprintf(m->seen_branch, sizeof m->seen_branch, "%.*s", STR_ARG(branch));
        }
    } else if (in_repo && !has_own) {
        m->seen[0] = m->seen_branch[0] = 0;
    }
    scratch_end(scratch);
    app->dirty = true;
}

// A thread from an earlier run: the worktree its agent was last seen in, if it is one still,
// with what is checked out there now. Kept as it was written when the repository cannot be
// found yet.
static void seen_again(App *app, ThreadMeta *m) {
    const char *common = repo_common(app);
    if (!common[0]) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str top, branch;
    if (m->seen[0] && worktree_containing(scratch.arena, m->seen, common, &top, &branch) &&
        str_eq(top, str_from_cstr(m->seen)) && branch.len < sizeof m->seen_branch)
        snprintf(m->seen_branch, sizeof m->seen_branch, "%.*s", STR_ARG(branch));
    else
        m->seen[0] = m->seen_branch[0] = 0;
    scratch_end(scratch);
}

// What the thread's tools may do, from its mode, the folder's trust and the settings.
void agent_env_apply(App *app, ThreadMeta *m) {
    Agent *a = app->agent;
    if (!m->env) return;
    m->env->mode = (u8)agent_thread_mode(app, m);
    m->env->commands = a->trusted;
    m->env->unconfined = !a->sandbox;
    m->env->network = a->command_network;
    m->env->timeout_ms = a->command_timeout * 1000;
    m->env->rules = a->project_rules;
    m->env->command_rules = &a->command_rules;
    if (m->web) {
        m->web->rules = agent_web_rules(app);
        m->web->search = agent_web_search(app);
        m->web->trusted = a->trusted;
        m->web->wake = wake;
        m->web->wake_user = app;
        // A browser of its own, in a folder named after the thread: none before it has a name.
        ThreadWeb *web = (ThreadWeb *)m->web;
        const char *program =
            agent_web_browser(app, &m->web->browser_width, &m->web->browser_height);
        if (program && m->id[0] &&
            thread_browser_dir(m, web->browser_dir, sizeof web->browser_dir)) {
            m->web->browser = program;
            m->web->browser_dir = web->browser_dir;
        } else {
            m->web->browser = NULL;
        }
        // An external agent is named a server that drives the same browser.
        const char *socket = control_socket(app);
        ArenaMark scratch = scratch_begin(NULL);
        const char *self = process_self(scratch.arena);
        m->web->offer = NULL;
        if (m->web->browser && agent_web_browser_offered_out(app) && socket && self &&
            strlen(self) < sizeof web->self && strlen(socket) < sizeof web->socket) {
            snprintf(web->self, sizeof web->self, "%s", self);
            snprintf(web->socket, sizeof web->socket, "%s", socket);
            const char *offer[] = {web->self, "ctl", "--socket", web->socket, "mcp", m->id, NULL};
            memcpy(web->offer, offer, sizeof offer);
            m->web->offer = web->offer;
        }
        scratch_end(scratch);
    }
    m->env->plan_write = agent_thread_plan_write;
    // A thread that was itself delegated delegates nothing: one level, no chains.
    bool delegates = agent_delegation_offered(app, m);
    m->env->delegate_start = delegates ? agent_delegate_start : NULL;
    m->env->delegate_poll = delegates ? agent_delegate_poll : NULL;
    m->env->delegate_cancel = agent_delegate_cancel; // a call under way can still be given up
    agent_profile_apply(app, m->env);
    // In a worktree its commands may commit on its branch.
    if (strcmp(m->git_for, m->worktree) != 0) {
        if (m->git_arena) arena_free(m->git_arena);
        m->git_arena = NULL;
        m->env->git_open_count = m->env->git_sealed_count = 0;
        snprintf(m->git_for, sizeof m->git_for, "%s", m->worktree);
        char *open[WORKTREE_GIT_OPEN], *sealed[WORKTREE_GIT_SEALED];
        Arena *arena = m->worktree[0] ? arena_new(0) : NULL;
        if (arena &&
            worktree_git_paths(arena, m->worktree, str_from_cstr(m->branch), open, sealed)) {
            m->git_arena = arena;
            for (u32 i = 0; i < WORKTREE_GIT_OPEN; i++) m->env->git_open[i] = open[i];
            for (u32 i = 0; i < WORKTREE_GIT_SEALED; i++) m->env->git_sealed[i] = sealed[i];
            m->env->git_open_count = WORKTREE_GIT_OPEN;
            m->env->git_open_files = WORKTREE_GIT_OPEN_FILES;
            m->env->git_sealed_count = WORKTREE_GIT_SEALED;
        } else if (arena) {
            arena_free(arena);
        }
    }
}

const MessageQueue *agent_slot_queue(const Slot *s) {
    if (s->chosen >= 0) return s->acp ? acp_queue(s->acp) : &s->meta.held;
    return s->thread ? ai_agent_queue(s->thread) : NULL;
}

// What a thread is doing, as its tab, the list of threads, the icon's count and scripts say.
ThreadState agent_slot_state(const Slot *s) {
    if (agent_slot_asking(s)) return THREAD_ASKING;
    if (agent_slot_busy(s)) return THREAD_WORKING;
    if (!s->meta.unseen) return THREAD_IDLE;
    const Transcript *t = agent_slot_transcript(s);
    return t && t->notes.len && array_last(&t->notes).kind == NOTE_ERROR ? THREAD_FAILED
                                                                         : THREAD_DONE;
}

const char *agent_slot_agent_name(const Agent *a, const Slot *s) {
    return s->chosen >= 0 ? a->externals.items[s->chosen].name : "";
}

Str agent_slot_draft(const Agent *a, u32 k, const Slot *s, Arena *arena) {
    Buffer *b = k == a->current ? a->input_buf : s->input_buf;
    return b ? rope_to_str(buf_text(b), arena) : S("");
}

// Changes whenever something written to the thread's file would.
static u64 slot_signature(const Agent *a, u32 k, Arena *arena) {
    Slot s = agent_slot_at(a, k);
    const Transcript *t = agent_slot_transcript(&s);
    const MessageQueue *q = agent_slot_queue(&s);
    u64 h = hash_u64(t ? t->revision * 2 + 1 : 0) ^ hash_u64(t ? (u64)t->notes.len << 20 : 0);
    h = hash_u64(h ^ (q ? q->revision * 7919 + q->items.len + q->held : 0));
    h ^= str_hash(agent_slot_draft(a, k, &s, arena));
    h ^= hash_u64(str_hash(str_from_cstr(s.name)) + (u64)(s.chosen + 1) * 31 + s.meta.unseen);
    h ^= hash_u64(str_hash(str_from_cstr(s.meta.mode)) + str_hash(str_from_cstr(s.meta.root)));
    h ^= hash_u64(str_hash(str_from_cstr(s.meta.seen)) * 5 +
                  str_hash(str_from_cstr(s.meta.seen_branch)));
    h ^= hash_u64(str_hash(str_from_cstr(s.meta.review)) * 3 +
                  str_hash(str_from_cstr(s.meta.proposals)));
    h ^= str_hash(str_from_cstr(s.config_model));
    h ^= hash_u64(s.meta.plan_revision * 13 + str_hash(str_from_cstr(s.meta.parent)));
    return h | 1; // never 0, which stands for never written
}

// Writes the thread to its file. Nothing is written for a thread that has never had anything
// in it; once written, it is written again whatever it holds.
static void save_slot(App *app, u32 k, bool archived) {
    Agent *a = app->agent;
    ThreadMeta *meta = agent_meta_at(a, k);
    if (!a->threads_dir || !a->keep_threads || !meta->id[0]) return;
    ArenaMark scratch = scratch_begin(NULL);
    Slot s = agent_slot_at(a, k);
    Str draft = agent_slot_draft(a, k, &s, scratch.arena);
    const Transcript *t = agent_slot_transcript(&s);
    const MessageQueue *q = agent_slot_queue(&s);
    bool worth = (t && t->notes.len) || (q && q->items.len) || str_trim(draft).len || s.name[0];
    if (worth || meta->saved) {
        // The record borrows what the thread holds: it is only read, and never freed.
        ThreadRecord r = {0};
        memcpy(r.id, meta->id, sizeof r.id);
        snprintf(r.name, sizeof r.name, "%s", s.name);
        snprintf(r.agent, sizeof r.agent, "%s", agent_slot_agent_name(a, &s));
        if (s.chosen < 0) snprintf(r.model, sizeof r.model, "%s", s.config_model);
        snprintf(r.session, sizeof r.session, "%s",
                 s.acp && acp_session(s.acp)[0] ? acp_session(s.acp) : meta->session);
        memcpy(r.root, meta->root, sizeof r.root);
        memcpy(r.worktree, meta->worktree, sizeof r.worktree);
        memcpy(r.branch, meta->branch, sizeof r.branch);
        memcpy(r.base, meta->base, sizeof r.base);
        memcpy(r.seen, meta->seen, sizeof r.seen);
        memcpy(r.seen_branch, meta->seen_branch, sizeof r.seen_branch);
        memcpy(r.mode, meta->mode, sizeof r.mode);
        memcpy(r.review, meta->review, sizeof r.review);
        memcpy(r.proposals, meta->proposals, sizeof r.proposals);
        memcpy(r.parent, meta->parent, sizeof r.parent);
        r.plan = meta->plan;
        r.created = meta->created;
        r.updated = (i64)time(NULL);
        r.archived = archived;
        r.unseen = meta->unseen;
        r.shown = k == a->current;
        r.order = (i32)k;
        r.draft = draft;
        if (t) r.transcript = *t;
        if (q) r.queue = *q;
        if (s.chosen < 0 && s.thread) r.conversation = *ai_agent_conversation(s.thread);
        if (!thread_save(a->threads_dir, &r))
            app_set_status(app, "the thread could not be kept: %s", strerror(errno));
    }
    u64 signature = slot_signature(a, k, scratch.arena);
    if (signature != meta->saved && worth) meta->active = (i64)time(NULL);
    meta->saved = signature;
    meta->save_ns = os_now_ns();
    scratch_end(scratch);
}

// Threads are written as they change; one at work at most every two seconds.
static void threads_tick(App *app) {
    Agent *a = app->agent;
    if (!a->threads_dir || !a->keep_threads) return;
    u64 now = os_now_ns();
    ArenaMark scratch = scratch_begin(NULL);
    for (u32 k = 0; k < a->slots.len; k++) {
        ThreadMeta *m = agent_meta_at(a, k);
        if (slot_signature(a, k, scratch.arena) == m->saved) continue;
        Slot s = agent_slot_at(a, k);
        if (agent_slot_busy(&s) && m->saved && now - m->save_ns < THREAD_SAVE_NS) continue;
        save_slot(app, k, false);
    }
    scratch_end(scratch);
}

// A thread of Wye's own agent, with its own copy of the settings: another thread may use
// another model.
AiAgent *agent_new_ai_thread(App *app, AiConfig **config, const char *model, ToolEnv *env) {
    Agent *a = app->agent;
    *config = malloc(sizeof **config);
    ASSERT(*config);
    **config = a->config;
    (*config)->api_key = a->config.api_key ? strdup(a->config.api_key) : NULL;
    (*config)->image_api_key = a->config.image_api_key ? strdup(a->config.image_api_key) : NULL;
    if (model && model[0]) snprintf((*config)->model, sizeof(*config)->model, "%s", model);
    AiAgent *t = ai_agent_new(*config, env, wake, app);
    ai_agent_set_mcp(t, a->servers, a->server_count);
    ai_agent_set_mcp_apps(t, a->apps);
    return t;
}

static void input_open_with(App *app, Slot *s, Str text) {
    s->input_buf = buf_new(1, text);
    s->input = editor_new(s->input_buf);
    eview_init(app, &s->input_view, s->input);
    s->input_view.plain = s->input_view.wrap = true;
}

// A thread read from its file, ready to be shown: Wye's agent with the conversation from
// before, or an external agent that is handed what the thread had when it starts.
static Slot slot_from_record(App *app, ThreadRecord *r) {
    Agent *a = app->agent;
    Slot s = {.chosen = -1, .follow = true};
    ThreadMeta *m = &s.meta;
    memcpy(m->id, r->id, sizeof m->id);
    memcpy(m->root, r->root, sizeof m->root);
    memcpy(m->worktree, r->worktree, sizeof m->worktree);
    if (m->root[0] && !os_file_info(m->root).is_dir) {
        // Its worktree was removed since: it works in the project's folder now.
        char why[300];
        snprintf(why, sizeof why,
                 "The worktree of %s is gone: this thread now works in the project's folder.",
                 r->branch);
        transcript_add(&r->transcript, NOTE_INFO, str_from_cstr(why));
        m->root[0] = m->worktree[0] = 0;
    }
    memcpy(m->branch, r->branch, sizeof m->branch);
    memcpy(m->base, r->base, sizeof m->base);
    memcpy(m->seen, r->seen, sizeof m->seen);
    memcpy(m->seen_branch, r->seen_branch, sizeof m->seen_branch);
    seen_again(app, m);
    memcpy(m->mode, r->mode, sizeof m->mode);
    memcpy(m->review, r->review, sizeof m->review);
    memcpy(m->proposals, r->proposals, sizeof m->proposals);
    memcpy(m->session, r->session, sizeof m->session);
    memcpy(m->parent, r->parent, sizeof m->parent);
    m->plan = r->plan; // taken over
    r->plan = (AgentPlan){0};
    m->created = r->created ? r->created : (i64)time(NULL);
    m->active = r->updated ? r->updated : m->created;
    m->unseen = r->unseen;
    snprintf(s.name, sizeof s.name, "%s", r->name);
    snprintf(s.model, sizeof s.model, "%s", a->model);
    input_open_with(app, &s, r->draft);
    for (u32 i = 0; r->agent[0] && i < a->externals.len; i++)
        if (!strcmp(a->externals.items[i].name, r->agent)) s.chosen = (int)i;
    if (s.chosen >= 0) {
        m->history = r->transcript;
        m->held = r->queue;
        r->transcript = (Transcript){0};
        r->queue = (MessageQueue){0};
        return s;
    }
    snprintf(s.config_model, sizeof s.config_model, "%s", r->model[0] ? r->model : a->config.model);
    s.thread =
        agent_new_ai_thread(app, &s.thread_config, s.config_model, agent_meta_env(app, &s.meta));
    if (r->agent[0]) {
        char why[240];
        snprintf(why, sizeof why,
                 "%s is no longer in the settings: this thread goes on with Wye Agent, which "
                 "has not seen the conversation above.",
                 r->agent);
        transcript_add(&r->transcript, NOTE_INFO, str_from_cstr(why));
    }
    ai_agent_restore(s.thread, &r->conversation, &r->transcript, &r->queue);
    return s;
}


static int by_order(const void *x, const void *y) {
    const ThreadSummary *a = x, *b = y;
    return a->order != b->order ? (a->order < b->order ? -1 : 1) : strcmp(a->id, b->id);
}

static void slot_mark_saved(App *app, u32 k) {
    ArenaMark scratch = scratch_begin(NULL);
    agent_meta_at(app->agent, k)->saved = slot_signature(app->agent, k, scratch.arena);
    agent_meta_at(app->agent, k)->save_ns = os_now_ns();
    scratch_end(scratch);
}

void agent_restore_threads(App *app) {
    Agent *a = app->agent;
    if (!a->threads_dir || !a->keep_threads || a->slots.len != 1) return;
    ArenaMark scratch = scratch_begin(NULL);
    ThreadSummary *list;
    u32 n = thread_list(a->threads_dir, scratch.arena, &list);
    qsort(list, n, sizeof *list, by_order);
    u32 restored = 0, shown = 0;
    for (u32 i = 0; i < n; i++) {
        if (list[i].archived || list[i].broken) continue;
        ThreadRecord r;
        Str why;
        if (!thread_load(a->threads_dir, list[i].id, &r, scratch.arena, &why)) continue;
        if (r.shown) shown = restored;
        Slot s = slot_from_record(app, &r);
        thread_record_free(&r);
        if (!restored) {
            // The empty thread there at the start gives its place.
            input_drop(a);
            end_thread(app);
            meta_free(&a->meta);
            a->slots.items[0] = s;
            slot_load(app, 0);
        } else {
            array_push(&a->slots, s);
        }
        restored++;
    }
    if (shown) agent_slot_switch(app, shown);
    for (u32 k = 0; k < a->slots.len && restored; k++) slot_mark_saved(app, k);
    scratch_end(scratch);
    app->dirty = true;
}

// The list of threads: the open ones first, those that want the person at the top; then the
// closed ones, the last updated first.
static int state_rank(ThreadState s) {
    switch (s) {
    case THREAD_ASKING:
        return 0;
    case THREAD_FAILED:
        return 1;
    case THREAD_DONE:
        return 2;
    case THREAD_WORKING:
        return 3;
    default:
        return 4;
    }
}

static void ago(i64 when, char *out, usize cap) {
    i64 d = (i64)time(NULL) - when;
    if (when <= 0)
        snprintf(out, cap, "%s", "");
    else if (d < 60)
        snprintf(out, cap, "just now");
    else if (d < 3600)
        snprintf(out, cap, "%lld min ago", (long long)(d / 60));
    else if (d < 86400)
        snprintf(out, cap, "%lld h ago", (long long)(d / 3600));
    else
        snprintf(out, cap, "%lld days ago", (long long)(d / 86400));
}

static void thread_opened(App *app, const PickItem *item, Str text);

// What the list of threads says of an open one, under its title: what it is doing, what it may
// do, where it works, what it proposed that is still to review, and when it last did something.
static void thread_overview(App *app, u32 k, char *out, usize cap) {
    Agent *a = app->agent;
    Slot s = agent_slot_at(a, k);
    const ThreadMeta *m = &s.meta;
    u32 changes = 0;
    for (usize i = 0; i < a->changes.len; i++)
        changes += !strcmp(a->changes.items[i].thread, m->id);
    char when[32], count[40], branch[160];
    const char *folder;
    if (agent_thread_where(app, m, branch, sizeof branch, &folder) == WHERE_PROJECT)
        snprintf(branch, sizeof branch, "project folder");
    ago(m->active, when, sizeof when);
    if (changes)
        snprintf(count, sizeof count, "%u change%s to review", changes, changes == 1 ? "" : "s");
    else
        snprintf(count, sizeof count, "nothing to review");
    snprintf(out, cap, "%s \xc2\xb7 %s \xc2\xb7 %s \xc2\xb7 %s%s%s \xc2\xb7 %s",
             thread_state_name(agent_slot_state(&s)), agent_mode_label(app, m), branch, count,
             when[0] ? ", active " : "", when,
             agent_slot_agent_name(a, &s)[0] ? agent_slot_agent_name(a, &s) : "Wye Agent");
}

void agent_threads_list_open(App *app) {
    Agent *a = app->agent;
    array_clear(&app->win->picker.all);
    array_clear(&a->listed);
    for (int rank = 0; rank <= 4; rank++) {
        for (u32 k = 0; k < a->slots.len; k++) {
            Slot s = agent_slot_at(a, k);
            ThreadState st = agent_slot_state(&s);
            if (state_rank(st) != rank) continue;
            PickItem item = {.ref = (u32)a->listed.len};
            char title[96];
            agent_slot_title(&s, title, sizeof title);
            snprintf(item.label, sizeof item.label, "%s%s", title,
                     k == a->current ? "  \xe2\x9c\x93" : "");
            snprintf(item.detail, sizeof item.detail, "%s", thread_state_name(st));
            thread_overview(app, k, item.sub, sizeof item.sub);
            array_push(&app->win->picker.all, item);
            Listed l = {.open = (i32)k};
            memcpy(l.id, s.meta.id, sizeof l.id);
            array_push(&a->listed, l);
        }
    }
    ArenaMark scratch = scratch_begin(NULL);
    ThreadSummary *list;
    u32 n = a->threads_dir ? thread_list(a->threads_dir, scratch.arena, &list) : 0;
    for (u32 i = 0; i < n; i++) {
        bool open = false;
        for (u32 k = 0; k < a->slots.len && !open; k++)
            open = !strcmp(agent_meta_at(a, k)->id, list[i].id);
        if (open || list[i].broken) continue;
        PickItem item = {.ref = (u32)a->listed.len};
        char when[32];
        ago(list[i].updated, when, sizeof when);
        snprintf(item.label, sizeof item.label, "%s", list[i].title);
        snprintf(item.detail, sizeof item.detail, "closed");
        snprintf(item.sub, sizeof item.sub, "closed \xc2\xb7 %s \xc2\xb7 active %s%s%s",
                 list[i].branch[0] ? list[i].branch : "project folder", when,
                 list[i].agent[0] ? " \xc2\xb7 " : "", list[i].agent);
        array_push(&app->win->picker.all, item);
        Listed l = {.open = -1};
        memcpy(l.id, list[i].id, sizeof l.id);
        array_push(&a->listed, l);
    }
    scratch_end(scratch);
    picker_open_list(app, "Open a thread...", thread_opened);
    app->win->picker.two_lines = true;
}

// Opens a thread by its id: shows it when it is open, reads it from its file otherwise.
static bool thread_open_id(App *app, const char *id) {
    Agent *a = app->agent;
    for (u32 k = 0; k < a->slots.len; k++)
        if (!strcmp(agent_meta_at(a, k)->id, id)) {
            agent_slot_switch(app, k);
            return true;
        }
    if (!a->threads_dir) return false;
    ArenaMark scratch = scratch_begin(NULL);
    ThreadRecord r;
    Str why;
    bool ok = thread_load(a->threads_dir, id, &r, scratch.arena, &why);
    if (ok) {
        Slot s = slot_from_record(app, &r);
        thread_record_free(&r);
        array_push(&a->slots, s);
        u32 k = (u32)a->slots.len - 1;
        agent_slot_switch(app, k);
        save_slot(app, a->current, false); // open again: no longer closed
    } else {
        app_set_status(app, "the thread cannot be read: %.*s", STR_ARG(why));
    }
    scratch_end(scratch);
    return ok;
}

static void thread_opened(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref >= app->agent->listed.len) return;
    char id[40];
    memcpy(id, app->agent->listed.items[item->ref].id, sizeof id);
    if (thread_open_id(app, id)) {
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
    }
}

// The next thread that wants the person, after the one shown: one that asks before one that
// finished.
bool agent_next_attention(App *app) {
    Agent *a = app->agent;
    u32 n = (u32)a->slots.len;
    for (int rank = 0; rank <= 2; rank++)
        for (u32 i = 1; i <= n; i++) {
            u32 k = (a->current + i) % n;
            Slot s = agent_slot_at(a, k);
            if (state_rank(agent_slot_state(&s)) != rank) continue;
            agent_slot_switch(app, k);
            app_show_side(app, SIDE_AGENT);
            app->win->focus = FOCUS_AGENT;
            return true;
        }
    return false;
}

void agent_delete_answered(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    if (item->ref != 0) return;
    // Another thread came to the front while the question was open: that one was not asked about.
    if (strcmp(a->meta.id, app->win->asked.thread) != 0) {
        app_set_status(app, "the thread in front changed: nothing was deleted");
        return;
    }
    if (a->threads_dir) thread_delete(a->threads_dir, a->meta.id);
    // Its browser goes with it: the profile it signed in with, what it saved and recorded.
    char browser_dir[1200];
    if (thread_browser_dir(&a->meta, browser_dir, sizeof browser_dir)) {
        agent_browser_thread_gone(app, a->meta.id);
        if (a->meta.web) web_thread_browser_close(a->meta.web->thread);
        browser_data_remove(browser_dir);
    }
    a->meta.saved = 0;
    a->meta.id[0] = 0; // nothing is written for it any more
    agent_slot_close(app, a->current);
    app_set_status(app, "the thread was deleted");
}

// --- permission modes ----------------------------------------------------------------------------

// A setting of the agent changed by the person is marked in the conversation, where it
// happened; see transcript_change.
static void mark_change(App *app, const char *what, const char *before, const char *now,
                        const char *text) {
    Transcript *t = agent_transcript(app->agent);
    if (t)
        transcript_change(t, what, str_from_cstr(before), str_from_cstr(now), str_from_cstr(text));
}

// Following the agent on or off, marked in the conversation like its other settings, with
// Undo beside the mark while nothing was said after it.
void agent_follow_set(App *app, bool on) {
    Agent *a = app->agent;
    if (a->following == on) return;
    a->following = on;
    mark_change(app, "follow", on ? "off" : "on", on ? "on" : "off",
                on ? "Follow on" : "Follow off");
    app_set_status(app, on ? "following the agent until you do something in the editors"
                           : "no longer following the agent");
    app->dirty = true;
}

void agent_mode_set(App *app, ToolMode mode) {
    Agent *a = app->agent;
    ToolMode before = agent_thread_mode(app, &a->meta);
    snprintf(a->meta.mode, sizeof a->meta.mode, "%s", tool_mode_name(mode));
    agent_env_apply(app, &a->meta);
    char text[64];
    snprintf(text, sizeof text, "Permission mode: %s", tool_mode_name(mode));
    mark_change(app, "mode", tool_mode_name(before), tool_mode_name(mode), text);
    app_set_status(app, "%s",
                   mode == TOOL_MODE_PLAN
                       ? "plan mode: the agent reads and answers with a plan; it changes nothing"
                   : !a->trusted ? "the agent runs no commands: the folder is not trusted"
                   : mode == TOOL_MODE_AUTO
                       ? (a->sandbox
                              ? "commands run without asking, confined to the thread's folder"
                              : "no sandbox here: each command is still asked")
                       : "each command is asked before it runs");
    app->dirty = true;
}

static void mode_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref < TOOL_MODE_COUNT) agent_mode_set(app, (ToolMode)item->ref);
}

void agent_mode_choose(App *app) {
    Agent *a = app->agent;
    static const char *const labels[TOOL_MODE_COUNT] = {
        "Ask before each command", "Run commands without asking (confined)",
        "Plan: read, change nothing, answer with a plan"};
    ToolMode now = agent_thread_mode(app, &a->meta);
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < TOOL_MODE_COUNT; i++) {
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%s%s", labels[i],
                 i == (u32)now ? "  \xe2\x9c\x93" : "");
        snprintf(item.detail, sizeof item.detail, "%s",
                 i == TOOL_MODE_PLAN                  ? ""
                 : !a->trusted                        ? "the folder is not trusted: no commands"
                 : i == TOOL_MODE_AUTO && !a->sandbox ? "no sandbox here: still asked"
                                                      : "");
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app, "Permission mode of this thread...", mode_chosen);
    app->win->picker.preselect = (u32)now;
}

static void trust_answered(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    if (item->ref != 1) return;
    config_trust(str_from_cstr(app->root));
    a->trusted = true;
    app_trust_changed(app);
    app_set_status(app, "trusted: agents may run commands here, and the project's language "
                        "servers and setup files are used");
}

void agent_trust_ask(App *app) {
    Agent *a = app->agent;
    if (app->no_project || a->trusted) {
        app_set_status(app, a->trusted ? "this folder is trusted already" : "no project is open");
        return;
    }
    // "Not now" first: an Enter meant for something else must not say yes.
    static const char *const choices[] = {"Not now", "Trust this folder"};
    app_ask(app,
            "Let agents run commands in this folder? Trusting it also lets its language "
            "servers, tasks and setup files run.",
            choices, 2, trust_answered);
}

// --- a worktree per thread ---------------------------------------------------------------------

// The slot of a thread by its id, or -1.
static i32 slot_of_id(Agent *a, const char *id) {
    for (u32 k = 0; k < a->slots.len; k++)
        if (id[0] && !strcmp(agent_meta_at(a, k)->id, id)) return (i32)k;
    return -1;
}

typedef struct ThreadScan {
    App *app;
    char id[40];
    char *root;
    ProjectSnapshot *snap;
} ThreadScan;

static void thread_scan_done(void *arg) {
    ThreadScan *j = arg;
    i32 k = slot_of_id(j->app->agent, j->id);
    if (k >= 0) {
        ThreadMeta *m = agent_meta_at(j->app->agent, (u32)k);
        m->scanning = false;
        project_snapshot_free(m->next_project);
        m->next_project = j->snap; // taken when the thread is idle: its tools may be reading
        j->snap = NULL;
    }
    project_snapshot_free(j->snap);
    free(j->root);
    free(j);
}

static void thread_scan_work(void *arg) {
    ThreadScan *j = arg;
    j->snap = project_scan(j->root);
    pool_post_main(j->app->pool, thread_scan_done, j);
}

// The files of a thread's worktree, scanned again: when it starts and before each message.
void agent_thread_scan(App *app, ThreadMeta *m) {
    if (!m->root[0] || m->scanning || m->making) return;
    ThreadScan *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    memcpy(j->id, m->id, sizeof j->id);
    j->root = strdup(m->root);
    m->scanning = true;
    pool_submit_named(app->pool, "Agent", thread_scan_work, j);
}

typedef struct WorktreeJob {
    App *app;
    char id[40];
    char *root;     // the project's folder
    char *data_dir; // where worktrees are made
    char *slug;
    bool trusted; // the project's setup files may be followed
    // Results.
    bool ok;
    char *error;
    char *path;   // the worktree's top
    char *folder; // the project's folder inside it
    char branch[160], base[160];
    u32 links;
    bool prepare; // .agents/prepare is there to run
    ProjectSnapshot *snap;
} WorktreeJob;

static void worktree_made(void *arg);

static void worktree_work(void *arg) {
    WorktreeJob *j = arg;
    Arena *arena = arena_new(0);
    Str top, base, why = S("");
    if (!worktree_repo_of(arena, j->root, &top, &base, &why)) {
        j->error =
            strdup(str_cstr(arena, str_fmt(arena, "not in a git repository: %.*s", STR_ARG(why))));
    } else {
        // The worktree mirrors the repository's top; the thread works in the same folder of it
        // as the project is of the repository.
        Str rel = str_sub(str_from_cstr(j->root), MIN(top.len, strlen(j->root)), strlen(j->root));
        char *path = str_cstr(arena, str_fmt(arena, "%s/worktrees/%016llx/%s-%.6s", j->data_dir,
                                             (unsigned long long)str_hash(top), j->slug,
                                             j->id + strlen(j->id) - 6));
        snprintf(j->branch, sizeof j->branch, "wye/%s-%.4s", j->slug, j->id + strlen(j->id) - 4);
        snprintf(j->base, sizeof j->base, "%.*s", STR_ARG(base));
        char *top_c = str_cstr(arena, top);
        if (worktree_add(arena, top_c, path, j->branch, j->base, &why)) {
            j->ok = true;
            j->path = strdup(path);
            j->folder = strdup(str_cstr(arena, str_fmt(arena, "%s%.*s", path, STR_ARG(rel))));
            if (j->trusted) {
                Str text;
                char *linked = str_cstr(arena, str_fmt(arena, "%.*s/.agents/linked", STR_ARG(top)));
                Str links[WORKTREE_LINKS_MAX];
                if (os_read_file(arena, linked, &text))
                    j->links =
                        worktree_link(arena, top_c, path, links,
                                      worktree_parse_links(arena, text, links, WORKTREE_LINKS_MAX));
                j->prepare =
                    os_file_info(str_cstr(arena, str_fmt(arena, "%s/.agents/prepare", path)))
                        .exists;
            }
            j->snap = project_scan(j->folder);
        } else {
            j->error = strdup(str_cstr(arena, why));
        }
    }
    arena_free(arena);
    pool_post_main(j->app->pool, worktree_made, j);
}

static void worktree_job_free(WorktreeJob *j) {
    free(j->root);
    free(j->data_dir);
    free(j->slug);
    free(j->error);
    free(j->path);
    free(j->folder);
    project_snapshot_free(j->snap);
    free(j);
}


static void worktree_made(void *arg) {
    WorktreeJob *j = arg;
    App *app = j->app;
    Agent *a = app->agent;
    i32 k = a ? slot_of_id(a, j->id) : -1;
    if (k < 0) {
        // Closed while it was being made: the worktree goes too, being empty.
        if (j->ok) {
            Arena *arena = arena_new(0);
            Str top, base, why;
            if (worktree_repo_of(arena, j->root, &top, &base, &why))
                worktree_remove(arena, str_cstr(arena, top), j->path, &why);
            arena_free(arena);
        }
        worktree_job_free(j);
        return;
    }
    ThreadMeta *m = agent_meta_at(a, (u32)k);
    m->making = false;
    if (!j->ok) {
        app_set_status(app, "no worktree for the thread: %s", j->error ? j->error : "?");
        m->branch[0] = 0;
        free(m->start_prompt);
        m->start_prompt = NULL;
        worktree_job_free(j);
        app->dirty = true;
        return;
    }
    // Before the folder is written: an environment made while there was none borrows the
    // project's own, which is not this thread's to free.
    bool owned_root = m->root[0] != 0;
    snprintf(m->root, sizeof m->root, "%s", j->folder);
    snprintf(m->worktree, sizeof m->worktree, "%s", j->path);
    memcpy(m->branch, j->branch, sizeof m->branch);
    memcpy(m->base, j->base, sizeof m->base);
    project_snapshot_free(m->project);
    m->project = j->snap;
    j->snap = NULL;
    if (m->env) {
        if (owned_root) free((char *)m->env->root);
        m->env->root = strdup(m->root);
        m->env->project = m->project;
    }
    char said[400];
    snprintf(said, sizeof said, "the thread works in its own worktree on %s, from %s%s", m->branch,
             m->base, j->links ? "; ignored files of the project are linked into it" : "");
    app_set_status(app, "%s", said);
    if (j->prepare) terminal_run(app, "prepare worktree", S("./.agents/prepare"), j->path, NULL);
    if ((u32)k == a->current && a->chosen >= 0) agent_start_external(app);
    if (m->start_prompt) {
        char *prompt = m->start_prompt, id[40];
        m->start_prompt = NULL;
        memcpy(id, m->id, sizeof id);
        ArenaMark scratch = scratch_begin(NULL);
        Str why;
        if (!agent_thread_send(app, str_from_cstr(id), str_from_cstr(prompt), scratch.arena, &why))
            app_set_status(app, "the thread's first message was not sent: %.*s", STR_ARG(why));
        scratch_end(scratch);
        free(prompt);
    }
    worktree_job_free(j);
    app->dirty = true;
}

// A new thread, not shown, named `text`, that waits for a worktree of its own: it is made on
// the thread pool. Grows the array of slots.
u32 agent_worktree_slot(App *app, Str text, const Slot *like) {
    Agent *a = app->agent;
    u32 k = agent_slot_add(a, like);
    Slot *s = &a->slots.items[k];
    snprintf(s->name, sizeof s->name, "%.*s", (int)MIN(text.len, sizeof s->name - 1), text.ptr);
    while (s->name[0] && !utf8_valid(str_from_cstr(s->name))) s->name[strlen(s->name) - 1] = 0;
    s->meta.making = true;
    snprintf(s->meta.branch, sizeof s->meta.branch, "(being made)");
    WorktreeJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    memcpy(j->id, s->meta.id, sizeof j->id);
    j->root = strdup(app->root);
    ArenaMark scratch = scratch_begin(NULL);
    j->data_dir = strdup(str_cstr(scratch.arena, config_data_dir(scratch.arena)));
    j->slug = strdup(str_cstr(scratch.arena, worktree_slug(scratch.arena, text)));
    scratch_end(scratch);
    j->trusted = config_is_trusted(str_from_cstr(app->root));
    pool_submit_named(app->pool, "Agent", worktree_work, j);
    return k;
}

void agent_worktree_named(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Agent *a = app->agent;
    text = str_trim(text);
    // A new thread, as agent-new-thread makes, that waits for its folder.
    Slot keep = agent_live(a);
    a->slots.items[a->current] = keep;
    input_stash(a, &a->slots.items[a->current]);
    slot_load(app, agent_worktree_slot(app, text, &keep));
    app_show_side(app, SIDE_AGENT);
    app->win->focus = FOCUS_AGENT;
    app_set_status(app, "making a worktree for the thread...");
}

// Unsaved text in the worktree, which removing it would lose.
static bool unsaved_under(App *app, const char *dir) {
    usize n = strlen(dir);
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        const char *p = od->path;
        if (p && !strncmp(p, dir, n) && (p[n] == '/' || !p[n]) && doc_is_dirty(od->doc))
            return true;
    }
    return false;
}

typedef struct RemoveJob {
    App *app;
    char *root, *path, *base, *branch;
    char said[400];
} RemoveJob;

static void worktree_removed(void *arg) {
    RemoveJob *j = arg;
    if (j->app->agent) app_set_status(j->app, "%s", j->said);
    free(j->root);
    free(j->path);
    free(j->base);
    free(j->branch);
    free(j);
}

static void remove_work(void *arg) {
    RemoveJob *j = arg;
    Arena *arena = arena_new(0);
    Str top, head, why = S("");
    const char *unsafe = worktree_unsafe(arena, j->path, j->base);
    if (unsafe)
        snprintf(j->said, sizeof j->said, "the worktree of %s is kept: %s", j->branch, unsafe);
    else if (!worktree_repo_of(arena, j->root, &top, &head, &why) ||
             !worktree_remove(arena, str_cstr(arena, top), j->path, &why))
        snprintf(j->said, sizeof j->said, "the worktree of %s is kept: %.*s", j->branch,
                 STR_ARG(why));
    else
        snprintf(j->said, sizeof j->said, "the worktree was removed; the branch %s stays",
                 j->branch);
    arena_free(arena);
    pool_post_main(j->app->pool, worktree_removed, j);
}

// A thread closed with a worktree: the worktree goes when nothing in it would be lost.
static void worktree_cleanup(App *app, const ThreadMeta *m) {
    if (!m->worktree[0] || m->making) return;
    const char *path = m->worktree;
    if (unsaved_under(app, path)) {
        app_set_status(app, "the worktree of %s is kept: it has unsaved changes", m->branch);
        return;
    }
    RemoveJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->root = strdup(app->root);
    j->path = strdup(path);
    j->base = strdup(m->base);
    j->branch = strdup(m->branch);
    pool_submit_named(app->pool, "Agent", remove_work, j);
}

void agent_open_worktree_window(App *app) {
    Agent *a = app->agent;
    // Its own worktree, or the one its agent made and works in.
    const char *folder = a->meta.seen[0] ? a->meta.seen : a->meta.root;
    if (!folder[0]) {
        app_set_status(app, "this thread works in the project's folder, not a worktree");
        return;
    }
    // A window of this process on the worktree: the one it has when it is open already.
    char root[sizeof a->meta.seen];
    snprintf(root, sizeof root, "%s", folder);
    if (!wye_open_path(app->wye, root, false, 0))
        app_set_status(app, "cannot open %s in a new window", root);
}

// --- a thread's work, taken to the project -------------------------------------------------------

// What the person does with a worktree thread's branch. Each first commits what the agent left
// in the worktree, with the thread's title as the message.

typedef struct WorkJob {
    App *app;
    WorkKind kind;
    char *root, *path, *branch, *base, *title;
    bool ok, made, conflicts;
    char into[200]; // the project's branch, for a merge
    char top[1024]; // the repository's top
    char url[600];  // the pull request's page
    char said[600];
} WorkJob;

static void work_free(WorkJob *j) {
    free(j->root);
    free(j->path);
    free(j->branch);
    free(j->base);
    free(j->title);
    free(j);
}

static void work_done(void *arg);

static void work_run(void *arg) {
    WorkJob *j = arg;
    Arena *arena = arena_new(0);
    Str why = S(""), top, into;
    j->ok = worktree_commit_all(arena, j->path, str_from_cstr(j->title), &j->made, &why);
    if (j->ok && j->kind != WORK_REVIEW) {
        j->ok = worktree_repo_of(arena, j->root, &top, &into, &why);
        if (j->ok) {
            snprintf(j->top, sizeof j->top, "%.*s", STR_ARG(top));
            snprintf(j->into, sizeof j->into, "%.*s", STR_ARG(into));
        }
    }
    if (j->ok && (j->kind == WORK_MERGE || j->kind == WORK_SQUASH))
        j->ok = worktree_merge(arena, j->top, str_from_cstr(j->branch), j->kind == WORK_SQUASH,
                               &j->conflicts, &why);
    if (j->ok && j->kind == WORK_PULL) {
        Str url;
        HostRemote remote;
        if (!worktree_origin(arena, j->top, &url)) {
            j->ok = false;
            why = S("the repository has no remote named origin");
        } else if (!hosting_remote_parse(arena, url, &remote)) {
            j->ok = false;
            why = str_fmt(arena,
                          "origin (%.*s) is not a repository Wye can open a pull request "
                          "on",
                          (int)MIN(url.len, 200), url.ptr);
        } else {
            Str page = hosting_compare_url(arena, &remote, str_from_cstr(j->base),
                                           str_from_cstr(j->branch));
            snprintf(j->url, sizeof j->url, "%.*s", STR_ARG(page));
        }
    }
    if (!j->ok) snprintf(j->said, sizeof j->said, "%.*s", STR_ARG(why));
    arena_free(arena);
    pool_post_main(j->app->pool, work_done, j);
}

static void work_done(void *arg) {
    WorkJob *j = arg;
    App *app = j->app;
    if (!app->agent) {
        work_free(j);
        return;
    }
    const char *committed = j->made ? " (what was left in its worktree was committed first)" : "";
    ArenaMark scratch = scratch_begin(NULL);
    if (!j->ok) {
        app_set_status(app, "%s: %s", j->branch, j->said);
    } else if (j->kind == WORK_REVIEW) {
        review_open(app,
                    str_cstr(scratch.arena, str_fmt(scratch.arena, "%s...%s", j->base, j->branch)),
                    S(""));
        app_set_status(app, "reviewing %s since %s%s", j->branch, j->base, committed);
    } else if (j->kind == WORK_MERGE) {
        app_set_status(app, "%s merged into %s%s", j->branch, j->into, committed);
    } else if (j->kind == WORK_SQUASH) {
        app_set_status(app, "the changes of %s are staged on %s: commit them from the git panel%s",
                       j->branch, j->into, committed);
    } else {
        // Pushed in a terminal, where git can ask for what it needs; then the page that opens
        // the pull request.
        Str cmd = str_fmt(scratch.arena, "git -c core.hooksPath=/dev/null push -u origin %.*s",
                          STR_ARG(command_quote(scratch.arena, str_from_cstr(j->branch))));
        if (!app->opt.hidden) terminal_run(app, "push", cmd, j->top, NULL);
        window_open_url(app->win->window, j->url);
        app_set_status(app, "pushing %s; the pull request opens at %s%s", j->branch, j->url,
                       committed);
    }
    scratch_end(scratch);
    work_free(j);
    app->dirty = true;
}

void agent_work_start(App *app, WorkKind kind) {
    Agent *a = app->agent;
    if (!a->meta.worktree[0] || a->meta.making) {
        app_set_status(app, a->meta.making ? "the thread's worktree is still being made"
                                           : "this thread works in the project's folder, not "
                                             "in a worktree of its own");
        return;
    }
    if (unsaved_under(app, a->meta.worktree)) {
        app_set_status(app, "accept or reject the thread's proposed changes first, and save its "
                            "files");
        return;
    }
    WorkJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    char title[96];
    Slot s = agent_live(a);
    agent_slot_title(&s, title, sizeof title);
    j->app = app;
    j->kind = kind;
    j->root = strdup(app->root);
    j->path = strdup(a->meta.worktree);
    j->branch = strdup(a->meta.branch);
    j->base = strdup(a->meta.base);
    j->title = strdup(title);
    pool_submit_named(app->pool, "Agent", work_run, j);
    app_set_status(app, "%s...", kind == WORK_REVIEW ? "preparing the review" : "working");
}

static void work_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    agent_work_start(app, (WorkKind)item->ref);
}

// Merge, squash or a pull request: agent_chosen in a list that names the branch.
void agent_work_choose(App *app) {
    Agent *a = app->agent;
    if (!a->meta.worktree[0]) {
        agent_work_start(app, WORK_MERGE); // says why not
        return;
    }
    array_clear(&app->win->picker.all);
    static const struct {
        WorkKind kind;
        const char *label, *sub;
    } k_choices[] = {
        {WORK_MERGE, "Merge into the Project's Branch",
         "a merge commit on the branch the project has checked out"},
        {WORK_SQUASH, "Squash into the Project's Branch",
         "its changes staged there, to commit from the git panel"},
        {WORK_PULL, "Push and Open a Pull Request",
         "pushed to origin in a terminal, then the page that opens the pull request"},
    };
    for (u32 i = 0; i < ARRAY_LEN(k_choices); i++) {
        PickItem item = {.ref = k_choices[i].kind};
        snprintf(item.label, sizeof item.label, "%s", k_choices[i].label);
        snprintf(item.sub, sizeof item.sub, "%s", k_choices[i].sub);
        array_push(&app->win->picker.all, item);
    }
    char title[200];
    snprintf(title, sizeof title, "Take the work of %s...", a->meta.branch);
    picker_open_list(app, title, work_chosen);
    app->win->picker.two_lines = true;
}

// The working marks turn one step at a time; the loop is woken for each.
#define SPIN_STEPS 8
#define SPIN_STEP_NS 125000000ull

u64 agent_spin_step(const App *app) {
    return app->now_ns / SPIN_STEP_NS;
}

// A ring of dots with a bright one going round: the thread is at work.
void agent_draw_spinner(App *app, f32 cx, f32 cy, f32 radius, Color c) {
    f32 dot = MAX(2, roundf(radius * 0.5f));
    u32 head = (u32)(agent_spin_step(app) % SPIN_STEPS);
    for (u32 i = 0; i < SPIN_STEPS; i++) {
        f32 angle = (f32)i * 6.2831853f / SPIN_STEPS - 1.5707963f;
        u32 behind = (head + SPIN_STEPS - i) % SPIN_STEPS;
        RectF d = {roundf(cx + cosf(angle) * radius - dot * 0.5f),
                   roundf(cy + sinf(angle) * radius - dot * 0.5f), dot, dot};
        Color shade = color_alpha(c, 1.0f - 0.11f * (f32)behind);
        gfx_rect_styled(app->win->renderer, d, shade, dot * 0.5f, 0, shade);
    }
}

// A round mark with a ? in it: the thread waits for the person's answer. It
// stays still, so that it reads apart from the one that turns.
void agent_draw_asking(App *app, f32 cx, f32 cy, f32 size, Color under) {
    RectF b = {roundf(cx - size * 0.5f), roundf(cy - size * 0.5f), size, size};
    gfx_rect_styled(app->win->renderer, b, g_theme.warn, size * 0.5f, 0, g_theme.warn);
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    f32 w = text_width(app->win->ui_fonts, S("?"));
    draw_text(app->win->renderer, app->win->ui_fonts, S("?"), roundf(cx - w * 0.5f),
              roundf(cy - um.line_height * 0.5f) + um.baseline, under, b.x, b.x + b.w);
}

// A tab's text: the thread's title. Its mark, when it works or asks, is drawn
// before it.
// A thread given its task by another one's delegate call begins with an arrow.
void agent_tab_label(const Agent *a, u32 k, char *out, usize cap) {
    Slot s = agent_slot_at(a, k);
    char title[96];
    agent_slot_title(&s, title, sizeof title);
    snprintf(out, cap, "%s%s", s.meta.parent[0] ? "\xe2\x86\xb3 " : "", title);
}

f32 agent_tab_mark_width(App *app, const Agent *a, u32 k) {
    Slot s = agent_slot_at(a, k);
    return agent_slot_state(&s) != THREAD_IDLE ? px(app, 18) : 0;
}

// A still dot: the thread finished (accent) or failed (bad) since the person last looked.
void agent_draw_unseen(App *app, f32 cx, f32 cy, f32 size, Color c) {
    RectF b = {roundf(cx - size * 0.5f), roundf(cy - size * 0.5f), size, size};
    gfx_rect_styled(app->win->renderer, b, c, size * 0.5f, 0, c);
}

f32 agent_tab_width(App *app, u32 k, f32 fair, f32 pad, f32 close_w) {
    char label[120];
    agent_tab_label(app->agent, k, label, sizeof label);
    return MIN(pad + agent_tab_mark_width(app, app->agent, k) +
                   ceilf(text_width(app->win->ui_fonts, str_from_cstr(label))) + px(app, 8) +
                   close_w + px(app, 4),
               fair);
}

AgentActivity agent_activity(App *app) {
    Agent *a = app->agent;
    AgentActivity most = AGENT_IDLE;
    for (u32 k = 0; a && k < a->slots.len; k++) {
        Slot s = agent_slot_at(a, k);
        most = MAX(most, agent_slot_activity(&s));
    }
    return most;
}

f32 agent_pulse(App *app) {
    u64 period = 2 * SPIN_STEPS;
    f32 t = (f32)(agent_spin_step(app) % period) / (f32)period;
    return 0.5f - 0.5f * cosf(t * 6.2831853f);
}

u32 agent_wait_ms(App *app, u32 ms) {
    // A frame at a time while lines an agent wrote are losing their tint.
    if (app->now_ns < app->agent->tint_until_ns) ms = MIN(ms, 16);
    // A Copy button goes back from Copied.
    u64 copied_end = app->agent->code_copied_ns + COPIED_NS;
    if (app->agent->code_copied && app->now_ns < copied_end)
        ms = MIN(ms, (u32)((copied_end - app->now_ns) / 1000000) + 1);
    if (agent_activity(app) != AGENT_WORKING) return ms;
    u64 now = os_now_ns(), next = (now / SPIN_STEP_NS + 1) * SPIN_STEP_NS;
    return (u32)MIN((u64)ms, (next - now) / 1000000 + 1);
}

// The field of the thread shown goes aside into `s`; another one is loaded next.
static void input_stash(Agent *a, Slot *s) {
    s->input_buf = a->input_buf;
    s->input = a->input;
    s->input_view = a->input_view;
    s->attached = a->attached;
    s->attached_bytes = a->attached_bytes;
    a->input_buf = NULL;
    a->input = NULL;
    a->attached = (Attachments){0};
    a->attached_bytes = 0;
}

// The field of the thread shown, dropped with it.
static void input_drop(Agent *a) {
    Slot s = {0};
    input_stash(a, &s);
    slot_free_input(&s);
}

// Loads slots[k] into the fields of the thread shown; the field there must
// have been stashed or dropped first.
static void slot_load(App *app, u32 k) {
    Agent *a = app->agent;
    Slot s = a->slots.items[k];
    a->slots.items[k] = (Slot){0};
    a->current = k;
    a->chosen = s.chosen;
    a->thread = s.thread;
    a->thread_config = s.thread_config;
    a->acp = s.acp;
    a->scroll = s.scroll;
    a->follow = s.follow;
    snprintf(a->model, sizeof a->model, "%s", s.model);
    snprintf(a->config.model, sizeof a->config.model, "%s", s.config_model);
    snprintf(a->thread_name, sizeof a->thread_name, "%s", s.name);
    a->meta = s.meta;
    // Each thread has its own field: what was typed in one stays with it.
    if (s.input) {
        a->input_buf = s.input_buf;
        a->input = s.input;
        a->input_view = s.input_view;
    } else {
        input_open(app, a);
    }
    a->attached = s.attached;
    a->attached_bytes = s.attached_bytes;
    a->editing = s.editing;
    a->asked = 0;
    a->asked_ai = 0;
    a->asking = false;
    a->rows_of = NULL;
    a->seen = NULL;
    array_clear(&a->rows);
    a->selected = a->selecting = false;
    app->dirty = true;
}

void agent_slot_switch(App *app, u32 k) {
    Agent *a = app->agent;
    if (k >= a->slots.len || k == a->current) return;
    if (a->asking && app->win->picker.open) picker_close(app);
    a->slots.items[a->current] = agent_live(a);
    input_stash(a, &a->slots.items[a->current]);
    slot_load(app, k);
}

static void clear_input(Agent *a);

// A new thread, not shown, that talks to what `like` talks to. Grows the array of slots.
u32 agent_slot_add(Agent *a, const Slot *like) {
    u32 k = (u32)a->slots.len;
    array_push(&a->slots, ((Slot){.chosen = like->chosen, .follow = true}));
    Slot *s = &a->slots.items[k];
    meta_new(&s->meta);
    snprintf(s->model, sizeof s->model, "%s", like->model);
    snprintf(s->config_model, sizeof s->config_model, "%s", like->config_model);
    return k;
}

// A new thread with what the one shown talks to; the others go on.
void agent_slot_new(App *app) {
    Agent *a = app->agent;
    Slot s = agent_live(a);
    a->slots.items[a->current] = s;
    input_stash(a, &a->slots.items[a->current]);
    slot_load(app, agent_slot_add(a, &s));
    if (a->chosen >= 0) agent_start_external(app);
}

void agent_slot_close(App *app, u32 k) {
    Agent *a = app->agent;
    if (k >= a->slots.len) return;
    // Closed, not gone: the list of threads opens it again. Its worktree goes when nothing
    // in it would be lost.
    save_slot(app, k, true);
    worktree_cleanup(app, agent_meta_at(a, k));
    if (k == a->current) {
        end_thread(app);
        meta_free(&a->meta);
    } else {
        slot_free(&a->slots.items[k]);
    }
    if (a->slots.len == 1) { // the last one stays, empty
        a->thread_name[0] = 0;
        clear_input(a);
        meta_new(&a->meta);
        a->scroll = 0;
        app->dirty = true;
        return;
    }
    Slot keep = agent_live(a);
    bool was_current = k == a->current;
    array_remove(&a->slots, k);
    if (was_current) {
        input_drop(a);
        slot_load(app, MIN(k, a->slots.len - 1));
    } else {
        if (k < a->current) a->current--;
        a->slots.items[a->current] = (Slot){0};
        (void)keep;
    }
    app->dirty = true;
}

// Moves the thread at `from` to the place `to`, past the ones between; the thread shown
// stays shown.
void agent_slot_move(App *app, u32 from, u32 to) {
    Agent *a = app->agent;
    if (from >= a->slots.len || to >= a->slots.len || from == to) return;
    // What notify_tick knows of a thread goes with it, or one that asks would say so again.
    bool watched = a->watched.len >= a->slots.len;
    for (u32 k = from; k != to;) {
        u32 next = from < to ? k + 1 : k - 1;
        Slot slot = a->slots.items[k];
        a->slots.items[k] = a->slots.items[next];
        a->slots.items[next] = slot;
        if (watched) {
            AiWatch watch = a->watch.items[k];
            a->watch.items[k] = a->watch.items[next];
            a->watch.items[next] = watch;
            const void *who = a->watched.items[k];
            a->watched.items[k] = a->watched.items[next];
            a->watched.items[next] = who;
        }
        if (a->current == k)
            a->current = next;
        else if (a->current == next)
            a->current = k;
        k = next;
    }
    // A thread's file says where its tab is, for the next start.
    for (u32 k = MIN(from, to); k <= MAX(from, to); k++) save_slot(app, k, false);
    app->dirty = true;
}

// The thread in front of whose tab the one dragged would go, let go at x, y: slots.len for
// after the last. False outside the strip.
bool agent_tab_drop_before(const Agent *a, f32 x, f32 y, u32 *before) {
    if (!a->tab_moving || !rect_contains(a->strip, x, y)) return false;
    u32 i = 0;
    while (i < a->slot_tabs.len && a->slot_tabs.items[i].x + a->slot_tabs.items[i].w * 0.5f < x)
        i++;
    *before = a->first_tab + i;
    return true;
}

void agent_renamed(App *app, const PickItem *item, Str text) {
    Agent *a = app->agent;
    text = str_trim(text);
    snprintf(a->thread_name, sizeof a->thread_name, "%.*s",
             (int)MIN(text.len, sizeof a->thread_name - 1), text.ptr);
    while (a->thread_name[0] && !utf8_valid(str_from_cstr(a->thread_name)))
        a->thread_name[strlen(a->thread_name) - 1] = 0;
    app->dirty = true;
}

// A name for the thread shown; empty gives back the one from its first message.
void agent_slot_rename(App *app) {
    Agent *a = app->agent;
    Slot s = agent_live(a);
    char title[96];
    agent_slot_title(&s, title, sizeof title);
    picker_open(app, PICK_INPUT, "Rename thread (empty: from its first message)", agent_renamed);
    if (a->thread_name[0]) editor_insert(app->win->picker.query, str_from_cstr(title));
}

// Whether an external agent is still one of the threads': one whose thread was closed is gone.
static bool acp_alive(const Agent *a, const AcpAgent *acp) {
    if (a->acp == acp) return true;
    for (u32 i = 0; i < a->slots.len; i++)
        if (i != a->current && a->slots.items[i].acp == acp) return true;
    return false;
}

// A sign-in the person chose that is a command: run in a terminal, where it asks what it
// needs, and the agent told when it ends.
static void login_start(App *app, AcpAgent *acp) {
    Agent *a = app->agent;
    ArenaMark scratch = scratch_begin(NULL);
    Str command, label;
    if (acp && acp_login_take(acp, scratch.arena, &command, &label)) {
        Tab *t = terminal_run(app, str_cstr(scratch.arena, label), command, app->root, NULL);
        if (t) {
            Login login = {++a->login_mark, acp};
            terminal_mark(t, login.mark);
            array_push(&a->logins, login);
            app_set_status(app, "sign in in the terminal: the agent goes on when it ends");
        } else {
            acp_login_done(acp, false);
        }
    }
    scratch_end(scratch);
}

static void logins_tick(App *app) {
    Agent *a = app->agent;
    login_start(app, a->acp);
    for (u32 i = 0; i < a->slots.len; i++)
        if (i != a->current) login_start(app, a->slots.items[i].acp);
    for (usize i = a->logins.len; i-- > 0;) {
        Login login = a->logins.items[i];
        int code;
        if (!terminal_ended(app, login.mark, &code)) continue;
        array_remove(&a->logins, i);
        if (acp_alive(a, login.acp)) acp_login_done(login.acp, code == 0);
        app->dirty = true;
    }
}

// The threads not shown go on: their answers come in, their tools run.
static void slots_tick(App *app) {
    Agent *a = app->agent;
    for (u32 i = 0; i < a->slots.len; i++) {
        Slot *s = &a->slots.items[i];
        if (i == a->current) continue;
        if (s->thread) ai_agent_poll(s->thread);
        if (s->acp) acp_poll(s->acp);
        const Transcript *t = agent_slot_transcript(s);
        u64 rev = t ? t->revision : 0;
        if (rev != s->seen_revision) {
            s->seen_revision = rev;
            app->dirty = true;
        }
        if (s->thread && ai_agent_waiting(s->thread)) app->dirty = true;
    }
}

// The person sees the thread shown: the panel is out and the window is in front (a hidden
// window, which scripts drive, counts as in front).
static bool looked_at(App *app) {
    return app_side_shown(app, SIDE_AGENT) &&
           (app->opt.hidden || window_has_focus(app->win->window));
}

// The person's ai.notify_command, its words with {event}, {title}, {thread} and {project}
// replaced. It is theirs, from their own settings: a project cannot set it.
static void run_notify_command(App *app, const Slot *s, const char *event) {
    Agent *a = app->agent;
    if (!a->notify_command) return;
    ArenaMark scratch = scratch_begin(NULL);
    char title[96];
    agent_slot_title(s, title, sizeof title);
    const char *keys[] = {"{event}", "{title}", "{thread}", "{project}"};
    const char *values[] = {event, title, s->meta.id, app->root};
    u32 n = 0;
    while (a->notify_command[n]) n++;
    char **argv = arena_alloc_n(scratch.arena, char *, n + 1);
    for (u32 i = 0; i < n; i++) {
        Str out = S("");
        for (const char *p = a->notify_command[i]; *p;) {
            bool replaced = false;
            for (usize k = 0; k < ARRAY_LEN(keys) && !replaced; k++) {
                usize len = strlen(keys[k]);
                if (strncmp(p, keys[k], len)) continue;
                out = str_fmt(scratch.arena, "%.*s%s", STR_ARG(out), values[k]);
                p += len;
                replaced = true;
            }
            if (!replaced) out = str_fmt(scratch.arena, "%.*s%c", STR_ARG(out), *p++);
        }
        argv[i] = str_cstr(scratch.arena, out);
    }
    argv[n] = NULL;
    if (!process_spawn_detached(argv, app->no_project ? NULL : app->root))
        app_set_status(app, "ai.notify_command cannot be started: %s", strerror(errno));
    scratch_end(scratch);
}

// A thread that finished or asks, said to a person who may be looking elsewhere:
// a notification while the window is not the active one, and a sound if asked for.
static void notify_tick(App *app) {
    Agent *a = app->agent;
    for (u32 k = 0; k < a->slots.len; k++) {
        Slot s = agent_slot_at(a, k);
        const void *who = s.chosen >= 0 ? (const void *)s.acp : (const void *)s.thread;
        while (a->watched.len <= k) {
            array_push(&a->watched, NULL);
            array_push(&a->watch, ((AiWatch){0}));
        }
        if (who != a->watched.items[k]) {
            a->watched.items[k] = who;
            a->watch.items[k] = (AiWatch){0};
        }
        AiNotice notice =
            ai_watch_step(&a->watch.items[k], who && agent_slot_busy(&s), agent_slot_asking(&s));
        ThreadMeta *meta = agent_meta_at(a, k);
        if (who && agent_slot_busy(&s)) meta->unseen = false; // at work: nothing to see yet
        if (notice == AI_NOTICE_NONE) continue;
        if (notice == AI_NOTICE_DONE && !(k == a->current && looked_at(app))) meta->unseen = true;
        {
            Slot now = agent_slot_at(a, k);
            const Transcript *t = agent_slot_transcript(&now);
            bool failed = t && t->notes.len && array_last(&t->notes).kind == NOTE_ERROR;
            run_notify_command(app, &now,
                               notice == AI_NOTICE_ASKING ? "asking"
                               : failed                   ? "failed"
                                                          : "done");
        }
        bool away = !window_has_focus(app->win->window);
        if (a->config.notify_sound == AI_SOUND_ALWAYS ||
            (a->config.notify_sound == AI_SOUND_WHEN_HIDDEN && away))
            window_beep(app->win->window);
        if (!a->config.notify || !away) continue;
        char title[96], body[260];
        agent_slot_title(&s, title, sizeof title);
        const Transcript *t = agent_slot_transcript(&s);
        const Note *last = t && t->notes.len ? &t->notes.items[t->notes.len - 1] : NULL;
        if (notice == AI_NOTICE_ASKING) {
            snprintf(body, sizeof body, "Waiting for your answer: %s",
                     s.chosen >= 0 && s.acp ? acp_question(s.acp)->title
                     : s.thread             ? ai_agent_question(s.thread)->title
                                            : "");
        } else if (last && last->kind == NOTE_ERROR) {
            usize len = 0, max = MIN((usize)last->text.len, sizeof body - 16);
            while (len < max && last->text.items[len] != '\n') len++;
            while (len > 0 && len < last->text.len && !utf8_is_boundary(last->text.items[len]))
                len--;
            snprintf(body, sizeof body, "Stopped: %.*s", (int)len, (const char *)last->text.items);
        } else {
            snprintf(body, sizeof body, "The agent has finished.");
        }
        window_notify(app->win->window, title, body);
    }
    // The count on the application's icon: the threads that want the person.
    u32 count = 0;
    for (u32 k = 0; k < a->slots.len; k++) {
        Slot s = agent_slot_at(a, k);
        count += thread_state_wants_person(agent_slot_state(&s));
    }
    if (count != a->badge) {
        a->badge = count;
        window_set_badge(app->win->window, count);
        app->dirty = true;
    }
}

void agent_start_external(App *app) {
    Agent *a = app->agent;
    if (a->acp || a->chosen < 0) return;
    External *e = &a->externals.items[a->chosen];
    if (e->builtin && !e->argv) {
        // Found in PATH, downloaded before, or fetched now from its releases,
        // checked against their SHA-256.
        if (!e->installer) {
            ArenaMark scratch = scratch_begin(NULL);
            e->installer = install_start("claude-agent-acp",
                                         str_cstr(scratch.arena, config_data_dir(scratch.arena)),
                                         NULL, app->settings.download_language_servers, wake, app);
            scratch_end(scratch);
        }
        InstallState state = install_poll(e->installer, e->progress, sizeof e->progress);
        if (state != INSTALL_READY) return;
        u32 n = 0;
        char *const *cmd = install_command(e->installer);
        while (cmd[n]) n++;
        e->argv = calloc(n + 1, sizeof *e->argv);
        ASSERT(e->argv);
        for (u32 i = 0; i < n; i++) {
            e->argv[i] = strdup(cmd[i]);
            ASSERT(e->argv[i]);
        }
        e->progress[0] = 0;
    }
    a->acp = acp_start(e->name, e->argv, e->env, agent_meta_env(app, &a->meta), NULL, wake, app);
    if (a->meta.history.notes.len || a->meta.session[0] || a->meta.held.items.len)
        acp_restore(a->acp, a->meta.session, &a->meta.history, &a->meta.held);
}

// Claude Agent being fetched: what is going on, or NULL.
const char *agent_installing(const Agent *a) {
    if (a->chosen < 0 || a->acp) return NULL;
    const External *e = &a->externals.items[a->chosen];
    return e->builtin && e->installer && e->progress[0] ? e->progress : NULL;
}

// Why nothing can be asked, or NULL.
const char *agent_unusable(const Agent *a) {
    static char why[200];
    if (a->chosen >= 0 || ai_config_usable(&a->config)) return NULL;
    if (!a->config.model[0])
        snprintf(why, sizeof why, "no model: set \"ai\": { \"model\": ... } in the settings");
    else
        snprintf(why, sizeof why, "no key: start Wye with %s in its environment",
                 a->config.api_key_env);
    return why;
}

static void clear_input(Agent *a) {
    editor_select_all(a->input);
    editor_insert(a->input, S(""));
    clear_attached(a);
    a->editing = 0;
}

// The note of the message being edited, when there is one still: the thread
// may have ended, or another agent been agent_chosen, since editing began.
bool agent_editing_note(Agent *a, u32 *note) {
    const Transcript *t = agent_transcript(a);
    u32 n = a->editing - 1;
    if (a->editing && a->chosen < 0 && a->thread && t && n < t->notes.len &&
        t->notes.items[n].kind == NOTE_USER) {
        *note = n;
        return true;
    }
    a->editing = 0;
    return false;
}

void agent_send(App *app) {
    Agent *a = app->agent;
    u32 edited = 0;
    bool editing = agent_editing_note(a, &edited);
    ArenaMark scratch = scratch_begin(NULL);
    Str typed = str_trim(rope_to_str(buf_text(a->input_buf), scratch.arena));
    // The attached text in front, in the order it was added; their names under
    // what was typed, as the agent_transcript shows the message.
    Str attached = {0}, names = {0};
    for (usize i = 0; i < a->attached.len; i++) {
        const Attachment *at = &a->attached.items[i];
        attached = str_fmt(scratch.arena, "%.*s%s", STR_ARG(attached), at->block);
        names = str_fmt(scratch.arena, "%.*s%s%s", STR_ARG(names), i ? ", " : "", at->name);
    }
    // The files sent as themselves go before the text; one the agent does not take is named.
    AiFile files[MAX_FILES];
    u32 images = 0;
    const char *refused = NULL;
    for (usize i = 0; i < a->attached.len && images < MAX_FILES; i++) {
        const Attachment *at = &a->attached.items[i];
        if (!at->data) continue;
        files[images++] =
            (AiFile){at->mime, str_from_cstr(at->data), at->path ? at->path : at->name};
    }
    const char *why = agent_unusable(a);
    bool was_busy = agent_busy(a);
    if (a->meta.making) {
        app_set_status(app, "the thread's worktree is still being made");
        scratch_end(scratch);
        return;
    }
    // What the agent may have changed on disk since: its worktree is read again.
    agent_thread_scan(app, &a->meta);
    if (editing && !typed.len && !a->attached.len) {
        app_set_status(app, "the message is empty: write it, or Escape stops editing");
    } else if (!typed.len && !a->attached.len) {
        // Nothing typed: Enter lets a queue that is held go on.
        if (was_busy || !agent_waiting_count(a))
            app_set_status(app, was_busy ? "the agent is still working; Stop ends its turn"
                                         : "write something to send first");
        else if (!(a->chosen >= 0 ? a->acp && acp_resume(a->acp) : ai_agent_resume(a->thread)))
            app_set_status(app, "%s cannot be asked now", agent_name(a));
        else
            a->follow = true;
    } else if (why) {
        app_set_status(app, "%s", why);
    } else if (agent_waiting_count(a) >= QUEUE_MAX) {
        app_set_status(app, "%d messages are waiting already: take one out first", QUEUE_MAX);
    } else {
        Str text = str_fmt(scratch.arena, "%.*s%.*s", STR_ARG(attached), STR_ARG(typed));
        if (a->meta.review[0])
            text = review_agent_wrap(app, a->meta.review, agent_transcript(a), text, scratch.arena);
        Str shown = names.len ? str_fmt(scratch.arena, "%.*s%s[%.*s]", STR_ARG(typed),
                                        typed.len ? "\n" : "", STR_ARG(names))
                              : typed;
        bool sent;
        if (a->chosen >= 0) {
            agent_start_external(app);
            if (!a->acp) {
                app_set_status(app, "%s is not ready yet: %s", agent_name(a),
                               agent_installing(a) ? agent_installing(a) : "starting");
                scratch_end(scratch);
                return;
            }
            for (u32 i = 0; i < images && !refused; i++)
                if (!acp_takes_file(a->acp, files[i].mime)) refused = files[i].mime;
            if (refused) {
                app_set_status(app, "%s does not take %s files: take them out to send",
                               agent_name(a), refused);
                scratch_end(scratch);
                return;
            }
            sent = acp_prompt_with(a->acp, text, shown, files, images);
            if (!sent)
                app_set_status(app, "%s: %s", agent_name(a),
                               acp_error(a->acp)[0] ? acp_error(a->acp) : "cannot be asked now");
        } else {
            if (!a->thread)
                a->thread = agent_new_ai_thread(app, &a->thread_config, NULL,
                                                agent_meta_env(app, &a->meta));
            for (u32 i = 0; i < images && !refused; i++)
                if (!ai_provider_takes(a->thread_config->provider, files[i].mime))
                    refused = files[i].mime;
            if (refused) {
                app_set_status(app, "%s",
                               a->thread_config->provider != AI_OPENAI
                                   ? "the model takes images and PDF files only: "
                                     "take the others out to send"
                                   : "local models get no files but text: take "
                                     "them out to send");
                scratch_end(scratch);
                return;
            }
            sent = editing ? ai_agent_resend(a->thread, edited, text, shown, files, images)
                           : ai_agent_send_with(a->thread, text, shown, files, images);
            if (sent && editing) {
                a->selected = false; // what it selected may be gone
                agent_checkpoints_forget(app, a->meta.id, edited);
            }
        }
        if (sent) {
            clear_input(a);
            a->follow = true;
            a->asked_now = true;
            if (a->follow_always) agent_follow_set(app, true);
            u32 n = agent_waiting_count(a);
            if (n) app_set_status(app, "queued: %u waiting for the agent's turn to end", n);
        }
    }
    scratch_end(scratch);
}

void agent_stop(App *app) {
    Agent *a = app->agent;
    if (a->chosen >= 0 && a->acp)
        acp_cancel(a->acp);
    else if (a->thread)
        ai_agent_stop(a->thread);
    if (agent_waiting_count(a))
        app_set_status(app, "stopped; Enter in the empty field sends the next queued message");
}

// --- editing a message sent -------------------------------------------------------------------

// A message of the person's goes back into the field; sent again, it takes the
// place of the first, and what came after it goes. `which` is 1 + its note, or 0
// for the one the context menu was opened on, else the last one.
void agent_edit_message(App *app, int which) {
    Agent *a = app->agent;
    const Transcript *t = agent_transcript(a);
    u32 note = which > 0 ? (u32)which - 1 : NO_NOTE;
    if (note == NO_NOTE && a->menu_note && t && a->menu_note - 1 < t->notes.len &&
        t->notes.items[a->menu_note - 1].kind == NOTE_USER)
        note = a->menu_note - 1;
    a->menu_note = 0;
    for (usize i = t ? t->notes.len : 0; note == NO_NOTE && i-- > 0;)
        if (t->notes.items[i].kind == NOTE_USER) note = (u32)i;
    u32 current = 0;
    bool editing = agent_editing_note(a, &current);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = S("");
    if (a->chosen >= 0) {
        app_set_status(app,
                       "%s cannot take a turn back: only Wye's own agent can edit a "
                       "message sent",
                       agent_name(a));
    } else if (!t || note >= t->notes.len || t->notes.items[note].kind != NOTE_USER) {
        app_set_status(app, "no message of yours to edit");
    } else if (!editing && (buf_len(a->input_buf) || a->attached.len)) {
        app_set_status(app, "send or clear what is in the field first");
    } else if (!a->thread || !ai_agent_sent_text(a->thread, note, scratch.arena, &text)) {
        app_set_status(app, "a message with files cannot be edited: write it again");
    } else {
        // Another message instead of the one being edited: the field takes it.
        clear_input(a);
        editor_insert(a->input, text);
        a->editing = note + 1;
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
        app_set_status(app, "editing: Enter sends it again, and what came after it goes; "
                            "Escape cancels");
    }
    scratch_end(scratch);
}

// Escape in the field: the message edited is left as it was. Otherwise Escape
// does what it does everywhere.
void agent_edit_cancel(App *app) {
    Agent *a = app->agent;
    u32 note;
    if (!agent_editing_note(a, &note)) {
        app_run_action(app, "cancel");
        return;
    }
    clear_input(a);
    app_set_status(app, "editing cancelled; the thread is as it was");
}

// --- the messages agent_waiting
// ---------------------------------------------------------------------

// `which` is 1 + the index of a message, or 0 for the one the action is about
// when nothing says: the first to go for sending, the last written otherwise.
static bool queue_pick(App *app, int which, bool first, u32 *index) {
    Agent *a = app->agent;
    u32 n = agent_waiting_count(a);
    if (!n) {
        app_set_status(app, "no message is queued");
        return false;
    }
    *index = which > 0 ? (u32)which - 1 : first ? 0 : n - 1;
    return *index < n;
}

// Gives up the turn under way and sends a agent_waiting message at once.
void agent_queue_send_now(App *app, int which) {
    Agent *a = app->agent;
    u32 index;
    if (!queue_pick(app, which, true, &index)) return;
    // A thread restored with its queue has no agent running yet.
    if (!(a->chosen >= 0 ? a->acp && acp_send_now(a->acp, index)
                         : ai_agent_send_now(a->thread, index)))
        app_set_status(app, "%s cannot be asked now", agent_name(a));
    else
        a->follow = true;
}

void agent_queue_take_out(App *app, int which) {
    Agent *a = app->agent;
    u32 index;
    if (!queue_pick(app, which, false, &index)) return;
    queue_remove(agent_waiting(a), index);
    app_set_status(app, "taken out of the queue; %u left", agent_waiting_count(a));
}

// A agent_waiting message goes back into the field, to be changed and sent again.
// Its text is all of what was to be sent: an attached file is by now part of it.
// Its files sent as themselves become attachments again, under the names they were sent with.
void agent_queue_edit(App *app, int which) {
    Agent *a = app->agent;
    u32 index;
    if (!queue_pick(app, which, false, &index)) return;
    const Queued *m = &agent_waiting(a)->items.items[index];
    if (buf_len(a->input_buf) || a->attached.len) {
        app_set_status(app, "send or clear what is in the field first");
    } else {
        ArenaMark scratch = scratch_begin(NULL);
        u32 count = MIN(m->file_count, MAX_FILES);
        usize root_len = app->root ? strlen(app->root) : 0;
        for (u32 i = 0; i < count; i++) {
            // The name is the file's path, shown from the project's folder, or what it was
            // shown as (a pasted picture's).
            const char *path = m->files[i].name;
            Str shown = path ? str_from_cstr(path) : str_fmt(scratch.arena, "file %u", i + 1);
            if (root_len && shown.len > root_len + 1 && !strncmp(path, app->root, root_len) &&
                path[root_len] == '/')
                shown = str_sub(shown, root_len + 1, shown.len);
            agent_attached_add(a, shown, S(""));
            if (path && path[0] == '/') agent_attached_place(a, path, 0, 0);
            Attachment *at = &a->attached.items[a->attached.len - 1];
            at->data = strndup(m->files[i].data.ptr, m->files[i].data.len);
            ASSERT(at->data);
            at->mime = ai_mime_known(str_from_cstr(m->files[i].mime ? m->files[i].mime : ""));
        }
        scratch_end(scratch);
        editor_insert(a->input, m->text);
        queue_remove(agent_waiting(a), index);
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
    }
}

void agent_queue_empty(App *app) {
    Agent *a = app->agent;
    u32 n = agent_waiting_count(a);
    if (!n) {
        app_set_status(app, "no message is queued");
        return;
    }
    queue_clear(agent_waiting(a));
    app_set_status(app, "%u queued message%s thrown away", n, n == 1 ? "" : "s");
}

// What the text of a tab from `start` to `end` is as an attachment: its name, the file with
// its lines, and the block that goes in front of the message. False when it is not text of
// one file.
static bool selection_block(App *app, Tab *t, u32 start, u32 end, Arena *arena, Str *name,
                            Str *block, const char **file, u32 *first, u32 *last) {
    // Where that is in its file, when the tab shows excerpts of several.
    u32 from = start, to = end;
    OpenDoc *od = multi_source_at(app, t, start, &from);
    OpenDoc *end_od = multi_source_at(app, t, end, &to);
    Str text = editor_text(t->ed, arena, start, end);
    if (!od || end_od != od || !text.len) return false;
    const Rope *source = buf_text(od->doc->buf);
    u32 first_row = rope_offset_to_point(source, from).row + 1;
    u32 last_row = rope_offset_to_point(source, MAX(to, from + 1) - 1).row + 1;
    Str path = app_display_path(app, od, arena);
    *block =
        str_fmt(arena, "From %.*s, lines %u to %u:\n```\n%.*s%s```\n\n", STR_ARG(path), first_row,
                last_row, STR_ARG(text), text.ptr[text.len - 1] == '\n' ? "" : "\n");
    *name = str_fmt(arena, "%.*s:%u-%u", STR_ARG(path), first_row, last_row);
    *file = od->path;
    *first = first_row;
    *last = last_row;
    return true;
}

// The selection, or the line of the cursor, with its file and lines.
void agent_add_selection(App *app) {
    Agent *a = app->agent;
    Tab *t = app_text_tab(app);
    if (!t) {
        app_set_status(app, "no text to add");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    SelRange sel = editor_primary(t->ed);
    const Rope *rope = buf_text(editor_buffer(t->ed));
    u32 start = sel.start, end = sel.end;
    if (start == end) {
        u32 row = rope_offset_to_point(rope, start).row;
        start = rope_line_start(rope, row);
        end = rope_line_end(rope, row);
    }
    Str name, block;
    const char *file;
    u32 first, last;
    if (!selection_block(app, t, start, end, scratch.arena, &name, &block, &file, &first, &last)) {
        app_set_status(app, "select text of one file first");
    } else if (a->attached_bytes + block.len > MAX_ATTACHED) {
        app_set_status(app, "that is too much to add to one message");
    } else {
        agent_attached_add(a, name, block);
        agent_attached_place(a, file, first, last);
        app_show_side(app, SIDE_AGENT);
        app->win->focus = FOCUS_AGENT;
    }
    scratch_end(scratch);
}

void agent_note_copy(App *app, Tab *t, Str text) {
    Agent *a = app->agent;
    if (!a) return;
    copied_forget(a);
    if (!t || t->kind != TAB_TEXT || editor_sel_count(t->ed) != 1) return;
    ArenaMark scratch = scratch_begin(NULL);
    SelRange sel = editor_primary(t->ed);
    Str name, block;
    const char *file;
    // Only what is exactly one selection of one file: a line copied with nothing selected,
    // or the pieces of several cursors, has no one place to name.
    if (sel.start != sel.end &&
        str_eq(editor_text(t->ed, scratch.arena, sel.start, sel.end), text) &&
        selection_block(app, t, sel.start, sel.end, scratch.arena, &name, &block, &file,
                        &a->copied_first, &a->copied_last)) {
        a->copied_path = file ? strdup(file) : NULL;
        a->copied_text = strndup(text.ptr, text.len);
        a->copied_name = strndup(name.ptr, name.len);
        a->copied_block = strndup(block.ptr, block.len);
        ASSERT(a->copied_text && a->copied_name && a->copied_block);
    }
    scratch_end(scratch);
}

bool agent_paste_reference(App *app, Str text) {
    Agent *a = app->agent;
    if (!a) return false;
    bool plain = a->paste_plain;
    a->paste_plain = false;
    if (plain || !a->copied_text || !str_eq(str_from_cstr(a->copied_text), text)) return false;
    usize size = strlen(a->copied_block);
    if (a->attached_bytes + size > MAX_ATTACHED) return false;
    agent_attached_add(a, str_from_cstr(a->copied_name), (Str){a->copied_block, size});
    agent_attached_place(a, a->copied_path, a->copied_first, a->copied_last);
    app->dirty = true;
    return true;
}

// --- the model or agent to talk to ---------------------------------------------------------------


// Another value for one of the agent's own options, marked in the conversation.
static void set_option(App *app, u32 which, u32 k) {
    Agent *a = app->agent;
    u32 count = 0;
    const AcpOption *opts = a->acp ? acp_options(a->acp, &count) : NULL;
    if (!opts || which >= count || k >= opts[which].choices.count) return;
    const AcpOption *o = &opts[which];
    i32 was = o->choices.current;
    if (!acp_set_option(a->acp, o->id, o->choices.items[k].value)) {
        app_set_status(app, "%s cannot change that now", agent_name(a));
        return;
    }
    if (was < 0 || (u32)was >= o->choices.count) return;
    char what[80], text[200];
    snprintf(what, sizeof what, "opt:%s", o->id);
    int on = agent_toggle_on(o);
    if (on >= 0)
        snprintf(text, sizeof text, "%s %s", o->name, (int)k == on ? "on" : "off");
    else
        snprintf(text, sizeof text, "%s: %s", o->name, o->choices.items[k].name);
    mark_change(app, what, o->choices.items[was].value, o->choices.items[k].value, text);
}

// Another model of the agent in use: the agent keeps the conversation.
static void set_model(App *app, u32 k) {
    Agent *a = app->agent;
    const AcpModels *m = a->acp ? acp_models(a->acp) : NULL;
    if (!m || k >= m->count || (i32)k == m->current) return;
    i32 was = m->current;
    if (!acp_set_model(a->acp, m->items[k].value)) {
        app_set_status(app, "%s cannot change its model now", agent_name(a));
        return;
    }
    app_set_status(app, "%s will use %s", agent_name(a), m->items[k].name);
    if (was < 0 || (u32)was >= m->count) return;
    char text[200];
    snprintf(text, sizeof text, "Switched to %s", m->items[k].name);
    mark_change(app, "model", m->items[was].value, m->items[k].value, text);
}

// Takes back the last change of the agent's settings, while nothing was said after it:
// the setting goes back to what it was and the mark leaves the conversation.
void agent_undo_change(App *app) {
    Agent *a = app->agent;
    const Transcript *t = agent_transcript(a);
    Str what_str, before_str;
    if (!t || !transcript_last_change(t, &what_str, &before_str)) {
        app_set_status(app, "no change of the agent to undo");
        return;
    }
    // Copies: the note goes away with the change.
    char what[80], before[128];
    snprintf(what, sizeof what, "%.*s", STR_ARG(what_str));
    snprintf(before, sizeof before, "%.*s", STR_ARG(before_str));
    ToolMode mode;
    if (!strcmp(what, "mode")) {
        if (tool_mode_parse(str_from_cstr(before), &mode)) agent_mode_set(app, mode);
    } else if (!strcmp(what, "follow")) {
        agent_follow_set(app, !strcmp(before, "on"));
    } else if (!strcmp(what, "model")) {
        const AcpModels *m = a->acp ? acp_models(a->acp) : NULL;
        for (u32 k = 0; m && k < m->count; k++)
            if (!strcmp(m->items[k].value, before)) set_model(app, k);
    } else if (!strncmp(what, "opt:", 4)) {
        u32 count = 0;
        const AcpOption *opts = a->acp ? acp_options(a->acp, &count) : NULL;
        for (u32 i = 0; i < count; i++) {
            if (strcmp(opts[i].id, what + 4) != 0) continue;
            for (u32 k = 0; k < opts[i].choices.count; k++)
                if (!strcmp(opts[i].choices.items[k].value, before)) set_option(app, i, k);
        }
    }
    // Still there: the agent no longer offers what it had.
    t = agent_transcript(a);
    Str still;
    if (t && transcript_last_change(t, &still, &before_str) && str_eq(still, str_from_cstr(what)))
        app_set_status(app, "%s cannot go back to that now", agent_name(a));
}

void agent_chosen(App *app, const PickItem *item, Str text) {
    Agent *a = app->agent;
    text = str_trim(text);
    if (item->label[0] && item->ref >= 3000) {
        set_option(app, (u32)(item->ref - 3000) / 100, (u32)(item->ref - 3000) % 100);
        return;
    }
    if (item->label[0] && item->ref >= 2000) {
        set_model(app, (u32)(item->ref - 2000));
        return;
    }
    int external = item->label[0] && item->ref >= 1000 ? (int)item->ref - 1000 : -1;
    char model[128] = "";
    if (external < 0 && item->label[0]) {
        snprintf(model, sizeof model, "%s", item->label);
        char *mark = strstr(model, "  \xe2\x9c\x93");
        if (mark) *mark = 0;
    } else if (external < 0)
        snprintf(model, sizeof model, "%.*s", (int)MIN(text.len, sizeof model - 1), text.ptr);
    if (external < 0 && !model[0]) return;
    if (external >= (int)a->externals.len) return;
    if (external == a->chosen && (external >= 0 || !strcmp(model, a->config.model))) return;
    // Another model cannot continue a conversation: what the first one thought
    // is kept in a form only it reads.
    end_thread(app);
    a->chosen = external;
    if (external >= 0) {
        agent_start_external(app);
        if (agent_installing(a)) app->dirty = true;
    } else {
        snprintf(a->model, sizeof a->model, "%s", model);
        snprintf(a->config.model, sizeof a->config.model, "%s", model);
    }
    app_set_status(app, "a new thread with %s", agent_name(a));
}

// One of the agent's other choices, as a list: a mark on the one in use.
static void choose_option(App *app, u32 which) {
    Agent *a = app->agent;
    u32 count;
    const AcpOption *opts = a->acp ? acp_options(a->acp, &count) : NULL;
    if (!opts || which >= count) return;
    const AcpOption *o = &opts[which];
    array_clear(&app->win->picker.all);
    for (u32 k = 0; k < o->choices.count; k++) {
        PickItem item = {.ref = 3000 + which * 100 + k};
        snprintf(item.label, sizeof item.label, "%s", o->choices.items[k].name);
        snprintf(item.detail, sizeof item.detail, "%s%s",
                 (i32)k == o->choices.current ? "\xe2\x9c\x93 " : "",
                 o->choices.items[k].description);
        array_push(&app->win->picker.all, item);
    }
    char title[96];
    snprintf(title, sizeof title, "%s of %s", o->name, agent_name(a));
    picker_open_list(app, title, agent_chosen);
}

static void reasoning_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    static const char *const levels[] = {"", AI_EFFORT_LEVELS};
    if (item->ref >= ARRAY_LEN(levels)) return;
    const char *level = levels[item->ref];
    snprintf(a->config.effort, sizeof a->config.effort, "%s", level);
    if (a->thread_config)
        snprintf(a->thread_config->effort, sizeof a->thread_config->effort, "%s", level);
    app_set_status(app,
                   level[0] ? "the agent now thinks with %s effort"
                            : "the agent now thinks as its model does by default",
                   level);
    app->dirty = true;
}

// How hard Wye's agent thinks, from the thread's next request: the model's own default or a
// level, each provider sent its own form of it. Until the settings change.
void act_agent_reasoning(App *app, int unused_a, int unused_b) {
    UNUSED(unused_a);
    UNUSED(unused_b);
    Agent *a = app->agent;
    if (a->chosen >= 0) {
        app_set_status(app, "%s chooses how hard it thinks by itself", agent_name(a));
        return;
    }
    static const char *const levels[] = {"", AI_EFFORT_LEVELS};
    static const char *const details[] = {
        "what the model does by default",         "the least thinking",       "", "",
        "more than high, where the model has it", "the most the model allows"};
    const char *now = a->thread_config ? a->thread_config->effort : a->config.effort;
    array_clear(&app->win->picker.all);
    for (u32 k = 0; k < ARRAY_LEN(levels); k++) {
        PickItem item = {.ref = k};
        snprintf(item.label, sizeof item.label, "%s", k ? levels[k] : "Default");
        snprintf(item.detail, sizeof item.detail, "%s%s",
                 !strcmp(now, levels[k]) ? "\xe2\x9c\x93 " : "", details[k]);
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app, "Reasoning effort", reasoning_chosen);
}

static const char *mcp_state_text(McpState st) {
    switch (st) {
    case MCP_STARTING:
        return "starting";
    case MCP_READY:
        return "ready";
    case MCP_FAILED:
        return "failed";
    case MCP_SIGN_IN:
        return "needs a sign-in: choose it to sign in";
    case MCP_SIGNING_IN:
        return "signing in, in the browser";
    }
    return "";
}

static void mcp_server_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    bool sign_out = item->ref >= 1000;
    u32 i = sign_out ? item->ref - 1000 : item->ref;
    if (i >= a->server_count) return;
    McpServer *server = a->servers[i];
    if (sign_out) {
        mcp_sign_out(server);
        a->signin_opened[i] = 0;
        app_set_status(app, "%s: signed out", mcp_name(server));
        return;
    }
    if (mcp_state(server) == MCP_SIGN_IN) {
        mcp_sign_in(server);
        app_set_status(app, "%s: signing in", mcp_name(server));
    }
}

// The MCP servers of the settings, what each is doing and how many tools it gave; choosing one
// that waits for a sign-in starts it. With `sign_out`, choosing a remote server forgets its
// tokens instead.
static void mcp_servers_list(App *app, bool sign_out) {
    Agent *a = app->agent;
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < a->server_count; i++) {
        McpServer *server = a->servers[i];
        if (sign_out && !mcp_is_remote(server)) continue;
        PickItem item = {.ref = sign_out ? 1000 + i : i};
        const char *why = mcp_error(server);
        snprintf(item.label, sizeof item.label, "%s: %s%s%s", mcp_name(server),
                 mcp_state_text(mcp_state(server)), why && why[0] ? " - " : "", why ? why : "");
        snprintf(item.detail, sizeof item.detail, "%s, %u tools",
                 mcp_is_remote(server) ? "remote" : "program", mcp_tool_count(server));
        array_push(&app->win->picker.all, item);
    }
    if (!app->win->picker.all.len) {
        app_set_status(app, sign_out ? "no remote MCP server in the settings"
                                     : "no MCP server in the settings (mcp_servers)");
        return;
    }
    picker_open_list(app, sign_out ? "Sign out of an MCP server" : "MCP servers",
                     mcp_server_chosen);
}

void act_mcp_servers(App *app, int sign_out, int unused) {
    UNUSED(unused);
    mcp_servers_list(app, sign_out != 0);
}

// One of the agent's own options is used: "on" and "off" flip at once, and
// the others open their list.
void agent_use_option(App *app, u32 which) {
    Agent *a = app->agent;
    u32 count = 0;
    const AcpOption *opts = a->acp ? acp_options(a->acp, &count) : NULL;
    if (!opts || which >= count) return;
    const AcpOption *o = &opts[which];
    int on = agent_toggle_on(o);
    if (on < 0) {
        choose_option(app, which);
        return;
    }
    set_option(app, which, o->choices.current == on ? 1 - (u32)on : (u32)on);
}

static void option_picked(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->label[0]) agent_use_option(app, item->ref);
}

// Every option of the agent in use, each with what it is set to: the way to them without
// the mouse.
void agent_pick_option(App *app) {
    Agent *a = app->agent;
    u32 count = 0;
    const AcpOption *opts = a->acp ? acp_options(a->acp, &count) : NULL;
    if (!opts || !count) {
        app_set_status(app, "%s has no options of its own", agent_name(a));
        return;
    }
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < count; i++) {
        const AcpOption *o = &opts[i];
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%s", o->name);
        if (o->choices.current >= 0 && (u32)o->choices.current < o->choices.count)
            snprintf(item.detail, sizeof item.detail, "%s",
                     o->choices.items[o->choices.current].name);
        array_push(&app->win->picker.all, item);
    }
    char title[96];
    snprintf(title, sizeof title, "Options of %s", agent_name(a));
    picker_open_list(app, title, option_picked);
}

void agent_choose_what(App *app, int what) {
    Agent *a = app->agent;
    array_clear(&app->win->picker.all);
    u32 current = 0;
    // The models of the agent in use first, a mark on the one in use.
    // Changing one keeps the thread.
    const AcpModels *m =
        a->chosen >= 0 && a->acp && what != CHOOSE_AGENT ? acp_models(a->acp) : NULL;
    if (what == CHOOSE_MODEL && a->chosen >= 0 && !(m && m->count)) what = CHOOSE_AGENT;
    for (u32 k = 0; m && k < m->count; k++) {
        PickItem item = {.ref = 2000 + k};
        bool now = (i32)k == m->current;
        snprintf(item.label, sizeof item.label, "%s%s", m->items[k].name,
                 now ? "  \xe2\x9c\x93" : "");
        snprintf(item.detail, sizeof item.detail, "%s", m->items[k].description);
        if (now) current = (u32)app->win->picker.all.len;
        array_push(&app->win->picker.all, item);
    }
    // Then Wye's own models, and the other agents: either starts a new thread.
    const char *models[] = {a->config.model, a->config.completion_model};
    for (u32 i = 0; i < 2 && !(what == CHOOSE_MODEL && a->chosen >= 0); i++) {
        if (!models[i][0] || (i && !strcmp(models[0], models[1]))) continue;
        PickItem item = {.ref = i};
        bool now = a->chosen < 0 && !strcmp(models[i], a->config.model);
        snprintf(item.label, sizeof item.label, "%s%s", models[i], now ? "  \xe2\x9c\x93" : "");
        snprintf(item.detail, sizeof item.detail, "%s, new thread",
                 a->config.provider == AI_ANTHROPIC ? "Anthropic API"
                 : a->config.provider == AI_GEMINI  ? "Gemini API"
                                                    : "local model");
        if (now) current = (u32)app->win->picker.all.len;
        array_push(&app->win->picker.all, item);
    }
    for (u32 i = 0; i < a->externals.len && what != CHOOSE_MODEL; i++) {
        if ((int)i == a->chosen && m && m->count) continue; // its models are above
        PickItem item = {.ref = 1000 + i};
        bool now = (int)i == a->chosen;
        snprintf(item.label, sizeof item.label, "%s%s", a->externals.items[i].name,
                 now ? "  \xe2\x9c\x93" : "");
        snprintf(item.detail, sizeof item.detail, "%s",
                 a->externals.items[i].builtin ? "Claude Code, with your subscription"
                                               : "external agent");
        if (now) current = (u32)app->win->picker.all.len;
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app,
                     what == CHOOSE_MODEL || (m && m->count) ? "Select a model..."
                                                             : "Select a model or an agent...",
                     agent_chosen);
    app->win->picker.free_text = true;
    app->win->picker.preselect = current;
}

void agent_choose(App *app) {
    agent_choose_what(app, CHOOSE_ALL);
}

// An external agent asks before it does something.
static void permission_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    const AcpQuestion *q = a->acp ? acp_question(a->acp) : NULL;
    a->asking = false;
    if (!q || q->request != a->asked || item->ref >= q->count) return;
    if (!strcmp(q->options[item->ref].id, "wye-always") && q->rule[0])
        keep_rule(app, str_from_cstr(q->rule));
    acp_answer(a->acp, q->options[item->ref].id);
}

// The person's answer to Wye's agent: refuse, run, or run this one and the thread's next
// commands without asking.
static void ai_permission_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    a->asking = false;
    const AiQuestion *q = a->thread ? ai_agent_question(a->thread) : NULL;
    if (!q || !q->request || q->request != a->asked_ai) return;
    if (item->ref == 2) {
        snprintf(a->meta.mode, sizeof a->meta.mode, "%s", tool_mode_name(TOOL_MODE_AUTO));
        agent_env_apply(app, &a->meta);
        app_set_status(app, "this thread's commands now run without asking, in the sandbox");
    }
    if (item->ref == 3) {
        ArenaMark scratch = scratch_begin(NULL);
        keep_rule(app, cmdrules_suggest(scratch.arena, str_from_cstr(q->command)));
        scratch_end(scratch);
    }
    ai_agent_answer(a->thread, q->request, item->ref >= 1);
}

static void mcp_permission_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    a->asking = false;
    const AiQuestion *q = a->thread ? ai_agent_question(a->thread) : NULL;
    if (!q || !q->request || q->request != a->asked_ai) return;
    if (item->ref == 2) {
        for (u32 i = 0; i < a->server_count; i++)
            if (!strcmp(mcp_name(a->servers[i]), q->server))
                mcp_set_permission(a->servers[i], str_from_cstr(q->tool), MCP_ALLOW);
        app_set_status(app, "%s's %s now runs without asking, until the settings change", q->server,
                       q->tool);
    }
    ai_agent_answer(a->thread, q->request, item->ref >= 1);
}

// The person's answer about a site: deny, allow for this thread, or keep a rule.
static void site_permission_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    a->asking = false;
    const AiQuestion *q = a->thread ? ai_agent_question(a->thread) : NULL;
    if (!q || !q->request || q->request != a->asked_ai) return;
    ai_agent_answer(a->thread, q->request,
                    agent_web_site_chosen(app, str_from_cstr(q->site), item->ref));
}

// The question of a thread, with the choices its kind has. "Refuse" comes first: an Enter
// meant for something else must not say yes.
static void ask_ai_question(App *app, const AiQuestion *q) {
    Agent *a = app->agent;
    a->asked_ai = q->request;
    a->asking = true;
    if (q->kind == AI_ASK_IMAGE) {
        const char *choices[] = {"Refuse", "Generate"};
        app_ask(app, q->title, choices, 2, ai_permission_answer);
        return;
    }
    // What the browser asks has no "always": a script is asked once a site, a file every time.
    if (q->kind == AI_ASK_SCRIPT || q->kind == AI_ASK_UPLOAD || q->kind == AI_ASK_DOWNLOAD) {
        const char *choices[] = {"Refuse", q->kind == AI_ASK_SCRIPT   ? "Run"
                                           : q->kind == AI_ASK_UPLOAD ? "Give the File"
                                                                      : "Save"};
        app_ask(app, q->title, choices, 2, ai_permission_answer);
        return;
    }
    if (q->kind == AI_ASK_SITE) {
        const char *choices[4];
        u32 count = agent_web_site_choices(app, choices);
        app_ask(app, q->title, choices, count, site_permission_answer);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    if (q->kind == AI_ASK_MCP) {
        const char *always =
            str_cstr(scratch.arena, str_fmt(scratch.arena,
                                            "Allow, and run %s without asking until the "
                                            "settings change",
                                            q->tool));
        const char *choices[] = {"Refuse", "Allow", always};
        app_ask(app, q->title, choices, 3, mcp_permission_answer);
        scratch_end(scratch);
        return;
    }
    Str rule = cmdrules_suggest(scratch.arena, str_from_cstr(q->command));
    const char *always = str_cstr(scratch.arena, str_fmt(scratch.arena,
                                                         "Run, and always run \"%.*s\" in "
                                                         "this project without asking",
                                                         STR_ARG(rule)));
    const char *choices[] = {"Refuse",
                             q->unconfined ? "Run (not confined: no sandbox here)" : "Run",
                             "Run, and run this thread's commands without asking", always};
    app_ask(app, q->title, choices, q->unconfined ? 2 : rule.len ? 4 : 3, ai_permission_answer);
    scratch_end(scratch);
}

static void ai_permission_tick(App *app) {
    Agent *a = app->agent;
    const AiQuestion *q = a->thread ? ai_agent_question(a->thread) : NULL;
    if (!q || !q->request) {
        if (a->asked_ai) a->asking = false;
        return;
    }
    if (a->asking && !app->win->picker.open && q->request == a->asked_ai) {
        // Closed without an answer: a no.
        a->asking = false;
        ai_agent_answer(a->thread, q->request, false);
    } else if (q->request != a->asked_ai && !app->win->picker.open) {
        ask_ai_question(app, q);
    }
}

static void app_call_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Agent *a = app->agent;
    a->asking_app = false;
    mcp_apps_answer(a->apps, a->asked_app, item->ref == 1);
}

// What the views of MCP Apps and the servers' sign-ins ask of the editor.
static void mcp_tick(App *app) {
    Agent *a = app->agent;
    if (!a->apps) return;
    mcp_apps_set_theme(a->apps, theme_is_dark(&g_theme_spec) ? "dark" : "light");
    mcp_apps_poll(a->apps);
    char url[2048];
    while (mcp_apps_next_link(a->apps, url, sizeof url)) window_open_url(app->win->window, url);
    while (mcp_apps_next_opened(a->apps, url, sizeof url))
        if (a->open_apps) window_open_url(app->win->window, url);
    if (a->thread) ai_agent_app_messages(a->thread);
    for (u32 i = 0; i < a->slots.len; i++)
        if (i != a->current && a->slots.items[i].thread)
            ai_agent_app_messages(a->slots.items[i].thread);

    McpAppAsk ask;
    bool has_ask = mcp_apps_next_ask(a->apps, &ask);
    if (a->asking_app && (!has_ask || ask.id != a->asked_app || !app->win->picker.open)) {
        // Closed without an answer, or the view went: a no.
        a->asking_app = false;
        if (has_ask && ask.id == a->asked_app) mcp_apps_answer(a->apps, ask.id, false);
        has_ask = mcp_apps_next_ask(a->apps, &ask);
    }
    if (has_ask && !a->asking_app && !app->win->picker.open) {
        ArenaMark scratch = scratch_begin(NULL);
        const char *title =
            str_cstr(scratch.arena, str_fmt(scratch.arena, "An app of %s calls %s: %s", ask.server,
                                            ask.tool, ask.arguments));
        const char *choices[] = {"Refuse", "Allow"};
        a->asked_app = ask.id;
        a->asking_app = true;
        app_ask(app, title, choices, 2, app_call_answer);
        scratch_end(scratch);
    }

    for (u32 i = 0; i < a->server_count; i++) {
        const char *page = mcp_sign_in_url(a->servers[i]);
        u64 hash = page && page[0] ? str_hash(str_from_cstr(page)) : 0;
        if (!hash || hash == a->signin_opened[i]) continue;
        a->signin_opened[i] = hash;
        window_open_url(app->win->window, page);
        app_set_status(app, "%s: sign in on the page opened in the browser",
                       mcp_name(a->servers[i]));
    }
}

static void permission_tick(App *app) {
    Agent *a = app->agent;
    if (a->chosen < 0) {
        ai_permission_tick(app);
        return;
    }
    const AcpQuestion *q = a->acp ? acp_question(a->acp) : NULL;
    if (!q || !q->request) {
        a->asking = false;
        return;
    }
    if (a->asking && !app->win->picker.open && q->request == a->asked) {
        // The question was closed without an answer.
        a->asking = false;
        acp_answer(a->acp, NULL);
    } else if (q->request != a->asked && !app->win->picker.open && q->count) {
        const char *choices[ACP_MAX_OPTIONS];
        char title[240];
        for (u32 i = 0; i < q->count; i++) choices[i] = q->options[i].name;
        snprintf(title, sizeof title, "%s: %s", agent_name(a), q->title);
        a->asked = q->request;
        a->asking = true;
        app_ask(app, title, choices, q->count, permission_answer);
    }
}

// --- proposed changes ----------------------------------------------------------------------

static void hunks_of(const Change *c, OpenDoc *od, Arena *arena, GitHunks *out, Str *text) {
    *text = rope_to_str(buf_text(od->doc->buf), arena);
    Str base = str_from_cstr(c->base);
    git_hunks(base, base, *text, out);
}

// Records whose file is gone, or is again as it was with no deletion or new name proposed,
// are done with.
static void settle(App *app) {
    Agent *a = app->agent;
    for (usize i = a->changes.len; i-- > 0;) {
        Change *c = &a->changes.items[i];
        OpenDoc *od = app_find_doc(app, c->path);
        bool same = false;
        if (od) {
            ArenaMark scratch = scratch_begin(NULL);
            same =
                str_eq(rope_to_str(buf_text(od->doc->buf), scratch.arena), str_from_cstr(c->base));
            scratch_end(scratch);
        }
        if (!od || (same && !c->deleting && !c->to)) change_remove(a, i);
    }
}

// A new file in a new folder can only be saved once the folder is there.
static void make_folders(App *app, const char *path) {
    usize root = strlen(app->root);
    if (strncmp(path, app->root, root) != 0 || path[root] != '/') return;
    char *copy = strdup(path);
    for (char *slash = strchr(copy + root + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
        *slash = 0;
        if (!os_file_info(copy).exists) os_make_dir(copy);
        *slash = '/';
    }
    free(copy);
}

// The folders above a path, made where missing. The path was confined to the thread's folder
// when it was proposed, which may be a worktree outside the project.
static bool make_parents(const char *path) {
    char *copy = strdup(path);
    bool ok = true;
    for (char *slash = strchr(copy + 1, '/'); slash && ok; slash = strchr(slash + 1, '/')) {
        *slash = 0;
        if (!os_file_info(copy).exists) ok = os_make_dir(copy);
        *slash = '/';
    }
    free(copy);
    return ok;
}

// Closes one tab of the document, wherever it is. False when it has none left.
static bool close_a_tab(App *app, Pane *p, const OpenDoc *od) {
    if (!p) return false;
    if (p->split) return close_a_tab(app, p->a, od) || close_a_tab(app, p->b, od);
    for (usize i = 0; i < p->tabs.len; i++)
        if (p->tabs.items[i]->od == od) {
            app_close_tab(app, p, (u32)i, true);
            return true;
        }
    return false;
}

static Str shown_path(App *app, Arena *arena, const char *abs) {
    return project_rel_path(app->project, app->root, arena, str_from_cstr(abs));
}

// A deletion accepted: the file to the Trash, as the file tree does, and its tabs closed with
// what was proposed in them. One that was only proposed is not on disk: its tabs go.
static bool delete_now(App *app, const char *path, bool created) {
    ArenaMark scratch = scratch_begin(NULL);
    Str name = shown_path(app, scratch.arena, path);
    bool ok = created || !os_file_info(path).exists || platform_trash(path);
    if (ok) {
        OpenDoc *od = app_find_doc(app, path);
        while (od && (close_a_tab(app, app->win->root_pane, od) ||
                      close_a_tab(app, app->win->dock, od))) {
        }
        app_rescan(app);
        app_set_status(app, "moved %.*s to the Trash", STR_ARG(name));
    } else {
        app_set_status(app, "cannot move %.*s to the Trash", STR_ARG(name));
    }
    scratch_end(scratch);
    return ok;
}

// A new name accepted: the file moves on disk, as a rename in the file tree does, and its
// tabs, with what was proposed in them, follow it.
static bool rename_now(App *app, const char *from, const char *to, bool created) {
    ArenaMark scratch = scratch_begin(NULL);
    Str name = shown_path(app, scratch.arena, to);
    bool on_disk = !created && os_file_info(from).exists, ok = false;
    if (os_file_info(to).exists) {
        app_set_status(app, "cannot rename: %.*s exists", STR_ARG(name));
    } else if (!make_parents(to)) {
        app_set_status(app, "cannot rename: the folders of %.*s cannot be made", STR_ARG(name));
    } else {
        if (on_disk) lspx_will_rename(app, from, to, false);
        if (on_disk && rename(from, to) != 0) {
            app_set_status(app, "cannot rename: %s", strerror(errno));
        } else {
            if (on_disk) lspx_did_rename(app, from, to, false);
            app_path_renamed(app, from, to);
            app_rescan(app);
            app_set_status(app, "renamed to %.*s", STR_ARG(name));
            ok = true;
        }
    }
    scratch_end(scratch);
    return ok;
}

// Accepts or rejects the deletion or the new name proposed for change `index`. A deletion
// accepted takes the record away; the others keep it for the edits it may still have. False
// when it could not be done.
static bool decide_file(App *app, usize index, bool accept) {
    Agent *a = app->agent;
    Change *c = &a->changes.items[index];
    a->review_stale = true;
    if (c->deleting) {
        if (!accept) {
            c->deleting = false;
            app_set_status(app, "rejected; the file stays");
            return true;
        }
        if (!delete_now(app, c->path, c->created)) return false;
        change_remove(a, index);
        return true;
    }
    if (accept && !rename_now(app, c->path, c->to, c->created)) return false;
    if (accept) {
        free(c->path);
        c->path = c->to;
    } else {
        free(c->to);
        app_set_status(app, "rejected; the file keeps its name");
    }
    c->to = NULL;
    return true;
}

static bool match_review(App *app, Tab *t, void *user) {
    UNUSED(app), UNUSED(user);
    return t->kind == TAB_TEXT && t->od->multi && t->od->title &&
           !strcmp(t->od->title, REVIEW_TITLE);
}
static Tab *review_tab(App *app) {
    return app_find_tab(app, false, match_review, NULL);
}

// The header of a file proposed for deletion or a new name says so: "src/a.c  deleted",
// "src/a.c → src/b.c". The others are the view's own.
static bool review_header(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                          f32 y) {
    App *app = user;
    const MultiBuffer *m = view->od->multi;
    if (!m || !multi_count(m)) return false;
    Excerpt ex = multi_excerpt(m, (u32)MAX(multi_excerpt_at(m, offset), 0));
    OpenDoc *od = ex.owner;
    if (offset + 1 != ex.start || ex.gap != GAP_FILE || !od || !od->path) return false;
    Change *c = agent_change_for(app->agent, od->path);
    if (!c || (!c->deleting && !c->to)) return false;
    FontMetrics fm = fontset_metrics(fonts);
    RectF area = view->area;
    f32 right = area.x + area.w, base = y + fm.baseline;
    gfx_rect(r, (RectF){area.x, y, area.w, fm.line_height}, g_theme.panel);
    const char *from = c->path, *to = c->to ? c->to : "";
    u32 skip = view->path_skip;
    if (skip && strlen(from) > skip && from[skip - 1] == '/') from += skip;
    if (skip && strlen(to) > skip && to[skip - 1] == '/') to += skip;
    f32 x = draw_text(r, fonts, str_from_cstr(from), area.x + px(app, 10), base, g_theme.text,
                      area.x, right);
    if (c->deleting) {
        draw_text(r, fonts, S("  deleted"), x, base, g_theme.bad, area.x, right);
    } else {
        x = draw_text(r, fonts, S(" \xe2\x86\x92 "), x, base, g_theme.dim, area.x, right);
        draw_text(r, fonts, str_from_cstr(to), x, base, g_theme.good, area.x, right);
    }
    return true;
}

// Whether a change at (index, row) comes at or after where the review is to jump.
static bool after_jump(const Agent *a, usize index, u32 row) {
    return index > a->jump_index || (index == a->jump_index && row >= a->jump_row);
}

static void review_build(App *app, Tab *t) {
    Agent *a = app->agent;
    ArenaMark scratch = scratch_begin(NULL);
    u32 at = 0;
    OpenDoc *was = multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at);
    Buffer *was_buf = was ? was->doc->buf : NULL;
    f64 scroll = t->view.target_y;
    a->review_hooks = (ViewHooks){.user = app, .gap_row = review_header};
    t->view.hooks = &a->review_hooks;
    multi_clear(t->od->multi);
    u32 hunks = 0, files = 0;
    // Where to jump: a row of a file, or the first excerpt of a file (a deletion's lines are
    // not a place of the file the cursor can be put at).
    Buffer *jump_buf = NULL, *first_buf = NULL;
    u32 jump_row = 0, first_row = 0;
    OpenDoc *jump_whole = NULL, *first_whole = NULL;
    for (usize i = 0; i < a->changes.len; i++) {
        Change *c = &a->changes.items[i];
        OpenDoc *od = app_find_doc(app, c->path);
        if (!od) continue;
        multi_hold(t->od, od);
        u32 rows = rope_line_count(buf_text(od->doc->buf));
        bool found = jump_buf || jump_whole;
        if (c->deleting) {
            // The whole file in red: it goes, whatever was proposed in it before.
            // Up to its last line: not the empty one after a final line break.
            const Rope *all = buf_text(od->doc->buf);
            u32 last = rows - 1 - (rows > 1 && rope_line_start(all, rows - 1) == rope_len(all));
            multi_add(t->od->multi, od->doc->buf, od, 0, last, GAP_FILE, EXCERPT_DELETED);
            hunks++, files++;
            if (!first_buf && !first_whole) first_whole = od;
            if (!found && after_jump(a, i, 0)) jump_whole = od;
            continue;
        }
        GitHunks hs = {0};
        Str text;
        hunks_of(c, od, scratch.arena, &hs, &text);
        // A file that is all new ends with its last line, not with the row after it.
        if (hs.len == 1 && !c->base[0]) rows = MIN(rows, hs.items[0].row + hs.items[0].count);
        if (c->to && !hs.len) {
            // A new name alone: the header says it, over the first lines.
            multi_add(t->od->multi, od->doc->buf, od, 0, MIN(rows - 1, 2), GAP_FILE, EXCERPT_TEXT);
            if (!first_buf && !first_whole) first_buf = od->doc->buf, first_row = 0;
            if (!found && after_jump(a, i, 0)) jump_buf = od->doc->buf, jump_row = 0;
        }
        hunks += git_add_changes(t->od->multi, od, str_from_cstr(c->base), hs.items, hs.len, rows);
        hunks += c->to != NULL;
        files += hs.len > 0 || c->to;
        for (usize k = 0; k < hs.len; k++) {
            u32 row = hs.items[k].row;
            if (!first_buf && !first_whole) first_buf = od->doc->buf, first_row = row;
            if (jump_buf || jump_whole || !after_jump(a, i, row)) continue;
            jump_buf = od->doc->buf;
            jump_row = row;
        }
        array_free(&hs);
    }
    u32 back;
    if (a->jump && !jump_buf && !jump_whole)
        jump_buf = first_buf, jump_row = first_row, jump_whole = first_whole;
    if (a->jump && jump_whole) {
        for (u32 k = 0; k < multi_count(t->od->multi); k++)
            if (multi_excerpt(t->od->multi, k).owner == jump_whole) {
                editor_set_cursor(t->ed, multi_excerpt(t->od->multi, k).start);
                break;
            }
    } else if (a->jump && jump_buf) {
        const Rope *rope = buf_text(jump_buf);
        u32 offset = rope_line_start(rope, MIN(jump_row, rope_line_count(rope) - 1));
        if (multi_from_source(t->od->multi, jump_buf, offset, &back))
            editor_set_cursor(t->ed, back);
    } else if (was_buf && multi_from_source(t->od->multi, was_buf, at, &back)) {
        editor_set_cursor(t->ed, back);
        t->view.target_y = t->view.scroll_y = scroll;
    } else if (multi_count(t->od->multi)) {
        editor_set_cursor(t->ed, multi_excerpt(t->od->multi, 0).start);
    }
    a->jump = false;
    app_set_status(app, hunks ? "%u proposed change%s in %u file%s" : "no proposed changes left",
                   hunks, hunks == 1 ? "" : "s", files, files == 1 ? "" : "s");
    scratch_end(scratch);
    app->dirty = true;
}

void agent_review_open(App *app) {
    Agent *a = app->agent;
    settle(app);
    if (!a->changes.len) {
        app_set_status(app, "no proposed changes to review");
        return;
    }
    Tab *t = review_tab(app);
    if (t)
        app_reveal_tab(app, t);
    else
        multi_tab_new(app, REVIEW_TITLE);
    a->review_stale = a->jump = true;
    a->jump_index = a->jump_row = 0;
    app->win->focus = FOCUS_EDITOR;
}

// The proposed change the cursor is in: in the review, or in the file itself. In a file
// proposed for deletion that is the deletion; elsewhere a hunk, else the file's new name.
void agent_resolve_here(App *app, bool accept) {
    Agent *a = app->agent;
    Tab *t = app_text_tab(app);
    u32 at = 0;
    OpenDoc *od = t ? multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at) : NULL;
    Change *c = od && od->path ? agent_change_for(a, od->path) : NULL;
    if (!c) {
        app_set_status(app, "no proposed change here");
        return;
    }
    usize index = (usize)(c - a->changes.items);
    if (c->deleting) {
        a->jump = true;
        a->jump_index = (u32)index;
        a->jump_row = 0;
        usize before = a->changes.len;
        decide_file(app, index, accept);
        settle(app);
        if (a->changes.len < before) a->jump_row = 0;
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    const Rope *now = buf_text(od->doc->buf);
    u32 row = rope_offset_to_point(now, at).row;
    GitHunks hs = {0};
    Str text;
    hunks_of(c, od, scratch.arena, &hs, &text);
    const GitHunk *h = NULL;
    for (usize i = 0; i < hs.len && !h; i++)
        if (row >= hs.items[i].row && row < hs.items[i].row + MAX(hs.items[i].count, 1))
            h = &hs.items[i];
    if (!h && c->to) {
        a->jump = true;
        a->jump_index = (u32)index;
        a->jump_row = 0;
        decide_file(app, index, accept);
        settle(app);
    } else if (!h) {
        app_set_status(app, "no proposed change here");
    } else {
        Str base = str_from_cstr(c->base);
        a->jump = true;
        a->jump_index = (u32)index;
        a->jump_row = h->row;
        if (accept) {
            char *next = strdup(
                str_cstr(scratch.arena, git_stage_hunk(scratch.arena, base, base, text, *h, true)));
            free(c->base);
            c->base = next;
            if (c->created) make_folders(app, c->path);
            localhist_label(app, "Agent change accepted");
            app_set_status(app, "accepted; the file is saved when you save it");
        } else {
            Rope old = rope_from_str(base);
            u32 x = rope_line_start(&old, h->old_row),
                y = rope_line_start(&old, h->old_row + h->old_count);
            Replacement r = {rope_line_start(now, h->row), rope_line_start(now, h->row + h->count),
                             str_sub(base, x, y)};
            app_edit_doc(app, od, &r, 1);
            rope_free(&old);
            app_set_status(app, "rejected; Cmd+Z in the file brings the change back");
        }
        // When the file is done with, the next one takes its place in the list.
        usize before = a->changes.len;
        settle(app);
        if (a->changes.len < before) a->jump_row = 0;
        a->review_stale = true;
    }
    array_free(&hs);
    scratch_end(scratch);
}

void agent_resolve_all(App *app, bool accept) {
    Agent *a = app->agent;
    settle(app);
    u32 files = (u32)a->changes.len, failed = 0;
    // From the last: a deletion accepted takes its record away.
    for (usize i = a->changes.len; i-- > 0;) {
        Change *c = &a->changes.items[i];
        OpenDoc *od = app_find_doc(app, c->path);
        if (!accept) {
            u32 at, end;
            if (od) agent_set_text(app, od, str_from_cstr(c->base), &at, &end);
            change_remove(a, i);
            continue;
        }
        bool deleting = c->deleting;
        if ((c->deleting || c->to) && !decide_file(app, i, true)) {
            failed++; // kept, to be tried again
            continue;
        }
        if (deleting) continue;
        c = &a->changes.items[i];
        if (c->created) make_folders(app, c->path);
        change_remove(a, i);
    }
    a->review_stale = true;
    if (files && accept) localhist_label(app, "Agent changes accepted");
    if (!files)
        app_set_status(app, "no proposed changes");
    else if (failed)
        app_set_status(app, "%u file%s could not be deleted or renamed; the rest is accepted",
                       failed, failed == 1 ? "" : "s");
    else
        app_set_status(app,
                       accept ? "accepted the changes in %u file%s; save to write them"
                              : "rejected the changes in %u file%s",
                       files, files == 1 ? "" : "s");
}

// --- inline completions --------------------------------------------------------------------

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

static void ghost_tick(App *app) {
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

// --- once per loop ---------------------------------------------------------------------------

// Whether an event may be the person doing something in the editors while the agent is
// followed: a key or text that goes to them, a click or the wheel anywhere but in the
// agent's panel, a list or a menu. agent_acted, once the event is handled, says whether it was.
bool agent_input(App *app, const Event *ev) {
    Agent *a = app->agent;
    if (!a) return false;
    a->asked_now = false;
    if (!a->following) return false;
    if (ev->kind == EV_KEY_DOWN || ev->kind == EV_TEXT) return app->win->focus == FOCUS_EDITOR;
    if (ev->kind != EV_MOUSE_DOWN && ev->kind != EV_SCROLL) return false;
    SideDock *under = app_dock_at(app, ev->x, ev->y);
    return !(under && under->side == SIDE_AGENT) && !app->win->picker.open && !app->win->ctx.open;
}

// The event agent_input spoke of has been handled. Following the agent ends, as following
// somebody in a shared project does, unless the event went elsewhere after all: it opened a
// list to agent_choose from, took the keyboard to a panel, or asked the agent something (Resolve
// with Agent above a conflict, a selection sent to it).
void agent_acted(App *app) {
    Agent *a = app->agent;
    if (!a->following || a->asked_now || app->win->focus != FOCUS_EDITOR || app->win->picker.open)
        return;
    agent_follow_set(app, false);
}

// A thread that finished, failed or waits for the person is announced once, by its title.
static void announce_state(App *app, u32 k) {
    ThreadMeta *m = agent_meta_at(app->agent, k);
    Slot s = agent_slot_at(app->agent, k);
    ThreadState now = agent_slot_state(&s);
    // The thread on screen is never unseen: from work to idle is its answer having come.
    if (now == THREAD_IDLE && m->said_state == THREAD_WORKING) now = THREAD_DONE;
    if (now == m->said_state) return;
    char title[96];
    agent_slot_title(&s, title, sizeof title);
    if (now == THREAD_DONE)
        app_announcef(app, ANNOUNCE_AGENT, "%s: answer finished", title);
    else if (now == THREAD_FAILED)
        app_announcef(app, ANNOUNCE_AGENT, "%s: failed", title);
    else if (now == THREAD_ASKING)
        app_announcef(app, ANNOUNCE_AGENT, "%s: waiting for permission", title);
    m->said_state = (u8)now;
}

void agent_tick(App *app) {
    Agent *a = app->agent;
    a->env.root = app->root;
    a->env.project = app->project;
    for (u32 i = 0; i < a->server_count; i++) mcp_poll(a->servers[i]);
    if (a->thread) ai_agent_poll(a->thread);
    // Not while its worktree is being made: it would start in the project's folder.
    // A thread kept from an earlier run starts its agent when it is shown, not at its
    // first message: the models and options to agent_choose from are the agent's to tell.
    if (a->chosen >= 0 && !a->acp && !a->meta.making &&
        (a->externals.items[a->chosen].installer || app_side_shown(app, SIDE_AGENT))) {
        char before[96];
        snprintf(before, sizeof before, "%s", a->externals.items[a->chosen].progress);
        agent_start_external(app);
        if (a->acp || strcmp(before, a->externals.items[a->chosen].progress) != 0)
            app->dirty = true;
    }
    if (a->acp) acp_poll(a->acp);
    slots_tick(app);
    agent_delegations_tick(app);
    logins_tick(app);
    permission_tick(app);
    mcp_tick(app);
    notify_tick(app);
    agent_browser_tick(app);
    // Threads in the project's folder see its files as they are now; one in a worktree takes
    // its new scan when idle, its tools reading the old one until then.
    for (u32 k = 0; k < a->slots.len; k++) {
        ThreadMeta *m = agent_meta_at(a, k);
        if (!m->root[0] && m->env) {
            m->env->root = app->root;
            m->env->project = app->project;
        }
        agent_env_apply(app, m);
        Slot s = agent_slot_at(a, k);
        if (m->next_project && !agent_slot_busy(&s)) {
            project_snapshot_free(m->project);
            m->project = m->next_project;
            m->next_project = NULL;
            if (m->env) m->env->project = m->project;
        }
        // A thread from an earlier run in a worktree: its files are read once.
        if (m->root[0] && !m->project && !m->next_project && !m->scanning && !m->making)
            agent_thread_scan(app, m);
    }
    if (a->meta.unseen && looked_at(app)) {
        a->meta.unseen = false;
        app->dirty = true;
    }
    for (u32 k = 0; k < a->slots.len; k++) announce_state(app, k);
    threads_tick(app);
    const Transcript *t = agent_transcript(a);
    if (t != a->seen || (t && t->revision != a->seen_revision)) {
        a->seen = t;
        a->seen_revision = t ? t->revision : 0;
        app->dirty = true;
    }
    // Waiting to try again is not something anything wakes the loop for.
    if (a->thread && ai_agent_waiting(a->thread)) app->dirty = true;
    // The working marks move by themselves.
    if (agent_activity(app) == AGENT_WORKING && agent_spin_step(app) != a->spin_step) {
        a->spin_step = agent_spin_step(app);
        app->dirty = true;
    }
    if (a->review_stale) {
        Tab *review = review_tab(app);
        a->review_stale = false;
        settle(app);
        if (review) review_build(app, review);
        a->review_stale = false;
        marks_settle(app);
        app->dirty = true;
    }
    // Once the agent has finished, what changes on disk is no longer its doing.
    if (a->wrote_path[0] && !agent_busy(a)) a->wrote_path[0] = 0;
    ghost_tick(app);
}

// --- the panel -------------------------------------------------------------------------------

static u32 cell_width(u32 cp) {
    if (cp < 0x1100) return 1;
    return (cp <= 0x115f || (cp >= 0x2e80 && cp <= 0xa4cf) || (cp >= 0xac00 && cp <= 0xd7a3) ||
            (cp >= 0xf900 && cp <= 0xfaff) || (cp >= 0xfe30 && cp <= 0xfe4f) ||
            (cp >= 0xff00 && cp <= 0xff60) || (cp >= 0x1f300 && cp <= 0x1faff) ||
            (cp >= 0x20000 && cp <= 0x3fffd))
               ? 2
               : 1;
}

// Breaks text into rows of at most `cols` cells, at spaces where there are any.
static void wrap(Agent *a, Str text, u32 cols, u8 kind, u8 status, u32 note) {
    while (text.len && (text.ptr[text.len - 1] == '\n' || text.ptr[text.len - 1] == ' '))
        text.len--;
    bool first = true;
    usize at = 0;
    do {
        usize eol = at;
        while (eol < text.len && text.ptr[eol] != '\n') eol++;
        usize p = at;
        do {
            usize q = p, space = 0;
            u32 col = 0;
            while (q < eol) {
                u32 cp;
                bool valid;
                u32 n = utf8_decode((const u8 *)text.ptr + q, eol - q, &cp, &valid);
                u32 w = cell_width(cp);
                if (col + w > cols && q > p) break;
                if (cp == ' ') space = q + 1;
                col += w;
                q += MAX(n, 1);
            }
            if (q < eol && space > p) q = space;
            Row row = {.text = str_sub(text, p, q),
                       .kind = kind,
                       .status = status,
                       .first = first,
                       .note = note,
                       .offset = (u32)p};
            array_push(&a->rows, row);
            first = false;
            p = q;
        } while (p < eol);
        at = eol + 1;
    } while (at <= text.len && text.len);
}

static Str hint_text(const Agent *a, Arena *arena, int *which) {
    const char *why = agent_unusable(a);
    if (why) {
        *which = 1;
        return str_fmt(arena,
                       "%s.\n\nKeys are never written in the settings. With the 1Password "
                       "CLI:\n\nop run --env-file=.env.tpl -- wye .\n\nwhere .env.tpl holds a "
                       "reference such as\n%s=op://Company/Anthropic/api-key\n\nSee "
                       "documentation/ai-agent.md.",
                       why, a->config.api_key_env);
    }
    *which = a->chosen >= 0 ? 2 : 3;
    if (a->chosen >= 0)
        return S("Ask the agent for something. It is a program of its own: what it reads of the "
                 "project, and where it sends it, is up to it. What it writes becomes proposed "
                 "changes to review.");
    HttpUrl url = {0};
    http_parse_url(str_from_cstr(a->config.base_url), &url);
    return str_fmt(arena,
                   "Ask about this project, or for a change to it.\n\nThe agent lists, reads and "
                   "searches the project's files (not the ignored ones); what it reads is sent "
                   "to %s. It runs no commands. Its edits are proposals: review them, then save.",
                   url.host[0] ? url.host : "the provider");
}

// Where pasted pictures are kept: beside the project's threads, or in the data
// folder when there is no project. image_path looks there for their names.
Str agent_pasted_dir(App *app, Arena *arena) {
    Agent *a = app->agent;
    return a->threads_dir ? str_fmt(arena, "%s/images", a->threads_dir)
                          : str_fmt(arena, "%.*s/images", STR_ARG(config_data_dir(arena)));
}

// The file of an image a message names, when it is one that can be shown:
// a path in the project or a whole one, never an address to fetch; or a
// picture that was pasted, by the name agent_paste_image gave it.
static const char *image_path(App *app, Arena *arena, Str src) {
    if (str_starts_with(src, S("file://"))) src = str_sub(src, 7, src.len);
    if (!src.len || str_find(src, S("://")) != STR_NPOS || str_starts_with(src, S("data:")))
        return NULL;
    char *path = src.ptr[0] == '/'
                     ? str_cstr(arena, src)
                     : str_cstr(arena, str_fmt(arena, "%s/%.*s", app->root, STR_ARG(src)));
    FileInfo info = os_file_info(path);
    if (!info.exists && thread_image_name_valid(src)) {
        path = str_cstr(arena, str_fmt(arena, "%.*s/%.*s", STR_ARG(agent_pasted_dir(app, arena)),
                                       STR_ARG(src)));
        info = os_file_info(path);
    }
    bool picture = preview_is_image(path) || str_ends_with(str_from_cstr(path), S(".svg"));
    return picture && info.exists && !info.is_dir ? path : NULL;
}

// The rows of a picture that is ready, as high as it is; false when it is not.
static bool image_rows(App *app, Str src, Row row, u32 cols, u32 *offset) {
    Agent *a = app->agent;
    const char *path = image_path(app, a->rows_arena, src);
    const Image *im = path ? image_get(app, path) : NULL;
    if (!im || im->state != IMAGE_READY || im->w <= 0 || im->h <= 0) return false;
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 w = MIN(roundf((f32)im->w / (f32)MAX(im->density, 1) * app->win->scale),
                (f32)cols * m.space_width);
    f32 h = w * (f32)im->h / (f32)im->w, most = IMAGE_ROWS * m.line_height;
    if (h > most) {
        w *= most / h;
        h = most;
    }
    u32 count = (u32)MAX(ceilf(h / MAX(m.line_height, 1)), 1);
    row.text = S("");
    row.runs = NULL;
    row.run_count = 0;
    row.image = path;
    row.image_w = roundf(w);
    row.image_h = roundf(h);
    for (u32 k = 0; k < count; k++) {
        row.image_row = k;
        row.offset = (*offset)++;
        array_push(&a->rows, row);
        row.first = false;
    }
    return true;
}

// Whether a line of a diff was added or removed: its first character, the
// line being the one of the code that holds byte `at`.
static i8 diff_mark(Str code, u32 at) {
    usize start = MIN((usize)at, code.len);
    while (start > 0 && code.ptr[start - 1] != '\n') start--;
    char c = start < code.len ? code.ptr[start] : 0;
    return c == '+' ? 1 : c == '-' ? -1 : 0;
}

// The rows of a text read as Markdown, after those already laid out of the same
// note: `row` carries what they share and whether the next is the note's first,
// `offset` where they begin in what the note's rows show.
static void rich_rows(App *app, Str text, u32 cols, Row *template, u32 *offset_io) {
    Agent *a = app->agent;
    Arena *arena = a->rows_arena;
    MdCells c = {0};
    markdown_cells(arena, text, cols, &c);
    u8 **styles = arena_alloc_n(arena, u8 *, MAX(c.codes.len, 1));
    for (usize k = 0; k < c.codes.len; k++) {
        Str code = c.codes.items[k].text;
        styles[k] = arena_push_zero(arena, code.len + 1, 1);
        markdown_code_styles(app, c.codes.items[k].language, code, styles[k]);
    }
    u32 offset = *offset_io;
    Row row = *template;
    for (usize i = 0; i < c.rows.len; i++) {
        const MdCellRow *r = &c.rows.items[i];
        row.md_kind = r->kind;
        row.join = r->join;
        if (r->kind == MDC_IMAGE && r->join == MDC_NEW_LINE &&
            image_rows(app, r->src, row, cols, &offset)) {
            // The picture stands for its description, however many rows that took.
            while (i + 1 < c.rows.len && c.rows.items[i + 1].kind == MDC_IMAGE &&
                   c.rows.items[i + 1].join != MDC_NEW_LINE)
                i++;
            row.first = false;
            continue;
        }
        row.text = r->text;
        row.offset = offset;
        row.pad = r->pad;
        row.runs = r->runs;
        row.run_count = r->run_count;
        row.styles = r->kind == MDC_CODE ? styles[r->code] + r->code_at : NULL;
        row.code = r->kind == MDC_CODE ? c.codes.items[r->code].text : (Str){0};
        row.diff = r->kind == MDC_CODE && str_eq(c.codes.items[r->code].language, S("diff"))
                       ? diff_mark(c.codes.items[r->code].text, r->code_at)
                       : 0;
        array_push(&a->rows, row);
        row.first = false;
        offset += (u32)r->text.len + 1;
    }
    // An answer that has no text yet is still a place in the conversation.
    if (row.first) {
        row.text = S("");
        row.offset = offset++;
        array_push(&a->rows, row);
        row.first = false;
    }
    template->first = row.first;
    *offset_io = offset;
    markdown_cells_free(&c);
}

// The file an attachment's name is of, as a whole path, when it is one on disk; NULL for
// a name that is no file ("now", a thread, an address).
static const char *attached_file(App *app, Arena *arena, Str name) {
    if (!name.len || str_find(name, S("://")) != STR_NPOS || (name.ptr[0] != '/' && !app->root))
        return NULL;
    const char *path = name.ptr[0] == '/'
                           ? str_cstr(arena, name)
                           : str_cstr(arena, str_fmt(arena, "%s/%.*s", app->root, STR_ARG(name)));
    FileInfo info = os_file_info(path);
    return info.exists && !info.is_dir ? path : NULL;
}

// "a.c:12-30", the name of lines attached: the file's name and the lines. False for any other.
static bool lines_name(Str name, Str *file, u32 *first, u32 *last) {
    usize colon = name.len;
    while (colon > 0 && name.ptr[colon - 1] != ':') colon--;
    if (colon < 2) return false;
    u32 n[2] = {0, 0}, k = 0;
    bool digits = false;
    for (usize i = colon; i < name.len; i++) {
        char c = name.ptr[i];
        if (c >= '0' && c <= '9' && n[k] < 100000000) {
            n[k] = n[k] * 10 + (u32)(c - '0');
            digits = true;
        } else if (c == '-' && k == 0 && digits) {
            k = 1;
            digits = false;
        } else {
            return false;
        }
    }
    if (k != 1 || !digits || !n[0] || n[1] < n[0]) return false;
    *file = str_sub(name, 0, colon - 1);
    *first = n[0];
    *last = n[1];
    return true;
}

// The card of a file that went with a message without a picture: its rows, CARD_ROWS of
// them; false when the name is of no file on disk.
static bool card_rows(App *app, Str name, Row row, u32 *offset) {
    Agent *a = app->agent;
    Arena *arena = a->rows_arena;
    Str file = name;
    if (str_ends_with(file, S(" (by path)"))) file = str_sub(file, 0, file.len - 10);
    FileCard *card = arena_alloc_n(arena, FileCard, 1);
    *card = (FileCard){.path = attached_file(app, arena, file)};
    if (!card->path && lines_name(file, &file, &card->first, &card->last))
        card->path = attached_file(app, arena, file);
    if (!card->path) return false;
    const char *slash = strrchr(card->path, '/');
    card->name = str_from_cstr(slash ? slash + 1 : card->path);
    if (card->first) {
        card->detail = card->first == card->last
                           ? str_fmt(arena, "line %u", card->first)
                           : str_fmt(arena, "lines %u to %u", card->first, card->last);
    } else {
        u64 bytes = os_file_info(card->path).size;
        Str size = bytes < KB(1)   ? str_fmt(arena, "%llu bytes", (unsigned long long)bytes)
                   : bytes < MB(1) ? str_fmt(arena, "%llu KB", (unsigned long long)(bytes / 1024))
                                   : str_fmt(arena, "%.1f MB", (double)bytes / (double)MB(1));
        const char *dot = strrchr(card->name.ptr, '.');
        Str kind = dot && dot != card->name.ptr ? str_from_cstr(dot + 1) : S("");
        char *upper = str_cstr(arena, kind);
        for (char *c = upper; *c; c++)
            if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 'a' + 'A');
        card->detail = kind.len ? str_fmt(arena, "%s \xc2\xb7 %.*s", upper, STR_ARG(size)) : size;
    }
    row.text = S("");
    row.runs = NULL;
    row.run_count = 0;
    row.card = card;
    for (u32 k = 0; k < CARD_ROWS; k++) {
        row.card_row = k;
        row.offset = (*offset)++;
        array_push(&a->rows, row);
        row.first = false;
    }
    return true;
}

// What a message of the person's carried, under it. agent_send() ends what the agent_transcript
// shows of a message with the names of what was attached, as "[a.png, notes.txt]": each of them
// that is an image on disk is drawn, each other file on disk is a card with its icon, name
// and size; the rest stay names only, their text having gone with the message.
static void attached_rows(App *app, Str text, u32 cols, Row *template, u32 *offset) {
    usize start = text.len;
    while (start > 0 && text.ptr[start - 1] != '\n') start--;
    Str line = str_sub(text, start, text.len);
    if (line.len < 3 || line.ptr[0] != '[' || line.ptr[line.len - 1] != ']') return;
    line = str_sub(line, 1, line.len - 1);
    while (line.len) {
        usize comma = str_find(line, S(", "));
        Str name = comma == STR_NPOS ? line : str_sub(line, 0, comma);
        line = comma == STR_NPOS ? S("") : str_sub(line, comma + 2, line.len);
        if (image_rows(app, name, *template, cols, offset) ||
            card_rows(app, name, *template, offset))
            template->first = false;
    }
}

// --- when -----------------------------------------------------------------------------------

static void local_time(i64 ms, struct tm *out) {
    time_t s = (time_t)(ms / 1000);
    if (!localtime_r(&s, out)) *out = (struct tm){.tm_mday = 1, .tm_year = 70};
}

// A local day, as a number that grows by one each day.
static i64 local_day(i64 ms) {
    struct tm tm;
    local_time(ms, &tm);
    return (i64)(tm.tm_year + 1900) * 400 + tm.tm_yday;
}

// "14:32", or "14:32:05".
void agent_clock_text(i64 ms, bool seconds, char *out, usize cap) {
    struct tm tm;
    local_time(ms, &tm);
    if (seconds)
        snprintf(out, cap, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    else
        snprintf(out, cap, "%02d:%02d", tm.tm_hour, tm.tm_min);
}

// "Wednesday 16 December 2026, 14:32:05": what a mark says under the pointer.
void agent_full_time(i64 ms, char *out, usize cap) {
    struct tm tm, epoch = {.tm_year = -1900};
    local_time(ms, &tm);
    char day[64], clock[16];
    // Against a today that is no day, when_day names the day in full, with its year.
    when_day(&tm, &epoch, day, sizeof day);
    agent_clock_text(ms, true, clock, sizeof clock);
    snprintf(out, cap, "%s, %s", day, clock);
}

// What the end of the turn begun by the person's message at `user` says: "14:33 · 41 s".
static bool turn_text(const Transcript *t, usize user, char *out, usize cap, i64 *start, i64 *end) {
    if (!transcript_turn(t, user, start, end)) return false;
    char clock[16], length[32];
    agent_clock_text(*end, false, clock, sizeof clock);
    when_length(*end - *start, length, sizeof length);
    snprintf(out, cap, "%s \xc2\xb7 %s", clock, length);
    return true;
}

// The mark at the end of the turn begun at note `user`, if it has a time.
static void turn_row(Agent *a, const Transcript *t, usize user) {
    char text[64];
    i64 start, end;
    if (!turn_text(t, user, text, sizeof text, &start, &end)) return;
    Row row = {.text = str_dup(a->rows_arena, str_from_cstr(text)),
               .kind = ROW_TURN,
               .first = true,
               .note = NO_NOTE,
               .when = end,
               .since = start};
    array_push(&a->rows, row);
}

static u64 note_hash(const Note *n) {
    Str text = {(const char *)n->text.items, n->text.len};
    Str detail = {(const char *)n->detail.items, n->detail.len};
    return str_hash(text) * 31 + str_hash(detail);
}

void agent_layout_rows(App *app, u32 cols) {
    Agent *a = app->agent;
    const Transcript *t = agent_transcript(a);
    bool is_busy = agent_busy(a), empty = !t || !t->notes.len;
    int hint = 0;
    ArenaMark scratch = scratch_begin(NULL);
    static char hint_buf[1200];
    Str hint_str = S("");
    if (empty) {
        hint_str = hint_text(a, scratch.arena, &hint);
        snprintf(hint_buf, sizeof hint_buf, "%.*s", STR_ARG(hint_str));
    }
    scratch_end(scratch);
    u64 proposals = a->meta.review[0] ? review_agent_revision(app) : 0;
    u64 plan = a->meta.plan_revision * 2 + agent_plan_open_now(app, is_busy);
    i64 today = local_day(os_wall_ms());
    bool same = a->rows_arena && t == a->rows_of && cols == a->rows_cols && hint == a->rows_hint &&
                app->image_revision == a->rows_images && proposals == a->rows_proposals &&
                today == a->rows_day && plan == a->rows_plan;
    if (same && (!t || t->revision == a->rows_revision) && is_busy == a->rows_busy && a->rows.len)
        return;
    a->rows_of = t;
    a->rows_revision = t ? t->revision : 0;
    a->rows_cols = cols;
    a->rows_hint = hint;
    a->rows_busy = is_busy;
    a->rows_images = app->image_revision;
    a->rows_proposals = proposals;
    a->rows_plan = plan;
    a->rows_day = today;
    if (!a->rows_arena) a->rows_arena = arena_new(0);
    if (!same) {
        array_clear(&a->rows);
        array_clear(&a->laid);
        arena_clear(a->rows_arena);
        a->note_rows = 0;
    }
    // An answer arrives a few words at a time: the notes before the first one
    // that changed keep their rows.
    usize keep = 0;
    for (; t && keep < a->laid.len && keep < t->notes.len; keep++) {
        const Note *n = &t->notes.items[keep];
        const Laid *l = &a->laid.items[keep];
        if (l->text != n->text.items || l->kind != n->kind || l->status != n->status ||
            l->hash != note_hash(n))
            break;
    }
    if (keep < a->laid.len) {
        a->rows.len = a->laid.items[keep].rows;
        arena_reset_to(a->laid.items[keep].mark);
        a->laid.len = keep;
    } else {
        a->rows.len = MIN(a->rows.len, a->note_rows);
    }
    if (empty && !a->rows.len) wrap(a, str_from_cstr(hint_buf), cols, ROW_HINT, 0, NO_NOTE);
    // The latest moment of the notes before, and the person's last message: the marks of time
    // are between notes.
    i64 last_time = 0;
    usize last_user = NO_NOTE;
    for (usize i = 0; t && i < keep; i++) {
        const Note *n = &t->notes.items[i];
        last_time = MAX(last_time, MAX(n->at, n->until));
        if (n->kind == NOTE_USER) last_user = i;
    }
    for (usize i = keep; t && i < t->notes.len; i++) {
        const Note *n = &t->notes.items[i];
        bool tool = n->kind == NOTE_TOOL, user = n->kind == NOTE_USER;
        Str text = {(const char *)n->text.items, n->text.len};
        Laid laid = {n->text.items, note_hash(n), (u8)n->kind,
                     (u8)n->status, a->rows.len,  arena_mark(a->rows_arena)};
        array_push(&a->laid, laid);
        // Calls follow each other closely; everything else gets some air, and
        // the person's messages more: each one starts a turn, and its frame
        // needs a blank row above to stand in.
        Row blank = {.blank = true, .note = NO_NOTE};
        // The turn before a message of the person's ends under its last note.
        if (user && last_user != NO_NOTE) turn_row(a, t, last_user);
        if (i && !(tool && t->notes.items[i - 1].kind == NOTE_TOOL)) array_push(&a->rows, blank);
        // The day above the first note of each, and a long silence as a break of its own.
        if (n->at > 0) {
            char when[96] = "";
            if (!last_time || local_day(last_time) != local_day(n->at)) {
                struct tm day, now;
                local_time(n->at, &day);
                local_time(os_wall_ms(), &now);
                when_day(&day, &now, when, sizeof when);
            } else if (n->at - last_time >= PAUSE_MS) {
                when_length(n->at - last_time, when, sizeof when);
                snprintf(when + strlen(when), sizeof when - strlen(when), " later");
            }
            if (when[0]) {
                Row mark = {.text = str_dup(a->rows_arena, str_from_cstr(when)),
                            .kind = ROW_DAY,
                            .first = true,
                            .note = NO_NOTE,
                            .when = n->at,
                            .since = last_time};
                array_push(&a->rows, mark);
                array_push(&a->rows, blank);
            }
        }
        last_time = MAX(last_time, MAX(n->at, n->until));
        if (user) last_user = i;
        if (user) array_push(&a->rows, blank);
        if (note_is_change(n)) {
            usize from = a->rows.len;
            wrap(a, text, cols, NOTE_INFO, 0, (u32)i);
            for (usize k = from; k < a->rows.len; k++) a->rows.items[k].change = true;
            continue;
        }
        u32 width = tool && cols > 6 ? cols - 3 : user && cols > 10 ? cols - 2 : cols;
        // Everything is read as Markdown, the person's messages too; under a
        // call, what it produced and the changes it made.
        Row row = {.kind = (u8)n->kind,
                   .status = (u8)n->status,
                   .first = true,
                   .note = (u32)i,
                   .rich = true};
        u32 offset = 0;
        // In a thread about a review, the comments the agent proposes become cards.
        if (n->kind == NOTE_ASSISTANT && a->meta.review[0])
            text = review_agent_markdown(app, a->meta.id, (u32)i, text,
                                         is_busy && i + 1 == t->notes.len, a->rows_arena);
        rich_rows(app, text, width, &row, &offset);
        if (user) attached_rows(app, text, width, &row, &offset);
        // The video of a browser's session, as a card while its file is there.
        if (n->kind == NOTE_INFO && str_starts_with(text, S(RECORDED_LINE)) &&
            card_rows(app, str_sub(text, sizeof RECORDED_LINE - 1, text.len), row, &offset))
            row.first = false;
        if (tool && n->detail.len)
            rich_rows(app, (Str){(const char *)n->detail.items, n->detail.len}, width, &row,
                      &offset);
        // The plan the call wrote, as a card the person comments on.
        if (tool && n->id[0] && a->meta.plan.text && !strcmp(n->id, a->meta.plan.call))
            rich_rows(app,
                      agent_plan_card(&a->meta.plan, a->rows_arena,
                                      agent_plan_open_now(app, is_busy),
                                      agent_delegation_offered(app, &a->meta)),
                      width, &row, &offset);
    }
    a->note_rows = a->rows.len;
    if (!is_busy && t && last_user != NO_NOTE) turn_row(a, t, last_user);
    if (is_busy) {
        Row blank = {.blank = true, .note = NO_NOTE};
        array_push(&a->rows, blank);
        wrap(a, S("Working..."), cols, ROW_BUSY, 0, NO_NOTE);
    }
}

// The row of the agent's note under (x, y) that says when the note began: its first. -1 when
// the pointer is on none, on a message of the person's (its time is above its frame) or on a
// note without a time.
i32 agent_timed_row_at(Agent *a, f32 x, f32 y) {
    if (!rect_contains(a->list, x, y) || a->row_h <= 0) return -1;
    f64 at = floor(((f64)y - a->list.y + floor(a->scroll)) / a->row_h);
    if (at < 0 || at >= (f64)a->rows.len) return -1;
    usize i = (usize)at;
    const Transcript *t = agent_transcript(a);
    u32 note = a->rows.items[i].note;
    if (!t || note == NO_NOTE || note >= t->notes.len || a->rows.items[i].blank) return -1;
    const Note *n = &t->notes.items[note];
    if (n->kind == NOTE_USER || note_is_change(n) || n->at <= 0) return -1;
    while (i > 0 && a->rows.items[i - 1].note == note && !a->rows.items[i - 1].blank) i--;
    return (i32)i;
}
