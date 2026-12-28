// Tabs made of excerpts from several files: the results of a project search,
// references, problems, and what a change over many files touched.
#include "app/app.h"

#include "base/arena.h"
#include "platform/os.h"
#include "workspace/project_search.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CONTEXT_ROWS 2
#define MAX_FILES 2000
#define TICK_BUDGET_NS 4000000ull // results added per frame, so the window stays smooth

// --- tabs of excerpts -----------------------------------------------------------------

Tab *multi_tab_new(App *app, const char *title) {
    Document *doc = doc_new(1);
    buf_free(doc->buf);
    MultiBuffer *m = multi_new();
    doc->buf = multi_buffer(m);
    OpenDoc *od = app_add_virtual(app, doc, title);
    od->multi = m;
    return app_show_doc(app, od);
}

void multi_hold(OpenDoc *od, OpenDoc *source) {
    for (usize i = 0; i < od->sources.len; i++)
        if (od->sources.items[i] == source) return;
    array_push(&od->sources, source);
    source->refs++;
}

void multi_release(App *app, OpenDoc *od) {
    // The text goes first: it points into the buffers of its sources.
    if (!od->multi) return;
    multi_free(od->multi);
    od->multi = NULL;
    od->doc->buf = NULL;
    for (usize i = 0; i < od->sources.len; i++) {
        OpenDoc *s = od->sources.items[i];
        if (--s->refs == 0 && s->views == 0) app_drop_doc(app, s);
    }
    array_free(&od->sources);
    array_free(&od->marks);
}

// Adds the lines around some ranges of a document, in order. Ranges close to
// each other share an excerpt.
static void add_ranges(OpenDoc *od, OpenDoc *src, const SearchHit *hits, usize count, bool mark) {
    Buffer *b = src->doc->buf;
    const Rope *rope = buf_text(b);
    u32 rows = rope_line_count(rope);
    ExcerptGap gap = GAP_FILE;
    multi_hold(od, src);
    for (usize i = 0; i < count;) {
        u32 first = rope_offset_to_point(rope, hits[i].start).row;
        u32 last = rope_offset_to_point(rope, hits[i].end).row;
        usize k = i + 1;
        for (; k < count; k++) {
            u32 next = rope_offset_to_point(rope, hits[k].start).row;
            if (next > last + 2 * CONTEXT_ROWS + 1) break;
            last = MAX(last, rope_offset_to_point(rope, hits[k].end).row);
        }
        multi_add(od->multi, b, src, first > CONTEXT_ROWS ? first - CONTEXT_ROWS : 0,
                  MIN(last + CONTEXT_ROWS, rows - 1), gap, EXCERPT_TEXT);
        gap = GAP_PART;
        for (; i < k; i++) {
            u32 a, z;
            if (!mark || !multi_from_source(od->multi, b, hits[i].start, &a) ||
                !multi_from_source(od->multi, b, hits[i].end, &z))
                continue;
            Buffer *mb = multi_buffer(od->multi);
            MarkRange r = {buf_anchor_at(mb, a, BIAS_RIGHT),
                           buf_anchor_at(mb, MAX(a, z), BIAS_LEFT)};
            array_push(&od->marks, r);
        }
    }
}

static int hit_cmp(const void *a, const void *b) {
    const SearchHit *x = a, *y = b;
    return x->start < y->start ? -1 : x->start > y->start;
}

static int place_cmp(const void *a, const void *b) {
    return str_cmp(((const MultiPlace *)a)->path, ((const MultiPlace *)b)->path);
}

u32 multi_show_places(App *app, const char *title, MultiPlace *places, u32 count) {
    Tab *t = NULL;
    return multi_fill_places(app, &t, title, places, count);
}

