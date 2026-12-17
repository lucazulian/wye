#include "workspace/windows.h"

#include "base/array.h"
#include "base/json.h"
#include "workspace/config.h"

#include <stdlib.h>
#include <string.h>

typedef struct SetProject {
    u32 id;
    char *root; // "" for a window without a folder
    usize root_len;
    u32 windows;
    void *user;
} SetProject;

typedef struct SetWindow {
    u32 id;
    u32 project;
    u64 used; // larger: used later
} SetWindow;

struct WindowSet {
    Array(SetWindow) windows; // in the order they were opened
    Array(SetProject) projects;
    u32 next_window, next_project;
    u64 clock;
};

WindowSet *winset_new(void) {
    WindowSet *ws = calloc(1, sizeof *ws);
    ASSERT(ws);
    return ws;
}

void winset_free(WindowSet *ws) {
    if (!ws) return; // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    for (usize i = 0; i < ws->projects.len; i++) // mutate: ignore (the same leak)
        free(ws->projects.items[i].root);        // mutate: ignore (the same leak)
    array_free(&ws->projects); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&ws->windows);  // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    free(ws);                  // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
}

static SetWindow *window_of(const WindowSet *ws, u32 id) {
    for (usize i = 0; id && i < ws->windows.len; i++)
        if (ws->windows.items[i].id == id) return &ws->windows.items[i];
    return NULL;
}

static SetProject *project_of(const WindowSet *ws, u32 id) {
    for (usize i = 0; id && i < ws->projects.len; i++)
        if (ws->projects.items[i].id == id) return &ws->projects.items[i];
    return NULL;
}

static SetProject *project_at_root(const WindowSet *ws, Str root) {
    if (!root.len) return NULL; // windows without a folder share nothing
    for (usize i = 0; i < ws->projects.len; i++) {
        SetProject *p = &ws->projects.items[i];
        if (str_eq((Str){p->root, p->root_len}, root)) return p;
    }
    return NULL;
}

// The project of the folder, with one more window on it.
static u32 project_take(WindowSet *ws, Str root) {
    ArenaMark scratch = scratch_begin(NULL);
    Str clean = windows_clean_path(scratch.arena, root);
    SetProject *p = project_at_root(ws, clean);
    if (!p) {
        // Any number but 0 that no other project has.
        u32 id = ++ws->next_project; // mutate: ignore (counting down gives such numbers too)
        SetProject made = {.id = id, .root_len = clean.len};
        made.root = malloc(clean.len + 1);
        ASSERT(made.root);
        if (clean.len) memcpy(made.root, clean.ptr, clean.len);
        made.root[clean.len] = 0; // mutate: ignore (for a debugger: the length is what is read)
        array_push(&ws->projects, made);
        p = &array_last(&ws->projects);
    }
    p->windows++;
    scratch_end(scratch); // mutate: ignore (scratch memory given back late, nothing a caller sees)
    return p->id;
}

static void project_drop(WindowSet *ws, u32 id) {
    SetProject *p = project_of(ws, id);
    if (!p) return;
    ASSERT(p->windows > 0);
    if (--p->windows) return;
    free(p->root); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_remove(&ws->projects, (usize)(p - ws->projects.items));
}

u32 winset_open(WindowSet *ws, Str root) {
    SetWindow w = {.id = ++ws->next_window, .used = ++ws->clock};
    w.project = project_take(ws, root);
    array_push(&ws->windows, w);
    return w.id;
}

u32 winset_open_beside(WindowSet *ws, u32 window) {
    const SetWindow *of = window_of(ws, window);
    if (!of) return 0;
    SetWindow w = {.id = ++ws->next_window, .project = of->project, .used = ++ws->clock};
    project_of(ws, w.project)->windows++;
    array_push(&ws->windows, w);
    return w.id;
}

void winset_join(WindowSet *ws, u32 window, u32 other) {
    SetWindow *w = window_of(ws, window);
    const SetWindow *o = window_of(ws, other);
    if (!w || !o || w->project == o->project) return;
    u32 old = w->project;
    w->project = o->project;
    project_of(ws, w->project)->windows++;
    project_drop(ws, old);
}

void winset_close(WindowSet *ws, u32 window) {
    SetWindow *w = window_of(ws, window);
    if (!w) return;
    u32 project = w->project;
    array_remove(&ws->windows, (usize)(w - ws->windows.items));
    project_drop(ws, project);
}

void winset_move(WindowSet *ws, u32 window, Str root) {
    SetWindow *w = window_of(ws, window);
    if (!w) return;
    // Taken before the old one is dropped: a window moved to the folder it shows keeps its
    // project, and what the application hung on it.
    u32 old = w->project;
    u32 now = project_take(ws, root);
    w->project = now;
    project_drop(ws, old);
}

void winset_use(WindowSet *ws, u32 window) {
    SetWindow *w = window_of(ws, window);
    if (w) w->used = ++ws->clock;
}

u32 winset_count(const WindowSet *ws) {
    return (u32)ws->windows.len;
}

