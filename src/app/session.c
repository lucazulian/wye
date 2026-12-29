// The session (workspace.h): what a window keeps of its tabs, panes, docks and folders between
// two starts, written and restored.
#include "app/workspace.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

// --- session ------------------------------------------------------------------

static void session_write_pane(App *app, JsonWriter *w, Pane *p) {
    json_begin_object(w);
    if (p->split) {
        json_key(w, "split");
        json_write_str(w, p->dir == UI_ROW ? S("row") : S("column"));
        json_key(w, "ratio");
        json_write_num(w, p->ratio);
        json_key(w, "a");
        session_write_pane(app, w, p->a);
        json_key(w, "b");
        session_write_pane(app, w, p->b);
    } else {
        json_key(w, "active");
        json_write_int(w, p->active);
        json_key(w, "focused");
        json_write_bool(w, p == app->win->active_pane);
        json_key(w, "tabs");
        json_begin_array(w);
        for (usize i = 0; i < p->tabs.len; i++) {
            Tab *t = p->tabs.items[i];
            // An untitled tab comes back when its text is kept (hot exit), under its number.
            bool untitled = !t->od->path && !t->od->title && t->od->hot_exit_kept;
            if (!untitled && (!t->od->path || t->od->title)) continue;
            json_begin_object(w);
            if (preview_is_shown(t)) {
                json_key(w, "preview");
                json_write_bool(w, true);
            }
            if (untitled) {
                json_key(w, "untitled");
                json_write_int(w, t->od->hot_exit_id);
            } else {
                json_key(w, "path");
                json_write_str(w, str_from_cstr(t->od->path));
            }
            json_key(w, "cursor");
            json_write_int(w, sel_head(editor_primary(t->ed)));
            json_key(w, "scroll");
            json_write_num(w, t->view.target_y / (f64)MAX(app->win->scale, 1));
            json_key(w, "wrap");
            json_write_bool(w, t->view.wrap);
            if (t->pinned) {
                json_key(w, "pinned");
                json_write_bool(w, true);
            }
            json_end_object(w);
        }
        json_end_array(w);
    }
    json_end_object(w);
}

// What a session keeps of the window in use, as members of the object `w` is in: where it is,
// its docks, the folders open in its tree, its panes and their tabs.
static void session_write_window(App *app, JsonWriter *w) {
    int x, y, width, height;
    u32 display;
    window_frame(app->win->window, &x, &y, &width, &height, &display);
    json_key(w, "frame");
    json_begin_object(w);
    json_key(w, "x");
    json_write_int(w, x);
    json_key(w, "y");
    json_write_int(w, y);
    json_key(w, "width");
    json_write_int(w, width);
    json_key(w, "height");
    json_write_int(w, height);
    json_key(w, "display");
    json_write_int(w, display);
    json_end_object(w);
    // Each dock by its side; "sidebar" too, for an older Wye.
    json_key(w, "sidebar");
    json_write_bool(w, app_side_dock(app, SIDE_FILES)->visible);
    json_key(w, "docks");
    json_begin_object(w);
    for (u32 i = 0; i < SIDE_DOCKS; i++) {
        static const char *const names[SIDE_DOCKS] = {"left", "right", "top", "bottom"};
        json_key(w, names[i]);
        json_begin_object(w);
        json_key(w, "visible");
        json_write_bool(w, app->win->docks[i].visible);
        json_key(w, "size");
        json_write_num(w, app->win->docks[i].size / MAX(app->win->scale, 1));
        json_end_object(w);
    }
    json_end_object(w);
    json_key(w, "expanded");
    json_begin_array(w);
    if (app->project) {
        for (u32 i = 0; i < app->project->count; i++) {
            const ProjectEntry *e = &app->project->entries[i];
            if (e->is_dir && map_get(&app->win->tree.expanded, str_hash(e->path), NULL))
                json_write_str(w, e->path);
        }
    }
    json_end_array(w);
    json_key(w, "panes");
    session_write_pane(app, w, app->win->root_pane);
}

