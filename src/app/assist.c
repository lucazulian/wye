// What language servers offer, in the editor: completion, hover, signature
// help, diagnostics, navigation, rename, code actions, formatting, inlay
// hints and semantic colors. The protocol itself is in language/lsp.c.
#include "app/app.h"

#include "base/fuzzy.h"
#include "base/json.h"
#include "base/utf8.h"
#include "collab/session.h"
#include "platform/os.h"
#include "text/markdown.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

#define NO_EXTRA ((LspExtra){0})
#define MENU_ROWS 10
#define POPUP_ROWS 14
#define RICH_ROWS 18   // rows of Markdown shown at once; the rest scrolls
#define RICH_LINES 600 // and how much of it is laid out at all
#define MOUSE_REST_NS 400000000ull
#define EDIT_REST_NS 250000000ull       // quiet time before asking for hints and colors
#define FORMAT_TIMEOUT_NS 2000000000ull // a save never waits longer for the formatter
#define MAX_TOKEN_BYTES KB(400)         // larger files keep the grammar's colors
#define MAX_PLACES 2000
#define HINT_MARGIN_ROWS 100

static void set_text(char **slot, Str s) {
    free(*slot);
    *slot = malloc(s.len + 1);
    ASSERT(*slot);
    if (s.len) memcpy(*slot, s.ptr, s.len);
    (*slot)[s.len] = 0;
}

static u32 head_of(const Tab *t) {
    return sel_head(editor_primary(t->ed));
}

static bool is_word_byte(u8 c) {
    return c == '_' || c >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z');
}

static Str read_text(const Rope *rope, Arena *arena, u32 start, u32 end) {
    end = MIN(end, rope_len(rope));
    start = MIN(start, end);
    char *p = arena_push(arena, (usize)(end - start) + 1, 1);
    return (Str){p, rope_read(rope, start, end, p)};
}

static u32 word_end(const Rope *rope, u32 offset) {
    char c;
    while (rope_read(rope, offset, MIN(offset + 1, rope_len(rope)), &c) == 1 && is_word_byte((u8)c))
        offset++;
    return offset;
}

// Callbacks get their tab as a number: it may have been closed meanwhile.
static Tab *tab_from(App *app, u64 tag) {
    Tab *t = (Tab *)(uintptr_t)tag;
    return app_tab_open(app, t, false) ? t : NULL;
}
static u64 tag_of(const Tab *t) {
    return (u64)(uintptr_t)t;
}

// A reply without a result: says why when there is a reason.
static bool failed(App *app, const LspReply *reply, const char *nothing) {
    if (reply->result) return false;
    if (reply->error.len)
        app_set_status(app, "%.*s", (int)MIN(reply->error.len, 200), reply->error.ptr);
    else
        app_set_status(app, "%s", nothing);
    return true;
}

// --- places -------------------------------------------------------------------

static void clear_places(App *app) {
    for (usize i = 0; i < app->assist.places.len; i++) free(app->assist.places.items[i].path);
    array_clear(&app->assist.places);
}

static bool current_place(App *app, Place *out) {
    Tab *t = app_text_tab(app);
    if (!t || !t->od->path) return false;
    TextPoint p = rope_offset_to_point(buf_text(t->od->doc->buf), head_of(t));
    *out = (Place){strdup(t->od->path), {p.row, p.col, true}};
    return true;
}

void assist_push_place(App *app) {
    Assist *as = &app->assist;
    Place here;
    if (!current_place(app, &here)) return;
    if (as->back.len >= 200) {
        free(as->back.items[0].path);
        array_remove(&as->back, 0);
    }
    array_push(&as->back, here);
    for (usize i = 0; i < as->forward.len; i++) free(as->forward.items[i].path);
    array_clear(&as->forward);
}

static void go_to(App *app, const char *path, LspPos pos) {
    Tab *t = app_open_path(app, path);
    if (!t) return;
    editor_set_cursor(t->ed, lsp_pos_offset(buf_text(t->od->doc->buf), pos));
    t->view.seen_revision = 0; // bring it into view even when the cursor was there already
    app->win->focus = FOCUS_EDITOR;
}

static void go_history(App *app, bool forward) {
    Assist *as = &app->assist;
    if (forward ? !as->forward.len : !as->back.len) return;
    Place to = forward ? array_pop(&as->forward) : array_pop(&as->back), here;
    if (current_place(app, &here)) {
        if (forward)
            array_push(&as->back, here);
        else
            array_push(&as->forward, here);
    }
    go_to(app, to.path, to.pos);
    free(to.path);
}

static void place_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref >= app->assist.places.len) return;
    assist_push_place(app);
    go_to(app, app->assist.places.items[item->ref].path, app->assist.places.items[item->ref].pos);
}

static Str relative(const App *app, Str path) {
    Str root = str_from_cstr(app->root);
    return str_starts_with(path, root) && path.len > root.len && path.ptr[root.len] == '/'
               ? str_sub(path, root.len + 1, path.len)
               : path;
}

static void add_place(App *app, Str path, LspPos pos, Str note, const char *detail) {
    PickItem item = {.ref = (u32)app->assist.places.len};
    Place place = {strndup(path.ptr, path.len), pos};
    array_push(&app->assist.places, place);
    Str shown = relative(app, path);
    note = str_trim(note);
    usize eol = str_find_char(note, '\n');
    if (eol != STR_NPOS) note = str_sub(note, 0, eol);
    snprintf(item.label, sizeof item.label, "%.*s:%u  %.*s", STR_ARG(shown), pos.row + 1,
             STR_ARG(note));
    snprintf(item.detail, sizeof item.detail, "%s", detail);
    // A cut in the middle of a character would not be valid text.
    while (*item.label && !utf8_valid(str_from_cstr(item.label)))
        item.label[strlen(item.label) - 1] = 0;
    array_push(&app->win->picker.all, item);
}

static void show_locations(App *app, const LspReply *reply, const char *title) {
    ArenaMark scratch = scratch_begin(NULL);
    LspLocation *loc;
    u32 n = lsp_parse_locations(reply->doc, reply->result, scratch.arena, &loc);
    if (n == 0) {
        app_set_status(app, "nothing found");
    } else if (n == 1) {
        assist_push_place(app);
        go_to(app, str_cstr(scratch.arena, loc[0].path), loc[0].start);
    } else {
        clear_places(app);
        array_clear(&app->win->picker.all);
        // The line each location is on, from the open buffer or from disk.
        Str last = {0};
        Rope text = rope_new();
        for (u32 i = 0; i < MIN(n, MAX_PLACES); i++) {
            if (!str_eq(loc[i].path, last)) {
                last = loc[i].path;
                rope_free(&text);
                OpenDoc *od = NULL;
                for (usize k = 0; k < app->docs.len; k++)
                    if (app->docs.items[k]->path &&
                        str_eq(str_from_cstr(app->docs.items[k]->path), last))
                        od = app->docs.items[k];
                ArenaMark inner = scratch_begin(scratch.arena);
                Str file = S("");
                if (!od) os_read_file(inner.arena, str_cstr(inner.arena, last), &file);
                text = od ? rope_clone(buf_text(od->doc->buf))
                          : rope_from_str(utf8_sanitize(inner.arena, file));
                scratch_end(inner);
            }
            u32 row = MIN(loc[i].start.row, rope_line_count(&text) - 1);
            Str line = read_text(&text, scratch.arena, rope_line_start(&text, row),
                                 rope_line_end(&text, row));
            add_place(app, loc[i].path, loc[i].start, line, "");
        }
        rope_free(&text);
        char full[96];
        snprintf(full, sizeof full, "%s: %u", title, n);
        picker_open_list(app, full, place_answer);
    }
    scratch_end(scratch);
}

static void on_definition(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    if (!failed(user, reply, "no definition found")) show_locations(user, reply, "Definitions");
}

static void on_references(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    App *app = user;
    if (failed(app, reply, "no references found")) return;
    ArenaMark scratch = scratch_begin(NULL);
    LspLocation *loc;
    u32 n = MIN(lsp_parse_locations(reply->doc, reply->result, scratch.arena, &loc), MAX_PLACES);
    MultiPlace *places = arena_alloc_n(scratch.arena, MultiPlace, n + 1);
    for (u32 i = 0; i < n; i++)
        places[i] = (MultiPlace){loc[i].path, loc[i].start, loc[i].end, S("")};
    assist_push_place(app);
    u32 files = multi_show_places(app, "References", places, n);
    if (files)
        app_set_status(app, "%u references in %u file%s", n, files, files == 1 ? "" : "s");
    else
        app_set_status(app, "no references found");
    scratch_end(scratch);
}

static void on_symbols(void *user, u64 tag, LspReply *reply) {
    App *app = user;
    Tab *t = tab_from(app, tag);
    if (!t || !t->od->path || failed(app, reply, "no symbols")) return;
    ArenaMark scratch = scratch_begin(NULL);
    LspSymbol *sym;
    u32 n = lsp_parse_symbols(reply->doc, reply->result, scratch.arena, &sym);
    clear_places(app);
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < MIN(n, MAX_PLACES); i++) {
        PickItem item = {.ref = i};
        Place place = {strdup(t->od->path), sym[i].pos};
        array_push(&app->assist.places, place);
        snprintf(item.label, sizeof item.label, "%*s%.*s", (int)MIN(sym[i].depth, 20) * 2, "",
                 (int)MIN(sym[i].name.len, 200), sym[i].name.ptr);
        snprintf(item.detail, sizeof item.detail, "%u", sym[i].pos.row + 1);
        array_push(&app->win->picker.all, item);
    }
    scratch_end(scratch);
    if (n) picker_open_list(app, "Symbols", place_answer);
}

// --- diagnostics ----------------------------------------------------------------

Str assist_cursor_message(App *app, Arena *arena) {
    Tab *t = app_text_tab(app);
    if (!t) return S("");
    LspDiagnostic *d;
    u32 n = app_diagnostics(app, t->od, t->od->lsp, arena, &d);
    u32 head = head_of(t);
    const Rope *rope = buf_text(t->od->doc->buf);
    u32 row = rope_offset_to_point(rope, head).row;
    u32 start = rope_line_start(rope, row), end = rope_line_end(rope, row);
    const LspDiagnostic *best = NULL;
    for (u32 i = 0; i < n; i++) {
        if (d[i].start <= head && head <= d[i].end) {
            best = &d[i];
            break;
        }
        if (!best && d[i].start >= start && d[i].start <= end) best = &d[i];
    }
    if (!best) return S("");
    usize eol = str_find_char(best->message, '\n');
    return str_sub(best->message, 0, MIN(eol, best->message.len));
}

// The diagnostics the Problems view lists, as places; *hash says what they are, leaving out
// where they are, which every edit above them moves.
static u32 problem_places(App *app, Arena *arena, MultiPlace **out, u64 *hash) {
    LspProblem *p;
    u32 n = MIN(lsp_problems(app->lsp, arena, &p), MAX_PLACES), shown = 0;
    LspSeverity worst = app->settings.problems_include_warnings ? LSP_WARNING : LSP_ERROR;
    MultiPlace *places = arena_alloc_n(arena, MultiPlace, n + 1);
    u64 h = 1469598103934665603ull;
    for (u32 i = 0; i < n; i++) {
        if (p[i].severity > worst) continue;
        const char *kind = p[i].severity == LSP_ERROR ? "error" : "warning";
        Str note = str_fmt(arena, "%s: %.*s", kind, STR_ARG(p[i].message));
        places[shown++] = (MultiPlace){p[i].path, p[i].pos, p[i].pos, note};
        h = (h ^ str_hash(p[i].path)) * 1099511628211ull;
        h = (h ^ str_hash(note)) * 1099511628211ull;
    }
    *out = places;
    *hash = h ^ shown;
    app->assist.problems_warnings = app->settings.problems_include_warnings;
    return shown;
}

static bool is_problems_tab(App *app, Tab *t, void *user) {
    UNUSED(user);
    return t->od == app->assist.problems_od && t->kind == TAB_TEXT;
}

// The tab of the Problems view, if it is still open.
static Tab *problems_tab(App *app) {
    OpenDoc *od = app->assist.problems_od;
    bool alive = false;
    for (usize i = 0; od && i < app->docs.len; i++) alive |= app->docs.items[i] == od;
    if (!alive) {
        app->assist.problems_od = NULL;
        return NULL;
    }
    Tab *found = app_find_tab(app, false, is_problems_tab, NULL);
    if (!found) app->assist.problems_od = NULL;
    return found;
}

static void show_problems(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    MultiPlace *places;
    u64 hash;
    u32 shown = problem_places(app, scratch.arena, &places, &hash);
    Tab *t = problems_tab(app);
    if (t) {
        // Already open: brought to the front, with what the servers say now.
        multi_fill_places(app, &t, "Problems", places, shown);
        app_show_doc(app, t->od);
    } else if (multi_fill_places(app, &t, "Problems", places, shown)) {
        app->assist.problems_od = t->od;
    }
    app->assist.problems_hash = hash;
    if (!shown) app_set_status(app, "no problems");
    scratch_end(scratch);
}

// The open Problems view follows the diagnostics: what the servers report as it is fixed or
// broken is added or taken away, and the cursor stays on the line it was on.
static void problems_follow(App *app) {
    if (!app->assist.problems_od) return;
    Tab *t = problems_tab(app);
    if (!t) return;
    ArenaMark scratch = scratch_begin(NULL);
    MultiPlace *places;
    u64 hash;
    u32 shown = problem_places(app, scratch.arena, &places, &hash);
    if (hash != app->assist.problems_hash) {
        app->assist.problems_hash = hash;
        u32 at = 0;
        OpenDoc *was = multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at);
        Buffer *was_buf = was ? was->doc->buf : NULL;
        f64 scroll = t->view.target_y;
        multi_fill_places(app, &t, "Problems", places, shown);
        u32 back;
        if (was_buf && multi_from_source(t->od->multi, was_buf, at, &back)) {
            editor_set_cursor(t->ed, back);
            t->view.target_y = scroll;
        }
        app->dirty = true;
    }
    scratch_end(scratch);
}

// Symbols of the whole project, as the language server finds them.
static void on_project_symbols(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    App *app = user;
    if (!app->win->picker.open || app->win->picker.kind != PICK_PROJECT_SYMBOLS) return;
    const JsonValue *v = reply->result;
    clear_places(app);
    array_clear(&app->win->picker.all);
    array_clear(&app->win->picker.items);
    ArenaMark scratch = scratch_begin(NULL);
    for (u32 i = 0; v && v->type == JSON_ARRAY && i < MIN(v->item_count, 200); i++) {
        LspLocation *loc;
        Str name = json_str(json_get(v->items[i], "name"), S(""));
        Str in = json_str(json_get(v->items[i], "containerName"), S(""));
        if (!lsp_parse_locations(reply->doc, json_get(v->items[i], "location"), scratch.arena,
                                 &loc))
            continue;
        Str note = in.len ? str_fmt(scratch.arena, "%.*s::%.*s", STR_ARG(in), STR_ARG(name)) : name;
        add_place(app, loc[0].path, loc[0].start, note, "");
        // The name matters more than the file here.
        PickItem *item = &array_last(&app->win->picker.all);
        Str file = relative(app, loc[0].path);
        snprintf(item->label, sizeof item->label, "%.*s  %.*s:%u", (int)MIN(note.len, 120),
                 note.ptr, (int)MIN(file.len, 160), file.ptr, loc[0].start.row + 1);
        array_push(&app->win->picker.items, *item);
    }
    scratch_end(scratch);
    app->win->picker.selected = app->win->picker.first_visible = 0;
    app->dirty = true;
}

