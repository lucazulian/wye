// large_files.c: files read on the thread pool, the progress their tab shows meanwhile, and
// what is off for files past the "large_files" limits (workspace/config.h).
//
// A file of at least large_files.background_kb opens at once as an empty, read-only document
// with its path, and a DocLoad reads it on the pool (text/document.h). Each tick polls the
// loads: a finished one moves its text into the same buffer, so the tab, its editor and the
// syntax tree carry on; a failed one closes the tabs that showed it. Dropping the document
// (closing its last tab, or the project) lets the load go, which stops it.
#include "app/app.h"

#include "platform/os.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static f32 pt(const App *app, f32 points) {
    return points * app->scale;
}

static bool refuse_loading(void *user, u32 start, u32 end, Str text) {
    UNUSED(start);
    UNUSED(end);
    UNUSED(text);
    app_set_status(user, "still loading: the file can be edited once it is in");
    return false;
}

static bool refuse_read_only(void *user, u32 start, u32 end, Str text) {
    UNUSED(start);
    UNUSED(end);
    UNUSED(text);
    app_set_status(user, "read-only: the file is larger than large_files.read_only_kb");
    return false;
}

Document *large_doc_new(App *app, const char *abs, FileInfo info, DocLoad **load) {
    *load = NULL;
    if (!large_file_background(&app->settings.large_files, info.size)) return NULL;
    Document *doc = doc_new_loading(1, abs, info.size, info.mtime_ns);
    buf_set_edit_filter(doc->buf, refuse_loading, app);
    *load = doc_load_new(abs, 0);
    return doc;
}

void large_doc_added(App *app, OpenDoc *od, u64 bytes) {
    od->large = large_file_flags(&app->settings.large_files, bytes);
    // A document still loading refuses edits already; it is made read-only once loaded.
    if ((od->large & LARGE_FILE_READ_ONLY) && !od->load)
        buf_set_edit_filter(od->doc->buf, refuse_read_only, app);
}

static OpenDoc *g_loaded;
// The cursor of an empty text sits at its end, which is now the end of the file: it goes to
// the start, or to where it was asked to go while the file loaded.
static void place_cursor(App *app, Tab *t) {
    UNUSED(app);
    if (t->od != g_loaded || !t->ed) return;
    const Rope *text = buf_text(t->od->doc->buf);
    t->view.scroll_x = t->view.target_x = 0;
    t->view.scroll_y = t->view.target_y = 0;
    if (t->load_line) {
        editor_set_cursor(t->ed,
                          rope_line_start(text, MIN(t->load_line, rope_line_count(text)) - 1));
        t->view.seen_revision = 0; // brought into sight
    } else {
        editor_set_cursor(t->ed, MIN(t->load_offset, rope_len(text)));
        t->view.scroll_y = t->view.target_y = t->load_scroll;
        t->view.seen_revision = editor_revision(t->ed); // the scroll as it was kept
    }
    t->load_line = t->load_offset = 0;
    t->load_scroll = 0;
}

static void load_done(App *app, OpenDoc *od) {
    buf_set_edit_filter(od->doc->buf, NULL, NULL);
    doc_load_finish(od->load, od->doc);
    doc_load_free(od->load);
    od->load = NULL;
    if (od->large & LARGE_FILE_READ_ONLY) buf_set_edit_filter(od->doc->buf, refuse_read_only, app);
    g_loaded = od;
    app_each_tab(app, app->root_pane, place_cursor);
    app_each_tab(app, app->dock, place_cursor);
    g_loaded = NULL;
    // The language server was left out while the text was empty.
    if (!od->light && !od->lsp) assist_attach(app, od);
    app->dirty = true;
}

static Tab *g_failed_tab;
static OpenDoc *g_failed;
static void find_failed(App *app, Tab *t) {
    UNUSED(app);
    if (t->od == g_failed && !g_failed_tab) g_failed_tab = t;
}

// Closes every tab of a document that could not be read. The document has no path any more,
// so nothing can save its empty text over the file meanwhile.
static void load_failed(App *app, OpenDoc *od) {
    app_set_status(app, "cannot open %s: %s", od->path, strerror(doc_load_error(od->load)));
    doc_load_free(od->load);
    od->load = NULL;
    free(od->doc->path);
    od->doc->path = NULL;
    free(od->path); // nor is it found again for that file, if excerpts keep it
    od->path = NULL;
    // The last tab closed frees the document: count them first, and stop there.
    for (u32 views = od->views; views > 0; views--) {
        g_failed = od;
        g_failed_tab = NULL;
        app_each_tab(app, app->root_pane, find_failed);
        app_each_tab(app, app->dock, find_failed);
        g_failed = NULL;
        if (!g_failed_tab || !app_close_view(app, g_failed_tab)) break;
    }
    app->dirty = true;
}

