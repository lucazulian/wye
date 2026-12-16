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

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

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

static Tab *g_search_tab;
static void match_search(App *app, Tab *t) {
    if (t->od->search_results && (!g_search_tab || t == app_active_tab(app))) g_search_tab = t;
}
static Tab *search_tab(App *app) {
    g_search_tab = NULL;
    app_each_tab(app, app->root_pane, match_search);
    return g_search_tab;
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
    f->active = replace && field_text(f, F_QUERY, scratch.arena).len ? F_REPLACE : F_QUERY;
    editor_select_all(f->field[f->active]);
    app->focus = FOCUS_PROJECT_FIND;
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
    editor_find_set(t->ed, query, f->flags, NULL);
    if (search) {
        OpenText *open = arena_alloc_n(scratch.arena, OpenText, app->docs.len + 1);
        u32 n = 0;
        for (usize i = 0; i < app->docs.len; i++) {
            OpenDoc *od = app->docs.items[i];
            Str root = str_from_cstr(app->root);
            if (!od->path || !str_starts_with(str_from_cstr(od->path), root) ||
                preview_is_image(od->path))
                continue;
            open[n++] = (OpenText){str_from_cstr(od->path + root.len + 1), *buf_text(od->doc->buf)};
        }
        f->running = psearch_start(app->pool, app->project, search,
                                   field_text(f, F_FILES, scratch.arena), open, n);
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
        f->active = (f->active + 3 + (b ? -1 : 1)) % 3;
        editor_select_all(f->field[f->active]);
        return;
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
        ArenaMark scratch = scratch_begin(NULL);
        u32 n = editor_replace(t->ed, field_text(f, F_REPLACE, scratch.arena), true);
        scratch_end(scratch);
        app_set_status(app, "replaced %u matches in %u files; Cmd+Z undoes it, Cmd+S saves it", n,
                       f->files);
        app->focus = FOCUS_EDITOR;
        return;
    }
    default:
        return;
    }
}

f32 project_find_height(App *app) {
    return 3 * (fontset_metrics(app->fonts).line_height + px(app, 14)) + px(app, 8);
}

void project_find_draw(App *app, RectF area) {
    ProjectFind *f = &app->pfind;
    Renderer *r = app->renderer;
    need_fields(f);
    FontMetrics m = fontset_metrics(app->fonts);
    gfx_rect(r, area, g_theme.panel);
    gfx_rect(r, (RectF){area.x, area.y + area.h - 1, area.w, MAX(1, px(app, 1))},
             g_theme.panel_border);
    static const char *const hints[] = {"Find in project", "Replace with",
                                        "Files: src, *.c, !tests"};
    f32 pad = px(app, 8), h = m.line_height + px(app, 8), info_w = roundf(m.space_width * 30);
    for (int i = 0; i < 3; i++) {
        f->rect[i] = (RectF){area.x + pad, area.y + pad + (f32)i * (h + px(app, 6)),
                             MAX(area.w - info_w - 3 * pad, px(app, 80)), h};
        field_draw(r, app->fonts, f->field[i], f->rect[i],
                   app->focus == FOCUS_PROJECT_FIND && f->active == i, str_from_cstr(hints[i]),
                   app->now_ns);
    }
    char lines[3][96];
    if (f->error)
        snprintf(lines[0], sizeof lines[0], "%s", f->error);
    else
        snprintf(lines[0], sizeof lines[0], "%u matches, %u files%s", f->hits, f->files,
                 f->running     ? "..."
                 : f->truncated ? " (more)"
                                : "");
    snprintf(lines[1], sizeof lines[1], "%s %s %s", f->flags & FIND_CASE ? "Aa" : "aa",
             f->flags & FIND_WORD ? "[w]" : " w ", f->flags & FIND_REGEX ? ".*" : "  ");
    snprintf(lines[2], sizeof lines[2], "Cmd+Enter: replace all");
    for (int i = 0; i < 3; i++)
        draw_text(r, app->fonts, str_from_cstr(lines[i]), f->rect[i].x + f->rect[i].w + pad,
                  f->rect[i].y + px(app, 4) + m.baseline,
                  i == 0 && f->error ? g_theme.bad : g_theme.inlay, area.x, area.x + area.w);
}

bool project_find_click(App *app, f32 x, f32 y) {
    ProjectFind *f = &app->pfind;
    for (int i = 0; i < 3; i++) {
        if (!rect_contains(f->rect[i], x, y)) continue;
        f->active = i;
        editor_select_all(f->field[i]);
        app->focus = FOCUS_PROJECT_FIND;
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