static LspDoc *any_ready_doc(App *app) {
    Tab *t = app_active_tab(app);
    if (t && lsp_doc_can(t->od->lsp, "workspaceSymbolProvider")) return t->od->lsp;
    for (usize i = 0; i < app->docs.len; i++)
        if (lsp_doc_can(app->docs.items[i]->lsp, "workspaceSymbolProvider"))
            return app->docs.items[i]->lsp;
    return NULL;
}

void assist_project_symbols(App *app, Str query) {
    LspDoc *doc = any_ready_doc(app);
    if (!doc) return;
    if (doc == app->assist.symbols_doc) lsp_cancel(doc, app->assist.symbols_request);
    app->assist.symbols_doc = doc;
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "query");
    json_write_str(&w, query);
    json_end_object(&w);
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *params = json_parse(scratch.arena, (Str){(char *)b.items, b.len}, NULL);
    app->assist.symbols_request =
        lsp_request_value(doc, "workspace/symbol", params, on_project_symbols, app, 0);
    scratch_end(scratch);
    array_free(&b);
}

static void next_problem(App *app, bool backward) {
    Tab *t = app_text_tab(app);
    if (!t) return;
    ArenaMark scratch = scratch_begin(NULL);
    LspDiagnostic *d;
    u32 n = app_diagnostics(app, t->od, t->od->lsp, scratch.arena, &d);
    u32 head = head_of(t), target = UINT32_MAX;
    u32 wrap = n ? (backward ? 0 : UINT32_MAX) : 0;
    for (u32 i = 0; i < n; i++) {
        u32 at = d[i].start;
        if (backward) {
            wrap = MAX(wrap, at);
            if (at < head && (target == UINT32_MAX || at > target)) target = at;
        } else {
            wrap = MIN(wrap, at);
            if (at > head) target = MIN(target, at);
        }
    }
    if (n)
        editor_set_cursor(t->ed, target == UINT32_MAX ? wrap : target);
    else
        app_set_status(app, "no problems in this file");
    if (n) app->win->status[0] = 0; // the status bar shows the problem's message
    scratch_end(scratch);
}

// --- edits over several files -----------------------------------------------------

static LspPathState disk_state(void *user, Str path) {
    UNUSED(user);
    ArenaMark scratch = scratch_begin(NULL);
    FileInfo info = os_file_info(str_cstr(scratch.arena, path));
    scratch_end(scratch);
    return (LspPathState){info.exists, info.is_dir};
}

static bool in_project(App *app, Arena *arena, Str path) {
    return !str_eq(project_rel_path(app->project, app->root, arena, path), path);
}

// Every path the edit names is inside the project: a server does not reach elsewhere.
static bool edit_stays_inside(App *app, const LspWorkspaceEdit *we, Arena *arena) {
    for (u32 i = 0; i < we->op_count; i++) {
        const LspFileOp *op = &we->ops[i];
        Str outside = !in_project(app, arena, op->path)               ? op->path
                      : op->to.len && !in_project(app, arena, op->to) ? op->to
                                                                      : (Str){0};
        if (!outside.len) continue;
        app_set_status(app, "this change reaches %.*s, outside the project; nothing was changed",
                       STR_ARG(outside));
        return false;
    }
    return true;
}

// The parents of a file the edit creates.
static bool make_parents(const char *path) {
    char dir[4096];
    snprintf(dir, sizeof dir, "%s", path);
    for (char *slash = strchr(dir + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
        *slash = 0;
        bool ok = os_file_info(dir).is_dir || os_make_dir(dir);
        *slash = '/';
        if (!ok) return false;
    }
    return true;
}

// Creates, renames or deletes a file as one step of an edit. A file replaced or deleted goes
// to the Trash, as from the file tree.
static bool run_file_op(App *app, const LspFileOp *op, Arena *arena) {
    char *path = str_cstr(arena, op->path), *to = op->to.len ? str_cstr(arena, op->to) : NULL;
    char *replaced = op->kind == LSP_OP_RENAME ? to : op->kind == LSP_OP_CREATE ? path : NULL;
    if (replaced && os_file_info(replaced).exists) {
        localhist_trashing(app, replaced);
        if (!platform_trash(replaced)) return false;
    }
    switch (op->kind) {
    case LSP_OP_CREATE: {
        OpenDoc *od = app_find_doc(app, path);
        if (!make_parents(path) || !os_write_file(path, S(""))) return false;
        // A file open in Wye that was replaced starts empty too.
        u32 len = od ? rope_len(buf_text(od->doc->buf)) : 0;
        if (len) app_edit_doc(app, od, &(Replacement){0, len, S("")}, 1);
        return true;
    }
    case LSP_OP_RENAME: {
        bool folder = os_file_info(path).is_dir;
        if (!make_parents(to) || rename(path, to) != 0) return false;
        lspx_did_rename(app, path, to, folder);
        app_path_renamed(app, path, to);
        return true;
    }
    case LSP_OP_DELETE:
        localhist_trashing(app, path);
        return platform_trash(path);
    }
    return false;
}

// Places the text edits made in files nobody is looking at, to show them.
static void show_hidden_changes(App *app, const LspWorkspaceEdit *we, OpenDoc **ods,
                                Replacement **edits, u32 places, Arena *arena) {
    MultiPlace *changed = arena_alloc_n(arena, MultiPlace, places + 1);
    u32 n = 0;
    for (u32 i = 0; i < we->count; i++) {
        if (!ods[i]) continue;
        i64 shift = 0;
        for (u32 k = 0; k < we->files[i].count; k++) {
            Replacement e = edits[i][k];
            const Rope *rope = buf_text(ods[i]->doc->buf);
            u32 at = (u32)((i64)e.start + shift);
            TextPoint a = rope_offset_to_point(rope, at);
            TextPoint z = rope_offset_to_point(rope, at + (u32)e.text.len);
            shift += (i64)e.text.len - (i64)(e.end - e.start);
            changed[n++] = (MultiPlace){
                str_from_cstr(ods[i]->path), {a.row, a.col, true}, {z.row, z.col, true}, S("")};
        }
    }
    multi_show_places(app, "Changes", changed, n);
}

// Every step is checked before the first one is made: the files created, renamed and deleted
// in order, and the text edits against the text each file has at that point. Then they are
// made in order; a step the disk refuses stops the rest.
static bool apply_workspace_edit(App *app, const LspWorkspaceEdit *we, u32 *places) {
    *places = 0;
    if (!we->step_count) return true;
    ArenaMark scratch = scratch_begin(NULL);
    LspEditPlan plan;
    Str error = {0};
    if (!edit_stays_inside(app, we, scratch.arena) ||
        !lsp_plan_workspace_edit(we, disk_state, NULL, scratch.arena, &plan, &error)) {
        if (error.len) app_set_status(app, "%.*s; nothing was changed", STR_ARG(error));
        scratch_end(scratch);
        return false;
    }
    // The text edits, resolved against the text each file will have: a new file's is empty.
    OpenDoc **ods = arena_alloc_n(scratch.arena, OpenDoc *, MAX(we->count, 1));
    Replacement **edits = arena_alloc_n(scratch.arena, Replacement *, MAX(we->count, 1));
    bool ok = true;
    Rope empty = rope_new();
    for (u32 i = 0; i < we->count && ok; i++) {
        const LspFileEdit *f = &we->files[i];
        bool is_new = !plan.origin[i].len;
        OpenDoc *from = is_new ? NULL : app_load_doc(app, str_cstr(scratch.arena, plan.origin[i]));
        // Two names for one file would apply the edits to moved text.
        for (u32 k = 0; k < i && from; k++) ok &= ods[k] != from;
        ok = ok && (from || is_new) &&
             lsp_resolve_edits(from ? buf_text(from->doc->buf) : &empty, f->edits, f->count,
                               scratch.arena, &edits[i]);
        ods[i] = from;
        if (!ok) app_set_status(app, "cannot change %.*s; nothing was changed", STR_ARG(f->path));
    }
    rope_free(&empty);
    if (!ok) {
        for (u32 i = 0; i < we->count; i++) {
            bool again = false;
            for (u32 k = 0; k < i; k++) again |= ods[k] == ods[i];
            if (ods[i] && !again && ods[i]->views == 0) app_drop_doc(app, ods[i]);
        }
        scratch_end(scratch);
        return false;
    }
    EditGroup group = {calloc(MAX(we->count, 1), sizeof *group.parts), 0};
    ASSERT(group.parts);
    bool hidden = false;
    u32 ops_done = 0;
    for (u32 s = 0; s < we->step_count && ok; s++) {
        LspEditStep step = we->steps[s];
        if (plan.skip[s]) continue;
        if (step.is_op) {
            ok = run_file_op(app, &we->ops[step.index], scratch.arena);
            if (!ok)
                app_set_status(app, "cannot %s %.*s: %s; the steps before it were made",
                               we->ops[step.index].kind == LSP_OP_CREATE   ? "create"
                               : we->ops[step.index].kind == LSP_OP_RENAME ? "rename"
                                                                           : "delete",
                               STR_ARG(we->ops[step.index].path), strerror(errno));
            ops_done += ok;
            continue;
        }
        // The file is at its own name by now (created, or moved there).
        const LspFileEdit *f = &we->files[step.index];
        OpenDoc *od = app_load_doc(app, str_cstr(scratch.arena, f->path));
        ok = od != NULL;
        if (!ok) {
            app_set_status(app, "cannot open %.*s; the steps before it were made",
                           STR_ARG(f->path));
            continue;
        }
        ods[step.index] = od;
        hidden |= od->views == 0;
        app_edit_doc(app, od, edits[step.index], f->count);
        group.parts[group.count].od = od;
        group.parts[group.count++].undo_id = buf_undo_id(od->doc->buf);
        *places += f->count;
    }
    if (hidden) show_hidden_changes(app, we, ods, edits, *places, scratch.arena);
    if (group.count > 1)
        array_push(&app->assist.groups, group);
    else
        free(group.parts);
    if (ops_done) app_rescan(app);
    scratch_end(scratch);
    app->dirty = true;
    return ok;
}

bool assist_apply_edit(App *app, const LspWorkspaceEdit *we, u32 *places) {
    return apply_workspace_edit(app, we, places);
}

static bool host_apply_edit(void *user, const LspWorkspaceEdit *edit) {
    u32 places;
    return apply_workspace_edit(user, edit, &places);
}

bool assist_undo_group(App *app, OpenDoc *od, bool redo) {
    u64 id = redo ? buf_redo_id(od->doc->buf) : buf_undo_id(od->doc->buf);
    EditGroup *group = NULL;
    for (usize i = 0; id && i < app->assist.groups.len; i++) {
        EditGroup *g = &app->assist.groups.items[i];
        for (u32 k = 0; k < g->count; k++)
            if (g->parts[k].od == od && g->parts[k].undo_id == id) group = g;
    }
    if (!group) return false;
    u32 files = 0;
    for (u32 k = 0; k < group->count; k++) {
        OpenDoc *other = group->parts[k].od;
        if (!other) continue;
        const Buffer *b = other->doc->buf;
        if ((redo ? buf_redo_id(b) : buf_undo_id(b)) != group->parts[k].undo_id) {
            app_set_status(app, "a file changed since then: only this one was %s",
                           redo ? "redone" : "undone");
            return false;
        }
        files++;
    }
    for (u32 k = 0; k < group->count; k++) {
        if (!group->parts[k].od) continue;
        app_undo_doc(app, group->parts[k].od, redo);
    }
    app_set_status(app, "%s in %u files", redo ? "redone" : "undone", files);
    return true;
}

static void on_rename(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    App *app = user;
    if (failed(app, reply, "cannot rename this")) return;
    if (!reply->all_unchanged) {
        app_set_status(app, "the text changed while renaming; try again");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    LspWorkspaceEdit we;
    u32 places;
    if (!lsp_parse_workspace_edit(reply->result, lsp_doc_utf8(reply->doc), scratch.arena, &we))
        app_set_status(app, "the language server sent an invalid edit");
    else if (apply_workspace_edit(app, &we, &places))
        app_set_status(app, "renamed in %u places, %u file(s); save all to write them", places,
                       we.count);
    scratch_end(scratch);
}

static void rename_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Tab *t = app_text_tab(app);
    text = str_trim(text);
    if (!t || !text.len) return;
    u32 head;
    OpenDoc *od = multi_source_at(app, t, head_of(t), &head);
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_write_str(&w, text);
    if (!lsp_request_at(od ? od->lsp : NULL, "textDocument/rename", head,
                        (LspExtra){"newName", {(const char *)b.items, b.len}}, on_rename, app, 0))
        app_set_status(app, "the language server is not ready");
    array_free(&b);
}

void assist_ask_rename(App *app, Str name) {
    picker_open(app, PICK_INPUT, "Rename to", rename_answer);
    array_clear(&app->win->picker.items);
    editor_insert(app->win->picker.query, name);
    editor_select_all(app->win->picker.query);
}

// --- code actions -----------------------------------------------------------------

static void ignore_reply(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    if (reply->error.len) failed(user, reply, "");
}

// Makes the action's edit, then runs its command.
static void run_code_action(App *app, LspDoc *doc, const JsonValue *action) {
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *edit = json_get(action, "edit"), *command = json_get(action, "command");
    LspWorkspaceEdit we;
    u32 places;
    bool ok = true;
    if (edit) {
        ok = lsp_parse_workspace_edit(edit, lsp_doc_utf8(doc), scratch.arena, &we) &&
             apply_workspace_edit(app, &we, &places);
        if (ok && we.count > 1)
            app_set_status(app, "changed %u places in %u files", places, we.count);
    }
    if (ok && command)
        lsp_request_value(doc, "workspace/executeCommand",
                          command->type == JSON_STRING ? action : command, ignore_reply, app, 0);
    scratch_end(scratch);
}

static void on_action_resolved(void *user, u64 tag, LspReply *reply) {
    UNUSED(tag);
    if (failed(user, reply, "nothing to do")) return;
    if (reply->all_unchanged)
        run_code_action(user, reply->doc, reply->result);
    else
        app_set_status(user, "the text changed; try again");
}

static void action_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Assist *as = &app->assist;
    if (item->ref >= as->actions.len || !as->actions_od) return;
    if (buf_text_edit_count(as->actions_od->doc->buf) != as->actions_edits) {
        app_set_status(app, "the text changed; try again");
        return;
    }
    CodeAction ca = as->actions.items[item->ref];
    const JsonValue *command = json_get(ca.action, "command");
    bool complete = json_get(ca.action, "edit") || command;
    // Resolved by the server that offered it.
    if (!complete && lsp_doc_can(ca.doc, "codeActionProvider.resolveProvider"))
        lsp_request_to(ca.doc, "codeAction/resolve", ca.action, on_action_resolved, app, 0);
    else
        run_code_action(app, ca.doc, ca.action);
}

static void actions_clear(Assist *as) {
    for (usize i = 0; i < as->actions_arenas.len; i++) arena_free(as->actions_arenas.items[i]);
    array_clear(&as->actions_arenas);
    array_clear(&as->actions);
}

static int by_server(const void *a, const void *b) {
    const CodeAction *x = a, *y = b;
    return (x->server > y->server) - (x->server < y->server);
}

