// app: the editor executable. Shared declarations for its source files.
//
//   main.c         start-up, event loop, input routing, scripted input
//   workspace.c    documents, panes and tabs, project, settings, session, actions
//   panels.c       tab bars, file tree, picker, find bar, status bar
//   editor_view.c  the text view
//   ui.c           theme, text drawing, frame-time meter
#ifndef WYE_APP_H
#define WYE_APP_H

#include "base/array.h"
#include "base/base.h"
#include "base/map.h"
#include "base/pool.h"
#include "editor/editor.h"
#include "gfx/font.h"
#include "gfx/gfx.h"
#include "platform/watch.h"
#include "platform/window.h"
#include "text/document.h"
#include "ui/layout.h"
#include "workspace/config.h"
#include "workspace/project.h"

#include <stdatomic.h>

// Target from docs/PROMPT.md, phase 2: a frame is produced in under 8 ms.
#define FRAME_BUDGET_MS 8.0f

// One Color per name in THEME_COLORS, in the same order as ThemeSpec.colors.
typedef struct Theme {
#define X(name) Color name;
    THEME_COLORS(X)
#undef X
} Theme;

extern Theme g_theme;
void theme_apply(const ThemeSpec *spec);
static inline Color theme_remote(u32 replica) {
    return (&g_theme.remote0)[replica % 6];
}

// Draws a run of text with its baseline at `baseline`, starting at x.
// Glyphs outside [clip_left, clip_right] are skipped. Returns the x after it.
f32 draw_text(Renderer *r, FontSet *fonts, Str text, f32 x, f32 baseline, Color color,
              f32 clip_left, f32 clip_right);
// The same in a font variant (FONT_BOLD, FONT_ITALIC).
f32 draw_text_styled(Renderer *r, FontSet *fonts, Str text, f32 x, f32 baseline, Color color,
                     f32 clip_left, f32 clip_right, u32 font_style);
// Font variant a SyntaxStyle is drawn in.
u32 theme_font_style(u8 style);
f32 text_width(FontSet *fonts, Str text);
// Color of a SyntaxStyle in the current theme.
Color theme_syntax(u8 style);

// --- editor view --------------------------------------------------------------

typedef struct EditorView {
    Editor *ed;             // not owned
    Syntax *syntax;         // not owned; NULL for plain text
    f64 scroll_x, scroll_y; // current, pixels
    f64 target_x, target_y; // where smooth scrolling is heading
    u64 seen_revision;
    u64 blink_epoch_ns;
    bool wrap;
    bool focused;
    int drag; // 0 none, 1 by character, 2 by word, 3 by line
    f32 drag_x, drag_y;
    char composing[256]; // text being composed by an input method
    // Geometry of the last layout, in framebuffer pixels.
    RectF area;
    f32 gutter_w, text_x, cell_w, line_h;
    f32 cursor_x, cursor_y;
} EditorView;

void eview_init(EditorView *view, Editor *ed);
// Lays out, follows the cursor and advances animations. True while moving.
bool eview_update(EditorView *view, f64 dt, FontMetrics metrics, RectF area, f32 scale, u64 now_ns);
void eview_draw(EditorView *view, Renderer *r, FontSet *fonts, f32 scale, u64 now_ns);
void eview_scroll_by(EditorView *view, f64 dx, f64 dy, bool smooth);
f64 eview_max_scroll(EditorView *view);
// Buffer offset under a point.
u32 eview_hit(EditorView *view, f32 x, f32 y);
void eview_mouse_down(EditorView *view, f32 x, f32 y, u32 clicks, bool extend, bool add);
void eview_mouse_drag(EditorView *view, f32 x, f32 y);
void eview_mouse_up(EditorView *view);

// A one-line text field backed by an Editor (find bar, picker).
void field_draw(Renderer *r, FontSet *fonts, Editor *ed, RectF box, bool focused, Str placeholder,
                u64 now_ns);

// --- frame-time meter ---------------------------------------------------------

#define METER_SAMPLES 120

typedef struct FrameMeter {
    f32 work_ms[METER_SAMPLES]; // time spent producing each frame
    u32 head, count;
    f32 shown_work_ms, shown_fps; // refreshed a few times per second
    u32 frames_since_refresh;
    f64 interval_sum_ms;
} FrameMeter;

void meter_push(FrameMeter *m, f32 work_ms, f32 interval_ms);
// Draws the meter with its top-right corner at (right, top).
void meter_draw(const FrameMeter *m, Renderer *r, FontSet *fonts, f32 right, f32 top, f32 scale,
                f32 budget_ms);

// --- workspace ----------------------------------------------------------------

// One per file, however many tabs show it.
typedef struct OpenDoc {
    Document *doc;
    Syntax *syntax;  // the document's syntax tree, shared by its views
    u64 syntax_seen; // generation of the tree last drawn
    char *path;      // absolute; NULL for a file that was never saved
    u32 views;       // tabs showing this document
    bool conflict;   // changed on disk while it had unsaved changes
    bool missing;    // deleted on disk
} OpenDoc;

typedef struct Tab {
    OpenDoc *od;
    Editor *ed;
    EditorView view;
} Tab;

typedef Array(Tab *) Tabs;
typedef Array(RectF) Rects;