u32 winset_at(const WindowSet *ws, u32 index) {
    return index < ws->windows.len ? ws->windows.items[index].id : 0;
}

u32 winset_front(const WindowSet *ws) {
    const SetWindow *best = NULL;
    for (usize i = 0; i < ws->windows.len; i++) {
        const SetWindow *w = &ws->windows.items[i];
        bool later = !best || w->used > best->used; // mutate: ignore (no two at one tick)
        if (later) best = w;
    }
    return best ? best->id : 0;
}

u32 winset_cycle(const WindowSet *ws, u32 window, int step) {
    const SetWindow *w = window_of(ws, window);
    if (!w) return winset_front(ws);
    i64 n = (i64)ws->windows.len;
    i64 at = ((i64)(w - ws->windows.items) + step) % n;
    if (at < 0) at += n;
    return ws->windows.items[at].id;
}

Str winset_root(const WindowSet *ws, u32 window) {
    const SetWindow *w = window_of(ws, window);
    const SetProject *p = w ? project_of(ws, w->project) : NULL;
    return p ? (Str){p->root, p->root_len} : S("");
}

u32 winset_project(const WindowSet *ws, u32 window) {
    const SetWindow *w = window_of(ws, window);
    return w ? w->project : 0;
}

u32 winset_find_project(const WindowSet *ws, Str root) {
    ArenaMark scratch = scratch_begin(NULL);
    const SetProject *p = project_at_root(ws, windows_clean_path(scratch.arena, root));
    u32 id = p ? p->id : 0;
    scratch_end(scratch); // mutate: ignore (scratch memory given back late, nothing a caller sees)
    return id;
}

u32 winset_project_count(const WindowSet *ws) {
    return (u32)ws->projects.len;
}

u32 winset_project_windows(const WindowSet *ws, u32 project) {
    const SetProject *p = project_of(ws, project);
    return p ? p->windows : 0;
}

u32 winset_project_window(const WindowSet *ws, u32 project) {
    const SetWindow *best = NULL;
    for (usize i = 0; project && i < ws->windows.len; i++) {
        const SetWindow *w = &ws->windows.items[i];
        bool later = !best || w->used > best->used; // mutate: ignore (no two at one tick)
        if (w->project == project && later) best = w;
    }
    return best ? best->id : 0;
}

void *winset_project_user(const WindowSet *ws, u32 project) {
    const SetProject *p = project_of(ws, project);
    return p ? p->user : NULL;
}

void winset_set_project_user(WindowSet *ws, u32 project, void *user) {
    SetProject *p = project_of(ws, project);
    if (p) p->user = user;
}

// --- paths -------------------------------------------------------------------------------------

Str windows_clean_path(Arena *arena, Str path) {
    if (!path.len) return S("");
    bool absolute = path.ptr[0] == '/';
    // The clean path is never longer than the one given, nor has more parts than bytes.
    char *out = arena_push(arena, path.len, 1);
    usize n = 0;
    // Where each kept part starts, so that ".." can take the last one away.
    usize *starts = arena_alloc_n(arena, usize, path.len);
    usize parts = 0;
    if (absolute) out[n++] = '/';
    usize i = 0;
    while (i < path.len) {
        while (i < path.len && path.ptr[i] == '/') i++;
        usize start = i;
        while (i < path.len && path.ptr[i] != '/') i++;
        usize len = i - start;
        if (!len || (len == 1 && path.ptr[start] == '.')) continue;
        bool up = len == 2 && path.ptr[start] == '.' && path.ptr[start + 1] == '.';
        // ".." of a kept part takes it away; at the root it goes nowhere; ahead of a relative
        // path, or after another "..", it stays.
        bool last_is_up = parts && n - starts[parts - 1] == 2 && out[starts[parts - 1]] == '.' &&
                          out[starts[parts - 1] + 1] == '.';
        if (up && parts && !last_is_up) {
            n = starts[--parts];
            if (n > 1) n--; // and the slash before it
            continue;
        }
        if (up && absolute) continue;
        if (n && out[n - 1] != '/') out[n++] = '/';
        starts[parts++] = n;
        memcpy(out + n, path.ptr + start, len);
        n += len;
    }
    if (!n) out[n++] = '.';
    return (Str){out, n};
}

bool windows_path_inside(Str root, Str path) {
    if (!root.len || !str_starts_with(path, root)) return false;
    if (path.len == root.len) return true;
    return root.ptr[root.len - 1] == '/' || path.ptr[root.len] == '/';
}