// Once every server has answered: one list, the file's own server's actions first, each
// named with its server when there are several.
static void list_actions(App *app) {
    Assist *as = &app->assist;
    if (!as->actions.len) {
        if (!app->win->status[0]) app_set_status(app, "no actions here");
        return;
    }
    // A stable order: the replies came in any order, each server's actions in its own.
    for (usize i = 1; i < as->actions.len; i++)
        for (usize k = i; k > 0 && by_server(&as->actions.items[k - 1], &as->actions.items[k]) > 0;
             k--) {
            CodeAction tmp = as->actions.items[k];
            as->actions.items[k] = as->actions.items[k - 1];
            as->actions.items[k - 1] = tmp;
        }
    bool several = as->actions.items[0].server != as->actions.items[as->actions.len - 1].server;
    array_clear(&app->win->picker.all);
    for (usize i = 0; i < as->actions.len; i++) {
        const JsonValue *a = as->actions.items[i].action;
        PickItem item = {.ref = (u32)i};
        Str title = json_str(json_get(a, "title"), S(""));
        snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(title.len, 300), title.ptr);
        Str kind = json_str(json_get(a, "kind"), S(""));
        const LspDoc *from = as->actions.items[i].doc;
        const char *server = !several ? "" : from ? lsp_doc_server_name(from) : "wye";
        snprintf(item.detail, sizeof item.detail, "%.*s%s%.40s", (int)MIN(kind.len, 40), kind.ptr,
                 kind.len && *server ? " · " : "", server);
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app, "Code actions", action_answer);
}

static void on_code_actions(void *user, u64 tag, LspReply *reply) {
    App *app = user;
    Assist *as = &app->assist;
    if (tag >> 8 != as->actions_round || !as->actions_waiting) return; // an earlier round's
    as->actions_waiting--;
    Tab *t = app_tab_open(app, as->actions_tab, false) ? as->actions_tab : NULL;
    if (t && !failed(app, reply, "") && reply->result->type == JSON_ARRAY) {
        if (!reply->doc_unchanged) as->actions_edits = (usize)-1;
        for (u32 i = 0; i < reply->result->item_count; i++) {
            const JsonValue *a = reply->result->items[i];
            if (!json_str(json_get(a, "title"), S("")).len || json_get(a, "disabled")) continue;
            array_push(&as->actions, ((CodeAction){a, reply->doc, (u32)(tag & 0xff)}));
        }
        array_push(&as->actions_arenas, lsp_reply_keep(reply));
    }
    if (!as->actions_waiting && t) list_actions(app);
}

static void request_code_actions(App *app, Tab *t, LspDoc *doc) {
    Assist *as = &app->assist;
    actions_clear(as);
    SelRange sel = editor_primary(t->ed);
    as->actions_tab = t;
    as->actions_od = t->od;
    as->actions_edits = buf_text_edit_count(t->od->doc->buf);
    app->win->status[0] = 0;
    // The fixes of Wye's own inspections, listed after the servers' actions.
    Arena *own = arena_new(0);
    const JsonValue *fixes[64];
    u32 n = refactor_code_actions(app, t, sel.start, sel.end, own, fixes, ARRAY_LEN(fixes));
    for (u32 i = 0; i < n; i++) array_push(&as->actions, ((CodeAction){fixes[i], NULL, 0x100}));
    array_push(&as->actions_arenas, own);
    as->actions_round++;
    bool asks = lsp_doc_ready(doc) && lsp_doc_can(doc, "codeActionProvider");
    as->actions_waiting = asks ? lsp_request_code_actions(doc, sel.start, sel.end, on_code_actions,
                                                          app, as->actions_round << 8)
                               : 0;
    if (as->actions_waiting) return;
    if (n || !doc || asks)
        list_actions(app);
    else
        app_set_status(app, lsp_doc_ready(doc) ? "the language server does not offer this"
                                               : "the language server is not ready yet");
}

// --- formatting -------------------------------------------------------------------

static OpenDoc *od_of(App *app, const LspDoc *doc) {
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i]->lsp == lsp_doc_primary((LspDoc *)doc)) return app->docs.items[i];
    return NULL;
}

// tag: whether the file is to be saved afterwards.
static void on_formatted(void *user, u64 save, LspReply *reply) {
    App *app = user;
    OpenDoc *od = od_of(app, reply->doc);
    if (!od) return;
    if (save) od->format_request = 0;
    ArenaMark scratch = scratch_begin(NULL);
    LspTextEdit *edits;
    Replacement *r;
    u32 n;
    const char *problem = NULL;
    if (reply->error.len)
        problem = "the formatter failed";
    else if (!reply->doc_unchanged)
        problem = "not formatted: the text changed meanwhile";
    else if (reply->result &&
             (!lsp_parse_text_edits(reply->result, lsp_doc_utf8(reply->doc), scratch.arena, &edits,
                                    &n) ||
              !lsp_resolve_edits(buf_text(od->doc->buf), edits, n, scratch.arena, &r)))
        problem = "the formatter sent an invalid edit";
    else if (reply->result && n) {
        predict_not_typing(app, od);
        app_edit_doc(app, od, r, n);
    }
    scratch_end(scratch);
    if (save) {
        // Saving may reload the settings and restart servers: not from here.
        od->format_note = problem ? problem : "";
        od->format_deadline_ns = 1;
    } else if (problem) {
        app_set_status(app, "%s", problem);
    }
}

static u64 request_format(App *app, OpenDoc *od, bool save) {
    if (!lsp_doc_can(od->lsp, "documentFormattingProvider")) return 0;
    const Language *lang = syntax_language(od->syntax);
    LanguageSettings ls = lang ? language_settings(lang) : (LanguageSettings){.use_tabs = -1};
    bool tabs = ls.use_tabs >= 0 ? ls.use_tabs != 0 : app->settings.use_tabs;
    char options[96];
    int n = snprintf(options, sizeof options, "{\"tabSize\":%u,\"insertSpaces\":%s}",
                     ls.indent_width ? ls.indent_width : app->settings.indent_width,
                     tabs ? "false" : "true");
    return lsp_request_doc(od->lsp, "textDocument/formatting",
                           (LspExtra){"options", {options, (usize)n}}, on_formatted, app, save);
}

bool assist_format_then_save(App *app, OpenDoc *od) {
    const Language *lang = od->syntax ? syntax_language(od->syntax) : NULL;
    i8 own = lang ? language_settings(lang).format_on_save : 0;
    if (own ? own < 0 : !app->settings.format_on_save) return false;
    if (od->format_deadline_ns) return true; // already on its way
    od->format_note = "not formatted: the language server did not answer";
    od->format_request = request_format(app, od, true);
    if (od->format_request) od->format_deadline_ns = app->now_ns + FORMAT_TIMEOUT_NS;
    return od->format_request != 0;
}

// --- completion -------------------------------------------------------------------

// Drops the requests of a list on its way: their answers no longer come.
static void menu_cancel_requests(Completion *m, LspDoc *doc) {
    lsp_cancel(doc, m->request);
    for (usize i = 0; i < ARRAY_LEN(m->more_requests); i++) lsp_cancel(doc, m->more_requests[i]);
    m->request = 0;
    memset(m->more_requests, 0, sizeof m->more_requests);
    m->waiting = 0;
}

// The memory of the list shown gives way to that of another list (or of none).
static void menu_take(Completion *m, Arena *arena, Arena *reply_arena) {
    if (m->arena) arena_free(m->arena);
    if (m->reply_arena) arena_free(m->reply_arena);
    for (u32 i = 0; i < m->more_count; i++) arena_free(m->more[i]);
    m->more_count = 0;
    m->arena = arena;
    m->reply_arena = reply_arena;
    m->parts = 0;
}

static void menu_close(App *app) {
    Completion *m = &app->assist.menu;
    if (m->tab) {
        menu_cancel_requests(m, m->tab->od->lsp);
        lsp_cancel(m->tab->od->lsp, m->resolve_request);
    }
    m->request = m->resolve_request = m->resolved = 0;
    m->waiting = 0;
    if (m->open) app->dirty = true;
    m->open = false;
    m->tab = NULL;
    m->items = NULL;
    m->count = 0;
    menu_take(m, NULL, NULL);
}

typedef struct Ranked {
    u32 index;
    i32 score;
} Ranked;

static const LspCompletionItem *g_rank_items;
static int ranked_cmp(const void *a_, const void *b_) {
    const Ranked *a = a_, *b = b_;
    if (a->score != b->score) return a->score > b->score ? -1 : 1;
    int c = str_cmp(g_rank_items[a->index].sort, g_rank_items[b->index].sort);
    return c ? c : a->index < b->index ? -1 : 1;
}

// How much text before the cursor an item replaces now.
static u32 replaced_before(const Completion *m, const LspCompletionItem *it, u32 head) {
    u32 at = buf_anchor_offset(editor_buffer(m->tab->ed), m->at);
    u32 typed = head > at ? head - at : 0;
    return MIN((it->has_range && it->start <= m->at_offset ? m->at_offset - it->start : 0) + typed,
               head);
}

// Narrows the list to what has been typed. Closes the menu when nothing is
// left, or when the cursor has gone elsewhere.
static void menu_filter(App *app) {
    Completion *m = &app->assist.menu;
    Tab *t = m->tab;
    m->seen_revision = editor_revision(t->ed);
    u32 head = head_of(t), at = buf_anchor_offset(editor_buffer(t->ed), m->at);
    u32 word = editor_word_start(t->ed, head);
    SelRange sel = editor_primary(t->ed);
    if (sel.start != sel.end || word > at || editor_word_start(t->ed, at) != word) {
        menu_close(app);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Ranked *ranked = arena_alloc_n(scratch.arena, Ranked, MAX(m->count, 1));
    u32 n = 0, last_before = UINT32_MAX;
    Str typed = {0};
    for (u32 i = 0; i < m->count; i++) {
        u32 before = replaced_before(m, &m->items[i], head);
        if (before != last_before)
            typed = read_text(buf_text(editor_buffer(t->ed)), scratch.arena, head - before, head);
        last_before = before;
        ranked[n].index = i;
        ranked[n].score = 0;
        n += fuzzy_match(typed, m->items[i].filter, &ranked[n].score, NULL);
    }
    g_rank_items = m->items;
    qsort(ranked, n, sizeof *ranked, ranked_cmp);
    array_clear(&m->shown);
    for (u32 i = 0; i < n; i++) array_push(&m->shown, ranked[i].index);
    scratch_end(scratch);
    m->selected = m->first_visible = 0;
    app->dirty = true;
    if (!n) menu_close(app);
}

static void request_completion(App *app, char trigger);
static void request_signature(App *app);

// --- user snippets ----------------------------------------------------------------

#define MAX_SNIPPET_ITEMS 200
#define SNIPPET_KIND 15 // CompletionItemKind.Snippet: "snip" in the list

static Str tab_language(const Tab *t) {
    const Language *lang = t->od->syntax ? syntax_language(t->od->syntax) : NULL;
    return lang ? language_name(lang) : S("plaintext");
}

// The person's snippets, then the project's, read again when a file of either changed. The
// project's are text offered in the list, never run, so they do not wait for trust.
static const UserSnippets *user_snippets(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    const char *dirs[2];
    u32 n = 0;
    dirs[n++] = str_cstr(
        scratch.arena, str_fmt(scratch.arena, "%.*s/snippets", STR_ARG(config_dir(scratch.arena))));
    if (app->root && !app->no_project)
        dirs[n++] = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/.wye/snippets", app->root));
    UserSnippets *set = &app->assist.snippets;
    if (user_snippets_stamp(dirs, n) != set->stamp) {
        user_snippets_load(set, dirs, n);
        if (set->failed) app_set_status(app, "snippets not read: %.*s", STR_ARG(set->error));
        user_snippets_add_builtin(set);
    }
    scratch_end(scratch);
    return set;
}

const UserSnippets *assist_snippets(App *app) {
    return user_snippets(app);
}

static bool has_user_snippets(App *app, const Tab *t) {
    const UserSnippets *set = user_snippets(app);
    for (usize i = 0; i < set->items.len; i++)
        if (user_snippet_applies(&set->items.items[i], tab_language(t))) return true;
    return false;
}

// Adds the snippets whose prefix the text before `at` begins to a list of items, copied into
// the list's arena since the set may be read again while the list is shown.
static void add_snippet_items(App *app, const Tab *t, const Rope *text, u32 at, Arena *arena,
                              LspCompletionItem **items, u32 *count) {
    const UserSnippets *set = user_snippets(app);
    if (!set->items.len) return;
    ArenaMark scratch = scratch_begin(arena);
    u32 start = rope_line_start(text, rope_offset_to_point(text, at).row);
    start = MAX(start, at > 128 ? at - 128 : 0);
    Str before = read_text(text, scratch.arena, start, at);
    u32 word = (u32)before.len;
    while (word > 0 && is_word_byte((u8)before.ptr[word - 1])) word--;
    UserSnippetMatch *m = arena_alloc_n(scratch.arena, UserSnippetMatch, MAX_SNIPPET_ITEMS);
    u32 n = user_snippets_match(set, tab_language(t), before, (u32)before.len - word, m,
                                MAX_SNIPPET_ITEMS);
    // Templates with a context (refactor.c) only where it holds; postfix ones after a dot.
    bool python = str_eq(tab_language(t), S("python"));
    Str whole = python ? rope_to_str(text, scratch.arena) : S("");
    bool contexts = false;
    for (u32 i = 0; i < n; i++) contexts |= m[i].snippet->context != 0;
    u32 word_at = at - ((u32)before.len - word), kept = 0;
    u32 here = contexts ? templates_context(app, (Tab *)t, whole, word_at) : 0;
    for (u32 i = 0; i < n; i++)
        if (user_snippet_in_context(m[i].snippet, here)) m[kept++] = m[i];
    n = kept;
    LspCompletionItem *postfix = NULL;
    u32 np = python ? templates_postfix(app, (Tab *)t, whole, at, arena, &postfix) : 0;
    if (np) {
        LspCompletionItem *all = arena_alloc_n(arena, LspCompletionItem, *count + np);
        if (*count) memcpy(all, *items, *count * sizeof *all);
        memcpy(all + *count, postfix, np * sizeof *all);
        *items = all;
        *count += np;
    }
    if (n) {
        LspCompletionItem *all = arena_alloc_n(arena, LspCompletionItem, *count + n);
        if (*count) memcpy(all, *items, *count * sizeof *all);
        for (u32 i = 0; i < n; i++) {
            const UserSnippet *s = m[i].snippet;
            Str prefix = str_dup(arena, m[i].prefix);
            all[*count + i] = (LspCompletionItem){
                .label = prefix,
                .detail = str_dup(arena, s->description.len ? s->description : s->name),
                .filter = prefix,
                .sort = prefix,
                .insert = str_dup(arena, s->body),
                .documentation = str_dup(arena, s->body),
                .kind = SNIPPET_KIND,
                .snippet = true,
                .has_range = true,
                .start = at - m[i].replace,
                .end = at};
        }
        *items = all;
        *count += n;
    }
    scratch_end(scratch);
}

// A file whose language server does not complete: the snippets alone.
static void snippet_completion(App *app, Tab *t) {
    Completion *m = &app->assist.menu;
    if (m->tab != t) menu_close(app);
    menu_cancel_requests(m, t->od->lsp);
    Arena *arena = arena_new(0);
    LspCompletionItem *items = NULL;
    u32 count = 0, head = head_of(t);
    add_snippet_items(app, t, buf_text(editor_buffer(t->ed)), head, arena, &items, &count);
    menu_take(m, arena, NULL);
    m->tab = t;
    m->at = buf_anchor_at(editor_buffer(t->ed), head, BIAS_LEFT);
    m->at_offset = head;
    m->items = items;
    m->count = count;
    m->incomplete = false;
    m->resolved = 0;
    m->open = count > 0;
    if (m->open)
        menu_filter(app);
    else
        menu_close(app);
}

void act_configure_snippets(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    Tab *t = app_text_tab(app);
    ArenaMark scratch = scratch_begin(NULL);
    Str language = t ? tab_language(t) : S("");
    Str dir = str_fmt(scratch.arena, "%.*s/snippets", STR_ARG(config_dir(scratch.arena)));
    mkdir(str_cstr(scratch.arena, config_dir(scratch.arena)), 0755);
    mkdir(str_cstr(scratch.arena, dir), 0755);
    // Without a file in front, the snippets of every language.
    char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/%.*s.json", STR_ARG(dir),
                                                 STR_ARG(language.len ? language : S("snippets"))));
    Str template = str_fmt(
        scratch.arena,
        "// Snippets%s%.*s, in the .code-snippets format. Saved changes apply at the next "
        "completion.\n"
        "// $1, $2... are tab stops, ${1:name} a placeholder, $0 where the cursor ends.\n{\n"
        "    // \"Print\": {\n"
        "    //     \"prefix\": \"print\",\n"
        "    //     \"body\": [\"printf(\\\"${1:text}\\\\n\\\"$2);\", \"$0\"],\n"
        "    //     \"description\": \"Print a line\"%s\n"
        "    // }\n}\n",
        language.len ? " for " : " for every language", STR_ARG(language),
        language.len ? "" : ",\n    //     \"scope\": \"c,cpp\"");
    if (!os_file_info(path).exists) os_write_file(path, template);
    app_open_path(app, path);
    app->win->focus = FOCUS_EDITOR;
    scratch_end(scratch);
}

