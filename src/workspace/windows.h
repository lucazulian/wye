// workspace/windows: the windows of one process and the folders they show, without a window.
//
// A WindowSet is the model the application keeps beside its real windows. A window shows a
// folder (its project) or none. Windows on the same folder share one project, which lives as
// long as one of them shows it; a window without a folder has a project of its own. The set
// knows which window was used last, answers where a path should open (winset_route), and the
// list of windows is what a session writes down (windows_session_encode).
//
// Windows and projects are named by numbers that are never given twice; 0 is none. Folders are
// absolute paths; the set compares them as text once cleaned (windows_clean_path), so the
// caller resolves links first when it wants two names of one folder to be one project.
#ifndef WYE_WORKSPACE_WINDOWS_H
#define WYE_WORKSPACE_WINDOWS_H

#include "base/arena.h"
#include "base/str.h"

typedef struct WindowSet WindowSet;

WindowSet *winset_new(void);
void winset_free(WindowSet *ws);

// A new window on the folder `root` (empty: no folder). It becomes the one used last.
u32 winset_open(WindowSet *ws, Str root);
// A new window on the project `window` shows, whether that has a folder or not; 0 when there is
// no such window. It becomes the one used last.
u32 winset_open_beside(WindowSet *ws, u32 window);
// `window` shows the project of `other` from now on. Nothing happens when either is not there.
void winset_join(WindowSet *ws, u32 window, u32 other);
// The window is gone; its project too when no other window shows it.
void winset_close(WindowSet *ws, u32 window);
// The window shows another folder (empty: none) from now on.
void winset_move(WindowSet *ws, u32 window, Str root);
// The window was used: it is the front one until another is.
void winset_use(WindowSet *ws, u32 window);

u32 winset_count(const WindowSet *ws);
// The windows in the order they were opened; 0 past the end.
u32 winset_at(const WindowSet *ws, u32 index);
// The window used last; 0 when there is none.
u32 winset_front(const WindowSet *ws);
// The window `step` places after `window` in the order of opening, around the ends.
u32 winset_cycle(const WindowSet *ws, u32 window, int step);
// The window's folder; empty for none and for a window that is not there.
Str winset_root(const WindowSet *ws, u32 window);

// The project a window shows; 0 for a window that is not there.
u32 winset_project(const WindowSet *ws, u32 window);
// The project of the folder; 0 when no window shows it (and for the empty folder).
u32 winset_find_project(const WindowSet *ws, Str root);
u32 winset_project_count(const WindowSet *ws);
// How many windows show the project; 0 once it is gone.
u32 winset_project_windows(const WindowSet *ws, u32 project);
// Of the project's windows, the one used last.
u32 winset_project_window(const WindowSet *ws, u32 project);
// What the application keeps for the project. NULL until set, and once the project is gone.
void *winset_project_user(const WindowSet *ws, u32 project);
void winset_set_project_user(WindowSet *ws, u32 project, void *user);

// `path` without "." and ".." parts, doubled or trailing slashes. Only the text is looked at.
Str windows_clean_path(Arena *arena, Str path);
// Whether `path` is the folder `root` or something inside it (both cleaned).
bool windows_path_inside(Str root, Str path);

typedef enum RouteKind {
    ROUTE_RAISE,      // the folder is open: bring `window` to the front
    ROUTE_FILE,       // open `file` in `window`
    ROUTE_FOLDER,     // `window` shows no folder: it takes `root`
    ROUTE_NEW_WINDOW, // a new window on `root` (empty: no folder), then `file` if there is one
} RouteKind;

typedef struct Route {
    RouteKind kind;
    u32 window; // 0 for a new window
    Str root;   // cleaned, in the arena
    Str file;   // cleaned, in the arena; empty when a folder was asked for
} Route;

// Where an absolute path opens. A folder that a window shows is brought to the front; a file
// goes to the window, used last, of the project that holds it: the one with the longest folder
// when several do. What no project holds goes to the front window when `new_window` is false
// and there is one (a folder only if that window has none), else to a new window. With
// `new_window` everything opens in a new window, a file of an open project in a new window on
// that project.
Route winset_route(const WindowSet *ws, Arena *arena, Str path, bool is_dir, bool new_window);

// --- the session -------------------------------------------------------------------------------

#define WINDOWS_SESSION_MAX 64 // windows kept; the rest of a longer list is dropped

typedef struct SessionWindow {
    Str root;       // empty: no folder
    i32 x, y;       // points, on the desktop
    i32 w, h;       // points; 0 by 0 when the size is not known
    u32 display;    // which screen, from 0
    bool front;     // the one that had the keys: one of the list at most
    bool has_place; // x and y were written down
} SessionWindow;

// The list as the text of sessions/windows.json.
Str windows_session_encode(Arena *arena, const SessionWindow *windows, u32 count);
// Reads that text. False when it is not such a list; what it holds is otherwise kept within
// bounds: sizes and places clamped, a second "front" dropped, at most WINDOWS_SESSION_MAX
// windows, a folder that is not an absolute path left out.
bool windows_session_decode(Arena *arena, Str text, SessionWindow **out, u32 *count);
// Which of the list a start brings back: `restore` is a WindowsRestore (workspace/config.h).
// Keeps the windows to open at the start of the array, in order, and returns how many.
u32 windows_session_restore(SessionWindow *windows, u32 count, u8 restore);

#endif