void app_save_session(App *app) {
    if (app->opt.no_session || !app->win->root_pane) return;
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "root");
    json_write_str(&w, str_from_cstr(app->root));
    json_key(&w, "folders");
    json_begin_array(&w);
    for (u32 i = 0; i < app->folder_count; i++) json_write_str(&w, str_from_cstr(app->folders[i]));
    json_end_array(&w);
    // The window in use as the members of the file itself, which is all an older Wye reads;
    // then every window of the project, that one marked.
    AppWindow *mine = app->win;
    session_write_window(app, &w);
    json_key(&w, "windows");
    json_begin_array(&w);
    for (usize i = 0; i < app->windows.len; i++) {
        app->win = app->windows.items[i];
        if (!app->win->root_pane) continue;
        json_begin_object(&w);
        session_write_window(app, &w);
        if (app->win == mine) {
            json_key(&w, "front");
            json_write_bool(&w, true);
        }
        json_end_object(&w);
    }
    app->win = mine;
    json_end_array(&w);
    json_end_object(&w);

    Str dir = config_dir(scratch.arena);
    mkdir(str_cstr(scratch.arena, dir), 0755);
    mkdir(str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/sessions", STR_ARG(dir))), 0755);
    Str path = config_session_path(scratch.arena, str_from_cstr(app->root));
    wye_keep(app->wye, str_cstr(scratch.arena, path), (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
    wye_save_windows(app->wye);
}

static void session_read_pane(App *app, Pane *p, const JsonValue *v, int depth, Pane **focused) {
    Str split = json_str(json_get(v, "split"), S(""));
    if (split.len && depth < 8 && json_get(v, "a") && json_get(v, "b")) {
        p->split = true;
        p->dir = str_eq(split, S("row")) ? UI_ROW : UI_COLUMN;
        p->ratio = (f32)CLAMP(json_num(json_get(v, "ratio"), 0.5), 0.1, 0.9);
        p->a = app_pane_new(p);
        p->b = app_pane_new(p);
        session_read_pane(app, p->a, json_get(v, "a"), depth + 1, focused);
        session_read_pane(app, p->b, json_get(v, "b"), depth + 1, focused);
        return;
    }
    const JsonValue *tabs = json_get(v, "tabs");
    for (u32 i = 0; tabs && i < tabs->item_count; i++) {
        const JsonValue *tv = tabs->items[i];
        ArenaMark scratch = scratch_begin(NULL);
        char *path = str_cstr(scratch.arena, json_str(json_get(tv, "path"), S("")));
        i64 untitled = json_int(json_get(tv, "untitled"), 0);
        // A file that is gone still comes back when its unsaved text was kept (hot exit).
        bool file = *path && (os_file_info(path).exists || hot_exit_has(app, path));
        if (file || (untitled > 0 && untitled <= UINT32_MAX)) {
            app->win->active_pane = p;
            usize tabs_before = p->tabs.len;
            Tab *t = file ? app_open_path(app, path) : hot_exit_open_untitled(app, (u32)untitled);
            if (t) {
                if (json_bool(json_get(tv, "preview"), false) && p->tabs.len > tabs_before)
                    preview_turn_on(app, t);
                editor_set_cursor(t->ed, (u32)json_int(json_get(tv, "cursor"), 0));
                t->view.wrap = json_bool(json_get(tv, "wrap"), t->view.wrap);
                t->pinned = json_bool(json_get(tv, "pinned"), false);
                f64 y = json_num(json_get(tv, "scroll"), 0) * (f64)app->win->scale;
                if (t->od->load) { // a large file still loading: the place waits for its text
                    t->load_offset = (u32)json_int(json_get(tv, "cursor"), 0);
                    t->load_scroll = y;
                }
                t->view.scroll_y = t->view.target_y = y;
                // Keep the restored scroll: do not jump to the cursor.
                t->view.seen_revision = editor_revision(t->ed);
            }
        }
        scratch_end(scratch);
    }
    if (p->tabs.len)
        p->active = (u32)CLAMP(json_int(json_get(v, "active"), 0), 0, (i64)p->tabs.len - 1);
    if (json_bool(json_get(v, "focused"), false)) *focused = p;
}

// Empty leaves left by files that no longer exist are folded away.
static void prune_empty(App *app, Pane *p) {
    if (p->split) {
        Pane *a = p->a, *b = p->b;
        prune_empty(app, a);
        prune_empty(app, b);
        return;
    }
    if (p->tabs.len == 0 && p->parent) app_pane_collapse(app, p);
}

// One window of a session, as session_write_window wrote it, into the window in use. False
// when it brought back no tab.
static bool session_read_window(App *app, const JsonValue *v) {
    const JsonValue *panes = json_get(v, "panes");
    if (!panes) return false;
    {
        const JsonValue *docks = json_get(v, "docks");
        if (docks && docks->type == JSON_OBJECT) {
            static const char *const names[SIDE_DOCKS] = {"left", "right", "top", "bottom"};
            for (u32 i = 0; i < SIDE_DOCKS; i++) {
                const JsonValue *d = json_get(docks, names[i]);
                if (!d) continue;
                SideDock *sd = &app->win->docks[i];
                sd->visible = json_bool(json_get(d, "visible"), sd->visible);
                sd->size = (f32)CLAMP(json_num(json_get(d, "size"), sd->size / app->win->scale), 80,
                                      2000) *
                           app->win->scale;
            }
        } else { // from before the docks: the sidebar was the dock of the files
            SideDock *d = app_side_dock(app, SIDE_FILES);
            d->visible = json_bool(json_get(v, "sidebar"), d->visible);
            d->size =
                (f32)CLAMP(json_num(json_get(v, "sidebar_width"), app->settings.sidebar_width), 120,
                           800) *
                app->win->scale;
        }
        const JsonValue *expanded = json_get(v, "expanded");
        for (u32 i = 0; expanded && i < expanded->item_count; i++)
            map_put(&app->win->tree.expanded, str_hash(json_str(expanded->items[i], S(""))), 1);
        Pane *focused = NULL;
        session_read_pane(app, app->win->root_pane, panes, 0, &focused);
        prune_empty(app, app->win->root_pane);
        Pane *leaf = app->win->root_pane;
        while (leaf->split) leaf = leaf->a;
        app->win->active_pane = leaf;
        // The focused pane may have been pruned; only use it if it survived.
        if (focused) {
            Pane *stack[64];
            int n = 0;
            stack[n++] = app->win->root_pane;
            while (n > 0) {
                Pane *q = stack[--n];
                if (q == focused && !q->split) app->win->active_pane = q;
                if (q->split && n < 62) stack[n++] = q->a, stack[n++] = q->b;
            }
        }
    }
    return app_active_tab(app) != NULL;
}

bool app_restore_session(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Str path = config_session_path(scratch.arena, str_from_cstr(app->root));
    Str json;
    bool ok = false;
    if (os_read_file(scratch.arena, str_cstr(scratch.arena, path), &json)) {
        JsonValue *root = json_parse(scratch.arena, json, NULL);
        // Folders added to the project; the watchers start with the project's own.
        const JsonValue *folders = json_get(root, "folders");
        for (u32 i = 0; folders && folders->type == JSON_ARRAY && i < folders->item_count &&
                        app->folder_count < 64;
             i++) {
            Str f = json_str(folders->items[i], S(""));
            if (f.len && f.ptr[0] == '/' && os_file_info(str_cstr(scratch.arena, f)).is_dir)
                app_folder_push(app, str_cstr(scratch.arena, f), false);
        }
        // The windows the project had: this one takes the one that had the keys, and with
        // "windows.restore": "all" the others come back beside it. A file of an older Wye
        // is a list of one.
        const JsonValue *list = json_get(root, "windows");
        u32 count = list && list->type == JSON_ARRAY ? list->item_count : 0;
        u32 front = 0;
        for (u32 i = 0; i < count; i++)
            if (json_bool(json_get(list->items[i], "front"), false)) front = i;
        ok = session_read_window(app, count ? list->items[front] : root);
        bool all = app->settings.windows.restore == WINDOWS_RESTORE_ALL;
        AppWindow *first = app->win;
        for (u32 i = 0; all && i < count && app->windows.len < WINDOWS_SESSION_MAX; i++) {
            const JsonValue *v = list->items[i];
            if (i == front || !v || v->type != JSON_OBJECT) continue;
            int x = 0, y = 0, width, height;
            window_frame(first->window, NULL, NULL, &width, &height, NULL);
            const JsonValue *frame = json_get(v, "frame");
            int fx = (int)json_int(json_get(frame, "x"), 0),
                fy = (int)json_int(json_get(frame, "y"), 0);
            int fw = (int)json_int(json_get(frame, "width"), 0);
            int fh = (int)json_int(json_get(frame, "height"), 0);
            // A hidden window is a test's, of the size the test gave it.
            if (!app->opt.hidden && fw > 0 && fh > 0 && fw < 100000 && fh < 100000 &&
                window_frame_on_screen(fx, fy, fw, fh))
                x = fx, y = fy, width = fw, height = fh;
            AppWindow *w = app_open_window(app, width, height, x, y);
            if (!w) break;
            // A window none of whose files is there any more does not come back.
            if (!session_read_window(app, v)) {
                app->win = first;
                app_close_window(app, w);
            }
        }
        app->win = first;
        app->laid_out = NULL;
        // The others were opened after it, and it is the one that had the keys.
        if (app->windows.len > 1) wye_focus_window(app->wye, app, first);
    }
    scratch_end(scratch);
    return ok;
}