// The answer of one of the file's servers that complete. The first answer with items is the
// list, with the person's snippets; the items of the others are added to it as they come.
static void on_completion(void *user, u64 tag, LspReply *reply) {
    App *app = user;
    Completion *m = &app->assist.menu;
    if (!m->tab || tag - tag_of(m->tab) >= LSP_ASK_MAX || !m->waiting) return;
    if (--m->waiting == 0) {
        m->request = 0;
        memset(m->more_requests, 0, sizeof m->more_requests);
    }
    bool first = m->parts == 0;
    Arena *arena = arena_new(0);
    LspCompletionItem *items = NULL;
    bool incomplete = false;
    u32 n = reply->result ? lsp_parse_completion(reply, arena, &items, &incomplete) : 0;
    // The person's snippets come along, for the text the list was asked for.
    if (first && !m->waiting)
        add_snippet_items(app, m->tab, &reply->at.text, m->next_offset, arena, &items, &n);
    if (!n) {
        arena_free(arena);
        // Nothing from this server: the others may still have something.
        if (first && !m->waiting) menu_close(app);
        return;
    }
    if (first) {
        if (m->waiting)
            add_snippet_items(app, m->tab, &reply->at.text, m->next_offset, arena, &items, &n);
        menu_take(m, arena, lsp_reply_keep(reply));
        m->at = m->next_at;
        m->at_offset = m->next_offset;
        m->items = items;
        m->count = n;
        m->incomplete = incomplete;
        m->resolved = 0;
    } else {
        // After the items that are there, which keep their places.
        LspCompletionItem *all = arena_alloc_n(arena, LspCompletionItem, m->count + n);
        memcpy(all, m->items, m->count * sizeof *all);
        memcpy(all + m->count, items, n * sizeof *all);
        m->more[m->more_count++] = arena;
        m->more[m->more_count++] = lsp_reply_keep(reply);
        m->items = all;
        m->count += n;
        m->incomplete = m->incomplete || incomplete;
    }
    m->parts++;
    // Items without a range replace the word before the cursor.
    u32 word = m->at_offset;
    char c;
    while (word > 0 && rope_read(&reply->at.text, word - 1, word, &c) == 1 && is_word_byte((u8)c))
        word--;
    for (u32 i = 0; i < m->count; i++) {
        if (m->items[i].has_range) continue;
        m->items[i].has_range = true;
        m->items[i].start = word;
        m->items[i].end = m->at_offset;
    }
    m->open = true;
    menu_filter(app);
    // A partial list for an older word: what is being typed may be missing.
    if (m->open && !m->waiting && m->incomplete && !reply->doc_unchanged)
        request_completion(app, '_');
}

// The same list when it comes from the host of a shared project: its items
// say how much around the place asked about they replace.
void assist_remote_completion(App *app, u64 request, const struct SessionCompletion *in, u32 count,
                              bool incomplete) {
    Completion *m = &app->assist.menu;
    if (!m->tab || m->request != request || !collab_is_remote(m->tab->od)) return;
    m->request = 0;
    m->waiting = 0;
    m->at = m->next_at;
    m->at_offset = m->next_offset;
    Arena *arena = arena_new(0);
    LspCompletionItem *items = arena_alloc_n(arena, LspCompletionItem, MAX(count, 1));
    for (u32 i = 0; i < count; i++)
        items[i] = (LspCompletionItem){.label = str_dup(arena, in[i].label),
                                       .detail = str_dup(arena, in[i].detail),
                                       .filter = str_dup(arena, in[i].filter),
                                       .sort = str_dup(arena, in[i].sort),
                                       .insert = str_dup(arena, in[i].insert),
                                       .kind = in[i].kind,
                                       .snippet = in[i].snippet,
                                       .has_range = true,
                                       .start = m->at_offset - MIN(in[i].before, m->at_offset),
                                       .end = m->at_offset + in[i].after};
    menu_take(m, arena, NULL);
    m->items = items;
    m->count = count;
    m->incomplete = incomplete;
    m->resolved = 0;
    m->open = true;
    menu_filter(app);
    if (m->open && incomplete && head_of(m->tab) != m->at_offset) request_completion(app, '_');
}

// A SQL file bound to a data source completes from the catalog when no server does.
static bool sql_completes(App *app, const Tab *t) {
    return t && !t->od->multi && !collab_is_remote(t->od) &&
           !lsp_doc_can(t->od->lsp, "completionProvider") && console_is_sql(app, t->od);
}

static bool sql_completion(App *app, Tab *t) {
    Completion *m = &app->assist.menu;
    Arena *arena = arena_new(0);
    LspCompletionItem *items = NULL;
    u32 count = 0;
    if (!console_complete(app, t, arena, &items, &count)) {
        arena_free(arena);
        return false;
    }
    add_snippet_items(app, t, buf_text(editor_buffer(t->ed)), head_of(t), arena, &items, &count);
    if (m->tab != t) menu_close(app);
    menu_cancel_requests(m, t->od->lsp);
    menu_take(m, arena, NULL);
    u32 head = head_of(t);
    m->tab = t;
    m->at = buf_anchor_at(editor_buffer(t->ed), head, BIAS_LEFT);
    m->at_offset = head;
    m->items = items;
    m->count = count;
    m->incomplete = false;
    m->resolved = 0;
    m->open = count > 0;
    if (m->open)
        menu_filter(app);
    else
        menu_close(app);
    return true;
}

static void request_completion(App *app, char trigger) {
    Completion *m = &app->assist.menu;
    Tab *t = app_text_tab(app);
    if (sql_completes(app, t) && sql_completion(app, t)) return;
    bool remote = t && collab_is_remote(t->od);
    if (!t || (!remote && !lsp_doc_can(t->od->lsp, "completionProvider"))) {
        // Without a server that completes, the person's snippets still do.
        if (t && !remote && !t->od->multi && has_user_snippets(app, t)) {
            snippet_completion(app, t);
            return;
        }
        if (!trigger) app_set_status(app, "no language server to ask");
        return;
    }
    // An open menu stays up, filtered, until the new list arrives.
    if (m->tab != t) menu_close(app);
    menu_cancel_requests(m, t->od->lsp);
    char context[64] = "{\"triggerKind\":1}";
    if (trigger && !is_word_byte((u8)trigger))
        snprintf(context, sizeof context, "{\"triggerKind\":2,\"triggerCharacter\":\"%s%c\"}",
                 trigger == '"' || trigger == '\\' ? "\\" : "", trigger);
    u32 head = head_of(t);
    // Every server of the file that completes is asked: their items make one list.
    u64 ids[LSP_ASK_MAX] = {0};
    u32 sent = 1;
    if (remote)
        ids[0] = collab_lsp_request(app, t, SLSP_COMPLETION, head, trigger);
    else
        sent = lsp_request_all_at(t->od->lsp, "textDocument/completion", head,
                                  (LspExtra){"context", str_from_cstr(context)}, on_completion, app,
                                  tag_of(t), ids, LSP_ASK_MAX);
    if (!sent || !ids[0]) return;
    m->tab = t;
    m->request = ids[0];
    memcpy(m->more_requests, ids + 1, sizeof m->more_requests);
    m->waiting = sent;
    m->next_at = buf_anchor_at(editor_buffer(t->ed), head, BIAS_LEFT);
    m->next_offset = head;
}

static LspCompletionItem *selected_item(Completion *m) {
    return m->open && m->selected < m->shown.len ? &m->items[m->shown.items[m->selected]] : NULL;
}

// Edits elsewhere in the file that come with an item, such as an #include.
static void apply_additional(App *app, Tab *t, const JsonValue *v, const BufferSnapshot *at,
                             bool utf8) {
    ArenaMark scratch = scratch_begin(NULL);
    LspTextEdit *edits;
    Replacement *r;
    u32 n;
    if (v && lsp_parse_text_edits(v, utf8, scratch.arena, &edits, &n) && n &&
        lsp_resolve_edits(&at->text, edits, n, scratch.arena, &r)) {
        // They were computed for the text before the completion: follow it.
        Buffer *b = editor_buffer(t->ed);
        for (u32 i = 0; i < n; i++) {
            bool insert = r[i].start == r[i].end;
            Anchor s = snapshot_anchor_at(at, r[i].start, insert ? BIAS_LEFT : BIAS_RIGHT);
            Anchor e = snapshot_anchor_at(at, r[i].end, BIAS_LEFT);
            r[i].start = buf_anchor_offset(b, s);
            r[i].end = MAX(buf_anchor_offset(b, e), r[i].start);
        }
        editor_apply(t->ed, r, n);
        app->dirty = true;
    }
    scratch_end(scratch);
}

static void on_accept_resolved(void *user, u64 tag, LspReply *reply) {
    Tab *t = tab_from(user, tag);
    if (t && reply->result)
        apply_additional(user, t, json_get(reply->result, "additionalTextEdits"), &reply->at,
                         lsp_doc_utf8(reply->doc));
}

// What the variables of a snippet are worth in the tab: its file, the project, the clipboard,
// the comments of its language, and the time and a seed for the random ones.
static SnippetContext snippet_context(App *app, Tab *t, Arena *arena) {
    SnippetContext ctx = {0};
    if (t->od->path) {
        ctx.file_path = str_from_cstr(t->od->path);
        ctx.relative_path = app_display_path(app, t->od, arena);
    }
    ctx.workspace_folder = str_from_cstr(app->root);
    ctx.clipboard = clipboard_get(arena);
    const Language *lang = app_doc_language(app, t->od);
    if (lang) {
        LanguageSettings ls = language_settings(lang);
        ctx.line_comment = str_dup(arena, str_from_cstr(ls.line_comment));
        ctx.block_comment_start = str_dup(arena, str_from_cstr(ls.block_comment[0]));
        ctx.block_comment_end = str_dup(arena, str_from_cstr(ls.block_comment[1]));
    }
    i64 ms = os_wall_ms();
    time_t now = (time_t)(ms / 1000);
    struct tm local;
    ctx.time = (i64)now;
    if (localtime_r(&now, &local)) ctx.utc_offset = (i32)local.tm_gmtoff;
    ctx.random = (u64)ms ^ app->now_ns;
    return ctx;
}

void assist_insert_snippet(App *app, Tab *t, u32 before, Str body) {
    ArenaMark scratch = scratch_begin(NULL);
    SnippetContext ctx = snippet_context(app, t, scratch.arena);
    Snippet sn = editor_expand_snippet(t->ed, scratch.arena, body, &ctx);
    buf_transaction_begin(editor_buffer(t->ed));
    editor_complete(t->ed, before, 0, &sn);
    buf_transaction_end(editor_buffer(t->ed));
    scratch_end(scratch);
}

static void accept_completion(App *app, bool enter) {
    Completion *m = &app->assist.menu;
    LspCompletionItem *it = selected_item(m);
    if (!it) return;
    Tab *t = m->tab;
    // The server that gave the item is the one that knows the rest of it.
    LspDoc *doc = it->doc ? it->doc : t->od->lsp;
    u32 head = head_of(t), before = replaced_before(m, it, head);
    u32 after = it->end > m->at_offset ? it->end - m->at_offset : 0;
    ArenaMark scratch = scratch_begin(NULL);
    // The word is complete already: Enter is just Enter.
    Str typed = read_text(buf_text(editor_buffer(t->ed)), scratch.arena, head - before, head);
    if (!it->snippet && !after && str_eq(typed, it->insert) && !it->additional) {
        menu_close(app);
        if (enter) editor_newline(t->ed);
        scratch_end(scratch);
        return;
    }
    // Imports may only come when the item is resolved; ask before the text
    // changes, so the answer refers to the text the list was made for.
    if (it->raw && !it->additional && lsp_doc_can(doc, "completionProvider.resolveProvider"))
        lsp_request_to(doc, "completionItem/resolve", it->raw, on_accept_resolved, app, tag_of(t));
    BufferSnapshot at = buf_snapshot(editor_buffer(t->ed));
    Snippet sn = {.text = it->insert};
    if (it->snippet) {
        SnippetContext ctx = snippet_context(app, t, scratch.arena);
        sn = editor_expand_snippet(t->ed, scratch.arena, it->insert, &ctx);
    }
    buf_transaction_begin(editor_buffer(t->ed)); // one undo step with the edits that come along
    editor_complete(t->ed, before, after, &sn);
    apply_additional(app, t, it->additional, &at, lsp_doc_utf8(doc));
    buf_transaction_end(editor_buffer(t->ed));
    snapshot_free(&at);
    bool call = sn.count > 1;
    scratch_end(scratch);
    menu_close(app);
    if (call) request_signature(app); // the arguments come next
}

void act_completion(App *app, int delta, int b) {
    UNUSED(b);
    Completion *m = &app->assist.menu;
    if (!m->open || !m->shown.len) return;
    u32 n = (u32)m->shown.len;
    m->selected = (m->selected + n + (u32)delta) % n;
}

static void on_resolved(void *user, u64 tag, LspReply *reply) {
    App *app = user;
    Completion *m = &app->assist.menu;
    m->resolve_request = 0;
    if (!m->open || m->resolved != tag || tag > m->count || !reply->result) return;
    LspCompletionItem *it = &m->items[tag - 1];
    Str doc = lsp_parse_markup_rich(json_get(reply->result, "documentation"), m->arena,
                                    &it->doc_markdown);
    it->documentation = str_dup(m->arena, doc);
    it->detail = str_dup(m->arena, json_str(json_get(reply->result, "detail"), it->detail));
    app->dirty = true;
}

