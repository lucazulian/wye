// Commands about files and folders: creating, renaming and trashing entries
// of the file tree, paths to the clipboard, the system's open dialogs, the
// list of recent folders, and closing several tabs at once.
#include "app/app.h"

#include "base/json.h"
#include "platform/os.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#define RECENT_MAX 12

static Str base_name(Str path) {
    usize slash = STR_NPOS;
    for (usize i = 0; i < path.len; i++)
        if (path.ptr[i] == '/') slash = i;
    return slash == STR_NPOS ? path : str_sub(path, slash + 1, path.len);
}

static Str dir_name(Str path) {
    Str name = base_name(path);
    return path.len > name.len + 1 ? str_sub(path, 0, path.len - name.len - 1) : S("/");
}

// A path as the person knows it: relative to the project when inside it.
static Str shown(const App *app, Arena *arena, Str abs) {
    Str root = str_from_cstr(app->root);
    if (str_eq(abs, root)) return base_name(root);
    return project_rel_path(app->project, app->root, arena, abs);
}

bool files_target(App *app, Arena *arena, Str *abs, bool *is_dir, bool *is_root) {
    *is_dir = *is_root = false;
    if (app->win->focus != FOCUS_TREE) {
        Tab *t = app_active_tab(app);
        if (!t || !t->od->path) return false;
        *abs = str_dup(arena, str_from_cstr(t->od->path));
        return true;
    }
    if (app->no_project) return false;
    FileTree *t = &app->win->tree;
    tree_rows(app);
    if (t->at_root || !app->project || t->selected >= t->rows.len) {
        *abs = str_dup(arena, str_from_cstr(app->root));
        *is_dir = *is_root = true;
        return true;
    }
    const ProjectEntry *e = &app->project->entries[t->rows.items[t->selected]];
    *abs = project_abs_path(app->project, app->root, arena, e->path);
    *is_dir = e->is_dir;
    // A folder added to the project is a root too: not renamed or trashed from here.
    *is_root = e->depth == 0 && (e->mount || !e->path.len);
    return true;
}

// Opens every folder above a path of the project in the file tree.
static void expand_to(App *app, Str rel) {
    // The top-level folder it is in: the project's own (an empty path) or an added one.
    map_remove(&app->win->tree.expanded, str_hash(S("")) ^ TREE_CLOSED);
    bool top = true;
    for (usize i = 0; i < rel.len; i++) {
        if (rel.ptr[i] != '/') continue;
        Str above = str_sub(rel, 0, i);
        if (top) map_remove(&app->win->tree.expanded, str_hash(above) ^ TREE_CLOSED);
        top = false;
        map_put(&app->win->tree.expanded, str_hash(above), 1);
    }
    app->win->tree.revision++;
    app->dirty = true;
}

// --- new file, new folder -------------------------------------------------------

// What the question being asked is about. One question at a time.

static bool make_folders(char *path) {
    for (char *p = path + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        bool ok = mkdir(path, 0755) == 0 || errno == EEXIST;
        *p = '/';
        if (!ok) return false;
    }
    return true;
}

static void new_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    text = str_trim(text);
    while (text.len && text.ptr[text.len - 1] == '/') text.len--;
    if (!text.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    // A name, or a path below the folder: never outside it.
    bool inside = text.ptr[0] != '/';
    for (usize i = 0; i + 1 < text.len; i++)
        if (text.ptr[i] == '.' && text.ptr[i + 1] == '.' && (i == 0 || text.ptr[i - 1] == '/') &&
            (i + 2 == text.len || text.ptr[i + 2] == '/'))
            inside = false;
    char *full = str_cstr(scratch.arena,
                          str_fmt(scratch.arena, "%s/%.*s", app->win->asked.path, STR_ARG(text)));
    Str label = shown(app, scratch.arena, str_from_cstr(full));
    if (!inside) {
        app_set_status(app, "give a name, or a path below the folder");
    } else if (os_file_info(full).exists) {
        app_set_status(app, "%.*s already exists", STR_ARG(label));
    } else if (!make_folders(full)) {
        app_set_status(app, "cannot create %.*s: %s", STR_ARG(label), strerror(errno));
    } else {
        int fd = app->win->asked.folder ? mkdir(full, 0755)
                                        : open(full, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd < 0) {
            app_set_status(app, "cannot create %.*s: %s", STR_ARG(label), strerror(errno));
        } else {
            if (!app->win->asked.folder) close(fd);
            expand_to(app,
                      str_concat(scratch.arena, label, app->win->asked.folder ? S("/") : S("")));
            app_rescan(app);
            if (!app->win->asked.folder && app_open_path(app, full)) app->win->focus = FOCUS_EDITOR;
            app_set_status(app, "created %.*s", STR_ARG(label));
        }
    }
    scratch_end(scratch);
}

