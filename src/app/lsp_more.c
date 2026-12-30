// What more the language servers offer, beyond assist.c: the other uses of the name at the
// cursor, code lenses above lines, the colors written in the text, links, folds and wider
// selections from the server where the language has no grammar, call and type hierarchies,
// formatting a selection or as one types, prepared renames, and the servers told when files change
// on disk or are renamed.
//
// Ranges a server sends are kept as anchors and asked for again once typing pauses; a reply
// for a text that has moved on since is dropped.
#include "app/app.h"

#include "base/utf8.h"
#include "language/language.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NO_EXTRA ((LspExtra){0})
#define HIGHLIGHT_REST_NS 150000000ull // the cursor rests this long before its uses are asked
#define EDIT_REST_NS 400000000ull      // and typing this long before lenses, links and folds
#define RENAME_WAIT_NS 1500000000ull   // a rename waits this long at most for the servers' edits
#define MAX_KEPT 4000                  // highlights, lenses or links kept for one document
#define MAX_CHANGED_PATHS 4096         // paths waiting for the servers, beyond which some are lost

typedef struct Lens {
    Anchor at;
    char *title; // empty until resolved
    u32 row;     // of `at`, for the text of `rows_edits`
    u32 index;   // in the reply kept in lens_arena
} Lens;

typedef struct DocColor {
    Anchor at;
    Color color;
    u32 offset; // of `at`, for the text of `color_edits`
} DocColor;

typedef struct Link {
    Anchor start, end;
    char *target; // a URI; NULL until resolved
    u32 index;
} Link;

struct LspMore {
    // The uses of the name at the cursor.
    Array(MarkRange) highlights;
    u64 highlight_request;
    u32 highlight_at;      // the cursor they were asked for
    usize highlight_edits; // and the text
    u64 highlight_due_ns;
    // Lenses, links and folds: asked again when the text has rested.
    usize asked_edits;
    u64 due_ns;
    u64 lens_request, link_request, fold_request;
    Array(Lens) lenses;
    Array(u32) lens_lines; // the lines that have a lens with a title, for rows_edits
    Arena *lens_arena;     // the reply the lenses came in, for resolve and their commands
    LspLens *lens_raw;
    u32 lens_raw_count;
    usize rows_edits;
    u64 resolve_request;
    char row_text[400]; // what lspx_lens returned last
    // The colors written in the text, in its order.
    Array(DocColor) colors;
    u64 color_request;
    usize color_version; // counts the answers
    usize color_edits;
    Array(Link) links;
    Arena *link_arena;
    LspLink *link_raw;
    // Folds of the server, valid for the text of fold_edits.
    LspFold *folds;
    u32 fold_count;
    usize fold_edits;
    // A selection asked to grow or shrink: where the cursor was, to see it did not move.
    u64 select_request;
    bool select_smaller;
    SelRange select_from;
};

// A value of a reply, copied into memory that outlives it.
static const JsonValue *copy_json(Arena *arena, const JsonValue *v) {
    if (!v) return NULL;
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_write_value(&w, v);
    const JsonValue *out =
        json_parse(arena, str_dup(arena, (Str){(const char *)b.items, b.len}), NULL);
    array_free(&b);
    return out;
}

static LspMore *more_of(OpenDoc *od) {
    if (!od->more) {
        od->more = calloc(1, sizeof *od->more);
        ASSERT(od->more);
        od->more->asked_edits = (usize)-1; // nothing asked yet
    }
    return od->more;
}

static void free_lenses(LspMore *m) {
    for (usize i = 0; i < m->lenses.len; i++) free(m->lenses.items[i].title);
    array_clear(&m->lenses);
    array_clear(&m->lens_lines);
    if (m->lens_arena) arena_free(m->lens_arena);
    m->lens_arena = NULL;
    m->lens_raw = NULL;
    m->lens_raw_count = 0;
}

static void free_links(LspMore *m) {
    for (usize i = 0; i < m->links.len; i++) free(m->links.items[i].target);
    array_clear(&m->links);
    if (m->link_arena) arena_free(m->link_arena);
    m->link_arena = NULL;
    m->link_raw = NULL;
}

void lspx_doc_free(OpenDoc *od) {
    LspMore *m = od->more;
    if (!m) return;
    free_lenses(m);
    free_links(m);
    array_free(&m->highlights);
    array_free(&m->lenses);
    array_free(&m->lens_lines);
    array_free(&m->colors);
    array_free(&m->links);
    free(m->folds);
    free(m);
    od->more = NULL;
}

// The bytes [start, end) of a rope.
static Str text_of(const Rope *rope, u32 start, u32 end, Arena *arena) {
    end = MIN(end, rope_len(rope));
    start = MIN(start, end);
    char *bytes = arena_push(arena, end - start + 1, 1);
    rope_read(rope, start, end, bytes);
    return (Str){bytes, end - start};
}

// The document a reply is about, if it is still open with that server.
static OpenDoc *doc_of_reply(App *app, const LspReply *reply) {
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i]->lsp == lsp_doc_primary(reply->doc)) return app->docs.items[i];
    return NULL;
}

static u32 head_of(const Tab *t) {
    return sel_head(editor_primary(t->ed));
}

// FormattingOptions for a document, as the settings and its language have them.
static Str formatting_options(App *app, OpenDoc *od, Arena *arena) {
    const Language *lang = od->syntax ? syntax_language(od->syntax) : NULL;
    LanguageSettings ls = lang ? language_settings(lang) : (LanguageSettings){.use_tabs = -1};
    bool tabs = ls.use_tabs >= 0 ? ls.use_tabs != 0 : app->settings.use_tabs;
    return str_fmt(arena, "{\"tabSize\":%u,\"insertSpaces\":%s}",
                   ls.indent_width ? ls.indent_width : app->settings.indent_width,
                   tabs ? "false" : "true");
}