// Documentation of the selected item, when the server sends it on demand.
static void resolve_selected(App *app) {
    Completion *m = &app->assist.menu;
    LspCompletionItem *it = selected_item(m);
    if (!it || !it->raw || it->documentation.len || m->resolve_request) return;
    u64 tag = (u64)(it - m->items) + 1;
    LspDoc *from = it->doc ? it->doc : m->tab->od->lsp;
    if (m->resolved == tag || !lsp_doc_can(from, "completionProvider.resolveProvider")) return;
    m->resolved = tag;
    m->resolve_request =
        lsp_request_to(from, "completionItem/resolve", it->raw, on_resolved, app, tag);
}

// --- hover and signature help -------------------------------------------------------

static void popup_close(App *app, Popup *p) {
    if (p->tab && !p->debug) {
        lsp_cancel(p->tab->od->lsp, p->request);
        for (usize i = 0; i < ARRAY_LEN(p->more_requests); i++)
            lsp_cancel(p->tab->od->lsp, p->more_requests[i]);
    }
    if (p->open) app->dirty = true;
    p->open = false;
    p->box = (RectF){0};
    p->scroll = 0;
    p->tab = NULL;
    p->request = 0;
    memset(p->more_requests, 0, sizeof p->more_requests);
    p->waiting = 0;
}

// Problems under the pointer first, then what the server knows.
static void show_hover(App *app, const LspDiagnostic *d, u32 n, Str info, bool markdown) {
    Popup *p = &app->assist.hover;
    if (!p->waiting) p->request = 0;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = S("");
    for (u32 i = 0; i < n; i++)
        if (d[i].start <= p->end && d[i].end >= p->start)
            text = str_fmt(scratch.arena, "%.*s%.*s\n\n", STR_ARG(text), STR_ARG(d[i].message));
    u32 problems = (u32)str_trim(text).len;
    text = str_trim(str_concat(scratch.arena, text, info));
    if (text.len) {
        set_text(&p->text, text);
        p->markdown = markdown;
        p->strong_start = 0;
        p->strong_end = MIN(problems, (u32)text.len);
        p->open = true;
        p->seen_revision = editor_revision(p->tab->ed);
        app->dirty = true;
    } else {
        if (!p->by_mouse) app_set_status(app, "nothing known about this");
        popup_close(app, p);
    }
    scratch_end(scratch);
}

static void on_hover(void *user, u64 tag, LspReply *reply) {
    App *app = user;
    Popup *p = &app->assist.hover;
    if (!p->tab || tag - tag_of(p->tab) >= LSP_ASK_MAX || !p->waiting) return;
    if (--p->waiting == 0) memset(p->more_requests, 0, sizeof p->more_requests);
    ArenaMark scratch = scratch_begin(NULL);
    LspDiagnostic *d;
    u32 n = lsp_diagnostics(lsp_doc_primary(reply->doc), scratch.arena, &d);
    bool markdown;
    Str info = lsp_parse_markup_rich(json_get(reply->result, "contents"), scratch.arena, &markdown);
    // What each server of the file knows, one under the other in the order they answer.
    Assist *as = &app->assist;
    Str said = str_from_cstr(as->hover_said ? as->hover_said : "");
    if (str_trim(info).len) {
        bool rule = said.len && (markdown || as->hover_said_markdown);
        said = str_fmt(scratch.arena, "%.*s%s%.*s", STR_ARG(said),
                       rule       ? "\n\n---\n\n"
                       : said.len ? "\n\n"
                                  : "",
                       STR_ARG(str_trim(info)));
        set_text(&as->hover_said, said);
        as->hover_said_markdown = as->hover_said_markdown || markdown;
    }
    // A server with nothing to say is not the last word while others have not answered.
    if (said.len || !p->waiting) show_hover(app, d, n, said, as->hover_said_markdown);
    scratch_end(scratch);
}

// The answer of the host's language server, for a file of a shared project.
void assist_remote_hover(App *app, u64 request, Str text) {
    Popup *p = &app->assist.hover;
    if (!p->tab || p->request != request || !collab_is_remote(p->tab->od)) return;
    ArenaMark scratch = scratch_begin(NULL);
    LspDiagnostic *d;
    u32 n = collab_diagnostics(p->tab->od, scratch.arena, &d);
    show_hover(app, d, n, text, false); // the host sends plain text
    scratch_end(scratch);
}

// What to ask the debugger about: the word, after the members it is reached through, as in
// `point.x` or `node->next`.
static Str hover_expression(const Rope *rope, Arena *arena, u32 start, u32 end) {
    u32 from = start;
    while (start - from < 256) {
        char two[2];
        u32 at = from, word;
        if (at >= 1 && rope_read(rope, at - 1, at, two) == 1 && two[0] == '.')
            at -= 1;
        else if (at >= 2 && rope_read(rope, at - 2, at, two) == 2 && two[0] == '-' && two[1] == '>')
            at -= 2;
        else
            break;
        for (word = at;
             word > 0 && rope_read(rope, word - 1, word, two) == 1 && is_word_byte((u8)two[0]);
             word--) {
        }
        if (word == at) break;
        from = word;
    }
    return read_text(rope, arena, from, end);
}

static void on_debug_hover(void *user, bool ok, Str result) {
    App *app = user;
    Assist *as = &app->assist;
    Popup *p = &as->hover;
    if (++as->debug_hovers_answered != as->debug_hovers_asked || !p->tab || !p->debug) return;
    if (!ok || !result.len) {
        if (!p->by_mouse) app_set_status(app, "nothing known about this");
        popup_close(app, p);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str expr = hover_expression(buf_text(p->tab->od->doc->buf), scratch.arena, p->start, p->end);
    set_text(&p->text, str_fmt(scratch.arena, "%.*s = %.*s", STR_ARG(expr), STR_ARG(result)));
    p->markdown = false;
    p->strong_start = 0;
    p->strong_end = (u32)expr.len;
    p->open = true;
    p->seen_revision = editor_revision(p->tab->ed);
    app->dirty = true;
    scratch_end(scratch);
}

// While the program is stopped, the value of what is under the pointer comes from it.
static bool request_debug_hover(App *app, Tab *t, u32 start, u32 end, bool by_mouse) {
    Assist *as = &app->assist;
    Popup *p = &as->hover;
    ArenaMark scratch = scratch_begin(NULL);
    Str expr = hover_expression(buf_text(t->od->doc->buf), scratch.arena, start, end);
    // Set before asking: the answer may come at once.
    *p = (Popup){.tab = t,
                 .text = p->text,
                 .at = buf_anchor_at(editor_buffer(t->ed), start, BIAS_LEFT),
                 .start = start,
                 .end = end,
                 .by_mouse = by_mouse,
                 .debug = true};
    as->debug_hovers_asked++;
    bool asked = debug_hover(app, t->od, expr, on_debug_hover, app);
    if (!asked) {
        as->debug_hovers_asked--;
        popup_close(app, p);
        p->debug = false;
    }
    scratch_end(scratch);
    return asked;
}

static void request_hover(App *app, Tab *t, u32 offset, bool by_mouse) {
    Popup *p = &app->assist.hover;
    const Rope *rope = buf_text(t->od->doc->buf);
    u32 start = editor_word_start(t->ed, offset), end = word_end(rope, offset);
    if (p->tab == t && p->start == start && p->end == end) return; // already there
    popup_close(app, p);
    if (request_debug_hover(app, t, start, end, by_mouse)) return;
    // Every server of the file that knows about the place is asked.
    u64 ids[LSP_ASK_MAX] = {0};
    u32 sent = 1;
    if (collab_is_remote(t->od))
        ids[0] = collab_lsp_request(app, t, SLSP_HOVER, offset, 0);
    else
        sent = lsp_request_all_at(t->od->lsp, "textDocument/hover", offset, NO_EXTRA, on_hover, app,
                                  tag_of(t), ids, LSP_ASK_MAX);
    if (!sent || !ids[0]) return;
    set_text(&app->assist.hover_said, S(""));
    app->assist.hover_said_markdown = false;
    *p = (Popup){.tab = t,
                 .request = ids[0],
                 .more_requests = {ids[1], ids[2], ids[3]},
                 .waiting = collab_is_remote(t->od) ? 0 : sent,
                 .text = p->text,
                 .at = buf_anchor_at(editor_buffer(t->ed), start, BIAS_LEFT),
                 .start = start,
                 .end = end,
                 .by_mouse = by_mouse};
}

// The word under the pointer; false over empty space.
static bool word_under_mouse(App *app, Tab **tab, u32 *offset) {
    f32 x = app->assist.mouse_x, y = app->assist.mouse_y;
    Tab *t = app_text_tab(app);
    if (!t || app->win->picker.open || app->win->drag_tab ||
        !rect_contains(app->win->active_pane->content, x, y) || x < t->view.text_x ||
        t->view.cell_w <= 0)
        return false;
    u32 at = eview_hit(&t->view, x - t->view.cell_w * 0.5f, y);
    DisplayPoint p = dmap_offset_to_point(editor_display(t->ed), at, BIAS_RIGHT);
    f64 left = t->view.text_x + p.col * (f64)t->view.cell_w - t->view.scroll_x;
    f64 top = t->view.area.y + eview_row_y(&t->view, p.row) - t->view.scroll_y;
    char c;
    if (x < left - 1 || x > left + 2 * (f64)t->view.cell_w || y < top || y > top + t->view.line_h ||
        rope_read(buf_text(t->od->doc->buf), at, MIN(at + 1, buf_len(t->od->doc->buf)), &c) != 1 ||
        !is_word_byte((u8)c))
        return false;
    *tab = t;
    *offset = at;
    return true;
}

static void hover_tick(App *app) {
    Assist *as = &app->assist;
    Popup *p = &as->hover;
    if (p->tab && p->open && editor_revision(p->tab->ed) != p->seen_revision) popup_close(app, p);
    if (!as->mouse_ns) return;
    Tab *t;
    u32 at;
    bool over = word_under_mouse(app, &t, &at);
    // The pointer may leave the word for the box, to read on or to scroll it:
    // the box, a margin around it, and the way there along the word's row.
    f32 mx = as->mouse_x, my = as->mouse_y, slack = roundf(8 * app->win->scale);
    RectF grown = {p->box.x - slack, p->box.y - slack, p->box.w + 2 * slack, p->box.h + 2 * slack};
    bool on_box = p->open && p->box.w > 0 &&
                  (rect_contains(grown, mx, my) ||
                   (mx >= grown.x && mx <= grown.x + grown.w && my >= p->word_y - slack &&
                    my <= p->word_y + p->word_h + slack));
    if (on_box) return;
    if (p->tab && p->by_mouse && (!over || t != p->tab || at < p->start || at > p->end))
        popup_close(app, p);
    if (app->now_ns - as->mouse_ns < MOUSE_REST_NS) return;
    as->mouse_ns = 0; // once per rest
    if (over && !as->menu.open &&
        (lsp_doc_can(t->od->lsp, "hoverProvider") || collab_is_remote(t->od) || debug_running(app)))
        request_hover(app, t, at, true);
}

static void on_signature(void *user, u64 tag, LspReply *reply) {
    App *app = user;
    Popup *p = &app->assist.signature;
    if (!p->tab || tag_of(p->tab) != tag) return;
    p->request = 0;
    ArenaMark scratch = scratch_begin(NULL);
    LspSignature sig;
    if (reply->result && lsp_parse_signature(reply->result, scratch.arena, &sig)) {
        Str text = sig.label;
        if (sig.count > 1)
            text = str_fmt(scratch.arena, "%.*s   (%u of %u)", STR_ARG(text), sig.index + 1,
                           sig.count);
        set_text(&p->text, text);
        p->strong_start = sig.param_start;
        p->strong_end = sig.param_end;
        p->open = true;
        app->dirty = true;
    } else {
        popup_close(app, p);
    }
    scratch_end(scratch);
}

static void request_signature(App *app) {
    Popup *p = &app->assist.signature;
    Tab *t = app_text_tab(app);
    if (!t || !lsp_doc_can(t->od->lsp, "signatureHelpProvider")) return;
    if (p->tab != t) popup_close(app, p);
    lsp_cancel(t->od->lsp, p->request);
    p->tab = t;
    p->seen_revision = editor_revision(t->ed);
    p->at = buf_anchor_at(editor_buffer(t->ed), head_of(t), BIAS_LEFT);
    p->request = lsp_request_at(t->od->lsp, "textDocument/signatureHelp", head_of(t), NO_EXTRA,
                                on_signature, app, tag_of(t));
    if (!p->request) popup_close(app, p);
}

// --- typing -----------------------------------------------------------------------

void assist_typed(App *app, Str text) {
    Assist *as = &app->assist;
    Completion *m = &as->menu;
    Tab *t = app_text_tab(app);
    popup_close(app, &as->hover);
    // Which characters ask the host's server is not known here: these do.
    bool remote = t && collab_is_remote(t->od) && text.len;
    bool sql = !remote && sql_completes(app, t);
    // Where no server completes, a word may still begin one of the person's snippets (or a
    // postfix template's key); anything else typed closes their list.
    bool snippets = t && !remote && !sql && text.len && !t->od->multi &&
                    (is_word_byte((u8)text.ptr[0]) || m->open) &&
                    !lsp_doc_can(t->od->lsp, "completionProvider") && has_user_snippets(app, t);
    if (!t || (!t->od->lsp && !remote && !sql && !snippets) || text.len == 0) return;
    char c = text.ptr[0];
    bool trigger = remote ? c == '.' || c == ':' || c == '>'
                   : sql  ? c == '.'
                          : lsp_doc_trigger(t->od->lsp, "completionProvider", c);
    if (text.len == 1 && trigger) {
        menu_close(app);
        request_completion(app, c);
    } else if (is_word_byte((u8)c)) {
        u32 head = head_of(t), word = editor_word_start(t->ed, head);
        char first = c;
        rope_read(buf_text(editor_buffer(t->ed)), word, word + 1, &first);
        bool number = first >= '0' && first <= '9';
        // A list on its way, or complete, only needs filtering.
        bool enough = m->tab == t && (m->request || (m->open && !m->incomplete));
        if (!number && !enough) request_completion(app, c);
    } else {
        menu_close(app);
    }
    if (!remote && !sql && text.len == 1 && lsp_doc_trigger(t->od->lsp, "signatureHelpProvider", c))
        request_signature(app);
    if (!remote && !sql && text.len == 1) lspx_typed(app, t, c);
}

void assist_close(App *app) {
    menu_close(app);
    popup_close(app, &app->assist.hover);
    popup_close(app, &app->assist.signature);
}

bool assist_mouse_down(App *app, const Event *ev) {
    Completion *m = &app->assist.menu;
    for (usize i = 0; i < app->assist.links.len; i++) {
        const DocLink *link = &app->assist.links.items[i];
        if (!rect_contains(link->rect, ev->x, ev->y)) continue;
        char href[sizeof link->href];
        memcpy(href, link->href, sizeof href);
        assist_close(app);
        lspx_open_target(app, str_from_cstr(href));
        return true;
    }
    if (m->open && rect_contains(m->list, ev->x, ev->y)) {
        u32 row = m->first_visible + (u32)((ev->y - m->list.y) / m->row_h);
        if (row < m->shown.len) {
            m->selected = row;
            accept_completion(app, false);
        }
        return true;
    }
    // A click on the documentation leaves it open.
    Popup *h = &app->assist.hover;
    if (h->open && rect_contains(h->box, ev->x, ev->y)) return true;
    assist_close(app);
    return false;
}

static void doc_link_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Assist *as = &app->assist;
    if (item->ref >= as->link_choices.len) return;
    char href[sizeof as->link_choices.items[0].href];
    memcpy(href, as->link_choices.items[item->ref].href, sizeof href);
    assist_close(app);
    lspx_open_target(app, str_from_cstr(href));
}

