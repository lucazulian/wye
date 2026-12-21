// Bookmarks: lines marked to come back to, with a mark in the gutter, kept per project
// (workspace/bookmarks.h holds them; this file gives them actions, a list and a file).
#include "app/app.h"

#include "base/utf8.h"
#include "workspace/bookmarks.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

struct AppBookmarks {
    Bookmarks set;
    u64 saved; // the set's serial when it was last written
};

// Where a project's bookmarks are kept: one file per project folder, beside the debugger's.
static char *state_path(App *app, Arena *arena, bool make) {
    Str dir = str_fmt(arena, "%.*s/bookmarks", STR_ARG(config_dir(arena)));
    if (make) {
        mkdir(str_cstr(arena, config_dir(arena)), 0755);
        mkdir(str_cstr(arena, dir), 0755);
    }
    return str_cstr(arena, str_fmt(arena, "%.*s/%016llx.json", STR_ARG(dir),
                                   (unsigned long long)str_hash(str_from_cstr(app->root))));
}

static void save(App *app) {
    struct AppBookmarks *b = app->bookmarks;
    if (app->no_project || b->saved == b->set.serial) return;
    ArenaMark scratch = scratch_begin(NULL);
    bookmarks_refresh(&b->set);
    const char *path = state_path(app, scratch.arena, true);
    if (!b->set.items.len)
        os_remove_file(path);
    else if (!os_write_file(path, bookmarks_save(&b->set, app->root, scratch.arena)))
        app_set_status(app, "cannot keep the bookmarks in %s", path);
    b->saved = b->set.serial;
    scratch_end(scratch);
}

void bookmarks_init(App *app) {
    struct AppBookmarks *b = calloc(1, sizeof *b);
    ASSERT(b);
    app->bookmarks = b;
    if (app->no_project) return;
    ArenaMark scratch = scratch_begin(NULL);
    const char *path = state_path(app, scratch.arena, false);
    Str json;
    if (os_file_info(path).size < MB(4) && os_read_file(scratch.arena, path, &json))
        bookmarks_load(&b->set, app->root, json);
    b->saved = b->set.serial;
    scratch_end(scratch);
}

void bookmarks_shutdown(App *app) {
    struct AppBookmarks *b = app->bookmarks;
    if (!b) return;
    // The rows as the open files have them now.
    b->saved = 0;
    save(app);
    bookmarks_free(&b->set);
    free(b);
    app->bookmarks = NULL;
}

// The bookmarks of open files follow their text; a file read again gets them anew.
void bookmarks_tick(App *app) {
    struct AppBookmarks *b = app->bookmarks;
    if (!b) return;
    for (usize i = 0; i < b->set.items.len; i++) {
        Bookmark *m = &b->set.items.items[i];
        OpenDoc *od = app_find_doc(app, m->path);
        const Buffer *buf = od && !od->multi ? od->doc->buf : NULL;
        if (buf == m->buf) continue;
        // The buffer it was in may be gone: the row last seen is where it was.
        m->buf = NULL;
        if (buf) bookmarks_attach(&b->set, m->path, buf);
    }
    bookmarks_refresh(&b->set);
    save(app);
}

void bookmarks_doc_dropped(App *app, const OpenDoc *od) {
    struct AppBookmarks *b = app->bookmarks;
    if (!b || od->multi) return;
    bookmarks_detach(&b->set, od->doc->buf);
    b->saved = 0; // the rows it leaves are written
}

bool bookmark_on_row(const OpenDoc *od, u32 row) {
    const struct AppBookmarks *b = od && od->app ? od->app->bookmarks : NULL;
    if (!b || !b->set.items.len || !od->path || od->multi) return false;
    return bookmarks_has(&b->set, od->path, row);
}

void bookmark_draw_mark(Renderer *r, RectF at) {
    // A ribbon: a bar with a notch cut into its foot, as bookmarks are drawn elsewhere.
    f32 w = MAX(3, roundf(at.w * 0.6f)), h = MAX(6, roundf(at.h * 0.7f));
    f32 x = at.x + roundf((at.w - w) * 0.5f), y = at.y + roundf((at.h - h) * 0.5f);
    f32 notch = roundf(MIN(h * 0.3f, w * 0.5f));
    gfx_rect(r, (RectF){x, y, w, h - notch}, g_theme.accent);
    // The two tails, each narrowing to a point away from the middle.
    for (f32 i = 0; i < notch; i++) {
        f32 tail = MAX(1, roundf((w * 0.5f) * (1 - (i + 1) / (notch + 1))));
        gfx_rect(r, (RectF){x, y + h - notch + i, tail, 1}, g_theme.accent);
        gfx_rect(r, (RectF){x + w - tail, y + h - notch + i, tail, 1}, g_theme.accent);
    }
}

// --- actions --------------------------------------------------------------------------------

// The file and row of the cursor in the text in front; NULL when it is not a file's.
static Tab *here(App *app, u32 *row) {
    Tab *t = app_text_tab(app);
    if (!t || !t->od->path || t->od->multi) return NULL;
    *row = rope_offset_to_point(buf_text(t->od->doc->buf), editor_primary(t->ed).start).row;
    return t;
}