// Edits of a reply made to the text, when the text is still the one they were computed for.
static bool apply_text_edits(App *app, OpenDoc *od, LspReply *reply, const char *what) {
    if (reply->error.len) {
        app_set_status(app, "%s: %.*s", what, (int)MIN(reply->error.len, 200), reply->error.ptr);
        return false;
    }
    if (!reply->doc_unchanged) return false; // typing goes on: the next trigger asks again
    if (!reply->result) return true;
    ArenaMark scratch = scratch_begin(NULL);
    LspTextEdit *edits;
    Replacement *r;
    u32 n;
    bool ok =
        lsp_parse_text_edits(reply->result, lsp_doc_utf8(reply->doc), scratch.arena, &edits, &n) &&
        lsp_resolve_edits(buf_text(od->doc->buf), edits, n, scratch.arena, &r);
    if (!ok)
        app_set_status(app, "%s: the language server sent an invalid edit", what);
    else if (n)
        app_edit_doc(app, od, r, n);
    scratch_end(scratch);
    return ok;
}

// --- the uses of the name at the cursor ------------------------------------------------

const MarkRange *lspx_highlights(const OpenDoc *od, u32 *count) {
    const LspMore *m = od ? od->more : NULL;
    *count =
        m && m->highlight_edits == buf_text_edit_count(od->doc->buf) ? (u32)m->highlights.len : 0;
    return *count ? m->highlights.items : NULL;
}

static void on_highlights(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    App *app = user;
    OpenDoc *od = doc_of_reply(app, reply);
    if (!od || !od->more) return;
    LspMore *m = od->more;
    m->highlight_request = 0;
    array_clear(&m->highlights);
    if (reply->error.len || !reply->doc_unchanged) return;
    ArenaMark scratch = scratch_begin(NULL);
    LspRange *r;
    u32 n = MIN(lsp_parse_highlights(reply, scratch.arena, &r), MAX_KEPT);
    // A name used once has nothing to point out.
    for (u32 i = 0; n > 1 && i < n; i++) {
        MarkRange mr = {snapshot_anchor_at(&reply->at, r[i].start, BIAS_LEFT),
                        snapshot_anchor_at(&reply->at, r[i].end, BIAS_RIGHT)};
        array_push(&m->highlights, mr);
    }
    m->highlight_edits = buf_text_edit_count(od->doc->buf);
    scratch_end(scratch);
    app->dirty = true;
}

static void highlight_tick(App *app, Tab *t) {
    OpenDoc *od = t->od;
    LspMore *m = more_of(od);
    u32 head = head_of(t);
    usize edits = buf_text_edit_count(od->doc->buf);
    // Where the cursor goes, what was pointed out goes too.
    if (head != m->highlight_at || edits != m->highlight_edits) {
        if (m->highlights.len) app->dirty = true;
        array_clear(&m->highlights);
        lsp_cancel(od->lsp, m->highlight_request);
        m->highlight_request = 0;
        m->highlight_at = head;
        m->highlight_edits = edits;
        m->highlight_due_ns = app->now_ns + HIGHLIGHT_REST_NS;
        return;
    }
    if (!m->highlight_due_ns || app->now_ns < m->highlight_due_ns) return;
    m->highlight_due_ns = 0;
    // Only on a name: not in the middle of blanks or punctuation.
    char here[2] = {0, 0};
    const Rope *rope = buf_text(od->doc->buf);
    if (head < rope_len(rope)) rope_read(rope, head, head + 1, &here[0]);
    if (head > 0) rope_read(rope, head - 1, head, &here[1]);
    bool word = false;
    for (int i = 0; i < 2; i++) {
        u8 c = (u8)here[i];
        word |= c == '_' || c >= 0x80 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9');
    }
    if (word)
        m->highlight_request = lsp_request_at(od->lsp, "textDocument/documentHighlight", head,
                                              NO_EXTRA, on_highlights, app, 0);
}

// --- code lenses -------------------------------------------------------------------------

// A lens has something to show once it has a title; one a server could not resolve has a
// blank one.
static bool shows(const Lens *l) {
    return l->title[0] && l->title[0] != ' ';
}

static int compare_rows(const void *a, const void *b) {
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return (x > y) - (x < y);
}

static void lens_rows(OpenDoc *od) {
    LspMore *m = od->more;
    usize edits = buf_text_edit_count(od->doc->buf);
    if (m->rows_edits == edits) return;
    m->rows_edits = edits;
    const Buffer *buf = od->doc->buf;
    array_clear(&m->lens_lines);
    for (usize i = 0; i < m->lenses.len; i++) {
        Lens *l = &m->lenses.items[i];
        l->row = rope_offset_to_point(buf_text(buf), buf_anchor_offset(buf, l->at)).row;
        if (shows(l)) array_push(&m->lens_lines, l->row);
    }
    // In the order of the text, each line once.
    qsort(m->lens_lines.items, m->lens_lines.len, sizeof(u32), compare_rows);
    usize kept = 0;
    for (usize i = 0; i < m->lens_lines.len; i++)
        if (!kept || m->lens_lines.items[kept - 1] != m->lens_lines.items[i])
            m->lens_lines.items[kept++] = m->lens_lines.items[i];
    m->lens_lines.len = kept;
}

const u32 *lspx_lens_lines(const OpenDoc *od, u32 *count) {
    LspMore *m = od ? od->more : NULL;
    *count = 0;
    if (!m || !m->lenses.len) return NULL;
    lens_rows((OpenDoc *)od);
    *count = (u32)m->lens_lines.len;
    return m->lens_lines.items;
}