u32 multi_fill_places(App *app, Tab **tab, const char *title, MultiPlace *places, u32 count) {
    if (count) qsort(places, count, sizeof *places, place_cmp);
    ArenaMark scratch = scratch_begin(NULL);
    Tab *t = *tab;
    if (t) {
        // Edits not saved yet survive in documents of their own, shown or not.
        app_keep_dirty(app, t->od);
        multi_clear(t->od->multi);
        multi_drop_sources(app, t->od);
        dmap_unfold_range(editor_display(t->ed), 0, UINT32_MAX);
        dmap_set_inlays(editor_display(t->ed), NULL, 0);
    }
    u32 files = 0;
    Array(InlaySpec) notes = {0};
    for (u32 i = 0; i < count && files < MAX_FILES;) {
        u32 n = 1;
        while (i + n < count && str_eq(places[i + n].path, places[i].path)) n++;
        OpenDoc *src = app_load_light(app, str_cstr(scratch.arena, places[i].path));
        if (src) {
            if (!t) t = multi_tab_new(app, title);
            const Rope *rope = buf_text(src->doc->buf);
            SearchHit *hits = arena_alloc_n(scratch.arena, SearchHit, n);
            for (u32 k = 0; k < n; k++) {
                hits[k].start = lsp_pos_offset(rope, places[i + k].start);
                hits[k].end = MAX(hits[k].start, lsp_pos_offset(rope, places[i + k].end));
            }
            qsort(hits, n, sizeof *hits, hit_cmp);
            add_ranges(t->od, src, hits, n, true);
            // Messages are shown at the end of their lines.
            for (u32 k = 0; k < n; k++) {
                Str note = places[i + k].note;
                u32 at;
                u32 eol = rope_line_end(rope, places[i + k].start.row);
                if (!note.len || !multi_from_source(t->od->multi, src->doc->buf, eol, &at))
                    continue;
                note = str_sub(note, 0, MIN(str_find_char(note, '\n'), note.len));
                InlaySpec in = {at, str_fmt(scratch.arena, "   %.*s", STR_ARG(note))};
                array_push(&notes, in);
            }
            files++;
        }
        i += n;
    }
    if (t) {
        if (notes.len) dmap_set_inlays(editor_display(t->ed), notes.items, (u32)notes.len);
        editor_set_cursor(t->ed,
                          multi_count(t->od->multi) ? multi_excerpt(t->od->multi, 0).start : 0);
    }
    *tab = t;
    array_free(&notes);
    scratch_end(scratch);
    return files;
}

OpenDoc *multi_source_at(App *app, Tab *t, u32 offset, u32 *source_offset) {
    UNUSED(app);
    Excerpt ex;
    if (!t->od->multi) {
        *source_offset = offset;
        return t->od;
    }
    multi_to_source(t->od->multi, offset, &ex, source_offset); // a header stands for its excerpt
    return multi_count(t->od->multi) ? ex.owner : NULL;
}

void act_multi(App *app, int what, int b) {
    UNUSED(b);
    Tab *t = app_text_tab(app);
    if (!t || !t->od->multi) return;
    u32 head = sel_head(editor_primary(t->ed)), at;
    if (what == MULTI_EXPAND) {
        multi_expand(t->od->multi, head, 5);
        return;
    }
    OpenDoc *src = multi_source_at(app, t, head, &at);
    if (!src || !src->path) return;
    Tab *opened = app_open_path(app, src->path);
    if (opened) editor_set_cursor(opened->ed, at);
}

void multi_tick(App *app) {
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!od->multi) {
            // Loaded only to show a part of it: colors when that part is on
            // screen, a language server once it has been changed.
            if (od->light && (od->want_syntax || doc_is_dirty(od->doc))) app_wake_doc(app, od);
            continue;
        }
        if (multi_sync(od->multi, NULL)) app->dirty = true;
        if (multi_refused(od->multi) && !review_refused(app, od) && !compare_refused(app, od))
            app_set_status(app, "an edit has to stay inside one excerpt");
    }
    // Indentation follows the file the cursor is in.
    Tab *t = app_text_tab(app);
    if (t && t->od->multi) {
        u32 at;
        OpenDoc *src = multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at);
        if (src && src != t->indent_from) {
            t->indent_from = src;
            app_indent_like(app, t, src);
        }
    }
}

bool multi_undo_tab(App *app, Tab *t, bool redo) {
    OpenDoc *od = t->od;
    u32 at = 0;
    if (multi_can_undo(od->multi, redo)) {
        u32 files = multi_undo(od->multi, redo);
        if (multi_sync(od->multi, &at)) editor_set_cursor(t->ed, at);
        app_set_status(app, "%s in %u file%s", redo ? "redone" : "undone", files,
                       files == 1 ? "" : "s");
        return true;
    }
    // The change it was opened to show, a rename for instance.
    for (usize i = 0; i < od->sources.len; i++)
        if (assist_undo_group(app, od->sources.items[i], redo)) return true;
    return true; // its own undo history means nothing
}

