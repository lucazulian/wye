// app: the editor executable. Shared declarations for its source files.
//
//   main.c         start-up, event loop, input routing, scripted input
//   workspace.c    documents, panes and tabs, project, settings, session, actions
//   panels.c       tab bars, file tree, picker, find bar, status bar
//   editor_view.c  the text view
//   menus.c        the menu bar and the context menus
//   files.c        file commands: new, rename, trash, open dialogs, recent folders
//   multi.c        tabs of excerpts: project search, references, problems
//   terminal.c     terminals in the dock below the editors, tasks
//   git.c          change marks, staging, blame, the git panel, the diff view
//   preview.c      image files; markdown_view.c  Markdown as it reads
//   about.c        the About panel
//   assist.c       what language servers offer: completion, hover, navigation...
//   ui.c           theme, text drawing, frame-time meter
#ifndef WYE_APP_H
#define WYE_APP_H

#include "base/array.h"
#include "base/base.h"
#include "base/map.h"
#include "base/pool.h"
#include "editor/editor.h"
#include "collab/share.h"
#include "gfx/font.h"
#include "gfx/gfx.h"
#include "language/lsp.h"
#include "platform/watch.h"
#include "platform/window.h"
#include "text/document.h"
#include "text/multibuffer.h"
#include "ui/layout.h"
#include "workspace/config.h"
#include "workspace/git.h"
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

typedef struct OpenDoc OpenDoc;