const char *lspx_lens(const OpenDoc *od, u32 row) {
    LspMore *m = od ? od->more : NULL;
    if (!m || !m->lenses.len) return NULL;
    lens_rows((OpenDoc *)od);
    usize len = 0;
    m->row_text[0] = 0;
    for (usize i = 0; i < m->lenses.len; i++) {
        const Lens *l = &m->lenses.items[i];
        if (l->row != row || !shows(l)) continue;
        int k = snprintf(m->row_text + len, sizeof m->row_text - len, "%s%s", len ? " | " : "",
                         l->title);
        if (k < 0 || (usize)k >= sizeof m->row_text - len) break;
        len += (usize)k;
    }
    while (len && !utf8_valid((Str){m->row_text, len})) m->row_text[--len] = 0;
    return len ? m->row_text : NULL;
}

static void set_title(Lens *l, Str title) {
    free(l->title);
    l->title = strndup(title.ptr, MIN(title.len, 200));
    ASSERT(l->title);
}

static void resolve_next(App *app, OpenDoc *od);

static void on_resolved(void *user, u64 index, LspReply *reply) {
    App *app = user;
    OpenDoc *od = doc_of_reply(app, reply);
    if (!od || !od->more) return;
    LspMore *m = od->more;
    m->resolve_request = 0;
    if (index >= m->lenses.len || index >= m->lens_raw_count) return;
    Lens *l = &m->lenses.items[index];
    Str title = json_str(json_path(reply->result, "command.title"), S(""));
    // Resolved or not, it is not asked about again: a server that cannot does not loop.
    set_title(l, title.len && str_find_char(title, '\n') == STR_NPOS ? title : S(" "));
    if (title.len) {
        // Its command, for code-lens to run.
        LspLens *raw = &m->lens_raw[l->index];
        raw->title = str_dup(m->lens_arena, title);
        raw->command =
            str_dup(m->lens_arena, json_str(json_path(reply->result, "command.command"), S("")));
        raw->arguments = copy_json(m->lens_arena, json_path(reply->result, "command.arguments"));
    }
    m->rows_edits = (usize)-1; // its line may now have something to show
    app->dirty = true;
    resolve_next(app, od);
}

// Lenses come without their title from some servers: one is resolved at a time.
static void resolve_next(App *app, OpenDoc *od) {
    LspMore *m = od->more;
    if (m->resolve_request || !lsp_doc_can(od->lsp, "codeLensProvider.resolveProvider")) return;
    for (usize i = 0; i < m->lenses.len; i++) {
        if (m->lenses.items[i].title[0]) continue;
        m->resolve_request =
            lsp_request_value(od->lsp, "codeLens/resolve",
                              m->lens_raw[m->lenses.items[i].index].raw, on_resolved, app, i);
        if (!m->resolve_request) set_title(&m->lenses.items[i], S(" "));
        return;
    }
}

static void on_lenses(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    App *app = user;
    OpenDoc *od = doc_of_reply(app, reply);
    if (!od || !od->more) return;
    LspMore *m = od->more;
    m->lens_request = 0;
    if (reply->error.len || !reply->doc_unchanged) return;
    lsp_cancel(od->lsp, m->resolve_request);
    m->resolve_request = 0;
    free_lenses(m);
    m->lens_arena = arena_new(0);
    LspLens *raw;
    u32 n = MIN(lsp_parse_lenses(reply, m->lens_arena, &raw), MAX_KEPT);
    // What points into the reply is copied: the reply goes once this returns.
    for (u32 i = 0; i < n; i++) {
        raw[i].raw = copy_json(m->lens_arena, raw[i].raw);
        raw[i].arguments = copy_json(m->lens_arena, raw[i].arguments);
        raw[i].title = str_dup(m->lens_arena, raw[i].title);
        raw[i].command = str_dup(m->lens_arena, raw[i].command);
        Lens l = {.at = snapshot_anchor_at(&reply->at, raw[i].offset, BIAS_RIGHT), .index = i};
        set_title(&l, raw[i].title);
        array_push(&m->lenses, l);
    }
    m->lens_raw = raw;
    m->lens_raw_count = n;
    m->rows_edits = (usize)-1;
    app->dirty = true;
    resolve_next(app, od);
}

static void ignore_reply(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    if (reply->error.len)
        app_set_status(user, "language server: %.*s", (int)MIN(reply->error.len, 200),
                       reply->error.ptr);
}

// Runs a lens's command on the server; commands of another editor are not Wye's to run.
static bool run_lens(App *app, OpenDoc *od, const LspLens *l) {
    if (!l->command.len) return false;
    if (!lsp_doc_can(od->lsp, "executeCommandProvider")) {
        app_set_status(app, "\"%.*s\" is a command for the editor the server was written for",
                       (int)MIN(l->command.len, 100), l->command.ptr);
        return false;
    }
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "command");
    json_write_str(&w, l->command);
    if (l->arguments) {
        json_key(&w, "arguments");
        json_write_value(&w, l->arguments);
    }
    json_end_object(&w);
    JsonValue *params = json_parse(
        scratch.arena, str_dup(scratch.arena, (Str){(const char *)b.items, b.len}), NULL);
    array_free(&b);
    bool sent = params && lsp_request_value(od->lsp, "workspace/executeCommand", params,
                                            ignore_reply, app, 0);
    if (sent) app_set_status(app, "%.*s", (int)MIN(l->title.len, 200), l->title.ptr);
    scratch_end(scratch);
    return sent;
}

static void lens_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    OpenDoc *od = app->win->asked.lens_od;
    bool open = false;
    for (usize i = 0; i < app->docs.len; i++) open |= app->docs.items[i] == od;
    if (!open || !od->more || item->ref >= od->more->lens_raw_count) return;
    run_lens(app, od, &od->more->lens_raw[item->ref]);
}