static void ask_new(App *app, bool folder) {
    if (app->no_project) {
        app_set_status(app, "open a folder first");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str abs = str_from_cstr(app->root);
    bool is_dir = true, is_root;
    // Next to the selected file, inside the selected folder, or in the project.
    if (files_target(app, scratch.arena, &abs, &is_dir, &is_root) && !is_dir) abs = dir_name(abs);
    if (str_eq(project_rel_path(app->project, app->root, scratch.arena, abs), abs))
        abs = str_from_cstr(app->root); // outside every folder of the project
    snprintf(app->win->asked.path, sizeof app->win->asked.path, "%.*s", STR_ARG(abs));
    app->win->asked.folder = folder;
    char title[200];
    snprintf(title, sizeof title, "New %s in %.*s/", folder ? "folder" : "file",
             (int)MIN(shown(app, scratch.arena, abs).len, 150), shown(app, scratch.arena, abs).ptr);
    picker_open(app, PICK_INPUT, title, new_answer);
    scratch_end(scratch);
}

// --- rename, trash ----------------------------------------------------------------

static void rename_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    text = str_trim(text);
    ArenaMark scratch = scratch_begin(NULL);
    Str from = str_from_cstr(app->win->asked.path);
    char *to = str_cstr(
        scratch.arena, str_fmt(scratch.arena, "%.*s/%.*s", STR_ARG(dir_name(from)), STR_ARG(text)));
    if (!text.len || str_eq(text, base_name(from))) {
        // Nothing to do.
    } else if (str_find_char(text, '/') != STR_NPOS || str_eq(text, S("..")) ||
               str_eq(text, S("."))) {
        app_set_status(app, "give a name, not a path");
    } else if (os_file_info(to).exists) {
        app_set_status(app, "%.*s already exists", STR_ARG(text));
    } else {
        // Language servers that update imports see the old names first.
        bool folder = os_file_info(app->win->asked.path).is_dir;
        lspx_will_rename(app, app->win->asked.path, to, folder);
        if (rename(app->win->asked.path, to) != 0) {
            app_set_status(app, "cannot rename: %s", strerror(errno));
        } else {
            lspx_did_rename(app, app->win->asked.path, to, folder);
            app_path_renamed(app, app->win->asked.path, to);
            app_rescan(app);
            app_set_status(app, "renamed to %.*s", STR_ARG(text));
        }
    }
    scratch_end(scratch);
}

static void trash_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref != 0) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str label = shown(app, scratch.arena, str_from_cstr(app->win->asked.path));
    localhist_trashing(app,
                       app->win->asked.path); // it can be brought back from the local history too
    if (platform_trash(app->win->asked.path)) {
        app_set_status(app, "moved %.*s to the Trash", STR_ARG(label));
        app_rescan(app);
    } else {
        app_set_status(app, "cannot move %.*s to the Trash", STR_ARG(label));
    }
    scratch_end(scratch);
}

// The entries a question about several is about, as absolute paths (malloc'd), are
// app->many_paths.
static void many_clear(App *app) {
    for (usize i = 0; i < app->many_paths.len; i++) free(app->many_paths.items[i]);
    array_free(&app->many_paths);
}

static void trash_many_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref != 0) {
        many_clear(app);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    u32 moved = 0;
    Str failed = {0};
    for (usize i = 0; i < app->many_paths.len; i++) {
        if (platform_trash(app->many_paths.items[i]))
            moved++;
        else if (!failed.len)
            failed = shown(app, scratch.arena, str_from_cstr(app->many_paths.items[i]));
    }
    if (failed.len)
        app_set_status(app, "moved %u of %zu items to the Trash; cannot move %.*s", moved,
                       app->many_paths.len, STR_ARG(failed));
    else
        app_set_status(app, "moved %u items to the Trash", moved);
    if (moved) {
        tree_unmark(app);
        app_rescan(app);
    }
    many_clear(app);
    scratch_end(scratch);
}