static void go_to(App *app, const char *path, u32 row) {
    char *copy = strdup(path); // the set may change while the file opens
    ASSERT(copy);
    Tab *t = app_open_path(app, copy);
    if (t) {
        assist_push_place(app);
        const Rope *text = buf_text(t->od->doc->buf);
        u32 rows = rope_line_count(text);
        editor_set_cursor(t->ed, rope_line_start(text, MIN(row, rows ? rows - 1 : 0)));
        app->win->focus = FOCUS_EDITOR;
    }
    free(copy);
}

static Str shown_path(const App *app, const char *path) {
    Str p = str_from_cstr(path), root = str_from_cstr(app->root);
    if (str_starts_with(p, root) && p.len > root.len && p.ptr[root.len] == '/')
        return str_sub(p, root.len + 1, p.len);
    return p;
}

static void chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    BookmarkPlaces all = {0};
    bookmarks_list(&app->bookmarks->set, &all);
    if (item->ref < all.len) go_to(app, all.items[item->ref].path, all.items[item->ref].row);
    array_free(&all);
}

// Every bookmark in a list, with its line's text, that goes to the one chosen.
static void show_list(App *app) {
    BookmarkPlaces all = {0};
    bookmarks_list(&app->bookmarks->set, &all);
    if (!all.len) {
        app_set_status(app, "no bookmarks");
        array_free(&all);
        return;
    }
    array_clear(&app->win->picker.all);
    for (usize i = 0; i < all.len; i++) {
        PickItem item = {.ref = (u32)i};
        Str path = shown_path(app, all.items[i].path);
        snprintf(item.detail, sizeof item.detail, "%.*s:%u", (int)MIN(path.len, 50), path.ptr,
                 all.items[i].row + 1);
        // The line's text, from the open file when it is open.
        OpenDoc *od = app_find_doc(app, all.items[i].path);
        if (od && !od->multi) {
            const Rope *text = buf_text(od->doc->buf);
            if (all.items[i].row < rope_line_count(text)) {
                u32 start = rope_line_start(text, all.items[i].row);
                u32 end = MIN(rope_line_end(text, all.items[i].row), start + 200);
                char line[201];
                u32 n = rope_read(text, start, end, line);
                Str shown = str_trim((Str){line, n});
                snprintf(item.label, sizeof item.label, "%.*s", (int)shown.len, shown.ptr);
            }
        }
        if (!item.label[0])
            snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(path.len, 300), path.ptr);
        while (*item.label && !utf8_valid(str_from_cstr(item.label)))
            item.label[strlen(item.label) - 1] = 0;
        while (*item.detail && !utf8_valid(str_from_cstr(item.detail)))
            item.detail[strlen(item.detail) - 1] = 0;
        array_push(&app->win->picker.all, item);
    }
    array_free(&all);
    picker_open_list(app, "Bookmarks", chosen);
}

bool bookmarks_enabled(App *app, const char *action) {
    struct AppBookmarks *b = app->bookmarks;
    if (!b) return false;
    u32 row;
    Tab *t = here(app, &row);
    if (!strcmp(action, "bookmark-toggle")) return t != NULL;
    if (!strcmp(action, "bookmark-clear-file")) {
        if (!t) return false;
        for (usize i = 0; i < b->set.items.len; i++)
            if (!strcmp(b->set.items.items[i].path, t->od->path)) return true;
        return false;
    }
    return b->set.items.len > 0;
}

void act_bookmark(App *app, int what, int arg) {
    UNUSED(arg);
    struct AppBookmarks *b = app->bookmarks;
    if (!b) return;
    u32 row = 0;
    Tab *t = here(app, &row);
    const char *path = t ? t->od->path : "";
    switch (what) {
    case BOOKMARK_TOGGLE:
        if (!t) {
            app_set_status(app, "bookmarks are set in a file's text");
            return;
        }
        bookmarks_toggle(&b->set, path, t->od->doc->buf, row);
        break;
    case BOOKMARK_NEXT:
    case BOOKMARK_PREVIOUS: {
        BookmarkPlace to;
        if (!bookmarks_step(&b->set, path, row, what == BOOKMARK_NEXT ? 1 : -1, &to)) {
            app_set_status(app, "no bookmarks");
            return;
        }
        go_to(app, to.path, to.row);
        break;
    }
    case BOOKMARK_LIST:
        show_list(app);
        break;
    case BOOKMARK_CLEAR_FILE:
        if (t) app_set_status(app, "%u bookmarks removed", bookmarks_clear(&b->set, path));
        break;
    case BOOKMARK_CLEAR_ALL:
        app_set_status(app, "%u bookmarks removed", bookmarks_clear(&b->set, NULL));
        break;
    }
    save(app);
    app->dirty = true;
}

Str bookmarks_text(App *app, Arena *arena) {
    if (!app->bookmarks) return S("");
    BookmarkPlaces all = {0};
    bookmarks_list(&app->bookmarks->set, &all);
    Str out = S("");
    for (usize i = 0; i < all.len; i++) {
        Str path = shown_path(app, all.items[i].path);
        out = str_fmt(arena, "%.*s%s%.*s:%u", STR_ARG(out), i ? "; " : "", STR_ARG(path),
                      all.items[i].row + 1);
    }
    array_free(&all);
    return out;
}