// The lenses of a line, to choose one from.
static void pick_lens(App *app, OpenDoc *od, u32 row) {
    LspMore *m = od->more;
    if (m) lens_rows(od);
    picker_open_list(app, "Code lens", lens_answer);
    array_clear(&app->win->picker.all); // what an earlier list left
    for (usize i = 0; m && i < m->lenses.len; i++) {
        const Lens *l = &m->lenses.items[i];
        if (l->row != row || !shows(l)) continue;
        PickItem item = {.ref = l->index};
        snprintf(item.label, sizeof item.label, "%s", l->title);
        array_push(&app->win->picker.all, item);
    }
    if (!app->win->picker.all.len) {
        picker_close(app);
        app_set_status(app, "no code lens on this line");
        return;
    }
    app->win->asked.lens_od = od;
    app->win->picker.seen_edits = (usize)-1;
}

bool lspx_lens_click(App *app, Tab *t, f32 x, f32 y) {
    u32 line;
    LspMore *m = t->od->more;
    if (!m || !rect_contains(t->view.area, x, y) || !eview_lens_band_at(&t->view, y, &line))
        return false;
    lens_rows(t->od);
    const Lens *only = NULL;
    u32 count = 0;
    for (usize i = 0; i < m->lenses.len; i++) {
        const Lens *l = &m->lenses.items[i];
        if (l->row != line || !shows(l)) continue;
        only = l;
        count++;
    }
    // One lens is run, several are listed.
    if (count == 1 && only->index < m->lens_raw_count)
        run_lens(app, t->od, &m->lens_raw[only->index]);
    else
        pick_lens(app, t->od, line);
    return true;
}

// --- colors --------------------------------------------------------------------------------

static void on_colors(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    App *app = user;
    OpenDoc *od = doc_of_reply(app, reply);
    if (!od || !od->more) return;
    LspMore *m = od->more;
    m->color_request = 0;
    if (reply->error.len || !reply->doc_unchanged) return;
    ArenaMark scratch = scratch_begin(NULL);
    LspColor *colors;
    u32 n = MIN(lsp_parse_colors(reply, scratch.arena, &colors), MAX_KEPT);
    array_clear(&m->colors);
    for (u32 i = 0; i < n; i++) {
        DocColor c = {snapshot_anchor_at(&reply->at, colors[i].start, BIAS_RIGHT),
                      {colors[i].red, colors[i].green, colors[i].blue, colors[i].alpha},
                      colors[i].start};
        array_push(&m->colors, c);
    }
    m->color_edits = buf_text_edit_count(od->doc->buf);
    m->color_version++;
    app->dirty = true;
    scratch_end(scratch);
}

static void color_offsets(const OpenDoc *od) {
    LspMore *m = od->more;
    usize edits = buf_text_edit_count(od->doc->buf);
    if (m->color_edits == edits) return;
    m->color_edits = edits;
    for (usize i = 0; i < m->colors.len; i++)
        m->colors.items[i].offset = buf_anchor_offset(od->doc->buf, m->colors.items[i].at);
}

u32 lspx_colors(const OpenDoc *od, usize *version) {
    LspMore *m = od && !od->multi ? od->more : NULL;
    *version = m ? m->color_version : 0;
    return m ? (u32)m->colors.len : 0;
}

u32 lspx_color_offset(const OpenDoc *od, u32 index) {
    color_offsets(od);
    return od->more->colors.items[index].offset;
}

bool lspx_color_at(const OpenDoc *od, u32 offset, Color *out) {
    LspMore *m = od ? od->more : NULL;
    if (!m) return false;
    color_offsets(od);
    // Anchors keep the order of the text, so the offsets are in order.
    usize lo = 0, hi = m->colors.len;
    while (lo < hi) {
        usize mid = lo + (hi - lo) / 2;
        if (m->colors.items[mid].offset < offset)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == m->colors.len || m->colors.items[lo].offset != offset) return false;
    *out = m->colors.items[lo].color;
    return true;
}

// --- links ---------------------------------------------------------------------------------

static void on_links(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    App *app = user;
    OpenDoc *od = doc_of_reply(app, reply);
    if (!od || !od->more) return;
    LspMore *m = od->more;
    m->link_request = 0;
    if (reply->error.len || !reply->doc_unchanged) return;
    free_links(m);
    m->link_arena = arena_new(0);
    LspLink *links;
    u32 n = MIN(lsp_parse_links(reply, m->link_arena, &links), MAX_KEPT);
    for (u32 i = 0; i < n; i++) {
        links[i].raw = copy_json(m->link_arena, links[i].raw);
        Link l = {snapshot_anchor_at(&reply->at, links[i].start, BIAS_LEFT),
                  snapshot_anchor_at(&reply->at, links[i].end, BIAS_RIGHT),
                  links[i].target.len ? strndup(links[i].target.ptr, links[i].target.len) : NULL,
                  i};
        array_push(&m->links, l);
    }
    // Links without a target are resolved when opened.
    m->link_raw = links;
    app->dirty = true;
}

void lspx_open_target(App *app, Str target) {
    ArenaMark scratch = scratch_begin(NULL);
    Str path = lsp_uri_to_path(scratch.arena, target);
    if (path.len) {
        // file:///a/b.c#L12 opens the file at that line.
        usize hash = str_find_char(path, '#');
        u32 line = 0;
        if (hash != STR_NPOS) {
            Str frag = str_sub(path, hash + 1, path.len);
            if (frag.len && (frag.ptr[0] == 'L' || frag.ptr[0] == 'l'))
                frag = str_sub(frag, 1, frag.len);
            for (usize i = 0; i < frag.len && frag.ptr[i] >= '0' && frag.ptr[i] <= '9'; i++)
                line = line * 10 + (u32)(frag.ptr[i] - '0');
            path = str_sub(path, 0, hash);
        }
        assist_push_place(app);
        Tab *t = app_open_path(app, str_cstr(scratch.arena, path));
        if (t && line)
            editor_set_cursor(t->ed, rope_line_start(buf_text(t->od->doc->buf), line - 1));
        if (t) app->win->focus = FOCUS_EDITOR;
    } else if (str_starts_with(target, S("http://")) || str_starts_with(target, S("https://"))) {
        window_open_url(app->win->window, str_cstr(scratch.arena, target));
        app_set_status(app, "opened %.*s", (int)MIN(target.len, 200), target.ptr);
    } else {
        app_set_status(app, "cannot open %.*s", (int)MIN(target.len, 200), target.ptr);
    }
    scratch_end(scratch);
}