void large_tick(App *app) {
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!od->load) continue;
        switch (doc_load_poll(od->load, NULL, NULL)) {
        case DOC_LOAD_WAITING:
            if (!app->loads_held) doc_load_start(od->load, app->pool);
            app->dirty = true;
            break;
        case DOC_LOAD_RUNNING:
            app->dirty = true; // the bar moves
            break;
        case DOC_LOAD_DONE:
            load_done(app, od);
            break;
        case DOC_LOAD_FAILED:
            load_failed(app, od);
            return; // the list of documents changed; the next tick goes on
        }
    }
}

bool large_loading(const App *app) {
    for (usize i = 0; i < app->docs.len; i++) {
        const OpenDoc *od = app->docs.items[i];
        if (od->load &&
            !(app->loads_held && doc_load_poll(od->load, NULL, NULL) == DOC_LOAD_WAITING))
            return true;
    }
    return false;
}

static Str megabytes(Arena *arena, u64 bytes) {
    if (bytes < MB(1)) return str_fmt(arena, "%llu KB", (unsigned long long)(bytes / 1024));
    return str_fmt(arena, "%.1f MB", (double)bytes / (double)MB(1));
}

bool large_draw(App *app, Tab *t, RectF area) {
    OpenDoc *od = t->od;
    if (!od->load) return false;
    u64 done, total;
    DocLoadState state = doc_load_poll(od->load, &done, &total);
    if (!total) total = od->doc->disk_size;
    f64 part = total ? MIN(1.0, (f64)done / (f64)total) : 0;
    Renderer *r = app->renderer;
    FontSet *fonts = app->ui_fonts;
    FontMetrics m = fontset_metrics(fonts);
    ArenaMark scratch = scratch_begin(NULL);
    gfx_rect(r, area, g_theme.background);
    Str path = app_display_path(app, od, scratch.arena);
    Str title = str_fmt(scratch.arena, "Loading %.*s", STR_ARG(path));
    Str detail =
        state == DOC_LOAD_WAITING
            ? S("waiting")
            : str_fmt(scratch.arena, "%.*s of %.*s  %d%%", STR_ARG(megabytes(scratch.arena, done)),
                      STR_ARG(megabytes(scratch.arena, total)), (int)(part * 100));
    f32 w = MIN(area.w - pt(app, 40), pt(app, 360)), bar_h = pt(app, 6);
    f32 gap = pt(app, 10), h = m.line_height * 2 + bar_h + gap * 2;
    if (w > pt(app, 40) && area.h > h) {
        f32 x = roundf(area.x + (area.w - w) * 0.5f);
        f32 y = roundf(area.y + (area.h - h) * 0.42f);
        title = text_fit(scratch.arena, fonts, title, w);
        draw_text(r, fonts, title, x, y + m.baseline, g_theme.text, area.x, area.x + area.w);
        y += m.line_height + gap;
        RectF track = {x, y, w, bar_h};
        gfx_rect_styled(r, track, color_alpha(g_theme.dim, 0.25f), bar_h * 0.5f, 0,
                        g_theme.background);
        if (part > 0) {
            RectF fill = {x, y, MAX(bar_h, roundf(w * (f32)part)), bar_h};
            gfx_rect_styled(r, fill, g_theme.accent, bar_h * 0.5f, 0, g_theme.accent);
        }
        y += bar_h + gap;
        draw_text(r, fonts, detail, x, y + m.baseline, g_theme.dim, area.x, area.x + area.w);
    }
    scratch_end(scratch);
    return true;
}

Str large_status(App *app, const OpenDoc *od, Arena *arena) {
    UNUSED(app);
    if (od->load) {
        u64 done, total;
        doc_load_poll(od->load, &done, &total);
        if (!total) total = od->doc->disk_size;
        return str_fmt(arena, "loading %d%%, read-only until loaded",
                       total ? (int)(MIN(done, total) * 100 / total) : 0);
    }
    bool plain = od->large & LARGE_FILE_PLAIN, read_only = od->large & LARGE_FILE_READ_ONLY;
    if (plain && read_only)
        return S("large file: read-only, no syntax colors, folds or language server");
    if (plain) return S("large file: no syntax colors, folds or language server");
    if (read_only) return S("large file: read-only");
    return S("");
}

Str large_query(const OpenDoc *od, bool loading, Arena *arena) {
    UNUSED(arena);
    if (loading) return od->load ? S("true") : S("false");
    bool plain = od->large & LARGE_FILE_PLAIN, read_only = od->large & LARGE_FILE_READ_ONLY;
    if (plain && read_only) return S("plain, read-only");
    if (plain) return S("plain");
    if (read_only) return S("read-only");
    return S("no");
}