// --- file headers -----------------------------------------------------------------------
//
// Above the first excerpt of each file: an arrow that folds the file's excerpts away, the
// file's icon and path, and under the pointer a button that opens the file.

// The rows of the tab's text a file takes: its header's, and the last of its excerpts'.
static bool head_rows(const MultiBuffer *m, u32 offset, u32 *header_row, u32 *last_row) {
    i32 at = multi_excerpt_at(m, offset);
    if (at < 0) return false;
    Excerpt ex = multi_excerpt(m, (u32)at);
    if (ex.gap != GAP_FILE || offset + 1 != ex.start) return false;
    u32 last = (u32)at;
    while (last + 1 < multi_count(m) && multi_excerpt(m, last + 1).gap != GAP_FILE) last++;
    const Rope *text = buf_text(multi_buffer(m));
    *header_row = rope_offset_to_point(text, offset).row;
    u32 end = multi_excerpt(m, last).end;
    *last_row = rope_offset_to_point(text, end ? end - 1 : 0).row;
    return *last_row > *header_row;
}

static bool head_gap_row(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                         f32 y) {
    App *app = user;
    const MultiBuffer *m = view->od ? view->od->multi : NULL;
    u32 header_row, last_row;
    if (!m || !head_rows(m, offset, &header_row, &last_row)) return false;
    Excerpt ex = multi_excerpt(m, (u32)multi_excerpt_at(m, offset));
    OpenDoc *od = ex.owner;
    RectF row = {view->area.x, y, view->area.w, view->line_h};
    bool hover = rect_contains(row, app->assist.mouse_x, app->assist.mouse_y) &&
                 rect_contains(view->area, app->assist.mouse_x, app->assist.mouse_y);
    gfx_rect(r, row, hover ? g_theme.line_highlight : g_theme.panel);
    bool folded = dmap_is_fold_start(editor_display(view->ed), header_row);
    ui_disclosure(app, row.x + px(app, 12), row.y + row.h * 0.5f, px(app, 4), !folded, g_theme.dim);
    // Relative to the project when the file is in it; a file elsewhere is named whole.
    Str path = str_from_cstr(od && od->path ? od->path : ""), root = str_from_cstr(app->root);
    if (path.len > root.len + 1 && str_starts_with(path, root) && path.ptr[root.len] == '/')
        path = str_sub(path, root.len + 1, path.len);
    Str label = S("Open");
    f32 open_w = ui_button_width(app, label, 0);
    RectF open = {row.x + row.w - open_w - px(app, 2 * UI_PAD), row.y + px(app, 1), open_w,
                  row.h - px(app, 2)};
    f32 x = ui_file_title(app, fonts, path, row.x + px(app, 28), row, g_theme.text,
                          open.x - px(app, UI_PAD));
    if (od && doc_is_dirty(od->doc))
        draw_text(r, fonts, S("  *"), x, y + fontset_metrics(fonts).baseline, g_theme.warn, row.x,
                  open.x);
    if (!hover || !od || !od->path) open = (RectF){0};
    if (open.w > 0) ui_button(app, open, label, UI_BUTTON_FLAT, 0);
    if (app->win->multi_head_count < MULTI_HEADS)
        app->win->multi_heads[app->win->multi_head_count++] = (MultiHead){view, row, open, offset};
    return true;
}

const ViewHooks *multi_view_hooks(App *app) {
    app->multi_hooks = (ViewHooks){.user = app, .gap_row = head_gap_row};
    return &app->multi_hooks;
}

// Folds the excerpts of the file whose header is at offset, or shows them again.
static void head_toggle(Tab *t, u32 offset) {
    u32 header_row, last_row;
    if (!head_rows(t->od->multi, offset, &header_row, &last_row)) return;
    DisplayMap *dm = editor_display(t->ed);
    if (dmap_is_fold_start(dm, header_row)) {
        dmap_unfold(dm, header_row);
        return;
    }
    // The cursor does not stay in what is hidden.
    u32 head = sel_head(editor_primary(t->ed));
    u32 row = rope_offset_to_point(buf_text(multi_buffer(t->od->multi)), head).row;
    if (row > header_row && row <= last_row) editor_set_cursor(t->ed, offset);
    dmap_fold(dm, header_row, last_row);
}