static void on_link_resolved(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    Str target = json_str(json_get(reply->result, "target"), S(""));
    if (target.len)
        lspx_open_target(user, target);
    else
        app_set_status(user, "the language server gave the link no target");
}

u32 lspx_link_count(const OpenDoc *od) {
    return od && od->more && !od->multi ? (u32)od->more->links.len : 0;
}

void lspx_link(const OpenDoc *od, u32 index, u32 *start, u32 *end) {
    const Link *l = &od->more->links.items[index];
    *start = buf_anchor_offset(od->doc->buf, l->start);
    *end = buf_anchor_offset(od->doc->buf, l->end);
}

bool lspx_open_link_at(App *app, Tab *t, u32 offset) {
    OpenDoc *od = t->od;
    LspMore *m = od->more;
    if (!m || od->multi) return false;
    const Buffer *buf = od->doc->buf;
    for (usize i = 0; i < m->links.len; i++) {
        const Link *l = &m->links.items[i];
        u32 s = buf_anchor_offset(buf, l->start), e = buf_anchor_offset(buf, l->end);
        if (offset < s || offset > e) continue;
        if (l->target) {
            lspx_open_target(app, str_from_cstr(l->target));
        } else if (!lsp_request_value(od->lsp, "documentLink/resolve", m->link_raw[l->index].raw,
                                      on_link_resolved, app, 0)) {
            app_set_status(app, "the language server is not ready");
        }
        return true;
    }
    return false;
}

// --- folds and selections from the server --------------------------------------------------

// The server's folds stand in where the language has no grammar.
static bool needs_server_ranges(const OpenDoc *od) {
    const Language *lang = od->syntax ? syntax_language(od->syntax) : od->language;
    return od->lsp && (!lang || !language_has_grammar(lang));
}

static void on_folds(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    App *app = user;
    OpenDoc *od = doc_of_reply(app, reply);
    if (!od || !od->more) return;
    LspMore *m = od->more;
    m->fold_request = 0;
    if (reply->error.len || !reply->doc_unchanged) return;
    ArenaMark scratch = scratch_begin(NULL);
    LspFold *f;
    u32 n = MIN(lsp_parse_folds(reply->result, scratch.arena, &f), MAX_KEPT);
    free(m->folds);
    m->folds = n ? malloc(n * sizeof *f) : NULL;
    if (n) memcpy(m->folds, f, n * sizeof *f);
    m->fold_count = n;
    m->fold_edits = buf_text_edit_count(od->doc->buf);
    scratch_end(scratch);
}

bool lspx_toggle_fold(App *app, Tab *t) {
    OpenDoc *od = t->od;
    LspMore *m = od->more;
    if (od->multi || !needs_server_ranges(od) || !m || !m->fold_count ||
        m->fold_edits != buf_text_edit_count(od->doc->buf))
        return false;
    DisplayMap *dm = editor_display(t->ed);
    const Rope *rope = buf_text(od->doc->buf);
    u32 row = rope_offset_to_point(rope, head_of(t)).row, last = rope_line_count(rope) - 1;
    if (dmap_is_fold_start(dm, row)) {
        dmap_unfold(dm, row);
        app->dirty = true;
        return true;
    }
    // The smallest range that starts on the line, else the smallest that holds it.
    i64 best = -1;
    for (int pass = 0; pass < 2 && best < 0; pass++)
        for (u32 i = 0; i < m->fold_count; i++) {
            LspFold f = m->folds[i];
            bool fits = pass == 0 ? f.start_row == row : f.start_row < row && row <= f.end_row;
            if (!fits || f.end_row > last) continue;
            if (best < 0 ||
                f.end_row - f.start_row < m->folds[best].end_row - m->folds[best].start_row)
                best = i;
        }
    if (best < 0) {
        app_set_status(app, "nothing to fold here");
        return true;
    }
    LspFold f = m->folds[best];
    dmap_fold(dm, f.start_row, f.end_row);
    editor_set_cursor(t->ed, rope_line_start(rope, f.start_row));
    app->dirty = true;
    return true;
}

static bool is_select_tab(App *app, Tab *t, void *user) {
    UNUSED(app), UNUSED(user);
    return t->od->more && t->od->more->select_request;
}

static void on_selection_ranges(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    App *app = user;
    OpenDoc *od = doc_of_reply(app, reply);
    if (!od || !od->more) return;
    LspMore *m = od->more;
    Tab *t = app_find_tab(app, false, is_select_tab, NULL);
    m->select_request = 0;
    if (!t || reply->error.len || !reply->doc_unchanged) return;
    SelRange now = editor_primary(t->ed);
    if (now.start != m->select_from.start || now.end != m->select_from.end) return;
    ArenaMark scratch = scratch_begin(NULL);
    LspRange *r;
    u32 n = lsp_parse_selection_ranges(reply, scratch.arena, &r);
    i64 pick = -1;
    for (u32 i = 0; i < n; i++) {
        bool holds = r[i].start <= now.start && r[i].end >= now.end;
        bool same = r[i].start == now.start && r[i].end == now.end;
        if (!m->select_smaller && holds && !same) {
            pick = i;
            break;
        }
        if (m->select_smaller && !holds && r[i].start >= now.start && r[i].end <= now.end)
            pick = i; // inside the selection: the widest of those
    }
    if (pick >= 0)
        editor_select(t->ed, r[pick].start, r[pick].end);
    else
        app_set_status(app, m->select_smaller ? "the selection is as small as it gets"
                                              : "the selection is as wide as it gets");
    scratch_end(scratch);
    app->dirty = true;
}