Route winset_route(const WindowSet *ws, Arena *arena, Str path, bool is_dir, bool new_window) {
    Str clean = windows_clean_path(arena, path);
    u32 front = winset_front(ws);
    if (is_dir) {
        Route r = {.kind = ROUTE_NEW_WINDOW, .root = clean};
        if (new_window) return r;
        const SetProject *p = project_at_root(ws, clean);
        if (p) {
            r.kind = ROUTE_RAISE;
            r.window = winset_project_window(ws, p->id);
        } else if (front && !winset_root(ws, front).len) {
            r.kind = ROUTE_FOLDER;
            r.window = front;
        }
        return r;
    }
    Route r = {.kind = ROUTE_NEW_WINDOW, .file = clean};
    const SetProject *holder = NULL;
    for (usize i = 0; i < ws->projects.len; i++) {
        const SetProject *p = &ws->projects.items[i];
        if (!windows_path_inside((Str){p->root, p->root_len}, clean)) continue;
        // Two folders of one length that hold one path are one folder.
        bool deeper = !holder || p->root_len > holder->root_len; // mutate: ignore (see above)
        if (deeper) holder = p;
    }
    if (holder) r.root = str_dup(arena, (Str){holder->root, holder->root_len});
    if (new_window) return r;
    u32 window = holder ? winset_project_window(ws, holder->id) : front;
    if (window) {
        r.kind = ROUTE_FILE;
        r.window = window;
        r.root = str_dup(arena, winset_root(ws, window));
    }
    return r;
}

// --- the session -------------------------------------------------------------------------------

#define PLACE_MAX 1000000 // points: further than any desktop reaches
#define SIZE_MAX_POINTS 100000
#define ROOT_MAX 4096

Str windows_session_encode(Arena *arena, const SessionWindow *windows, u32 count) {
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 2); // mutate: ignore (how far lines are indented)
    json_begin_object(&w);
    json_key(&w, "version");
    json_write_int(&w, 1);
    json_key(&w, "windows");
    json_begin_array(&w);
    for (u32 i = 0; i < count && i < WINDOWS_SESSION_MAX; i++) {
        const SessionWindow *s = &windows[i];
        json_begin_object(&w);
        json_key(&w, "root");
        json_write_str(&w, s->root);
        if (s->has_place) {
            json_key(&w, "x");
            json_write_int(&w, s->x);
            json_key(&w, "y");
            json_write_int(&w, s->y);
        }
        json_key(&w, "width");
        json_write_int(&w, s->w);
        json_key(&w, "height");
        json_write_int(&w, s->h);
        json_key(&w, "display");
        json_write_int(&w, s->display);
        if (s->front) {
            json_key(&w, "front");
            json_write_bool(&w, true);
        }
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return text;
}

static i32 bounded(const JsonValue *v, i64 lo, i64 hi) {
    // Through a double: a number of any size becomes one of the two ends.
    f64 n = json_num(v, 0);
    // NaN too. At an end itself the answer is that end either way.
    if (!(n > (f64)lo)) return (i32)lo; // mutate: ignore (see above)
    if (n > (f64)hi) return (i32)hi;    // mutate: ignore (the same)
    return (i32)n;
}

bool windows_session_decode(Arena *arena, Str text, SessionWindow **out, u32 *count) {
    *out = NULL;
    *count = 0;
    const JsonValue *root = json_parse(arena, text, NULL);
    if (!root || root->type != JSON_OBJECT) return false;
    const JsonValue *list = json_get(root, "windows");
    if (!list || list->type != JSON_ARRAY) return false;
    SessionWindow *windows = arena_alloc_n(arena, SessionWindow, WINDOWS_SESSION_MAX);
    u32 n = 0;
    bool front = false;
    for (u32 i = 0; i < list->item_count && n < WINDOWS_SESSION_MAX; i++) {
        const JsonValue *v = list->items[i];
        if (!v || v->type != JSON_OBJECT) continue;
        const JsonValue *folder = json_get(v, "root");
        Str path = folder && folder->type == JSON_STRING ? folder->string : S("");
        // A folder is an absolute path of this system, and one a C string can hold.
        if (path.len &&
            (path.ptr[0] != '/' || path.len >= ROOT_MAX || memchr(path.ptr, 0, path.len) != NULL))
            continue;
        SessionWindow s = {.root = path.len ? windows_clean_path(arena, path) : S("")};
        const JsonValue *x = json_get(v, "x"), *y = json_get(v, "y");
        s.has_place = x && y && x->type == JSON_NUMBER && y->type == JSON_NUMBER;
        if (s.has_place) {
            s.x = bounded(x, -PLACE_MAX, PLACE_MAX);
            s.y = bounded(y, -PLACE_MAX, PLACE_MAX);
        }
        s.w = bounded(json_get(v, "width"), 0, SIZE_MAX_POINTS);
        s.h = bounded(json_get(v, "height"), 0, SIZE_MAX_POINTS);
        if (!s.w || !s.h) s.w = s.h = 0;
        s.display = (u32)bounded(json_get(v, "display"), 0, 255);
        s.front = !front && json_bool(json_get(v, "front"), false);
        front = front || s.front;
        windows[n++] = s;
    }
    *out = windows;
    *count = n;
    return true;
}

u32 windows_session_restore(SessionWindow *windows, u32 count, u8 restore) {
    if (restore == WINDOWS_RESTORE_NONE) return 0;
    if (restore == WINDOWS_RESTORE_ALL || !count) return count;
    // The one that had the keys; a list that names none gives its last, the one opened last.
    u32 keep = count - 1;
    for (u32 i = 0; i < count; i++)
        if (windows[i].front) keep = i;
    windows[0] = windows[keep];
    return 1;
}