bool assist_open_doc_link(App *app) {
    Assist *as = &app->assist;
    // The links drawn change with every frame: those to choose from are kept apart. A link
    // cut over two lines is drawn twice: one entry per target.
    array_clear(&as->link_choices);
    for (usize i = 0; i < as->links.len; i++) {
        bool seen = false;
        for (usize k = 0; k < as->link_choices.len && !seen; k++)
            seen = !strcmp(as->link_choices.items[k].href, as->links.items[i].href);
        if (!seen) array_push(&as->link_choices, as->links.items[i]);
    }
    usize n = as->link_choices.len;
    if (!n) return false;
    if (n == 1) {
        doc_link_answer(app, &(PickItem){.ref = 0}, S(""));
        return true;
    }
    array_clear(&app->win->picker.all);
    for (usize i = 0; i < n; i++) {
        PickItem item = {.ref = (u32)i};
        snprintf(item.label, sizeof item.label, "%s", as->link_choices.items[i].href);
        snprintf(item.detail, sizeof item.detail, "%s", as->link_choices.items[i].text);
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app, "Links in the documentation", doc_link_answer);
    return true;
}

bool assist_scroll(App *app, const Event *ev) {
    Popup *h = &app->assist.hover;
    if (!h->open || !rect_contains(h->box, ev->x, ev->y)) return false;
    h->scroll = CLAMP(h->scroll + ev->scroll_y, 0, h->max_scroll);
    app->dirty = true;
    return true;
}

// --- hints and colors ---------------------------------------------------------------

static void on_hints(void *user, u64 tag, LspReply *reply) {
    App *app = user;
    Tab *t = tab_from(app, tag);
    if (!t) return;
    t->hint_request = 0;
    if (reply->error.len || !app->settings.inlay_hints) return;
    ArenaMark scratch = scratch_begin(NULL);
    LspHint *hints;
    u32 n = lsp_parse_hints(reply, scratch.arena, &hints);
    InlaySpec *inlays = arena_alloc_n(scratch.arena, InlaySpec, MAX(n, 1));
    for (u32 i = 0; i < n; i++) {
        Anchor a = snapshot_anchor_at(&reply->at, hints[i].offset, BIAS_RIGHT);
        inlays[i] = (InlaySpec){buf_anchor_offset(editor_buffer(t->ed), a), hints[i].text};
    }
    dmap_set_inlays(editor_display(t->ed), inlays, n);
    agent_inlays_replaced(app, t);
    scratch_end(scratch);
    app->dirty = true;
}

// Hints for what is on screen and a margin around it, once typing pauses.
static void hint_tick(App *app, Tab *t) {
    if (!app->settings.inlay_hints || t->view.line_h <= 0 ||
        !lsp_doc_can(t->od->lsp, "inlayHintProvider"))
        return;
    const Rope *rope = buf_text(t->od->doc->buf);
    DisplayMap *dm = editor_display(t->ed);
    u32 top = eview_row_at(&t->view, t->view.scroll_y, NULL);
    u32 bottom = top + (u32)(t->view.area.h / t->view.line_h) + 1;
    u32 first = rope_offset_to_point(rope, dmap_point_to_offset(dm, (DisplayPoint){top, 0})).row;
    u32 last = rope_offset_to_point(rope, dmap_point_to_offset(dm, (DisplayPoint){bottom, 0})).row;
    usize edits = buf_text_edit_count(t->od->doc->buf);
    if (edits != t->hint_edits) {
        t->hint_edits = edits;
        t->hint_due_ns = app->now_ns + EDIT_REST_NS;
    }
    bool covered = t->hint_last && first >= t->hint_first && last <= t->hint_last;
    if (covered && (!t->hint_due_ns || app->now_ns < t->hint_due_ns)) return;
    lsp_cancel(t->od->lsp, t->hint_request);
    t->hint_first = first > HINT_MARGIN_ROWS ? first - HINT_MARGIN_ROWS : 0;
    t->hint_last = last + HINT_MARGIN_ROWS;
    t->hint_due_ns = 0;
    t->hint_request = lsp_request_range(
        t->od->lsp, "textDocument/inlayHint", rope_line_start(rope, t->hint_first),
        rope_line_end(rope, MIN(t->hint_last, rope_line_count(rope) - 1)), NO_EXTRA, on_hints, app,
        tag_of(t));
}

static void hint_panes(App *app, Pane *p) {
    if (p->split) {
        hint_panes(app, p->a);
        hint_panes(app, p->b);
    } else if (p->tabs.len && p->tabs.items[p->active]->kind == TAB_TEXT) {
        hint_tick(app, p->tabs.items[p->active]);
    }
}

static void hint_clear(App *app, Tab *t) {
    UNUSED(app);
    lsp_cancel(t->od->lsp, t->hint_request);
    t->hint_request = t->hint_due_ns = 0;
    t->hint_first = t->hint_last = 0;
    dmap_set_inlays(editor_display(t->ed), NULL, 0);
}

static void drop_tokens(OpenDoc *od) {
    if (od->token_arena) arena_free(od->token_arena);
    od->token_arena = NULL;
    od->tokens = NULL;
    od->token_count = 0;
}

// Moves the tokens along with the edits made since they were computed; a
// token that was edited loses its color until new ones arrive.
static void shift_tokens(OpenDoc *od) {
    usize count;
    const TextEdit *log = buf_text_edits(od->doc->buf, od->token_edits, &count);
    od->token_edits += count;
    if (!od->token_count) return;
    for (usize e = 0; e < count; e++) {
        u32 start = log[e].start, end = start + log[e].old_len, lo = 0, hi = od->token_count;
        while (lo < hi) {
            u32 mid = (lo + hi) / 2;
            if (od->tokens[mid].end < start)
                lo = mid + 1;
            else
                hi = mid;
        }
        u32 out = lo;
        for (u32 i = lo; i < od->token_count; i++) {
            LspToken t = od->tokens[i];
            if (t.start >= end) {
                t.start = t.start - log[e].old_len + log[e].new_len;
                t.end = t.end - log[e].old_len + log[e].new_len;
            } else if (t.end > start) {
                continue;
            }
            od->tokens[out++] = t;
        }
        od->token_count = out;
    }
}

// tag: the number of text edits when the tokens were asked for.
static void on_tokens(void *user, u64 tag, LspReply *reply) {
    App *app = user;
    OpenDoc *od = od_of(app, reply->doc);
    if (!od) return;
    od->token_request = 0;
    if (!reply->result) return;
    drop_tokens(od);
    od->token_arena = arena_new(0);
    od->token_count = lsp_parse_tokens(reply, od->token_arena, &od->tokens);
    od->token_edits = (usize)tag;
    shift_tokens(od);
    app->dirty = true;
}

static void token_tick(App *app, OpenDoc *od) {
    usize edits = buf_text_edit_count(od->doc->buf);
    if (edits != od->token_edits) {
        shift_tokens(od);
        od->token_due_ns = app->now_ns + EDIT_REST_NS;
    }
    if (!od->token_due_ns || app->now_ns < od->token_due_ns || !lsp_doc_ready(od->lsp)) return;
    od->token_due_ns = 0;
    if (!app->settings.semantic_highlighting || buf_len(od->doc->buf) > MAX_TOKEN_BYTES ||
        !lsp_doc_can(od->lsp, "semanticTokensProvider.full")) {
        drop_tokens(od);
        return;
    }
    lsp_cancel(od->lsp, od->token_request);
    od->token_request = lsp_request_doc(od->lsp, "textDocument/semanticTokens/full", NO_EXTRA,
                                        on_tokens, app, (u64)edits);
}

// --- trust ------------------------------------------------------------------------
// Some servers run the project's own code just by being started in it: cargo
// build scripts, mix.exs. That needs a yes first, once per folder.

static Str parent_folder(Str path) {
    usize slash = 0;
    for (usize i = 0; i < path.len; i++)
        if (path.ptr[i] == '/') slash = i;
    return str_sub(path, 0, slash);
}

// The folder above the project is offered too when it is one below the home
// folder: trusting all of the home would include the downloads.
static bool parent_is_safe(Str parent) {
    const char *home = getenv("HOME");
    Str h = str_from_cstr(home ? home : "");
    return h.len > 1 && parent.len > h.len + 1 && str_starts_with(parent, h) &&
           parent.ptr[h.len] == '/';
}

void app_trust_changed(App *app) {
    if (app->lsp) lsp_set_trusted(app->lsp, config_is_trusted(str_from_cstr(app->root)));
    python_refresh(app);
    git_refresh(app);
}

bool app_trust(App *app, Str folder) {
    if (!config_trust(folder)) {
        app_set_status(app, "not trusted: the list of trusted folders cannot be written: %s",
                       strerror(errno));
        return false;
    }
    app_trust_changed(app);
    return true;
}

static void trust_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 0) return;
    Str root = str_from_cstr(app->root);
    app_trust(app, item->ref == 2 ? parent_folder(root) : root);
}

static void ask_trust(App *app) {
    const char *server = app->lsp ? lsp_wants_trust(app->lsp) : NULL;
    if (!server) {
        // No server waits: git may, or the project's own Python.
        if (!git_ask_trust(app) && !python_ask_trust(app))
            app_set_status(app, "nothing here needs it");
        return;
    }
    Str root = str_from_cstr(app->root), parent = parent_folder(root);
    char title[160], all[320];
    snprintf(title, sizeof title, "%s runs code from this project. Do you trust its authors?",
             server);
    snprintf(all, sizeof all, "Trust every project in %.*s", (int)MIN(parent.len, 280), parent.ptr);
    // "Not now" comes first: an Enter meant for the editor must not say yes.
    const char *choices[] = {"Not now", "Trust this folder", all};
    app_ask(app, title, choices, parent_is_safe(parent) ? 3 : 2, trust_answer);
}

// --- life -------------------------------------------------------------------------

static void host_wake(void *user) {
    platform_wake();
}

static void host_message(void *user, Str text) {
    app_set_status(user, "%.*s", STR_ARG(text));
}

void assist_init(App *app) {
    if (app->opt.no_lsp || app->no_project) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *dir = str_cstr(scratch.arena, config_dir(scratch.arena));
    char *logs = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/logs", dir));
    mkdir(dir, 0755);
    mkdir(logs, 0755);
    LspHost host = {app, host_wake, host_message, host_apply_edit};
    app->lsp = lsp_new(host, app->root, logs, app->pool);
    lsp_set_trusted(app->lsp, config_is_trusted(str_from_cstr(app->root)));
    scratch_end(scratch);
}

// The folders added to the project, told to the servers whenever they change.
static void follow_folders(App *app) {
    u64 h = 14695981039346656037ull ^ app->folder_count;
    for (u32 i = 0; i < app->folder_count; i++)
        for (const char *c = app->folders[i]; *c; c++) h = (h ^ (u8)*c) * 1099511628211ull;
    if (app->assist.folders_told == app->lsp && app->assist.folders_hash == h) return;
    app->assist.folders_told = app->lsp;
    app->assist.folders_hash = h;
    lsp_set_folders(app->lsp, (const char *const *)app->folders, app->folder_count);
}

void assist_attach(App *app, OpenDoc *od) {
    const Language *lang = syntax_language(od->syntax);
    // A file still loading is told to its server once its text is in (large_files.c).
    if (!app->lsp || !od->path || !lang || od->load) return;
    follow_folders(app); // a file of an added folder needs to know it is one
    od->lsp = lsp_doc_open(app->lsp, language_name(lang), od->path, od->doc->buf);
    od->token_edits = buf_text_edit_count(od->doc->buf);
    od->token_due_ns = od->lsp ? 1 : 0; // as soon as the server is ready
}

void assist_detach(App *app, OpenDoc *od) {
    Assist *as = &app->assist;
    if ((as->menu.tab && as->menu.tab->od == od) || (as->hover.tab && as->hover.tab->od == od) ||
        (as->signature.tab && as->signature.tab->od == od))
        assist_close(app);
    if (as->actions_od == od) as->actions_od = NULL;
    lsp_doc_close(od->lsp);
    od->lsp = NULL;
    od->token_request = od->format_request = 0;
    drop_tokens(od);
    lspx_doc_free(od); // its requests went with the document
}

// A group outlives the tabs of its files: the "Changes" tab holds the ones nobody looks at, and
// lets go of them when it closes.
void assist_doc_dropped(App *app, const OpenDoc *od) {
    for (usize i = 0; i < app->assist.groups.len; i++)
        for (u32 k = 0; k < app->assist.groups.items[i].count; k++)
            if (app->assist.groups.items[i].parts[k].od == od)
                app->assist.groups.items[i].parts[k].od = NULL;
}

void assist_tab_closed(App *app, Tab *t) {
    Assist *as = &app->assist;
    if (as->menu.tab == t || as->hover.tab == t || as->signature.tab == t) assist_close(app);
    lsp_cancel(t->od->lsp, t->hint_request);
}

void assist_configure(App *app, const JsonValue *settings) {
    if (app->lsp) {
        ArenaMark scratch = scratch_begin(NULL);
        lsp_set_downloads(app->lsp, str_cstr(scratch.arena, config_data_dir(scratch.arena)),
                          app->settings.download_language_servers);
        scratch_end(scratch);
    }
    // The servers of extensions' languages count as settings the person can override.
    ArenaMark merge = scratch_begin(NULL);
    bool changed =
        app->lsp &&
        lsp_configure(app->lsp, ext_lsp_config(app, json_get(settings, "lsp"), merge.arena));
    scratch_end(merge);
    if (changed) {
        for (usize i = 0; i < app->docs.len; i++) {
            assist_detach(app, app->docs.items[i]);
            assist_attach(app, app->docs.items[i]);
        }
        lsp_restart(app->lsp);
    }
    // Whatever the settings now say about hints and colors takes effect.
    for (usize i = 0; i < app->docs.len; i++) app->docs.items[i]->token_due_ns = 1;
    if (app->win->root_pane && !app->settings.inlay_hints) app_each_editor_tab(app, hint_clear);
}

void assist_tick(App *app) {
    if (!app->lsp) {
        // Without language servers, hover still shows what the debugger knows.
        if (app->win->focus != FOCUS_EDITOR) assist_close(app);
        hover_tick(app);
        return;
    }
    Assist *as = &app->assist;
    follow_folders(app);
    bool heard = lsp_poll(app->lsp);
    if (heard) app->dirty = true;
    // Only when a server said something, or what the view lists was changed in the settings.
    if (heard || as->problems_warnings != app->settings.problems_include_warnings)
        problems_follow(app);
    if (!as->trust_asked && !app->win->picker.open && lsp_wants_trust(app->lsp)) {
        as->trust_asked = true;
        ask_trust(app);
    }
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->lsp) token_tick(app, od);
        if (od->format_deadline_ns && app->now_ns > od->format_deadline_ns) {
            const char *note = od->format_note;
            if (app_save_now(app, od) && *note) app_set_status(app, "saved; %s", note);
        }
    }
    hint_panes(app, app->win->root_pane);
    lspx_tick(app);
    if (app->win->focus != FOCUS_EDITOR) assist_close(app);
    if (as->menu.open && editor_revision(as->menu.tab->ed) != as->menu.seen_revision)
        menu_filter(app);
    resolve_selected(app);
    hover_tick(app);
    // The active parameter follows the cursor.
    if (as->signature.open && editor_revision(as->signature.tab->ed) != as->signature.seen_revision)
        request_signature(app);
}