bool lspx_select(App *app, Tab *t, bool smaller) {
    OpenDoc *od = t->od;
    if (od->multi || !needs_server_ranges(od) || !lsp_doc_can(od->lsp, "selectionRangeProvider"))
        return false;
    LspMore *m = more_of(od);
    SelRange sel = editor_primary(t->ed);
    // Narrowing asks about the middle of the selection, where the smaller ranges are.
    u32 at = smaller ? sel.start + (sel.end - sel.start) / 2 : head_of(t);
    TextPoint p = rope_offset_to_point(buf_text(od->doc->buf), at);
    TextPointUtf16 q = rope_offset_to_point_utf16(buf_text(od->doc->buf), at);
    ArenaMark scratch = scratch_begin(NULL);
    Str positions = str_fmt(scratch.arena, "[{\"line\":%u,\"character\":%u}]", p.row,
                            lsp_doc_utf8(od->lsp) ? p.col : q.col);
    lsp_cancel(od->lsp, m->select_request);
    m->select_smaller = smaller;
    m->select_from = sel;
    m->select_request =
        lsp_request_doc(od->lsp, "textDocument/selectionRange", (LspExtra){"positions", positions},
                        on_selection_ranges, app, 0);
    scratch_end(scratch);
    return true;
}

// --- per document, once typing rests -------------------------------------------------------

static void doc_tick(App *app, OpenDoc *od) {
    if (!lsp_doc_ready(od->lsp) || od->multi || !od->views) return;
    LspMore *m = more_of(od);
    if (!app->settings.code_lens && m->lenses.len) {
        free_lenses(m);
        app->dirty = true;
    }
    usize edits = buf_text_edit_count(od->doc->buf);
    if (edits != m->asked_edits) {
        m->asked_edits = edits;
        m->due_ns = app->now_ns + (m->due_ns ? EDIT_REST_NS : 1);
        return;
    }
    if (!m->due_ns || app->now_ns < m->due_ns) return;
    m->due_ns = 0;
    if (app->settings.code_lens && lsp_doc_can(od->lsp, "codeLensProvider")) {
        lsp_cancel(od->lsp, m->lens_request);
        m->lens_request =
            lsp_request_doc(od->lsp, "textDocument/codeLens", NO_EXTRA, on_lenses, app, 0);
    }
    if (app->settings.color_swatches && lsp_doc_can(od->lsp, "colorProvider")) {
        lsp_cancel(od->lsp, m->color_request);
        m->color_request =
            lsp_request_doc(od->lsp, "textDocument/documentColor", NO_EXTRA, on_colors, app, 0);
    } else if (!app->settings.color_swatches && m->colors.len) {
        array_clear(&m->colors);
        m->color_version++;
        app->dirty = true;
    }
    if (lsp_doc_can(od->lsp, "documentLinkProvider")) {
        lsp_cancel(od->lsp, m->link_request);
        m->link_request =
            lsp_request_doc(od->lsp, "textDocument/documentLink", NO_EXTRA, on_links, app, 0);
    }
    if (needs_server_ranges(od) && lsp_doc_can(od->lsp, "foldingRangeProvider")) {
        lsp_cancel(od->lsp, m->fold_request);
        m->fold_request =
            lsp_request_doc(od->lsp, "textDocument/foldingRange", NO_EXTRA, on_folds, app, 0);
    }
}

static void drain_changed_paths(App *app) {
    pthread_mutex_lock(&app->watch_lock);
    usize n = app->changed_paths.len;
    char **paths = app->changed_paths.items;
    memset(&app->changed_paths, 0, sizeof app->changed_paths);
    pthread_mutex_unlock(&app->watch_lock);
    if (!n) return;
    ArenaMark scratch = scratch_begin(NULL);
    LspFileChange *changes = arena_alloc_n(scratch.arena, LspFileChange, n);
    u32 count = 0;
    for (usize i = 0; i < n; i++) {
        FileInfo info = os_file_info(paths[i]);
        if (!info.is_dir)
            changes[count++] = (LspFileChange){str_dup(scratch.arena, str_from_cstr(paths[i])),
                                               info.exists ? LSP_FILE_CHANGED : LSP_FILE_DELETED};
        free(paths[i]);
    }
    free(paths);
    lsp_files_changed(app->lsp, changes, count);
    scratch_end(scratch);
}

void lspx_paths_changed(App *app, const char *const *paths, u32 count) {
    pthread_mutex_lock(&app->watch_lock);
    for (u32 i = 0; i < count && app->changed_paths.len < MAX_CHANGED_PATHS; i++) {
        usize n = strlen(app->root) + strlen(paths[i]) + 2;
        char *abs = malloc(n);
        ASSERT(abs);
        snprintf(abs, n, "%s%s%s", app->root, paths[i][0] ? "/" : "", paths[i]);
        array_push(&app->changed_paths, abs);
    }
    pthread_mutex_unlock(&app->watch_lock);
}

void lspx_tick(App *app) {
    if (!app->lsp) return;
    drain_changed_paths(app);
    for (usize i = 0; i < app->docs.len; i++) doc_tick(app, app->docs.items[i]);
    Tab *t = app_text_tab(app);
    if (t && t->kind == TAB_TEXT && !t->od->multi && app->settings.document_highlights &&
        lsp_doc_can(t->od->lsp, "documentHighlightProvider"))
        highlight_tick(app, t);
    else if (t && t->od->more && t->od->more->highlights.len)
        array_clear(&t->od->more->highlights);
}