// The pane tree: a pane either holds tabs or is split in two.
typedef struct Pane Pane;
struct Pane {
    Pane *parent, *a, *b;
    bool split;
    UiDir dir; // UI_ROW: side by side
    f32 ratio; // share of the first child
    Tabs tabs;
    u32 active;
    // Geometry of the last layout.
    RectF rect, tabbar, content, divider;
    Rects tab_rects;
};

typedef enum Focus { FOCUS_EDITOR, FOCUS_FIND, FOCUS_REPLACE, FOCUS_PICKER, FOCUS_TREE } Focus;

typedef struct FindBar {
    bool open;
    Buffer *query_buf, *replace_buf;
    Editor *query, *replace;
    u32 flags;
    usize seen_query_edits;
    u32 origin; // where the cursor was when the search began
    const char *error;
} FindBar;

typedef enum PickerKind {
    PICK_COMMANDS, // the command palette
    PICK_FILES,    // the fuzzy file finder
    PICK_CHOICE,   // a question with fixed answers
    PICK_SYMBOLS,  // the outline of the current file
    PICK_INPUT,    // free text (a line number, a file name)
} PickerKind;

typedef struct PickItem {
    char label[320];
    char detail[64];
    i32 score;
    u32 ref; // what the item stands for: action index, entry index, choice number
} PickItem;

typedef struct App App;
typedef void (*PickAccept)(App *app, const PickItem *item, Str text);

typedef struct Picker {
    bool open;
    PickerKind kind;
    char title[160];
    Buffer *buf;
    Editor *query;
    usize seen_edits;
    Array(PickItem) items;
    u32 selected, first_visible;
    PickAccept accept;
    Focus return_focus;
    RectF rect, list;
    f32 row_h;
} Picker;

typedef struct FileTree {
    Map expanded;   // hash of a folder's path -> 1
    U32Array rows;  // visible entries, as indices into the project snapshot
    u64 rows_stamp; // what the rows were computed from
    u64 revision;   // bumped when folders are opened or closed
    u32 selected;   // index into rows
    f64 scroll;
    RectF rect;
    f32 row_h;
} FileTree;

typedef struct Binding {
    u32 mods, key;
    char context[16];
    char action[48];
    char keys[40];
} Binding;

typedef struct DemoPeer {
    Buffer *buf;
    OpenDoc *od;
    u64 rng;
    u64 next_ms;
    u32 pos;
} DemoPeer;

typedef struct Options {
    const char *path, *screenshot, *script;
    f32 size_pt; // 0: from settings
    f64 bench_seconds;
    u32 start_line;
    bool continuous, no_vsync, wrap, demo_peer, no_session, hidden, bench_type;
} Options;

struct App {
    Options opt;
    Window *window;
    Renderer *renderer;
    FontSet *fonts;
    ThreadPool *pool;
    UiLayout layout;

    Settings settings;
    LanguageRegistry *languages;
    Array(Binding) keymap;
    i64 settings_mtime, keymap_mtime, theme_mtime;

    char *root;      // project folder, absolute
    bool no_project; // started without a folder (from the Dock): nothing to scan
    ProjectSnapshot *project;
    Watcher *watcher;
    atomic_bool fs_changed;
    bool scanning, rescan_wanted;

    Array(OpenDoc *) docs;
    Pane *root_pane, *active_pane;
    Focus focus;
    FindBar find;
    Picker picker;
    FileTree tree;
    DemoPeer peer;
    FrameMeter meter;

    bool sidebar_visible;
    f32 sidebar_w; // pixels
    RectF sidebar_rect, panes_rect, status_rect;
    Pane *drag_divider;
    bool drag_sidebar;
    Tab *drag_tab; // the tab whose view is being dragged in

    char status[256];
    u64 status_until_ns;
    f32 scale;
    int fb_w, fb_h;
    u64 now_ns;
    u32 untitled_count;
    bool dirty; // a redraw is needed
    bool quit, quit_confirmed;
};

// workspace.c
void app_init_workspace(App *app, const char *path);
void app_shutdown_workspace(App *app);
void app_set_status(App *app, const char *fmt, ...) WYE_PRINTF(2, 3);
Tab *app_active_tab(App *app);
// The editor that receives typing: a field of the picker or find bar, or the active tab's.
Editor *app_focused_editor(App *app);
Tab *app_open_path(App *app, const char *path);
void app_activate(App *app, Pane *pane, u32 tab_index);
void app_close_tab(App *app, Pane *pane, u32 tab_index, bool force);
void app_type_text(App *app, Str text);
bool app_run_action(App *app, const char *name);
bool app_dispatch_key(App *app, u32 mods, u32 key);
// Once per loop: finished scans, files changed on disk, config files, the find field.
void app_tick(App *app);
void app_save_session(App *app);
void app_apply_settings(App *app);
void picker_close(App *app);
void picker_accept(App *app);
void picker_move(App *app, int delta);
void tree_rows(App *app);
void tree_activate(App *app, u32 row);
const char *app_binding_for(App *app, const char *action);
u32 app_action_count(void);
const char *app_action_name(u32 index);
Str app_display_path(App *app, const OpenDoc *od, Arena *arena);

// panels.c
void panels_layout(App *app);
void panels_draw(App *app);
// Mouse press outside the text views. True when a panel took it.
bool panels_mouse_down(App *app, const Event *ev);
Pane *pane_at(Pane *pane, f32 x, f32 y);

#endif