void assist_shutdown(App *app) {
    Assist *as = &app->assist;
    assist_close(app);
    lsp_free(app->lsp);
    app->lsp = NULL;
    clear_places(app);
    for (usize i = 0; i < as->back.len; i++) free(as->back.items[i].path);
    for (usize i = 0; i < as->forward.len; i++) free(as->forward.items[i].path);
    for (usize i = 0; i < as->groups.len; i++) free(as->groups.items[i].parts);
    array_free(&as->places);
    array_free(&as->back);
    array_free(&as->forward);
    array_free(&as->groups);
    array_free(&as->menu.shown);
    user_snippets_free(&as->snippets);
    free(as->hover.text);
    free(as->hover_said);
    free(as->signature.text);
    actions_clear(as);
    array_free(&as->actions_arenas);
    array_free(&as->actions);
    array_free(&as->links);
    array_free(&as->link_choices);
    for (usize i = 0; i < as->code_styles.len; i++) free(as->code_styles.items[i].styles);
    array_free(&as->code_styles);
}

// --- actions ----------------------------------------------------------------------

void act_lsp(App *app, int what, int b) {
    switch (what) { // what works without a server
    case LSP_BACK:
        go_history(app, false);
        return;
    case LSP_FORWARD:
        go_history(app, true);
        return;
    case LSP_ACCEPT:
        accept_completion(app, b != 0);
        return;
    case LSP_COMPLETE: {
        // Without a server, a SQL file of a data source still completes, and so do the
        // person's snippets.
        Tab *t = app_text_tab(app);
        bool snippets = t && !collab_is_remote(t->od) && !t->od->multi &&
                        !lsp_doc_can(t->od->lsp, "completionProvider") && has_user_snippets(app, t);
        if (sql_completes(app, t) || snippets) {
            menu_close(app);
            request_completion(app, 0);
            return;
        }
        break;
    }
    case LSP_TOGGLE_HINTS:
        app->settings.inlay_hints = !app->settings.inlay_hints;
        if (!app->settings.inlay_hints) app_each_editor_tab(app, hint_clear);
        app_set_status(app, "inlay hints %s", app->settings.inlay_hints ? "on" : "off");
        return;
    default:
        break;
    }
    // A file of a shared project: the host's server is asked, for what the
    // session carries.
    // While a program is stopped, hover asks it first, with or without a language server.
    Tab *shown = app_text_tab(app);
    if (what == LSP_HOVER && shown && debug_running(app) && !shown->od->multi &&
        !collab_is_remote(shown->od)) {
        popup_close(app, &app->assist.hover);
        u32 head = head_of(shown);
        const Rope *rope = buf_text(shown->od->doc->buf);
        if (request_debug_hover(app, shown, editor_word_start(shown->ed, head),
                                word_end(rope, head), false))
            return;
    }
    Tab *guest = app_text_tab(app);
    if (guest && collab_is_remote(guest->od) && what != LSP_RESTART && what != LSP_TRUST &&
        what != LSP_PROBLEMS && what != LSP_PROJECT_SYMBOLS) {
        if (what == LSP_PROBLEM_NEXT) {
            next_problem(app, b != 0);
        } else if (what == LSP_HOVER) {
            popup_close(app, &app->assist.hover);
            request_hover(app, guest, head_of(guest), false);
        } else if (what == LSP_COMPLETE) {
            menu_close(app);
            request_completion(app, 0);
        } else if (what == LSP_DEFINITION) {
            collab_definition(app, guest, head_of(guest));
        } else {
            app_set_status(app, "the host's language server is asked only for hover, "
                                "completion and definitions");
        }
        return;
    }
    if (what == LSP_TRUST) {
        ask_trust(app);
        return;
    }
    // Wye's own problems and their fixes are there without language servers.
    Tab *own = app_text_tab(app);
    if (own && what == LSP_PROBLEM_NEXT) {
        next_problem(app, b != 0);
        return;
    }
    if (own && what == LSP_CODE_ACTION && !own->od->multi && !app->lsp) {
        request_code_actions(app, own, NULL);
        return;
    }
    if (!app->lsp) {
        app_set_status(app, "language servers are off");
        return;
    }
    if (what == LSP_RESTART) {
        lsp_restart(app->lsp);
        app_set_status(app, "restarting language servers");
        return;
    }
    if (what == LSP_PROBLEMS) {
        show_problems(app);
        return;
    }
    if (what == LSP_PROJECT_SYMBOLS) {
        if (any_ready_doc(app))
            picker_open(app, PICK_PROJECT_SYMBOLS, "Go to symbol in project", place_answer);
        else
            app_set_status(app, "no language server to ask: open a source file first");
        return;
    }
    Tab *t = own;
    if (!t) return;
    // In excerpts, questions about a name go to the file it is in.
    u32 head;
    OpenDoc *source = multi_source_at(app, t, head_of(t), &head);
    if (!source) return;
    if (t->od->multi && what != LSP_DEFINITION && what != LSP_TYPE_DEFINITION &&
        what != LSP_IMPLEMENTATION && what != LSP_REFERENCES && what != LSP_RENAME) {
        app_set_status(app, "open the file first (Alt+Enter)");
        return;
    }
    if (source->light && !source->lsp) {
        source->light = false;
        if (!source->syntax) app_wake_doc(app, source);
        assist_attach(app, source);
    }
    LspDoc *doc = source->lsp;
    // Wye's own fixes do not wait for a server.
    if (what == LSP_CODE_ACTION && source == t->od) {
        request_code_actions(app, t, doc);
        return;
    }
    if (!lsp_doc_ready(doc)) {
        app_set_status(app, doc ? "the language server is not ready yet"
                                : "no language server for this file");
        return;
    }
    static const struct {
        const char *method, *capability;
    } jumps[] = {[LSP_DEFINITION] = {"textDocument/definition", "definitionProvider"},
                 [LSP_TYPE_DEFINITION] = {"textDocument/typeDefinition", "typeDefinitionProvider"},
                 [LSP_IMPLEMENTATION] = {"textDocument/implementation", "implementationProvider"}};
    static const char *const needs[] = {[LSP_HOVER] = "hoverProvider",
                                        [LSP_REFERENCES] = "referencesProvider",
                                        [LSP_SYMBOLS] = "documentSymbolProvider",
                                        [LSP_RENAME] = "renameProvider",
                                        [LSP_CODE_ACTION] = "codeActionProvider",
                                        [LSP_FORMAT] = "documentFormattingProvider",
                                        [LSP_SIGNATURE] = "signatureHelpProvider",
                                        [LSP_COMPLETE] = "completionProvider"};
    bool jump = (usize)what < ARRAY_LEN(jumps) && jumps[what].method;
    const char *need = jump                             ? jumps[what].capability
                       : (usize)what < ARRAY_LEN(needs) ? needs[what]
                                                        : NULL;
    if (need && !lsp_doc_can(doc, need)) {
        app_set_status(app, "the language server does not offer this");
        return;
    }
    if (jump) {
        lsp_request_at(doc, jumps[what].method, head, NO_EXTRA, on_definition, app, 0);
    } else if (what == LSP_REFERENCES) {
        lsp_request_at(doc, "textDocument/references", head,
                       (LspExtra){"context", S("{\"includeDeclaration\":true}")}, on_references,
                       app, 0);
    } else if (what == LSP_SYMBOLS) {
        lsp_request_doc(doc, "textDocument/documentSymbol", NO_EXTRA, on_symbols, app, tag_of(t));
    } else if (what == LSP_HOVER) {
        popup_close(app, &app->assist.hover);
        request_hover(app, t, head, false);
    } else if (what == LSP_CODE_ACTION) {
        request_code_actions(app, t, doc);
    } else if (what == LSP_FORMAT) {
        request_format(app, t->od, false);
    } else if (what == LSP_SIGNATURE) {
        request_signature(app);
    } else if (what == LSP_COMPLETE) {
        menu_close(app);
        request_completion(app, 0);
    } else if (what == LSP_RENAME) {
        const Rope *rope = buf_text(t->od->doc->buf);
        ArenaMark scratch = scratch_begin(NULL);
        Str word = read_text(rope, scratch.arena, editor_word_start(t->ed, head_of(t)),
                             word_end(rope, head_of(t)));
        if (word.len) assist_ask_rename(app, word);
        // A server that prepares renames says whether this can be renamed, and to start from what.
        bool asked = lspx_prepare_rename(app, t, source, head, word);
        if (!word.len && !asked) {
            app_set_status(app, "put the cursor on a name to rename it");
        }
        scratch_end(scratch);
    }
}

// --- drawing ----------------------------------------------------------------------

// Where a buffer offset is on screen: its left edge and the top of its row.
static void draw_box(App *app, RectF r) {
    Color fill = g_theme.popup;
    fill.a = 1; // the panel color lets a little of what is behind show through
    gfx_rect_styled(app->win->renderer, r, fill, px(app, UI_RADIUS_CARD), ui_hair(app),
                    g_theme.popup_border);
}

typedef struct TextLine {
    Str text;
    u32 start; // in the whole text
} TextLine;

// Breaks text into lines of at most `cols` cells (counting bytes, which is
// exact for code and only breaks other text a little early).
static u32 wrap_lines(Str text, u32 cols, TextLine *out, u32 max) {
    u32 n = 0;
    usize pos = 0;
    while (pos <= text.len && n < max) {
        usize eol = str_find_char(str_sub(text, pos, text.len), '\n');
        usize end = eol == STR_NPOS ? text.len : pos + eol, next = end + 1;
        if (end - pos > cols) {
            usize cut = pos + cols;
            while (cut > pos && !utf8_is_boundary((u8)text.ptr[cut])) cut--;
            usize space = cut;
            while (space > pos && text.ptr[space] != ' ') space--;
            end = space > pos ? space : cut;
            next = space > pos ? space + 1 : cut;
        }
        out[n++] = (TextLine){str_sub(text, pos, end), (u32)pos};
        pos = next;
    }
    return n;
}

static void draw_lines(App *app, const TextLine *lines, u32 n, f32 x, f32 y, f32 right, Color color,
                       u32 strong_start, u32 strong_end, Color strong) {
    FontMetrics m = fontset_metrics(app->win->fonts);
    for (u32 i = 0; i < n; i++, y += m.line_height) {
        Str s = lines[i].text;
        u32 a = CLAMP(strong_start, lines[i].start, lines[i].start + (u32)s.len) - lines[i].start;
        u32 b = CLAMP(strong_end, lines[i].start, lines[i].start + (u32)s.len) - lines[i].start;
        f32 at = draw_text(app->win->renderer, app->win->fonts, str_sub(s, 0, a), x, y + m.baseline,
                           color, x, right);
        at = draw_text(app->win->renderer, app->win->fonts, str_sub(s, a, b), at, y + m.baseline,
                       strong, x, right);
        draw_text(app->win->renderer, app->win->fonts, str_sub(s, b, s.len), at, y + m.baseline,
                  color, x, right);
    }
}

// --- Markdown in a box ------------------------------------------------------------
// Hovers and documentation come as Markdown. It is laid out for a small box
// of monospace text: headings in bold, code set apart and colored by its language, lists
// with their marks, links by their text, which a click follows.

typedef struct RichRun {
    Str text;
    Color color;
    u8 style;
    Str href; // a link's target, or empty
} RichRun;

typedef struct RichLine {
    u32 first, count;
    bool code; // a line of a code block: it gets a background
} RichLine;

typedef struct Rich {
    App *app;
    Str language; // of the code blocks that do not name theirs
    Arena *arena;
    Array(RichRun) runs;
    Array(RichLine) lines;
    u32 cols, max_lines;
    u32 col, indent; // cells used on the last line, and those every line starts with
    bool cut;        // there was more than fits
} Rich;

static bool rich_line(Rich *r, bool code) {
    if (r->lines.len >= r->max_lines) {
        r->cut = true;
        return false;
    }
    RichLine line = {(u32)r->runs.len, 0, code};
    array_push(&r->lines, line);
    r->col = 0;
    return true;
}

static void rich_put_link(Rich *r, Str text, Color color, u8 style, Str href) {
    if (!r->lines.len || r->cut || !text.len) return;
    RichRun run = {text, color, style, href};
    array_push(&r->runs, run);
    array_last(&r->lines).count++;
    r->col += (u32)utf8_count(text);
}

static void rich_put(Rich *r, Str text, Color color, u8 style) {
    rich_put_link(r, text, color, style, (Str){0});
}

static void rich_indent(Rich *r) {
    static const char spaces[] = "                                ";
    rich_put(r, (Str){spaces, MIN(r->indent, sizeof spaces - 1)}, g_theme.text, 0);
}

// Text that wraps between words.
static void rich_flow(Rich *r, Str text, Color color, u8 style, Str href) {
    usize i = 0;
    while (i < text.len && !r->cut) {
        usize j = i;
        bool space = text.ptr[i] == ' ';
        while (j < text.len && (text.ptr[j] == ' ') == space) j++;
        Str part = str_sub(text, i, j);
        i = j;
        if (space) {
            if (r->col > r->indent) rich_put_link(r, S(" "), color, style, href);
            continue;
        }
        if (r->col > r->indent && r->col + utf8_count(part) > r->cols) {
            if (!rich_line(r, false)) return;
            rich_indent(r);
        }
        rich_put_link(r, part, color, style, href);
    }
}

static void rich_spans(Rich *r, MdSpans spans, Color color, u8 style) {
    for (u32 i = 0; i < spans.count && !r->cut; i++) {
        const MdSpan *sp = &spans.items[i];
        if (sp->line_break) {
            if (rich_line(r, false)) rich_indent(r);
            continue;
        }
        u8 st = style;
        if (sp->flags & MD_BOLD) st |= FONT_BOLD;
        if (sp->flags & MD_ITALIC) st |= FONT_ITALIC;
        Color c = sp->href.len ? g_theme.accent : sp->flags & MD_CODE ? g_theme.syn_string : color;
        rich_flow(r, sp->text, c, st, sp->href);
    }
}

// Plain text, wrapped: the lines of wrap_lines as runs.
static void rich_plain(Rich *r, Str text, Color color) {
    TextLine lines[POPUP_ROWS];
    u32 n = wrap_lines(text, r->cols, lines, POPUP_ROWS);
    for (u32 i = 0; i < n && rich_line(r, false); i++) rich_put(r, lines[i].text, color, 0);
}

#define DOC_CODE_KEPT 16 // code blocks whose colors are kept

// The colors of a code block, worked out once while it is shown: by its fence's language,
// else by the file's.
static const u8 *code_styles(Rich *r, Str language, Str code) {
    Assist *as = &r->app->assist;
    u64 key = str_hash(code) ^ hash_u64(str_hash(language));
    for (usize i = 0; i < as->code_styles.len; i++)
        if (as->code_styles.items[i].key == key) return as->code_styles.items[i].styles;
    if (as->code_styles.len == DOC_CODE_KEPT) {
        free(as->code_styles.items[0].styles);
        array_remove(&as->code_styles, 0);
    }
    u8 *styles = calloc(code.len + 1, 1);
    ASSERT(styles);
    markdown_code_styles(r->app, language, code, styles);
    array_push(&as->code_styles, ((DocCodeStyles){key, styles}));
    return styles;
}