// --- formatting ----------------------------------------------------------------------------

static void on_typed_format(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    App *app = user;
    OpenDoc *od = doc_of_reply(app, reply);
    if (od) apply_text_edits(app, od, reply, "formatting");
}

void lspx_typed(App *app, Tab *t, char c) {
    OpenDoc *od = t->od;
    if (!app->settings.format_on_type || od->multi || !od->lsp) return;
    if (!lsp_doc_on_type_trigger(od->lsp, c)) return;
    ArenaMark scratch = scratch_begin(NULL);
    lsp_request_on_type(od->lsp, head_of(t), c, formatting_options(app, od, scratch.arena),
                        on_typed_format, app, 0);
    scratch_end(scratch);
}

static void on_range_format(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    App *app = user;
    OpenDoc *od = doc_of_reply(app, reply);
    if (!od) return;
    if (!reply->doc_unchanged)
        app_set_status(app, "not formatted: the text changed meanwhile");
    else if (apply_text_edits(app, od, reply, "formatting"))
        app_set_status(app, "formatted the selection");
}

// --- prepared renames ----------------------------------------------------------------------

// The rename picker opens at once with the word at the cursor, so nothing typed is lost while
// the server thinks; its answer then closes it (nothing to rename there) or puts in the name
// it prepared, if the person has not started typing.
static u64 g_rename_serial;

static bool rename_picker_open(App *app) {
    return app->win->picker.open && app->win->picker.kind == PICK_INPUT &&
           !strcmp(app->win->picker.title, "Rename to");
}

static void on_prepared(void *user, u64 serial, LspReply *reply) {
    App *app = user;
    if (serial != g_rename_serial) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str query = app->win->picker.query
                    ? rope_to_str(buf_text(editor_buffer(app->win->picker.query)), scratch.arena)
                    : S("");
    bool untouched =
        rename_picker_open(app) && str_eq(query, str_from_cstr(app->win->asked.rename_word));
    LspPrepared p;
    if (reply->error.len || !lsp_parse_prepare_rename(reply, scratch.arena, &p)) {
        if (untouched) picker_close(app);
        if (untouched || !rename_picker_open(app))
            app_set_status(app, "this cannot be renamed%s%.*s", reply->error.len ? ": " : "",
                           (int)MIN(reply->error.len, 200), reply->error.ptr);
    } else if (reply->doc_unchanged) {
        Str name = p.placeholder;
        if (!name.len && !p.default_behavior)
            name = text_of(&reply->at.text, p.start, p.end, scratch.arena);
        if (name.len && untouched && !str_eq(name, query)) {
            editor_select_all(app->win->picker.query);
            editor_insert(app->win->picker.query, name);
            editor_select_all(app->win->picker.query);
        } else if (name.len && !app->win->picker.open && !app->win->asked.rename_word[0]) {
            assist_ask_rename(app, name);
        }
    }
    scratch_end(scratch);
    app->dirty = true;
}

bool lspx_prepare_rename(App *app, Tab *t, OpenDoc *od, u32 offset, Str word) {
    UNUSED(t);
    if (!lsp_doc_can(od->lsp, "renameProvider.prepareProvider")) return false;
    snprintf(app->win->asked.rename_word, sizeof app->win->asked.rename_word, "%.*s",
             (int)MIN(word.len, 255), word.ptr);
    return lsp_request_at(od->lsp, "textDocument/prepareRename", offset, NO_EXTRA, on_prepared, app,
                          ++g_rename_serial) != 0;
}

// --- hierarchies ---------------------------------------------------------------------------

static const struct {
    const char *prepare, *capability, *request, *key, *title;
} k_hierarchy[] = {
    [LSPX_INCOMING_CALLS] = {"textDocument/prepareCallHierarchy", "callHierarchyProvider",
                             "callHierarchy/incomingCalls", "from", "Callers of"},
    [LSPX_OUTGOING_CALLS] = {"textDocument/prepareCallHierarchy", "callHierarchyProvider",
                             "callHierarchy/outgoingCalls", "to", "Called by"},
    [LSPX_SUPERTYPES] = {"textDocument/prepareTypeHierarchy", "typeHierarchyProvider",
                         "typeHierarchy/supertypes", NULL, "Supertypes of"},
    [LSPX_SUBTYPES] = {"textDocument/prepareTypeHierarchy", "typeHierarchyProvider",
                       "typeHierarchy/subtypes", NULL, "Subtypes of"},
};