bool multi_header_click(App *app, Tab *t, f32 x, f32 y) {
    if (!t->od->multi || !rect_contains(t->view.area, x, y)) return false;
    for (u32 i = 0; i < app->win->multi_head_count; i++) {
        const MultiHead *h = &app->win->multi_heads[i];
        if (h->view != &t->view || !rect_contains(h->row, x, y)) continue;
        if (rect_contains(h->open, x, y)) {
            u32 at;
            OpenDoc *src = multi_source_at(app, t, h->offset + 1, &at);
            if (src && src->path) {
                Tab *opened = app_open_path(app, src->path);
                if (opened) editor_set_cursor(opened->ed, at);
            }
        } else {
            head_toggle(t, h->offset);
        }
        app->dirty = true;
        return true;
    }
    return false;
}

bool multi_header_target(App *app, u32 n, bool open, RectF *out) {
    Tab *t = app_text_tab(app);
    u32 seen = 0;
    for (u32 i = 0; t && i < app->win->multi_head_count; i++) {
        const MultiHead *h = &app->win->multi_heads[i];
        if (h->view != &t->view || ++seen != n) continue;
        *out = open ? h->open : h->row;
        return out->w > 0;
    }
    return false;
}

u32 multi_folded_count(App *app) {
    Tab *t = app_text_tab(app);
    if (!t || !t->od->multi) return 0;
    const MultiBuffer *m = t->od->multi;
    u32 n = 0, header_row, last_row;
    for (u32 i = 0; i < multi_count(m); i++) {
        Excerpt ex = multi_excerpt(m, i);
        if (ex.gap == GAP_FILE && ex.start && head_rows(m, ex.start - 1, &header_row, &last_row))
            n += dmap_is_fold_start(editor_display(t->ed), header_row);
    }
    return n;
}

// --- project search ---------------------------------------------------------------------

enum { F_QUERY, F_REPLACE, F_FILES };

static void need_fields(ProjectFind *f) {
    for (int i = 0; i < 3 && !f->field[i]; i++) {
        f->buf[i] = buf_new(1, S(""));
        f->field[i] = editor_new(f->buf[i]);
    }
}

static Str field_text(const ProjectFind *f, int i, Arena *arena) {
    return rope_to_str(buf_text(f->buf[i]), arena);
}

// The tab of search results: the active one when several are open.
static bool match_active_search(App *app, Tab *t, void *user) {
    UNUSED(user);
    return t->od->search_results && t == app_active_tab(app);
}
static bool match_search(App *app, Tab *t, void *user) {
    UNUSED(app), UNUSED(user);
    return t->od->search_results;
}
static Tab *search_tab(App *app) {
    Tab *t = app_find_tab(app, false, match_active_search, NULL);
    return t ? t : app_find_tab(app, false, match_search, NULL);
}

static void stop_search(App *app) {
    psearch_free(app->pfind.running);
    app->pfind.running = NULL;
}

void project_find_open(App *app, Str files, bool replace) {
    if (app->no_project) {
        app_set_status(app, "open a folder first");
        return;
    }
    ProjectFind *f = &app->pfind;
    need_fields(f);
    // The selection is what one wants to find, more often than not.
    Tab *from = app_text_tab(app);
    ArenaMark scratch = scratch_begin(NULL);
    if (from && !from->od->search_results) {
        SelRange s = editor_primary(from->ed);
        Str word = s.end > s.start && s.end - s.start < 200
                       ? editor_text(from->ed, scratch.arena, s.start, s.end)
                       : S("");
        if (word.len && str_find_char(word, '\n') == STR_NPOS) {
            editor_select_all(f->field[F_QUERY]);
            editor_insert(f->field[F_QUERY], word);
        }
    }
    if (files.ptr) {
        editor_select_all(f->field[F_FILES]);
        editor_insert(f->field[F_FILES], files);
    }
    Tab *t = search_tab(app);
    if (t)
        app_reveal_tab(app, t);
    else {
        t = multi_tab_new(app, "Project Search");
        t->od->search_results = true;
    }
    // The rows asked for are shown; the others stay as they were.
    if (replace) f->show[F_REPLACE] = true;
    if (files.len) f->show[F_FILES] = true;
    f->active = replace && field_text(f, F_QUERY, scratch.arena).len ? F_REPLACE : F_QUERY;
    editor_select_all(f->field[f->active]);
    app->win->focus = FOCUS_PROJECT_FIND;
    scratch_end(scratch);
}