// A code block: its lines wrapped, each in runs of one color.
static void rich_code(Rich *r, const MdBlock *b) {
    Str code = b->code;
    while (code.len && code.ptr[code.len - 1] == '\n') code.len--;
    const u8 *styles = code_styles(r, b->language.len ? b->language : r->language, code);
    TextLine lines[RICH_ROWS];
    u32 n = wrap_lines(code, r->cols - r->indent, lines, RICH_ROWS);
    for (u32 k = 0; k < n && rich_line(r, true); k++) {
        rich_indent(r);
        Str line = lines[k].text;
        usize base = (usize)(line.ptr - code.ptr);
        for (usize at = 0; at < line.len;) {
            usize end = at + 1;
            while (end < line.len && styles[base + end] == styles[base + at]) end++;
            while (end < line.len && !utf8_is_boundary((u8)line.ptr[end])) end++;
            u8 style = styles[base + at];
            r->app->assist.code_colored += style != 0;
            rich_put(r, str_sub(line, at, end), style ? theme_syntax(style) : g_theme.text,
                     (u8)theme_font_style(style));
            at = end;
        }
    }
}

static void rich_markdown(Rich *r, Str text) {
    MdBlocks blocks = {0};
    markdown_parse(r->arena, text, &blocks);
    for (usize i = 0; i < blocks.len && !r->cut; i++) {
        const MdBlock *b = &blocks.items[i];
        // A blank line between blocks, except inside a compact list.
        if (r->lines.len && !b->tight && !rich_line(r, false)) break;
        r->indent = MIN((u32)b->quote * 2 + (u32)b->indent * 2, r->cols / 2);
        if (b->kind == MD_CODE_BLOCK) {
            rich_code(r, b);
            continue;
        }
        if (!rich_line(r, false)) break;
        if (b->kind == MD_RULE) {
            Str dashes = S("────────────────────────────────────────");
            rich_put(r, str_sub(dashes, 0, MIN(r->cols, 40) * 3), g_theme.dim, 0);
            continue;
        }
        if (b->marker.len) {
            // The mark hangs in the indentation of its item.
            u32 back = MIN(r->indent, 2);
            r->indent -= back;
            rich_indent(r);
            r->indent += back;
            rich_put(r, b->task > 0 ? S("☑") : b->task == 0 ? S("☐") : b->marker, g_theme.dim, 0);
            rich_put(r, S(" "), g_theme.dim, 0);
            r->indent = MAX(r->indent, r->col);
        } else {
            rich_indent(r);
        }
        if (b->kind == MD_TABLE) {
            for (u32 row = 0; row < b->rows && !r->cut; row++) {
                if (row && !rich_line(r, false)) break;
                for (u32 c = 0; c < b->columns; c++) {
                    if (c) rich_put(r, S("  │  "), g_theme.dim, 0);
                    rich_spans(r, b->cells[row * b->columns + c], g_theme.text,
                               row ? 0 : FONT_BOLD);
                }
            }
            continue;
        }
        rich_spans(r, b->text, b->quote ? g_theme.inlay : g_theme.text,
                   b->kind == MD_HEADING ? FONT_BOLD : 0);
    }
    array_free(&blocks);
    r->indent = 0;
}

static void rich_free(Rich *r) {
    array_free(&r->runs);
    array_free(&r->lines);
    arena_free(r->arena);
}

#define DOC_LINKS_MAX 64

// A link's run as drawn, where it shows inside the box: the runs of one link, word by word,
// are each a place to click.
static void keep_link(App *app, const RichRun *run, f32 x0, f32 x1, f32 y, f32 h, RectF inner) {
    Assist *as = &app->assist;
    f32 top = MAX(y, inner.y), bottom = MIN(y + h, inner.y + inner.h);
    if (x1 <= x0 || bottom <= top) return;
    // The next word of the same link on the same line widens it.
    DocLink *last = as->links.len ? &array_last(&as->links) : NULL;
    if (last && last->rect.y == top && !strncmp(last->href, run->href.ptr, run->href.len) &&
        !last->href[run->href.len]) {
        last->rect.w = x1 - last->rect.x;
        usize len = strlen(last->text);
        snprintf(last->text + len, sizeof last->text - len, "%.*s", STR_ARG(run->text));
        return;
    }
    if (as->links.len >= DOC_LINKS_MAX) return;
    DocLink link = {.rect = {x0, top, x1 - x0, bottom - top}};
    snprintf(link.text, sizeof link.text, "%.*s", STR_ARG(run->text));
    snprintf(link.href, sizeof link.href, "%.*s", STR_ARG(run->href));
    array_push(&as->links, link);
}

static f32 rich_width(App *app, const Rich *r) {
    f32 w = 0;
    for (usize i = 0; i < r->lines.len; i++) {
        f32 lw = 0;
        const RichLine *line = &r->lines.items[i];
        for (u32 k = 0; k < line->count; k++)
            lw += text_width(app->win->fonts, r->runs.items[line->first + k].text);
        w = MAX(w, lw);
    }
    return w;
}

// Draws the lines from `scroll` pixels down; `inner` is what shows of them. The links that
// show are kept, for a click to follow.
static void rich_draw(App *app, const Rich *r, RectF inner, f64 scroll) {
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 y = inner.y - (f32)floor(scroll), right = inner.x + inner.w;
    RectF clip = {inner.x - px(app, 4), inner.y, inner.w + px(app, 8), inner.h};
    gfx_clip(app->win->renderer, &clip);
    for (usize i = 0; i < r->lines.len; i++, y += m.line_height) {
        const RichLine *line = &r->lines.items[i];
        if (y + m.line_height < inner.y || y > inner.y + inner.h) continue;
        if (line->code)
            gfx_rect(app->win->renderer,
                     (RectF){inner.x - px(app, 3), y, inner.w + px(app, 6), m.line_height},
                     g_theme.line_highlight);
        f32 x = inner.x;
        for (u32 k = 0; k < line->count; k++) {
            const RichRun *run = &r->runs.items[line->first + k];
            f32 from = x;
            x = draw_text_styled(app->win->renderer, app->win->fonts, run->text, x, y + m.baseline,
                                 run->color, inner.x, right, run->style);
            if (run->href.len) keep_link(app, run, from, MIN(x, right), y, m.line_height, inner);
        }
    }
    gfx_clip(app->win->renderer, NULL);
}

// The language of the file documentation is about: the code blocks that name none are in it.
static Str doc_language(const Tab *t) {
    const OpenDoc *od = t ? t->od : NULL;
    const Language *lang = !od ? NULL : od->syntax ? syntax_language(od->syntax) : od->language;
    return lang ? language_name(lang) : S("");
}

// A hover whose text is Markdown: the problems first, as they are, then the
// documentation laid out.
static void draw_rich_popup(App *app, Popup *p, f32 x, f32 y, Color strong) {
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 pad = px(app, UI_PAD), max_w = MIN(px(app, 620), app->win->panes_rect.w - 2 * pad);
    Rich r = {.app = app,
              .language = doc_language(p->tab),
              .arena = arena_new(0),
              .cols = (u32)MAX((max_w - 2 * pad) / m.space_width, 10),
              .max_lines = RICH_LINES};
    Str text = str_from_cstr(p->text);
    u32 split = MIN(p->strong_end, (u32)text.len);
    if (split) {
        rich_plain(&r, str_trim(str_sub(text, 0, split)), strong);
        rich_line(&r, false);
    }
    rich_markdown(&r, str_sub(text, split, text.len));
    f32 w = ceilf(MIN(rich_width(app, &r), max_w - 2 * pad)) + 2 * pad;
    f32 full = (f32)r.lines.len * m.line_height;
    f32 shown = MIN(full, (f32)RICH_ROWS * m.line_height), h = shown + pad;
    x = MAX(MIN(x, app->win->panes_rect.x + app->win->panes_rect.w - w - pad),
            app->win->panes_rect.x);
    f32 above = y - h - px(app, 3);
    RectF box = {x, above >= 0 ? above : y + m.line_height + px(app, 3), w, h};
    p->box = box;
    p->word_y = y;
    p->word_h = m.line_height;
    p->max_scroll = full - shown;
    p->scroll = CLAMP(p->scroll, 0, p->max_scroll);
    draw_box(app, box);
    rich_draw(app, &r, (RectF){x + pad, box.y + pad * 0.5f, w - 2 * pad, shown}, p->scroll);
    if (p->max_scroll > 0) {
        // How far down, on the right edge.
        f32 track = h - px(app, 8), bar = MAX(track * shown / full, px(app, 16));
        f32 at = (f32)(p->scroll / p->max_scroll) * (track - bar);
        gfx_rect_styled(app->win->renderer,
                        (RectF){box.x + w - px(app, 6), box.y + px(app, 4) + at, px(app, 3), bar},
                        g_theme.scrollbar, px(app, UI_RADIUS_MARK), 0, g_theme.scrollbar);
    }
    rich_free(&r);
}

// Above its line when there is room, so it does not hide what comes next.
static void draw_popup(App *app, Popup *p, u32 offset, Color strong) {
    f32 x, y;
    if (!p->open || p->tab != app_text_tab(app) || !eview_place_on_screen(p->tab, offset, &x, &y))
        return;
    if (p->markdown) {
        draw_rich_popup(app, p, x, y, strong);
        return;
    }
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 pad = px(app, UI_PAD), max_w = MIN(px(app, 620), app->win->panes_rect.w - 2 * pad);
    TextLine lines[POPUP_ROWS];
    u32 cols = (u32)MAX((max_w - 2 * pad) / m.space_width, 10);
    u32 n = wrap_lines(str_from_cstr(p->text), cols, lines, POPUP_ROWS);
    f32 w = 0;
    for (u32 i = 0; i < n; i++) w = MAX(w, text_width(app->win->fonts, lines[i].text));
    w = ceilf(MIN(w, max_w - 2 * pad)) + 2 * pad;
    f32 h = (f32)n * m.line_height + pad;
    x = MAX(MIN(x, app->win->panes_rect.x + app->win->panes_rect.w - w - pad),
            app->win->panes_rect.x);
    f32 above = y - h - px(app, 3);
    RectF box = {x, above >= 0 ? above : y + m.line_height + px(app, 3), w, h};
    p->box = box;
    p->word_y = y;
    p->word_h = m.line_height;
    p->max_scroll = 0;
    draw_box(app, box);
    draw_lines(app, lines, n, x + pad, box.y + pad * 0.5f, x + w - pad * 0.5f, g_theme.text,
               p->strong_start, p->strong_end, strong);
}

static const char *kind_name(u32 kind) {
    static const char *const names[] = {
        "",    "text",   "method", "func",  "ctor",   "field", "var",  "class", "iface",
        "mod", "prop",   "unit",   "value", "enum",   "key",   "snip", "color", "file",
        "ref", "folder", "enum",   "const", "struct", "event", "op",   "type"};
    return kind < ARRAY_LEN(names) ? names[kind] : "";
}

static void draw_menu(App *app) {
    Completion *c = &app->assist.menu;
    f32 x, y;
    if (!c->open || c->tab != app_text_tab(app) || !c->shown.len) return;
    u32 head = head_of(c->tab);
    if (!eview_place_on_screen(c->tab, editor_word_start(c->tab->ed, head), &x, &y)) return;
    FontMetrics m = fontset_metrics(app->win->fonts);
    u32 shown = MIN((u32)c->shown.len, MENU_ROWS);
    if (c->selected < c->first_visible) c->first_visible = c->selected;
    if (c->selected >= c->first_visible + MENU_ROWS) c->first_visible = c->selected + 1 - MENU_ROWS;
    f32 pad = px(app, UI_PAD), rh = m.line_height + px(app, 2);
    f32 w = px(app, 440), h = (f32)shown * rh + px(app, 6);
    f32 right = app->win->panes_rect.x + app->win->panes_rect.w;
    x = MAX(MIN(x - pad, right - w), app->win->panes_rect.x);
    f32 below = y + m.line_height + px(app, 2);
    bool up = below + h > (f32)app->win->fb_h && y - h > 0;
    RectF box = {x, up ? y - h - px(app, 2) : below, w, h};
    draw_box(app, box);
    c->list = (RectF){box.x, box.y + px(app, 3), w, (f32)shown * rh};
    c->row_h = rh;
    f32 kind_w = m.space_width * 7;
    for (u32 i = 0; i < shown; i++) {
        u32 idx = c->first_visible + i;
        if (idx >= c->shown.len) break;
        const LspCompletionItem *it = &c->items[c->shown.items[idx]];
        f32 ry = c->list.y + (f32)i * rh, base = ry + px(app, 1) + m.baseline;
        if (idx == c->selected)
            gfx_rect_styled(app->win->renderer, (RectF){x + px(app, 3), ry, w - px(app, 6), rh},
                            g_theme.selection, px(app, UI_RADIUS), 0, g_theme.selection);
        draw_text(app->win->renderer, app->win->fonts, str_from_cstr(kind_name(it->kind)), x + pad,
                  base, g_theme.inlay, x, x + w);
        // The type goes to the right, cut to leave room for the name.
        Str detail = str_sub(it->detail, 0, MIN(str_find_char(it->detail, '\n'), it->detail.len));
        f32 dw = MIN(ceilf(text_width(app->win->fonts, detail)), w * 0.35f);
        draw_text(app->win->renderer, app->win->fonts, str_trim(it->label), x + pad + kind_w, base,
                  it->deprecated ? g_theme.dim : g_theme.text, x, x + w - dw - 2 * pad);
        draw_text(app->win->renderer, app->win->fonts, detail, x + w - pad - dw, base,
                  g_theme.inlay, x, x + w - pad);
    }
    // Documentation of the selected item, beside the list where it fits.
    const LspCompletionItem *it = selected_item(c);
    if (!it || !it->documentation.len) return;
    f32 dw = px(app, 360), dx = x + w + px(app, 4);
    if (dx + dw > right) dx = x - dw - px(app, 4);
    if (dx < app->win->panes_rect.x) return;
    if (it->doc_markdown) {
        Rich rich = {.app = app,
                     .language = doc_language(c->tab),
                     .arena = arena_new(0),
                     .cols = (u32)MAX((dw - 2 * pad) / m.space_width, 10),
                     .max_lines = RICH_ROWS};
        rich_markdown(&rich, it->documentation);
        RectF side = {dx, box.y, dw, (f32)rich.lines.len * m.line_height + pad};
        draw_box(app, side);
        rich_draw(app, &rich, (RectF){dx + pad, side.y + pad * 0.5f, dw - 2 * pad, side.h - pad},
                  0);
        rich_free(&rich);
        return;
    }
    TextLine lines[POPUP_ROWS];
    u32 n = wrap_lines(it->documentation, (u32)((dw - 2 * pad) / m.space_width), lines, POPUP_ROWS);
    RectF side = {dx, box.y, dw, (f32)n * m.line_height + pad};
    draw_box(app, side);
    draw_lines(app, lines, n, dx + pad, side.y + pad * 0.5f, dx + dw - pad * 0.5f, g_theme.text, 0,
               0, g_theme.text);
}

void assist_draw(App *app) {
    Assist *as = &app->assist;
    array_clear(&as->links);
    as->code_colored = 0;
    if (as->signature.open)
        draw_popup(app, &as->signature,
                   buf_anchor_offset(editor_buffer(as->signature.tab->ed), as->signature.at),
                   g_theme.accent);
    if (as->hover.open)
        draw_popup(app, &as->hover,
                   buf_anchor_offset(editor_buffer(as->hover.tab->ed), as->hover.at), g_theme.bad);
    draw_menu(app);
}