typedef struct EditorView {
    OpenDoc *od;            // not owned; NULL for text that is no document
    Editor *ed;             // not owned
    Syntax *syntax;         // not owned; NULL for plain text
    const LspDoc *lsp;      // not owned; its diagnostics are drawn
    const LspToken *tokens; // semantic colors, painted over the syntax's
    u32 token_count;
    f64 scroll_x, scroll_y; // current, pixels
    f64 target_x, target_y; // where smooth scrolling is heading
    u64 seen_revision;
    u64 blink_epoch_ns;
    bool plain;     // no line numbers: the commit message
    char note[200]; // shown after the line note_row: who wrote it
    u32 note_row;
    // A change opened in place: what was there before is drawn in a gap of
    // gap_rows lines above the display row gap_at. It is not part of the text.
    bool peek, peek_reveal;
    Anchor peek_at; // start of the change's first line
    u32 gap_at, gap_rows;
    RectF peek_buttons[3]; // stage or unstage, revert, close
    u32 tab_width;
    u32 path_skip; // length of the project's path, left out of excerpt headers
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
// Where a display row is, and which one is there, from the top of the text.
f64 eview_row_y(const EditorView *view, u32 row);
u32 eview_row_at(const EditorView *view, f64 y, bool *in_gap);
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
// Returns its left edge.
f32 meter_draw(const FrameMeter *m, Renderer *r, FontSet *fonts, f32 right, f32 top, f32 scale,
               f32 budget_ms);

// --- workspace ----------------------------------------------------------------

// One per file, however many tabs show it.
typedef struct MarkRange {
    Anchor start, end;
} MarkRange;

struct OpenDoc {
    Document *doc;
    Syntax *syntax;  // the document's syntax tree, shared by its views
    u64 syntax_seen; // generation of the tree last drawn
    char *path;      // absolute; NULL for a file that was never saved
    u32 views;       // tabs showing this document
    bool conflict;   // changed on disk while it had unsaved changes
    bool missing;    // deleted on disk

    bool language_chosen;     // by the person, not by the name of the file
    const Language *language; // then this one; NULL for plain text

    char *shared_name; // guest of another Wye: the name of the host's file
    LspDoc *lsp;       // NULL when no language server follows this file
    // Semantic colors, moved along by every edit until the server sends new ones.
    Arena *token_arena;
    LspToken *tokens;
    u32 token_count;
    usize token_edits; // text edits the tokens account for
    u64 token_request, token_due_ns;
    u64 format_request, format_deadline_ns; // a save waiting for the formatter
    const char *format_note;                // what to say about the formatting once saved

    // Documents that are not files: search results, terminals... They have a
    // title and are never saved.
    char *title;
    MultiBuffer *multi; // made of excerpts of `sources`
    Array(OpenDoc *) sources;
    Array(MarkRange) marks; // ranges to point out
    bool search_results;
    bool project_diff;
    u64 diff_generation; // of the git status it was built from
    u32 refs;            // such documents showing parts of this one
    bool light;          // loaded for that only: no syntax tree, no language server
    bool want_syntax;    // a part of it is on screen
    struct GitDoc *git;
};

typedef enum TabKind {
    TAB_TEXT,
    TAB_MARKDOWN, // the document as it reads
    TAB_IMAGE,
    TAB_TERMINAL, // only in the dock
} TabKind;

typedef struct TermView TermView;

typedef struct MarkdownView MarkdownView;

typedef struct Tab {
    TabKind kind;
    MarkdownView *md;
    TermView *term;
    f32 zoom, pan_x, pan_y; // images; zoom 0 fits the picture to the pane
    bool panning;
    OpenDoc *od;
    Editor *ed;
    EditorView view;
    // Inlay hints: the rows they were asked for, and when to ask again.
    u32 hint_first, hint_last;
    usize hint_edits;
    u64 hint_request, hint_due_ns;
    OpenDoc *indent_from; // excerpts: the file whose indentation applies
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
    RectF header;         // the fields of a project search
    RectF preview_button; // empty when the active tab has no preview
    Rects tab_rects;
};

typedef enum Focus {
    FOCUS_EDITOR,
    FOCUS_FIND,
    FOCUS_REPLACE,
    FOCUS_PICKER,
    FOCUS_TREE,
    FOCUS_PROJECT_FIND,
    FOCUS_GIT,   // the list of changed files
    FOCUS_COMMIT // the message
} Focus;

typedef struct FindBar {
    bool open;
    Buffer *query_buf, *replace_buf;
    Editor *query, *replace;
    u32 flags;
    usize seen_query_edits;
    u32 origin; // where the cursor was when the search began
    const char *error;
} FindBar;

typedef struct ProjectSearch ProjectSearch;

// The fields at the top of the project search: what, with what, and where.
typedef struct ProjectFind {
    Buffer *buf[3];
    Editor *field[3];
    RectF rect[3];
    int active;
    u32 flags;
    const char *error;
    ProjectSearch *running;
    u64 started_ns;
    u32 files, hits;
    bool truncated;
} ProjectFind;

typedef struct GitDoc GitDoc;
typedef enum GitMarkKind { GIT_SAME, GIT_ADDED, GIT_CHANGED, GIT_REMOVED } GitMarkKind;
typedef struct GitMark {
    GitMarkKind kind; // removed: lines that were above this one are gone
    bool staged;
} GitMark;

typedef struct Git {
    bool checked, repo, refreshing, refresh_again, busy, closing;
    bool bases_stale;   // the commit or the index is not the one the documents were compared with
    int wanted;         // GIT_STAGE_HUNK or GIT_UNSTAGE_HUNK, as soon as what we know is current
    char git_dir[4096]; // HEAD and index are in it
    i64 stamp;          // of those two files
    bool blame_anew;
    u64 next_stamp_ns;
    u64 refresh_due_ns, generation;
    char top[4096]; // the repository's folder
    Arena *arena;
    GitStatus status;
    char jump[1024];    // file the diff view is to go to
    char restore[4096]; // file being asked about
    // The panel.
    u32 selected;
    f64 scroll;
    f32 row_h;
    RectF list, box, button;
    Buffer *message_buf;
    Editor *message;
    EditorView message_view;
} Git;

typedef enum PickerKind {
    PICK_COMMANDS,        // the command palette
    PICK_FILES,           // the fuzzy file finder
    PICK_CHOICE,          // a question with fixed answers
    PICK_SYMBOLS,         // the outline of the current file
    PICK_INPUT,           // free text (a line number, a file name)
    PICK_LIST,            // a prepared list that typing filters
    PICK_PROJECT_SYMBOLS, // asked of the language server as one types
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
    Array(PickItem) all; // PICK_LIST: what `items` is filtered from
    u32 selected, first_visible;
    PickAccept accept;
    bool free_text; // a list where what is typed can be an answer too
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
    bool at_root;   // commands apply to the project folder, not to the selection
    f64 scroll;
    RectF rect;
    f32 row_h;
} FileTree;

// A context menu: the one opened with the right mouse button.
typedef struct MenuRow {
    char label[64];
    char action[48];
    char keys[32];
    bool separator, enabled;
} MenuRow;

typedef enum ImageState { IMAGE_LOADING, IMAGE_READY, IMAGE_FAILED } ImageState;
typedef struct Image {
    char *path;
    ImageState state;
    int w, h;
    u64 bytes;
    u32 texture;
    i64 mtime_ns;
    u64 used_ns;
} Image;

#define STATUS_ITEMS 16
typedef struct StatusItem {
    RectF rect;
    const char *action, *tip;
} StatusItem;

typedef struct ContextMenu {
    bool open;
    Array(MenuRow) rows;
    i32 selected; // -1 for none
    RectF rect;
    f32 row_h, keys_w;
} ContextMenu;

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

// A place in a file: go back, and the targets of a list of locations.
typedef struct Place {
    char *path;
    LspPos pos;
} Place;

// The menu of completions. Items refer to the text where they were asked
// for (`at`); what was typed since then narrows the list.
typedef struct Completion {
    bool open;
    Tab *tab;
    u64 request, resolve_request;
    Arena *arena, *reply_arena;
    LspCompletionItem *items;
    u32 count;
    bool incomplete;
    Anchor at;
    u32 at_offset;  // the same place when it was asked
    Anchor next_at; // likewise for the request on its way
    u32 next_offset;
    U32Array shown;
    u32 selected, first_visible;
    u64 seen_revision;
    u64 resolved; // 1 + the item whose documentation was asked for
    RectF list;
    f32 row_h;
} Completion;

// A box of text next to a place in the active view.
typedef struct Popup {
    bool open;
    Tab *tab;
    u64 request;
    char *text;
    u32 strong_start, strong_end; // part drawn in the accent color
    Anchor at;
    u32 start, end; // hover: the word it is about
    u64 seen_revision;
    bool by_mouse;
} Popup;

// Buffers changed by one command (a rename): undone and redone together.
typedef struct EditGroup {
    struct {
        OpenDoc *od; // NULL once closed
        u64 undo_id;
    } *parts;
    u32 count;
} EditGroup;

typedef struct Assist {
    Completion menu;
    Popup hover, signature;
    f32 mouse_x, mouse_y;
    u64 mouse_ns;        // when the pointer last moved; 0 once it has been dealt with
    Array(Place) places; // behind the open list
    Array(Place) back, forward;
    Arena *actions_arena;
    const JsonValue *actions;
    OpenDoc *actions_od;
    usize actions_edits;
    Array(EditGroup) groups;
    bool trust_asked; // once per project and run
} Assist;

typedef struct Options {
    const char *path, *screenshot, *script, *host, *join;
    f32 size_pt; // 0: from settings
    f64 bench_seconds;
    u32 start_line;
    bool continuous, no_vsync, wrap, demo_peer, no_session, hidden, bench_type, bench_lsp, no_lsp;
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
    Pane *last_pane; // the editor pane used last, while the dock has the focus
    Pane *dock;      // terminals; outside the tree of panes
    bool dock_visible;
    f32 dock_h; // pixels
    char last_task[256];
    Focus focus;
    FindBar find;
    ProjectFind pfind;
    Git git;
    Picker picker;
    FileTree tree;
    DemoPeer peer;
    LspManager *lsp;
    Assist assist;
    ContextMenu ctx;
    Array(Image *) images;
    u32 image_revision; // changes when an image has been loaded
    bool about_open;
    int about_button; // 0 OK, 1 Copy
    Share *share;     // a buffer shared with another Wye on this machine
    OpenDoc *share_od;
    ShareState share_state;
    FrameMeter meter; // everything from `settings` to here belongs to the open project

    Array(char *) recent;  // project folders, the latest first
    char *pending_project; // a folder to switch to at the next tick
    bool switch_confirmed; // unsaved changes were already asked about

    bool sidebar_visible;
    bool sidebar_git; // it shows the git panel, not the files
    RectF sidebar_tabs[2];
    f32 sidebar_w; // pixels
    RectF sidebar_rect, panes_rect, status_rect;
    StatusItem status_items[STATUS_ITEMS]; // of the last frame
    u32 status_count;
    bool status_hover;
    Pane *drag_divider;
    bool drag_sidebar, drag_dock;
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
// The active tab when it holds text to edit, not a preview; NULL otherwise.
Tab *app_text_tab(App *app);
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

// Opens another folder as the project, in this window, at the next tick.
// Asks first when files have unsaved changes.
void app_request_project(App *app, const char *path);
// The shortcut the keymap shows for an action.
bool app_binding_keys(App *app, const char *action, u32 *mods, u32 *key);
bool app_key_bound(App *app, u32 mods, u32 key);
bool app_action_exists(const char *name);
void app_rescan(App *app);
// A file or folder was renamed on disk: open documents follow it.
void app_path_renamed(App *app, const char *from, const char *to);
// A question with fixed answers; accept gets the answer's index in item->ref.
void app_ask(App *app, const char *title, const char *const *choices, u32 count, PickAccept accept);
// The file's document: the open one, or a new one with no views yet (NULL when
// the file cannot be read). app_drop_doc releases one that got no view.
OpenDoc *app_load_doc(App *app, const char *path);
void app_drop_doc(App *app, OpenDoc *od);
OpenDoc *app_find_doc(App *app, const char *abs);
// Like app_load_doc, without a syntax tree or a language server until needed.
OpenDoc *app_load_light(App *app, const char *path);
// Takes over a document loaded elsewhere, the same way.
OpenDoc *app_adopt_doc(App *app, Document *doc);
void app_wake_doc(App *app, OpenDoc *od);
// A document that is not a file.
OpenDoc *app_add_virtual(App *app, Document *doc, const char *title);
// A new tab for it in the active pane.
Tab *app_show_doc(App *app, OpenDoc *od);
void app_reveal_tab(App *app, Tab *t);
// Gives unsaved sources that only these excerpts hold a tab of their own.
void app_keep_dirty(App *app, OpenDoc *od);
void app_indent_like(App *app, Tab *t, OpenDoc *od);
bool app_is_dirty(const OpenDoc *od);
// A new tab in the dock, which is shown and gets the focus.
Tab *app_dock_tab(App *app, OpenDoc *od);
// Gives the focus back to the editors. Files never open in the dock.
void app_leave_dock(App *app);
// Edits a document as one undo step, through one of its views if it has any.
void app_edit_doc(App *app, OpenDoc *od, const Replacement *edits, u32 count);
void app_undo_doc(App *app, OpenDoc *od, bool redo);
// A view of the document, opened in the background when there is none.
Tab *app_view_of(App *app, OpenDoc *od);
void app_each_tab(App *app, Pane *pane, void (*fn)(App *, Tab *));
// Writes the file, without formatting it first.
bool app_save_now(App *app, OpenDoc *od);
void picker_open(App *app, PickerKind kind, const char *title, PickAccept accept);
// Opens a list made of picker.all, which the caller has filled.
void picker_open_list(App *app, const char *title, PickAccept accept);

// Shows a Markdown document as it reads, in the pane beside it.
void app_open_preview(App *app, Tab *source);
// Fonts in order of preference (main.c). Returns how many there are.
u32 app_font_paths(App *app, const char **out, u32 max);

// status_bar.c
void status_bar_draw(App *app);
void status_bar_draw_tip(App *app);
void status_bar_click(App *app, f32 x, f32 y);
void status_bar_mouse_move(App *app, f32 x, f32 y);
enum { STATUS_FILES, STATUS_GIT, STATUS_SERVERS };
void act_status(App *app, int what, int b);

// file_icons.c: the interface's own icons, centred in a box.
typedef enum UiIcon {
    UI_SIDEBAR,
    UI_TREE,
    UI_BRANCH,
    UI_SEARCH,
    UI_BOLT,
    UI_ERROR,
    UI_WARNING,
    UI_CHECK,
    UI_TERMINAL
} UiIcon;
void ui_icon_draw(App *app, UiIcon icon, RectF box, Color color);

// The language a document is treated as; NULL for plain text.
const Language *app_doc_language(const App *app, const OpenDoc *od);

// menus.c: the keys of an action as the platform writes them, or "".
void menus_keys(App *app, const char *action, char *out, usize cap);
void menus_open_servers(App *app, f32 x, f32 y);

// git.c
void git_tick(App *app);
// Something may have changed: look again shortly.
void git_refresh(App *app);
void git_doc_free(OpenDoc *od);
GitMark git_mark_at(const OpenDoc *od, u32 row);
bool git_hunk_here(App *app);
typedef struct GitPeek {
    GitHunk hunk;
    Str old;      // the lines it replaces
    bool waiting; // the text changed and has not been compared yet
} GitPeek;
// The change that holds a row.
bool git_peek(const OpenDoc *od, u32 row, GitPeek *out);
// A click on a change's bar or on what it opened; false when it is elsewhere.
bool git_peek_click(App *app, Tab *t, f32 x, f32 y);
void git_panel_draw(App *app, RectF area);
void git_panel_click(App *app, f32 x, f32 y, u32 clicks);
Color git_tree_color(App *app, Str path, bool is_dir, Color normal);
// Nothing new is started from here on.
void git_closing(App *app);
void git_shutdown(App *app);
enum {
    GIT_PANEL,
    GIT_UP,
    GIT_DOWN,
    GIT_TOGGLE,
    GIT_OPEN,
    GIT_MESSAGE,
    GIT_STAGE_ALL,
    GIT_UNSTAGE_ALL,
    GIT_COMMIT,
    GIT_DIFF,
    GIT_STAGE_HUNK,
    GIT_UNSTAGE_HUNK,
    GIT_REVERT_HUNK,
    GIT_SHOW_HUNK,
    GIT_NEXT_HUNK,
    GIT_PREVIOUS_HUNK,
    GIT_BRANCH,
    GIT_PUSH,
    GIT_PULL,
    GIT_FETCH,
    GIT_HISTORY,
    GIT_RESTORE,
    GIT_IGNORE,
};
void act_git(App *app, int what, int b);

// terminal.c
// Runs a command line in a terminal named after it.
void terminal_run(App *app, const char *label, Str command, const char *cwd, char *const env[]);
void terminal_free(Tab *t);
void terminal_tick(App *app);
void terminal_layout(App *app, Tab *t, RectF area);
void terminal_draw(App *app, Tab *t, bool focused);
void terminal_text(Tab *t, Str text);
// True when the key means something to a terminal.
bool terminal_key(Tab *t, u32 mods, u32 key);
void terminal_mouse(App *app, Tab *t, const Event *ev);
bool terminal_has_selection(const Tab *t);
enum {
    TERMINAL_TOGGLE,
    TERMINAL_NEW,
    TERMINAL_HERE,
    TERMINAL_COPY,
    TERMINAL_PASTE,
    TERMINAL_CLEAR,
    TERMINAL_PAGE_UP,
    TERMINAL_PAGE_DOWN,
    TASK_SPAWN,
    TASK_AGAIN,
    TASK_EDIT,
};
void act_terminal(App *app, int what, int b);

// multi.c
Tab *multi_tab_new(App *app, const char *title);
void multi_release(App *app, OpenDoc *od);
void multi_drop_sources(App *app, OpenDoc *od);
// Keeps a document open for as long as these excerpts are.
void multi_hold(OpenDoc *od, OpenDoc *source);
typedef struct MultiPlace {
    Str path;
    LspPos start, end;
    Str note; // shown after the line
} MultiPlace;
// Opens a tab with the lines around each place. Returns the number of files.
u32 multi_show_places(App *app, const char *title, MultiPlace *places, u32 count);
// The document and the offset an offset of a tab stands for.
OpenDoc *multi_source_at(App *app, Tab *t, u32 offset, u32 *source_offset);
void multi_tick(App *app);
bool multi_undo_tab(App *app, Tab *t, bool redo);
enum { MULTI_OPEN, MULTI_EXPAND };
void act_multi(App *app, int what, int b);
enum { PFIND_OPEN, PFIND_IN_FOLDER, PFIND_RUN, PFIND_NEXT_FIELD, PFIND_TOGGLE, PFIND_REPLACE };
void act_project_find(App *app, int what, int b);
void project_find_open(App *app, Str files, bool replace);
void project_find_tick(App *app);
f32 project_find_height(App *app);
void project_find_draw(App *app, RectF area);
bool project_find_click(App *app, f32 x, f32 y);
void project_find_shutdown(App *app);

// file_icons.c
// Draws the icon of a file or folder, centered in a row of height h. Returns
// the width it takes up, 0 when icons are off.
f32 file_icon_draw(App *app, Str path, bool is_dir, bool open, f32 x, f32 y, f32 h, Color color);
f32 file_icon_width(const App *app);
// The button that switches a Markdown tab: an eye, or a pencil to go back.
void preview_icon_draw(App *app, bool editing, RectF box, Color color);

// preview.c
bool preview_is_image(const char *path);
// An image file, being loaded or ready. Valid until the next images_tick.
const Image *image_get(App *app, const char *path);
void images_tick(App *app);
void images_shutdown(App *app);
bool preview_update(App *app, Tab *t, f64 dt, RectF area);
void preview_draw(App *app, Tab *t, RectF area);
void preview_scroll(App *app, Tab *t, const Event *ev);
void preview_mouse_down(App *app, Tab *t, f32 x, f32 y);
void preview_mouse_drag(Tab *t, f32 x, f32 y);
void preview_status(App *app, Tab *t, char *out, usize cap);
bool preview_available(App *app);
bool preview_available_for(const Tab *t);
enum {
    PREVIEW_OPEN,
    PREVIEW_OPEN_SIDE,
    PREVIEW_ZOOM_IN,
    PREVIEW_ZOOM_OUT,
    PREVIEW_ZOOM_RESET,
    PREVIEW_ZOOM_FIT,
    PREVIEW_UP,
    PREVIEW_DOWN,
    PREVIEW_PAGE_UP,
    PREVIEW_PAGE_DOWN,
    PREVIEW_TOP,
    PREVIEW_BOTTOM,
};
void act_preview(App *app, int what, int b);

// markdown_view.c
bool markdown_update(App *app, Tab *t, f64 dt, RectF area);
void markdown_draw(App *app, Tab *t, RectF area);
void markdown_scroll(Tab *t, f64 by, bool smooth);
void markdown_click(App *app, Tab *t, f32 x, f32 y);
void markdown_view_free(Tab *t);
// Switches a tab between the text and how it reads, staying at the same place.
void markdown_toggle(App *app, Tab *t);
void markdown_shutdown(void);

// about.c
void act_about(App *app, int a, int b);
void about_draw(App *app);
// True when the open panel took the event.
bool about_event(App *app, const Event *ev);
// "0.6.0+release.7.c976cc0a1b2c"
void about_version(char *out, usize cap);

// menus.c
// (Re)builds the menu bar from the keymap and the recent folders.
void menus_build(App *app);
// Whether an action can do something right now (greyed out in menus when not).
bool menus_enabled(App *app, const char *action);
// Chooses an item of the menu bar by its path, "File > Save" (scripted tests).
void menus_click(App *app, const char *path);
// The right mouse button: opens the menu for what is under the pointer.
void menus_context(App *app, const Event *ev);
bool menus_mouse_down(App *app, const Event *ev);
void menus_mouse_move(App *app, f32 x, f32 y);
void menus_draw(App *app);
void menus_close(App *app);
void menus_shutdown(App *app);
void act_menu(App *app, int what, int b); // 1 next, -1 previous, 0 confirm

// files.c
enum {
    FILE_NEW,
    FILE_NEW_FOLDER,
    FILE_RENAME,
    FILE_TRASH,
    FILE_COPY_PATH,
    FILE_COPY_RELATIVE_PATH,
    FILE_REVEAL,
    FILE_REVEAL_IN_TREE,
    FILE_OPEN_DIALOG,
    FILE_OPEN_FOLDER_DIALOG,
    FILE_OPEN_RECENT,
    FILE_CLOSE_OTHERS,
    FILE_CLOSE_RIGHT,
    FILE_CLOSE_ALL,
};
void act_file(App *app, int what, int b);
// The file a command is about: the file tree's selection while the tree has
// the focus, the active tab's file otherwise. False when there is none.
bool files_target(App *app, Arena *arena, Str *abs, bool *is_dir, bool *is_root);
// Puts the open project first in the list of recent folders and saves it.
void files_recent_add(App *app);
void files_shutdown(App *app);

// assist.c
void assist_init(App *app);
void assist_shutdown(App *app);
void assist_tick(App *app);
void assist_draw(App *app);
// Reads "lsp" from the settings file and reconnects the documents if it changed.
void assist_configure(App *app, const JsonValue *settings);
void assist_attach(App *app, OpenDoc *od);
void assist_detach(App *app, OpenDoc *od);
void assist_tab_closed(App *app, Tab *tab);
// After typing in the active editor.
void assist_typed(App *app, Str text);
void assist_close(App *app); // the menu and the popups
bool assist_mouse_down(App *app, const Event *ev);
// Starts formatting before a save. False when there is nothing to wait for.
bool assist_format_then_save(App *app, OpenDoc *od);
// Undo or redo of a change that spans several files. False when the next
// step of this document is an ordinary one.
bool assist_undo_group(App *app, OpenDoc *od, bool redo);
// Remembers where the cursor is, before jumping away.
void assist_push_place(App *app);
// The diagnostic to show in the status bar, or an empty string.
Str assist_cursor_message(App *app, Arena *arena);
void act_lsp(App *app, int what, int b);
// Asks for the project's symbols that match what is typed in the picker.
void assist_project_symbols(App *app, Str query);
void act_completion(App *app, int delta, int b);
enum {
    LSP_HOVER,
    LSP_DEFINITION,
    LSP_TYPE_DEFINITION,
    LSP_IMPLEMENTATION,
    LSP_REFERENCES,
    LSP_SYMBOLS,
    LSP_RENAME,
    LSP_CODE_ACTION,
    LSP_FORMAT,
    LSP_COMPLETE,
    LSP_ACCEPT,
    LSP_SIGNATURE,
    LSP_PROBLEMS,
    LSP_PROBLEM_NEXT,
    LSP_BACK,
    LSP_FORWARD,
    LSP_TOGGLE_HINTS,
    LSP_RESTART,
    LSP_TRUST,
    LSP_PROJECT_SYMBOLS,
};

// panels.c
void panels_layout(App *app);
void panels_draw(App *app);
// Mouse press outside the text views. True when a panel took it.
bool panels_mouse_down(App *app, const Event *ev);
Pane *pane_at(Pane *pane, f32 x, f32 y);
// The pane under a point, the dock included.
Pane *app_pane_at(App *app, f32 x, f32 y);

#endif