static void run_search(App *app) {
    ProjectFind *f = &app->pfind;
    Tab *t = search_tab(app);
    if (!t || !app->project) return;
    stop_search(app);
    ArenaMark scratch = scratch_begin(NULL);
    Str query = field_text(f, F_QUERY, scratch.arena);
    const char *error = NULL;
    Search *search = search_new(query, f->flags, &error);
    f->error = error;
    f->files = f->hits = 0;
    f->truncated = false;
    // Edits not saved yet survive in documents of their own, shown or not.
    app_keep_dirty(app, t->od);
    multi_clear(t->od->multi);
    multi_drop_sources(app, t->od);
    dmap_unfold_range(editor_display(t->ed), 0, UINT32_MAX); // files folded in the old results
    editor_find_set(t->ed, query, f->flags, NULL);
    if (search) {
        OpenText *open = arena_alloc_n(scratch.arena, OpenText, app->docs.len + 1);
        u32 n = 0;
        for (usize i = 0; i < app->docs.len; i++) {
            OpenDoc *od = app->docs.items[i];
            Str root = str_from_cstr(app->root);
            if (!od->path || !str_starts_with(str_from_cstr(od->path), root) ||
                preview_is_binary(od->path))
                continue;
            open[n++] = (OpenText){str_from_cstr(od->path + root.len + 1), *buf_text(od->doc->buf)};
        }
        f->running =
            psearch_start(app->pool, app->project, search, field_text(f, F_FILES, scratch.arena),
                          open, n, (Encoding)app->settings.fallback_encoding);
        f->started_ns = app->now_ns;
    }
    scratch_end(scratch);
    app->dirty = true;
}

void project_find_tick(App *app) {
    ProjectFind *f = &app->pfind;
    if (!f->running) return;
    Tab *t = search_tab(app);
    if (!t) {
        stop_search(app);
        return;
    }
    u64 start = os_now_ns();
    FileHits r;
    while (os_now_ns() - start < TICK_BUDGET_NS && psearch_next(f->running, &r)) {
        OpenDoc *src = app_find_doc(app, r.path.ptr);
        if (src) {
            // Open by now, or all along: what counts is its text as it is.
            if (r.doc) {
                doc_free(r.doc);
                array_clear(&r.hits);
                ArenaMark scratch = scratch_begin(NULL);
                Search *s = search_new(field_text(f, F_QUERY, scratch.arena), f->flags, NULL);
                if (s)
                    search_all(s, rope_to_str(buf_text(src->doc->buf), scratch.arena),
                               PSEARCH_MAX_HITS, &r.hits);
                search_free(s);
                scratch_end(scratch);
            }
        } else if (r.doc) {
            src = app_adopt_doc(app, r.doc);
        }
        if (src && r.hits.len) {
            bool first = multi_count(t->od->multi) == 0;
            add_ranges(t->od, src, r.hits.items, r.hits.len, false);
            f->files++;
            f->hits += (u32)r.hits.len;
            if (first) editor_set_cursor(t->ed, multi_excerpt(t->od->multi, 0).start);
        }
        array_free(&r.hits);
        if (f->hits >= PSEARCH_MAX_HITS || f->files >= MAX_FILES) {
            f->truncated = true;
            stop_search(app);
            break;
        }
        app->dirty = true;
    }
    if (f->running && psearch_done(f->running)) stop_search(app);
    app->dirty = true;
}