// Several entries selected together go to the Trash after one question.
static bool ask_trash_many(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Str *paths;
    u32 n = app->win->focus == FOCUS_TREE ? tree_targets(app, scratch.arena, &paths) : 0;
    if (n) {
        many_clear(app);
        for (u32 i = 0; i < n; i++)
            array_push(&app->many_paths, strndup(paths[i].ptr, paths[i].len));
        static const char *const choices[] = {"Move to Trash", "Cancel"};
        char title[200];
        if (n == 1)
            snprintf(title, sizeof title, "Move %.*s to the Trash?",
                     (int)MIN(base_name(paths[0]).len, 120), base_name(paths[0]).ptr);
        else
            snprintf(title, sizeof title, "Move %u items to the Trash?", n);
        app_ask(app, title, choices, 2, trash_many_answer);
    }
    scratch_end(scratch);
    return n > 0;
}

// Rename and trash act on the file tree's selection only.
static void ask_entry(App *app, bool trash) {
    if (trash && ask_trash_many(app)) return;
    if (!trash && app->win->focus == FOCUS_TREE && tree_marked_count(app)) {
        app_set_status(app, "rename one file or folder at a time");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str abs;
    bool is_dir, is_root;
    if (app->win->focus != FOCUS_TREE ||
        !files_target(app, scratch.arena, &abs, &is_dir, &is_root) || is_root) {
        app_set_status(app, "select a file or folder in the file tree first");
        scratch_end(scratch);
        return;
    }
    snprintf(app->win->asked.path, sizeof app->win->asked.path, "%.*s", STR_ARG(abs));
    Str name = base_name(abs);
    char title[200];
    if (trash) {
        static const char *const choices[] = {"Move to Trash", "Cancel"};
        snprintf(title, sizeof title, "Move %s %.*s to the Trash?", is_dir ? "the folder" : "",
                 (int)MIN(name.len, 120), name.ptr);
        app_ask(app, title, choices, 2, trash_answer);
    } else {
        snprintf(title, sizeof title, "Rename %.*s to", (int)MIN(name.len, 150), name.ptr);
        picker_open(app, PICK_INPUT, title, rename_answer);
        editor_insert(app->win->picker.query, name);
        editor_select_all(app->win->picker.query);
    }
    scratch_end(scratch);
}

// --- move, copy, duplicate ----------------------------------------------------------

bool files_transfer(App *app, const char *from, const char *dir, bool copy) {
    if (collab_is_guest(app)) {
        app_set_status(app, "files of a shared project are moved and copied by the host");
        return false;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str src = str_from_cstr(from), into = str_from_cstr(dir);
    while (src.len > 1 && src.ptr[src.len - 1] == '/') src.len--;
    Str name = base_name(src);
    bool ok = false;
    bool inside = into.len >= src.len && !memcmp(into.ptr, src.ptr, src.len) &&
                  (into.len == src.len || into.ptr[src.len] == '/');
    if (!os_file_info(dir).is_dir) {
        app_set_status(app, "%.*s is not a folder", STR_ARG(shown(app, scratch.arena, into)));
    } else if (inside) {
        app_set_status(app, "a folder does not go into itself");
    } else if (copy) {
        Str to = os_copy_name(scratch.arena, into, name, false);
        ok = os_copy_path(str_cstr(scratch.arena, src), str_cstr(scratch.arena, to));
        if (ok) {
            expand_to(app, shown(app, scratch.arena, to));
            app_set_status(app, "copied to %.*s", STR_ARG(shown(app, scratch.arena, to)));
        } else {
            app_set_status(app, "cannot copy %.*s: %s", STR_ARG(name), strerror(errno));
        }
    } else if (str_eq(dir_name(src), into)) {
        // It is there already.
    } else {
        char *to = str_cstr(scratch.arena,
                            str_fmt(scratch.arena, "%.*s/%.*s", STR_ARG(into), STR_ARG(name)));
        Str label = shown(app, scratch.arena, str_from_cstr(to));
        char *old_path = str_cstr(scratch.arena, src);
        bool folder = os_file_info(old_path).is_dir;
        if (os_file_info(to).exists) {
            app_set_status(app, "%.*s already exists", STR_ARG(label));
        } else {
            lspx_will_rename(app, old_path, to, folder);
            if (rename(old_path, to) != 0) {
                app_set_status(app, "cannot move %.*s: %s", STR_ARG(name), strerror(errno));
            } else {
                ok = true;
                lspx_did_rename(app, old_path, to, folder);
                app_path_renamed(app, old_path, to);
                expand_to(app, label);
                app_set_status(app, "moved to %.*s", STR_ARG(label));
            }
        }
    }
    if (ok) app_rescan(app);
    scratch_end(scratch);
    return ok;
}

static void clip_clear(App *app) {
    for (usize i = 0; i < app->file_clip.len; i++) free(app->file_clip.items[i]);
    array_clear(&app->file_clip);
}

// Duplicate, cut, copy and paste, on the file tree's selection.
static void tree_clip(App *app, int what) {
    ArenaMark scratch = scratch_begin(NULL);
    Str abs;
    bool is_dir, is_root;
    Str *several;
    u32 count = app->win->focus == FOCUS_TREE && what != FILE_PASTE
                    ? tree_targets(app, scratch.arena, &several)
                    : 0;
    if (count) {
        if (what == FILE_DUPLICATE && collab_is_guest(app)) {
            app_set_status(app, "files of a shared project are copied by the host");
        } else if (what == FILE_DUPLICATE) {
            u32 copied = 0;
            for (u32 i = 0; i < count; i++) {
                Str to =
                    os_copy_name(scratch.arena, dir_name(several[i]), base_name(several[i]), true);
                if (os_copy_path(str_cstr(scratch.arena, several[i]), str_cstr(scratch.arena, to)))
                    copied++;
            }
            if (copied) app_rescan(app);
            app_set_status(app, "duplicated %u of %u items", copied, count);
        } else {
            clip_clear(app);
            for (u32 i = 0; i < count; i++)
                array_push(&app->file_clip, strndup(several[i].ptr, several[i].len));
            app->file_clip_cut = what == FILE_CUT;
            app_set_status(app, "%s %u items: paste them into a folder",
                           what == FILE_CUT ? "cut" : "copied", count);
        }
    } else if (app->win->focus != FOCUS_TREE ||
               !files_target(app, scratch.arena, &abs, &is_dir, &is_root)) {
        app_set_status(app, "select a file or folder in the file tree first");
    } else if (what == FILE_PASTE) {
        if (!app->file_clip.len) app_set_status(app, "nothing was cut or copied in the file tree");
        // Into the selected folder, or next to the selected file.
        char *dir = str_cstr(scratch.arena, is_dir ? abs : dir_name(abs));
        bool all = app->file_clip.len > 0;
        for (usize i = 0; i < app->file_clip.len; i++)
            all &= files_transfer(app, app->file_clip.items[i], dir, !app->file_clip_cut);
        // What was cut is moved once.
        if (all && app->file_clip_cut) clip_clear(app);
        if (all) tree_unmark(app);
    } else if (is_root) {
        app_set_status(app, "a folder of the project is not copied or moved from here");
    } else if (what == FILE_DUPLICATE) {
        Str to = os_copy_name(scratch.arena, dir_name(abs), base_name(abs), true);
        if (collab_is_guest(app)) {
            app_set_status(app, "files of a shared project are copied by the host");
        } else if (os_copy_path(str_cstr(scratch.arena, abs), str_cstr(scratch.arena, to))) {
            app_rescan(app);
            app_set_status(app, "copied to %.*s", STR_ARG(shown(app, scratch.arena, to)));
        } else {
            app_set_status(app, "cannot copy %.*s: %s", STR_ARG(base_name(abs)), strerror(errno));
        }
    } else {
        clip_clear(app);
        array_push(&app->file_clip, strndup(abs.ptr, abs.len));
        app->file_clip_cut = what == FILE_CUT;
        app_set_status(app, "%s %.*s: paste it into a folder", what == FILE_CUT ? "cut" : "copied",
                       STR_ARG(shown(app, scratch.arena, abs)));
    }
    scratch_end(scratch);
}

// --- recent folders ---------------------------------------------------------------

static char *recent_file(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/recent.json", STR_ARG(config_dir(arena))));
}

static void recent_load(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Str json;
    if (os_read_file(scratch.arena, recent_file(scratch.arena), &json)) {
        const JsonValue *list = json_parse(scratch.arena, json, NULL);
        for (u32 i = 0; list && i < list->item_count && app->recent.len < RECENT_MAX; i++) {
            Str path = json_str(list->items[i], S(""));
            if (path.len && path.ptr[0] == '/')
                array_push(&app->recent, strndup(path.ptr, path.len));
        }
    }
    scratch_end(scratch);
}

void files_recent_reload(App *app) {
    for (usize i = 0; i < app->recent.len; i++) free(app->recent.items[i]);
    array_clear(&app->recent);
    recent_load(app);
}

// recent.json for the list as it is, without the folder at `without` (app->recent.len: all).
static Str recent_text(const App *app, Arena *arena, usize without) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_array(&w);
    for (usize i = 0; i < app->recent.len; i++)
        if (i != without) json_write_str(&w, str_from_cstr(app->recent.items[i]));
    json_end_array(&w);
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}

bool files_make_starter(App *app, const char *path, Str text) {
    if (os_file_info(path).exists || os_write_file(path, text)) return true;
    ArenaMark scratch = scratch_begin(NULL);
    app_set_status(app, "cannot write %.*s: %s", STR_ARG(app_home_relative(scratch.arena, path)),
                   strerror(errno));
    scratch_end(scratch);
    return false;
}

void files_recent_add(App *app) {
    files_recent_reload(app);
    // Sessions that leave no trace (screenshots, benchmarks) leave none here.
    if (!app->no_project && !app->opt.no_session) {
        for (usize i = 0; i < app->recent.len; i++) {
            if (strcmp(app->recent.items[i], app->root) != 0) continue;
            free(app->recent.items[i]);
            array_remove(&app->recent, i);
            break;
        }
        array_reserve(&app->recent, app->recent.len + 1);
        memmove(app->recent.items + 1, app->recent.items, app->recent.len * sizeof(char *));
        app->recent.items[0] = strdup(app->root);
        app->recent.len++;
        while (app->recent.len > RECENT_MAX) free(array_pop(&app->recent));
        ArenaMark scratch = scratch_begin(NULL);
        mkdir(str_cstr(scratch.arena, config_dir(scratch.arena)), 0755);
        wye_keep(app->wye, recent_file(scratch.arena),
                 recent_text(app, scratch.arena, app->recent.len));
        scratch_end(scratch);
    }
    menus_build(app);
}

void files_shutdown(App *app) {
    for (usize i = 0; i < app->recent.len; i++) free(app->recent.items[i]);
    array_free(&app->recent);
    free(app->pending_project);
    app->pending_project = NULL;
    many_clear(app);
}

// The groups of the list of projects, as PickItem.group numbers them. A row of an open
// window stands for that window by its id, and a row of a recent folder for a path the list
// keeps (asked.projects): neither is a place in a list that can change while this one is
// shown, as the windows of the process and recent.json can from another window.
enum { PROJECT_WINDOW = 1, PROJECT_RECENT };

void files_project_list_free(App *app) {
    for (usize i = 0; i < app->win->asked.projects.len; i++)
        free(app->win->asked.projects.items[i]);
    array_free(&app->win->asked.projects);
}

static void project_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->group == PROJECT_WINDOW) {
        App *other;
        AppWindow *w = wye_window(app->wye, item->ref, &other);
        if (w)
            wye_focus_window(app->wye, other, w);
        else
            app_set_status(app, "that window was closed");
        return;
    }
    if (item->ref >= app->win->asked.projects.len) return;
    // The switch of project lets the list go, and the path with it.
    char *path = strdup(app->win->asked.projects.items[item->ref]);
    // With Cmd held (Cmd+Enter, Cmd+click) or from its button the folder takes a window of
    // its own.
    bool new_window = app->win->asked.recent_in_new_window || app->win->picker.alt ||
                      (app->win->key_down_mods & MOD_SUPER);
    app->win->asked.recent_in_new_window = false;
    if (!new_window)
        app_request_project(app, path);
    else if (!wye_open_path(app->wye, path, true, 0))
        app_set_status(app, "cannot open %s in a new window", path);
    free(path);
}