static void on_hierarchy(void *user, u64 what, LspReply *reply) {
    App *app = user;
    if (reply->error.len) {
        app_set_status(app, "language server: %.*s", (int)MIN(reply->error.len, 200),
                       reply->error.ptr);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    LspHierarchyItem *items;
    u32 n = lsp_parse_hierarchy(reply->doc, reply->result, k_hierarchy[what].key, scratch.arena,
                                &items);
    if (!n) {
        app_set_status(app, "%s %s: none", k_hierarchy[what].title, app->win->asked.hierarchy_name);
        scratch_end(scratch);
        return;
    }
    MultiPlace *places = arena_alloc_n(scratch.arena, MultiPlace, n);
    for (u32 i = 0; i < n; i++)
        places[i] = (MultiPlace){items[i].path, items[i].start, items[i].start,
                                 items[i].detail.len
                                     ? str_fmt(scratch.arena, "%.*s  %.*s", STR_ARG(items[i].name),
                                               STR_ARG(items[i].detail))
                                     : items[i].name};
    char title[200];
    snprintf(title, sizeof title, "%s %s", k_hierarchy[what].title, app->win->asked.hierarchy_name);
    assist_push_place(app);
    u32 files = multi_show_places(app, title, places, n);
    app_set_status(app, "%s: %u in %u file%s", title, n, files, files == 1 ? "" : "s");
    scratch_end(scratch);
}

static void on_prepared_hierarchy(void *user, u64 what, LspReply *reply) {
    App *app = user;
    ArenaMark scratch = scratch_begin(NULL);
    LspHierarchyItem *items;
    u32 n = reply->error.len
                ? 0
                : lsp_parse_hierarchy(reply->doc, reply->result, NULL, scratch.arena, &items);
    if (!n) {
        app_set_status(app, "nothing here to ask about: put the cursor on a name");
        scratch_end(scratch);
        return;
    }
    snprintf(app->win->asked.hierarchy_name, sizeof app->win->asked.hierarchy_name, "%.*s",
             (int)MIN(items[0].name.len, 150), items[0].name.ptr);
    // The item goes back as it came.
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "item");
    json_write_value(&w, items[0].raw);
    json_end_object(&w);
    JsonValue *params = json_parse(
        scratch.arena, str_dup(scratch.arena, (Str){(const char *)b.items, b.len}), NULL);
    array_free(&b);
    if (!params ||
        !lsp_request_value(reply->doc, k_hierarchy[what].request, params, on_hierarchy, app, what))
        app_set_status(app, "the language server is not ready");
    scratch_end(scratch);
}

// --- renames of files ----------------------------------------------------------------------

typedef struct RenameWait {
    App *app;
    u32 sent, answered;
    bool abandoned; // the rename went on without the late ones
} RenameWait;

static void on_will_rename(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    RenameWait *w = user;
    w->answered++;
    if (!w->abandoned && !reply->error.len && reply->result) {
        ArenaMark scratch = scratch_begin(NULL);
        LspWorkspaceEdit we;
        u32 places;
        if (lsp_parse_workspace_edit(reply->result, lsp_doc_utf8(reply->doc), scratch.arena, &we) &&
            we.count && assist_apply_edit(w->app, &we, &places))
            app_set_status(w->app, "updated %u place%s for the rename; save all to write them",
                           places, places == 1 ? "" : "s");
        scratch_end(scratch);
    }
    if (w->abandoned && w->answered == w->sent) free(w);
}

void lspx_will_rename(App *app, const char *from, const char *to, bool folder) {
    if (!app->lsp) return;
    RenameWait *w = calloc(1, sizeof *w);
    ASSERT(w);
    w->app = app;
    w->sent = lsp_will_rename_files(app->lsp, str_from_cstr(from), str_from_cstr(to), folder,
                                    on_will_rename, w, 0);
    // The edits are about the old names: they come before the rename, or not at all.
    u64 deadline = os_now_ns() + RENAME_WAIT_NS;
    while (w->answered < w->sent && os_now_ns() < deadline) {
        lsp_poll(app->lsp);
        if (w->answered < w->sent) os_sleep_ms(2);
    }
    if (w->answered == w->sent)
        free(w);
    else
        w->abandoned = true;
}

void lspx_did_rename(App *app, const char *from, const char *to, bool folder) {
    if (app->lsp) lsp_did_rename_files(app->lsp, str_from_cstr(from), str_from_cstr(to), folder);
}

// --- actions -------------------------------------------------------------------------------

void act_lspx(App *app, int what, int b) {
    UNUSED(b);
    Tab *t = app_text_tab(app);
    if (!t) return;
    if (!app->lsp) {
        app_set_status(app, "language servers are off");
        return;
    }
    u32 head;
    OpenDoc *od = multi_source_at(app, t, head_of(t), &head);
    if (!od) return;
    if (what == LSPX_OPEN_LINK) {
        if (!assist_open_doc_link(app) && !lspx_open_link_at(app, t, head_of(t)))
            app_set_status(app, "no link here");
        return;
    }
    if (!lsp_doc_ready(od->lsp)) {
        app_set_status(app, od->lsp ? "the language server is not ready yet"
                                    : "no language server for this file");
        return;
    }
    switch (what) {
    case LSPX_INCOMING_CALLS:
    case LSPX_OUTGOING_CALLS:
    case LSPX_SUPERTYPES:
    case LSPX_SUBTYPES:
        if (!lsp_doc_can(od->lsp, k_hierarchy[what].capability)) {
            app_set_status(app, "the language server does not offer this");
            return;
        }
        lsp_request_at(od->lsp, k_hierarchy[what].prepare, head, NO_EXTRA, on_prepared_hierarchy,
                       app, (u64)what);
        break;
    case LSPX_FORMAT_SELECTION: {
        SelRange sel = editor_primary(t->ed);
        if (t->od->multi) {
            app_set_status(app, "open the file first (Alt+Enter)");
            return;
        }
        if (sel.start == sel.end) {
            app_set_status(app, "select the lines to format first");
            return;
        }
        if (!lsp_doc_can(od->lsp, "documentRangeFormattingProvider")) {
            app_set_status(app, "the language server cannot format a selection");
            return;
        }
        ArenaMark scratch = scratch_begin(NULL);
        lsp_request_range(od->lsp, "textDocument/rangeFormatting", sel.start, sel.end,
                          (LspExtra){"options", formatting_options(app, od, scratch.arena)},
                          on_range_format, app, 0);
        scratch_end(scratch);
        break;
    }
    case LSPX_CODE_LENS:
        if (t->od->multi) {
            app_set_status(app, "open the file first (Alt+Enter)");
            return;
        }
        pick_lens(app, t->od, rope_offset_to_point(buf_text(t->od->doc->buf), head_of(t)).row);
        break;
    default:
        break;
    }
}