void act_project_find(App *app, int what, int b) {
    ProjectFind *f = &app->pfind;
    Tab *t = app_text_tab(app);
    switch (what) {
    case PFIND_OPEN:
        project_find_open(app, (Str){0}, b != 0);
        return;
    case PFIND_IN_FOLDER: {
        ArenaMark scratch = scratch_begin(NULL);
        Str abs;
        bool is_dir, is_root;
        if (files_target(app, scratch.arena, &abs, &is_dir, &is_root)) {
            Str rel = str_eq(abs, str_from_cstr(app->root))
                          ? S("")
                          : project_rel_path(app->project, app->root, scratch.arena, abs);
            project_find_open(app, rel.ptr ? str_dup(scratch.arena, rel) : S(""), false);
        }
        scratch_end(scratch);
        return;
    }
    case PFIND_RUN:
        run_search(app);
        return;
    case PFIND_NEXT_FIELD:
        need_fields(f); // the action may run before the panel was ever opened
        // Tab goes through the three fields, and shows the one it reaches.
        f->active = (f->active + 3 + (b ? -1 : 1)) % 3;
        f->show[f->active] = true;
        editor_select_all(f->field[f->active]);
        return;
    case PFIND_SHOW: {
        // The row of the replacement or of the files, shown or put away.
        int row = b == F_FILES ? F_FILES : F_REPLACE;
        need_fields(f);
        f->show[row] = !f->show[row];
        if (f->show[row]) {
            f->active = row;
            editor_select_all(f->field[row]);
            app->win->focus = FOCUS_PROJECT_FIND;
        } else {
            if (f->active == row) f->active = F_QUERY;
            // Files left out of sight would still narrow the search: the row takes them away.
            if (row == F_FILES && buf_len(f->buf[F_FILES])) {
                editor_select_all(f->field[F_FILES]);
                editor_insert(f->field[F_FILES], S(""));
                run_search(app);
            }
        }
        app->dirty = true;
        return;
    }
    case PFIND_TOGGLE:
        f->flags ^= (u32)b;
        run_search(app);
        return;
    case PFIND_REPLACE: {
        if (!t || !t->od->search_results) return;
        if (f->running) {
            app_set_status(app, "still searching");
            return;
        }
        if (!f->show[F_REPLACE]) {
            // Never a replacement nobody can see: the row first, then the key again.
            f->show[F_REPLACE] = true;
            f->active = F_REPLACE;
            editor_select_all(f->field[F_REPLACE]);
            app->win->focus = FOCUS_PROJECT_FIND;
            app_set_status(app, "type the replacement, then Cmd+Enter replaces every match");
            return;
        }
        ArenaMark scratch = scratch_begin(NULL);
        u32 n = editor_replace(t->ed, field_text(f, F_REPLACE, scratch.arena), true);
        scratch_end(scratch);
        app_set_status(app, "replaced %u matches in %u files; Cmd+Z undoes it, Cmd+S saves it", n,
                       f->files);
        app->win->focus = FOCUS_EDITOR;
        return;
    }
    default:
        return;
    }
}

static bool row_shown(const ProjectFind *f, int i) {
    return i == F_QUERY || f->show[i];
}

f32 project_find_height(App *app) {
    const ProjectFind *f = &app->pfind;
    f32 rows = 1 + (f->show[F_REPLACE] ? 1 : 0) + (f->show[F_FILES] ? 1 : 0);
    f32 h = fontset_metrics(app->win->ui_fonts).line_height + px(app, 8);
    return rows * h + (rows - 1) * px(app, UI_GAP) + 2 * px(app, UI_PAD);
}

static const char *const k_row_toggles[2] = {"Replace", "Filters"};