// A row of the list: the folder's name, and under it where it is.
static void project_item(App *app, const char *path, u8 group, u32 ref) {
    ArenaMark scratch = scratch_begin(NULL);
    PickItem item = {.ref = ref, .group = group, .buttons = group == PROJECT_RECENT};
    Str name = base_name(str_from_cstr(path));
    snprintf(item.label, sizeof item.label, "%.*s", STR_ARG(name));
    snprintf(item.sub, sizeof item.sub, "%.*s", STR_ARG(app_home_relative(scratch.arena, path)));
    if (group == PROJECT_WINDOW && !strcmp(path, app->root ? app->root : ""))
        snprintf(item.detail, sizeof item.detail, "this window");
    array_push(&app->win->picker.all, item);
    scratch_end(scratch);
}

// The folders the windows of the process show, each once, then the recent ones that no
// window shows.
static void project_items(App *app) {
    Array(const char *) open = {0};
    array_clear(&app->win->picker.all);
    files_project_list_free(app);
    App *other;
    AppWindow *w;
    for (u32 n = 1; (w = wye_window_at(app->wye, n, &other)) != NULL; n++) {
        if (other->no_project || !other->root) continue;
        bool seen = false;
        for (usize i = 0; i < open.len; i++) seen = seen || !strcmp(open.items[i], other->root);
        if (seen) continue;
        array_push(&open, other->root);
        project_item(app, other->root, PROJECT_WINDOW, w->id);
    }
    for (usize i = 0; i < app->recent.len; i++) {
        bool shown = false;
        for (usize k = 0; k < open.len; k++)
            shown = shown || !strcmp(open.items[k], app->recent.items[i]);
        if (shown) continue;
        project_item(app, app->recent.items[i], PROJECT_RECENT, (u32)app->win->asked.projects.len);
        array_push(&app->win->asked.projects, strdup(app->recent.items[i]));
    }
    array_free(&open);
}

// The cross of a recent folder's row: it leaves the file that keeps it, and then the list.
// The file is read again first, so that what another window added since is not written away.
static void project_forget(App *app, const PickItem *item) {
    if (item->group != PROJECT_RECENT || item->ref >= app->win->asked.projects.len) return;
    const char *path = app->win->asked.projects.items[item->ref];
    files_recent_reload(app);
    usize at = 0;
    while (at < app->recent.len && strcmp(app->recent.items[at], path) != 0) at++;
    if (at < app->recent.len) {
        ArenaMark scratch = scratch_begin(NULL);
        bool written =
            os_write_file(recent_file(scratch.arena), recent_text(app, scratch.arena, at));
        scratch_end(scratch);
        if (!written) {
            // The folder would be back at the next start: it stays, and the person is told.
            app_set_status(app, "cannot write recent.json: %s", strerror(errno));
            return;
        }
        free(app->recent.items[at]);
        array_remove(&app->recent, at);
    }
    project_items(app);
}

// The list of projects, under the project's name in the title bar when there is one: the
// windows that are open, the recent folders, and under them what opens anything else.
static void pick_recent(App *app, bool new_window) {
    files_recent_reload(app);
    app->win->asked.recent_in_new_window = new_window;
    project_items(app);
    picker_open_list(app,
                     new_window ? "Open a project in a new window" : "Search projects\xe2\x80\xa6",
                     project_answer);
    Picker *p = &app->win->picker;
    p->two_lines = true;
    p->anchor = app->win->title_project;
    p->groups[PROJECT_WINDOW - 1] = "Open Windows";
    p->groups[PROJECT_RECENT - 1] = "Recent";
    // A recent folder opens here on Enter; its button is for the other way.
    if (!new_window) p->alt_label = "New Window";
    p->remove = project_forget;
    p->footer[0] = (PickerFooter){"Open Folder\xe2\x80\xa6",
                                  new_window ? "open-folder-in-new-window" : "open-folder"};
    p->footer[1] = (PickerFooter){"Open Remote Project\xe2\x80\xa6", "open-remote-project"};
    p->footer[2] = (PickerFooter){"New Window", "new-window"};
    p->footer_count = 3;
}