void project_find_draw(App *app, RectF area) {
    ProjectFind *f = &app->pfind;
    Renderer *r = app->win->renderer;
    need_fields(f);
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    gfx_rect(r, area, g_theme.panel);
    gfx_rect(r, (RectF){area.x, area.y + area.h - 1, area.w, ui_hair(app)}, g_theme.panel_border);
    static const char *const hints[] = {"Find in project", "Replace with",
                                        "Files: src, *.c, !tests"};
    f32 pad = px(app, UI_PAD), gap = px(app, UI_GAP), h = m.line_height + px(app, 8);
    // At the right of the first row: the buttons of the two other rows, then the count.
    f32 toggles_w = gap;
    for (int i = 0; i < 2; i++)
        toggles_w += ui_button_width(app, str_from_cstr(k_row_toggles[i]), 0) + gap;
    f32 info_w = toggles_w + px(app, 170);
    f32 field_w = MAX(area.w - info_w - 3 * pad, px(app, 80));
    bool typing = app->win->focus == FOCUS_PROJECT_FIND;
    f32 y = area.y + pad;
    f->replace_all = (RectF){0};
    for (int i = 0; i < 3; i++) {
        if (!row_shown(f, i)) {
            f->rect[i] = (RectF){0};
            continue;
        }
        f->rect[i] = (RectF){area.x + pad, y, field_w, h};
        y += h + gap;
        if (i != F_QUERY) {
            field_draw(app, r, app->win->ui_fonts, f->field[i], f->rect[i],
                       typing && f->active == i, str_from_cstr(hints[i]), app->win->scale,
                       app->now_ns);
            continue;
        }
        // The options are inside the field they change the meaning of, at its right end.
        f32 options_w = ui_find_options_width(app), inset = px(app, UI_INSET);
        field_draw_inset(app, r, app->win->ui_fonts, f->field[i], f->rect[i], options_w + inset,
                         typing && f->active == i, str_from_cstr(hints[i]), app->win->scale,
                         app->now_ns);
        ui_find_options(app, f->rect[i].x + field_w - options_w - inset, f->rect[i].y + inset,
                        h - 2 * inset, f->flags, f->option);
    }
    RectF q = f->rect[F_QUERY];
    f32 x = q.x + q.w + pad;
    for (int i = 0; i < 2; i++) {
        Str label = str_from_cstr(k_row_toggles[i]);
        f->toggle[i] = (RectF){x, q.y, ui_button_width(app, label, 0), h};
        ui_button(app, f->toggle[i], label, UI_BUTTON_FLAT, f->show[i + 1] ? UI_ON : 0);
        x += f->toggle[i].w + gap;
    }
    char count[96];
    if (f->error)
        snprintf(count, sizeof count, "%s", f->error);
    else
        snprintf(count, sizeof count, "%u matches, %u files%s", f->hits, f->files,
                 f->running     ? "..."
                 : f->truncated ? " (more)"
                                : "");
    draw_text(r, app->win->ui_fonts, str_from_cstr(count), x + gap,
              ui_text_base(app->win->ui_fonts, q.y, h), f->error ? g_theme.bad : g_theme.dim,
              area.x, area.x + area.w);
    if (f->show[F_REPLACE]) {
        // Beside the replacement, what puts it in every match.
        RectF rp = f->rect[F_REPLACE];
        Str label = S("Replace All");
        f->replace_all = (RectF){rp.x + rp.w + pad, rp.y, ui_button_width(app, label, 0), h};
        ui_button(app, f->replace_all, label, UI_BUTTON_OUTLINE,
                  f->hits && !f->running ? 0 : UI_DISABLED);
        app_hint(app, f->replace_all, "replace-in-results");
    }
}

bool project_find_click(App *app, f32 x, f32 y) {
    static const char *const k_actions[3] = {"project-find-toggle-case", "project-find-toggle-word",
                                             "project-find-toggle-regex"};
    static const char *const k_rows[2] = {"project-find-toggle-replace",
                                          "project-find-toggle-filters"};
    ProjectFind *f = &app->pfind;
    for (int i = 0; i < 3; i++) {
        if (rect_contains(f->option[i], x, y)) {
            app_run_action(app, k_actions[i]);
            app->win->focus = FOCUS_PROJECT_FIND; // a button of the bar leaves the keyboard in it
            return true;
        }
    }
    for (int i = 0; i < 2; i++) {
        if (rect_contains(f->toggle[i], x, y)) {
            app_run_action(app, k_rows[i]);
            app->win->focus = FOCUS_PROJECT_FIND;
            return true;
        }
    }
    if (rect_contains(f->replace_all, x, y)) {
        app_run_action(app, "replace-in-results");
        return true;
    }
    for (int i = 0; i < 3; i++) {
        if (!rect_contains(f->rect[i], x, y)) continue;
        f->active = i;
        editor_select_all(f->field[i]);
        app->win->focus = FOCUS_PROJECT_FIND;
        return true;
    }
    return false;
}

void project_find_shutdown(App *app) {
    stop_search(app);
    for (int i = 0; i < 3; i++) {
        editor_free(app->pfind.field[i]);
        buf_free(app->pfind.buf[i]);
    }
}

void multi_drop_sources(App *app, OpenDoc *od) {
    for (usize i = 0; i < od->sources.len; i++) {
        OpenDoc *s = od->sources.items[i];
        if (--s->refs == 0 && s->views == 0) app_drop_doc(app, s);
    }
    array_clear(&od->sources);
    array_clear(&od->marks);
}