// --- tabs -------------------------------------------------------------------------

// Closes the pane's tabs in [from, to) except `keep` and the pinned ones. Tabs that would
// ask about unsaved changes stay open.
static void close_tabs(App *app, Pane *pane, usize from, usize to, const Tab *keep) {
    u32 kept = 0;
    for (usize i = MIN(to, pane->tabs.len); i-- > from;) {
        Tab *t = pane->tabs.items[i];
        if (t == keep || t->pinned) continue;
        if (t->od->format_deadline_ns) app_save_now(app, t->od);
        if (t->od->views == 1 && t->od->refs == 0 && app_is_dirty(t->od) &&
            !(t->od->shared_name && !t->od->path)) {
            kept++;
            continue;
        }
        bool last = pane->tabs.len == 1; // closing it removes the pane itself
        app_close_tab(app, pane, (u32)i, true);
        if (last) return;
    }
    if (keep) {
        for (usize i = 0; i < pane->tabs.len; i++)
            if (pane->tabs.items[i] == keep) app_activate(app, pane, (u32)i);
    }
    if (kept) app_set_status(app, "%u tab%s unsaved changes", kept, kept == 1 ? " has" : "s have");
}

// --- the actions ------------------------------------------------------------------

void act_file(App *app, int what, int b) {
    Pane *pane = app->win->active_pane;
    Tab *tab = app_active_tab(app);
    if (what <= FILE_TRASH && collab_is_guest(app)) {
        // The tree shows the host's files; the folder on this disk is another.
        app_set_status(app,
                       "files of a shared project are created, renamed and removed by the host");
        return;
    }
    switch (what) {
    case FILE_NEW:
    case FILE_NEW_FOLDER:
        ask_new(app, what == FILE_NEW_FOLDER);
        return;
    case FILE_RENAME:
    case FILE_TRASH:
        ask_entry(app, what == FILE_TRASH);
        return;
    case FILE_DUPLICATE:
    case FILE_CUT:
    case FILE_COPY:
    case FILE_PASTE:
        tree_clip(app, what);
        return;
    case FILE_OPEN_DIALOG:
    case FILE_OPEN_FOLDER_DIALOG:
        app->adding_folder = false; // the answer opens, not adds
        app->folder_in_new_window = b != 0;
        window_open_dialog(app->win->window, what == FILE_OPEN_FOLDER_DIALOG, app->root);
        return;
    case FILE_OPEN_RECENT:
        pick_recent(app, b != 0);
        return;
    case FILE_CLOSE_OTHERS:
        if (tab) close_tabs(app, pane, 0, pane->tabs.len, tab);
        return;
    case FILE_CLOSE_RIGHT:
        if (tab) close_tabs(app, pane, pane->active + 1, pane->tabs.len, tab);
        return;
    case FILE_CLOSE_ALL:
        if (tab) close_tabs(app, pane, 0, pane->tabs.len, NULL);
        return;
    default:
        break;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str abs;
    bool is_dir, is_root;
    if (what == FILE_REVEAL_IN_TREE) {
        // Always about the file being edited.
        Str rel =
            tab && tab->od->path ? shown(app, scratch.arena, str_from_cstr(tab->od->path)) : S("");
        u32 row = UINT32_MAX;
        if (rel.len && app->project) {
            expand_to(app, rel);
            tree_rows(app);
            for (u32 i = 0; i < app->win->tree.rows.len && row == UINT32_MAX; i++)
                if (str_eq(app->project->entries[app->win->tree.rows.items[i]].path, rel)) row = i;
        }
        if (row == UINT32_MAX) {
            app_set_status(app, "this file is not in the file tree");
        } else {
            tree_unmark(app);
            app->win->tree.selected = row;
            app->win->tree.at_root = false;
            app_show_side(app, SIDE_FILES);
            app->win->focus = FOCUS_TREE;
        }
    } else if (!files_target(app, scratch.arena, &abs, &is_dir, &is_root)) {
        app_set_status(app, "this file has not been saved yet");
    } else if (what == FILE_REVEAL) {
        window_reveal(app->win->window, str_cstr(scratch.arena, abs));
    } else if (app->win->focus == FOCUS_TREE && tree_marked_count(app)) {
        // The paths of a selection of several, one per line.
        Str *several;
        u32 count = tree_targets(app, scratch.arena, &several);
        Str text = {0};
        for (u32 i = 0; i < count; i++) {
            Str one = what == FILE_COPY_RELATIVE_PATH ? shown(app, scratch.arena, several[i])
                                                      : several[i];
            text = i ? str_fmt(scratch.arena, "%.*s\n%.*s", STR_ARG(text), STR_ARG(one)) : one;
        }
        clipboard_set(text);
        app_set_status(app, "copied the paths of %u items", count);
    } else {
        Str text =
            what == FILE_COPY_RELATIVE_PATH && !is_root ? shown(app, scratch.arena, abs) : abs;
        clipboard_set(text);
        app_set_status(app, "copied %.*s", (int)MIN(text.len, 200), text.ptr);
    }
    scratch_end(scratch);
}
