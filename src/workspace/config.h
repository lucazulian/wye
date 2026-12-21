// workspace/config: settings, keymap and themes, read from JSON files.
//
// Files live in the configuration folder (config_dir): settings.json,
// keymap.json and themes/<name>.json. They are JSON with comments and
// trailing commas allowed. Everything is optional: a missing file or key
// keeps the default, an unknown key is ignored, and a file that does not
// parse leaves the previous values in place and reports why.
#ifndef WYE_CONFIG_H
#define WYE_CONFIG_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/json.h"
#include "base/str.h"
#include "text/encoding.h"
#include "workspace/keycast.h"

typedef enum CursorShape { CURSOR_BAR, CURSOR_BLOCK, CURSOR_UNDERLINE, CURSOR_HOLLOW } CursorShape;

// Which blank characters get a mark: a dot for a space, an arrow for a tab,
// ¬ for the end of a line (that one only with "all" and "selection").
typedef enum ShowWhitespace {
    WHITESPACE_NONE,
    WHITESPACE_SELECTION, // inside the selections
    WHITESPACE_BOUNDARY,  // all but single spaces between words
    WHITESPACE_TRAILING,  // after the last character of a line
    WHITESPACE_ALL,
} ShowWhitespace;

// What "current_line_highlight" lights on the cursor's line: its number, its band, or both.
typedef enum LineHighlight {
    LINE_HIGHLIGHT_NONE = 0,
    LINE_HIGHLIGHT_GUTTER = 1, // the line number
    LINE_HIGHLIGHT_LINE = 2,   // the band behind the text
    LINE_HIGHLIGHT_ALL = 3,
} LineHighlight;

// When a tab shows its cross ("tabs": { "close_button" }).
// "ui_font": "text" draws the interface in the text's font, as before it had one of its own.
#define UI_FONT_TEXT "text"

typedef enum TabCloseButton { TAB_CLOSE_ALWAYS, TAB_CLOSE_HOVER, TAB_CLOSE_HIDDEN } TabCloseButton;

// Where the active tab of the focused pane has its accent line ("tabs": { "indicator" }).
typedef enum TabIndicator {
    TAB_INDICATOR_TOP,
    TAB_INDICATOR_BOTTOM,
    TAB_INDICATOR_NONE
} TabIndicator;

// Which side of a tab its cross is on ("tabs": { "close_position" }).
typedef enum TabClosePosition { TAB_CLOSE_RIGHT, TAB_CLOSE_LEFT } TabClosePosition;

// How far the text scrolls past its last line ("scroll_beyond_last_line").
typedef enum ScrollBeyond {
    SCROLL_BEYOND_ONE_PAGE, // until the last line is at the top
    SCROLL_BEYOND_OFF,      // until the last line is at the bottom
    SCROLL_BEYOND_MARGIN,   // "vertical_scroll_margin" lines past the bottom
} ScrollBeyond;

// When the scroll bars of editors and terminals show ("scrollbar": { "show" }): "auto" only in
// the active tab of a focused window, "always" in every pane whatever has the focus.
typedef enum ScrollbarShow { SCROLLBAR_AUTO, SCROLLBAR_NEVER, SCROLLBAR_ALWAYS } ScrollbarShow;

// Which theme "theme" picks: one by name, or one of two by the light or dark mode.
typedef enum ThemeMode {
    THEME_MODE_FIXED,  // "theme": "name"
    THEME_MODE_SYSTEM, // the system's appearance chooses between "light" and "dark"
    THEME_MODE_LIGHT,
    THEME_MODE_DARK,
} ThemeMode;

// What Enter sends to a board in a serial monitor ("serial": { "enter" }).
typedef enum SerialEnter { SERIAL_ENTER_CR, SERIAL_ENTER_LF, SERIAL_ENTER_CRLF } SerialEnter;

// The cursor of terminals when the program in them asks for none ("terminal": { "cursor_shape" }).
typedef enum TermCursorSetting {
    TERM_CURSOR_BLOCK,
    TERM_CURSOR_BAR,
    TERM_CURSOR_UNDERLINE,
    TERM_CURSOR_HOLLOW
} TermCursorSetting;

// A font of its own for one part of the window. Empty and 0: the one that part follows,
// the interface font for tabs, the file tree and the status bar, the text font for terminals.
typedef struct AreaFont {
    char font[512]; // a family name or a path
    f32 size;       // points; 0 for the size followed
} AreaFont;

#define WRAP_GUIDES_MAX 8

// "file_tree": { "diagnostics" }: the files with problems marked in the file tree, and the
// folders that hold them.
typedef enum TreeDiagnostics { TREE_DIAG_OFF, TREE_DIAG_ERRORS, TREE_DIAG_ALL } TreeDiagnostics;

// Where a panel goes, from "panel_positions". DOCK_DEFAULT: the side panels
// go where "sidebar_position" says, the terminal below the editors.
typedef enum DockSide { DOCK_DEFAULT, DOCK_LEFT, DOCK_RIGHT, DOCK_TOP, DOCK_BOTTOM } DockSide;

// The panels that can be placed: the side panels in the order of the app's
// SidePanel, then the terminal.
enum {
    PANEL_FILES,
    PANEL_GIT,
    PANEL_DEBUG,
    PANEL_COLLAB,
    PANEL_AGENT,
    PANEL_EXTENSIONS,
    PANEL_OUTLINE,
    PANEL_DATABASE,
    PANEL_TERMINAL,
    PANEL_COUNT
};
extern const char *const k_panel_names[PANEL_COUNT]; // the keys of "panel_positions"

// "review": how changes are compared and shown in a review (Ctrl+Shift+D, review-open).
typedef struct ReviewSettings {
    char base[200];        // what review-open offers first: "head", "merge-base" or a ref
    char base_branch[200]; // for "merge-base"; empty: the remote's HEAD, else main, else master
    u32 context;           // unchanged lines shown around a change, 0..20
    bool word_diff;        // words changed inside a line
    bool ignore_whitespace;
    bool collapse_reviewed; // a file marked reviewed folds to its header
    bool file_list;         // the list of files beside the diff
    bool comments;
    bool guide; // the steps of the guide are written by the model of "ai"; else by folder
    bool split; // "layout": "split": old lines on the left, new on the right; else "unified"
} ReviewSettings;

// "coverage": which lines the tests ran, from the reports coverage tools write
// (workspace/coverage.h, documentation/coverage.md).
#define COVERAGE_FILES_MAX 16
#define COVERAGE_PATH_MAP_MAX 16
typedef enum CoverageStale {
    COVERAGE_STALE_DIM,  // the marks of a file changed after its report are drawn dimmed
    COVERAGE_STALE_HIDE, // or not at all
    COVERAGE_STALE_SHOW, // or as any others
} CoverageStale;

typedef struct CoverageSettings {
    bool show;            // marks in the gutter when a report is loaded
    bool highlight_lines; // the background of uncovered and partial lines tinted too
    bool show_in_tree;    // percentages beside files and folders in the file tree
    bool status_bar;      // the active file's percentage in the status bar
    bool branches;        // partial marks from branch data; else a line ran or did not
    u32 warn, bad;        // percentages, 0..100, under which a figure is yellow, then red
    u8 stale;             // CoverageStale
    // Reports loaded with the project and when they change: paths or globs, from its folder.
    char files[COVERAGE_FILES_MAX][256];
    u32 file_count;
    // Prefixes of report paths replaced before they are looked for: [from, to] pairs.
    char path_map[COVERAGE_PATH_MAP_MAX][2][256];
    u32 path_map_count;
} CoverageSettings;

typedef enum GitPull { GIT_PULL_FF_ONLY, GIT_PULL_REBASE, GIT_PULL_MERGE } GitPull;
typedef enum GitHosting { GIT_HOSTING_NONE, GIT_HOSTING_GITHUB, GIT_HOSTING_GITLAB } GitHosting;

// The rest of "git", beside "git_gutter": commits, pulling, and the service that hosts the
// repository's pull requests.
typedef struct GitSettings {
    bool blame_gutter;      // who last changed each line, beside the line numbers
    bool commit_message_ai; // Git > Write Commit Message asks the model of "ai"
    bool sign_off;          // commits get a Signed-off-by line (git commit --signoff)
    u8 pull;                // GitPull
    // GitHosting, "github" unless set: the service of a host that is not github.com, gitlab.com
    // or bitbucket.org, whose own services are known; nothing is asked anywhere with "none"
    u8 hosting;
    // Where the service's API is, for an installation of one's own; empty for the service's
    // own address. https, or http to this machine alone.
    char hosting_api[256];
} GitSettings;

// "compare": how two files are shown side by side or one under the other (compare-files).
typedef enum CompareLayout {
    COMPARE_UNIFIED, // removed lines above the added ones, in one column
    COMPARE_SPLIT,   // the old file at the left, the new one at the right, rows aligned
} CompareLayout;

typedef struct CompareSettings {
    u8 layout;      // CompareLayout of a new comparison
    u32 context;    // unchanged lines shown around a change, 0..20
    bool word_diff; // words changed inside a line
    bool ignore_whitespace;
} CompareSettings;

// "local_history": revisions of the project's files kept apart from git, and undo kept across
// restarts.
typedef struct LocalHistorySettings {
    bool enabled;     // revisions recorded at save, on a change on disk, at opening
    u32 max_age_days; // revisions, labels and kept undo older than this go; 1..3650
    u32 max_size_mb;  // then the oldest revisions go until the contents fit; 1..100000
    bool keep_undo;   // undo and redo of a file survive closing it and quitting
    u32 undo_max_kb;  // a file whose history takes more than this keeps none; 16..1048576
} LocalHistorySettings;

// "telemetry": what the editor measures about itself. Nothing leaves the machine.
typedef struct TelemetrySettings {
    bool metrics;     // latencies, counts and gauges, in memory for the session
    bool diagnostics; // the event log, and crash and hang reports in the data folder
    u32 hang_ms;      // the main thread busy this long is a hang; 0: no hang reports
    bool status_bar;  // its button beside the CPU meter, while either is on
} TelemetrySettings;

// "updates": whether a newer Wye is looked for, and of which kind.
typedef enum UpdateChannel {
    UPDATES_STABLE,   // releases
    UPDATES_UNSTABLE, // commits of the main branch
    UPDATES_OFF,      // nothing is asked
} UpdateChannel;

typedef struct UpdateSettings {
    u8 channel; // UpdateChannel
    // The repository asked, as its address in the hosting service's API; empty for Wye's own.
    char api[256];
} UpdateSettings;

// "kubernetes": the Kubernetes tab. Read from the person's settings only, never a project's:
// kubectl is a program run.
typedef struct KubernetesSettings {
    char kubectl[1024];     // the program; empty: kubectl on the PATH
    char context[256];      // the context the tab opens on; empty: kubectl's current one
    bool system_namespaces; // kube-system, kube-public and kube-node-lease are shown
} KubernetesSettings;

// "podman": the Podman tab. Read from the person's settings only, never a project's: podman is
// a program run. Stats, actions, stopped containers and masked names follow "containers".
typedef struct PodmanSettings {
    char program[1024]; // the podman program; empty: podman on the PATH
    char host[1024];    // "unix:///path"; empty: found (CONTAINER_HOST, sockets, the program)
    bool host_refused;  // the file asked for a host that is not unix://; the previous kept
} PodmanSettings;

// "containers": the Containers tab.
typedef enum ContainerActions {
    CONTAINER_ACTIONS_ALL,     // every container may be changed
    CONTAINER_ACTIONS_PROJECT, // those whose Compose working directory is inside the project
    CONTAINER_ACTIONS_NONE,    // look only
} ContainerActions;

#define CONTAINERS_MASK_MAX 32
typedef struct ContainersSettings {
    char host[1024];       // "unix:///path"; empty: found (DOCKER_HOST, the context, sockets)
    bool host_refused;     // the file asked for a host that is not unix://; the previous kept
    bool stats;            // live CPU and memory on the cards
    u32 stats_interval_ms; // 1000..30000
    u8 actions;            // ContainerActions
    bool show_stopped;     // stopped and exited containers are shown
    char mask_env[CONTAINERS_MASK_MAX][64]; // names whose values are masked, without case
    u32 mask_count;
} ContainersSettings;

// "http_client": request files (.http, .rest) sent from the editor.
typedef struct HttpClientSettings {
    u32 timeout_ms;       // nothing arrives for this long: the request fails; 1000..600000
    u32 max_response_mb;  // of a body kept for the answer tab; more is cut; 1..1024
    char environment[64]; // of http-client.env.json; "" for none
} HttpClientSettings;

// "remote": Open Remote Project, over ssh or in a container.
typedef struct RemoteSettings {
    char ssh[512];          // the ssh program
    char docker[512];       // the docker program
    char host_command[512]; // wye-host on the far side, a name in its PATH or a path
    bool servers;           // language servers run on the far side
} RemoteSettings;

// "python": which Python the project uses (workspace/python_env.h).
typedef struct PythonSettings {
    // A python executable or an environment's folder; from the project's folder when
    // relative. Empty: detect.
    char interpreter[1024];
    bool activate_in_terminal; // terminals and tasks run in the environment
    // "inspections": Wye's own inspections of Python code (language/python_inspect.h), each on
    // or off, in the order of PyInspection.
    bool inspect_unused_import, inspect_unused_variable, inspect_unreachable_code,
        inspect_redeclared, inspect_mutable_default, inspect_none_comparison,
        inspect_shadowed_builtin, inspect_undefined_name;
} PythonSettings;

#define SPELL_DICTIONARIES_MAX 8
// "spell_check": true, or { "enabled": true, "names": false, "dictionaries": ["words.txt"] }.
typedef struct SpellSettings {
    bool enabled;
    bool names;           // also the names of code, split into their words
    bool english_endings; // "files" from "file": the English endings tried on every word
    // Word lists or Hunspell .dic files, absolute, from ~ or from the project's folder. When
    // there are none, the system's are used.
    char dictionaries[SPELL_DICTIONARIES_MAX][512];
    u32 dictionary_count;
} SpellSettings;

// "record": screen recording (record-window, record-tab). The frame rate is a ceiling: a frame
// is written only when the window draws one.
#define RECORD_SETTING_FPS_MIN 10
#define RECORD_SETTING_FPS_MAX 60
typedef enum RecordEncoder { RECORD_ENCODER_AUTO, RECORD_ENCODER_FFMPEG } RecordEncoder;
typedef struct RecordSettings {
    u32 fps;           // RECORD_SETTING_FPS_MIN to RECORD_SETTING_FPS_MAX
    bool audio;        // the microphone as the video's sound
    bool cursor;       // the mouse pointer drawn into the video
    bool button;       // the record button in the status bar while nothing is recorded
    u8 encoder;        // RecordEncoder: the system's encoder where there is one, or ffmpeg
    char device[128];  // a recording device by name; "" for the system's default
    char folder[1024]; // where files go; "" for the system's Movies folder
    char ffmpeg[1024]; // the ffmpeg program; "" for "ffmpeg" on the search path
} RecordSettings;

// "zen_mode": what zen mode (toggle-zen-mode) takes away from the window while it is on. The
// docks and the terminal are always hidden, and come back as they were when it ends.
#define ZEN_MAX_WIDTH_MIN 40
#define ZEN_MAX_WIDTH_MAX 400
typedef struct ZenSettings {
    bool hide_tab_bar;
    bool hide_status_bar;   // it comes back over the text while the pointer is at the bottom
    bool hide_line_numbers; // the gutter's other marks too: changes, folds, runnables
    bool center_layout;     // the text in a column in the middle of the window
    u32 max_width;          // columns of that column, ZEN_MAX_WIDTH_MIN to ZEN_MAX_WIDTH_MAX
    bool full_screen;       // the window goes full screen, and back when it ends
} ZenSettings;

// "accessibility": what a screen reader is told (a11y/a11y.h, src/app/a11y.c).
typedef enum ScreenReaderMode {
    SCREEN_READER_AUTO, // on while the system says a screen reader runs
    SCREEN_READER_ON,
    SCREEN_READER_OFF,
} ScreenReaderMode;

// What is announced without moving the focus, each of which can be turned off
// ("accessibility": { "announce": { "find": false } }).
#define ANNOUNCE_CATEGORIES(X)                                                                     \
    X(DIAGNOSTICS, "diagnostics")                                                                  \
    X(COMPLETION, "completion")                                                                    \
    X(FIND, "find")                                                                                \
    X(SAVE, "save")                                                                                \
    X(NOTIFICATIONS, "notifications")                                                              \
    X(TASKS, "tasks")                                                                              \
    X(AGENT, "agent")                                                                              \
    X(COLLABORATION, "collaboration")

typedef enum AnnounceCategory {
#define X(name, key) ANNOUNCE_##name,
    ANNOUNCE_CATEGORIES(X)
#undef X
        ANNOUNCE_COUNT
} AnnounceCategory;

extern const char *const k_announce_names[ANNOUNCE_COUNT]; // "diagnostics"...

// The short sounds that say what the line the cursor reached has (a11y/sounds.h, whose
// A11ySound is in this order), each of which can be turned off
// ("accessibility": { "sounds": { "fold": false } }).
#define LINE_SOUNDS(X)                                                                             \
    X(ERROR, "error")                                                                              \
    X(WARNING, "warning")                                                                          \
    X(BREAKPOINT, "breakpoint")                                                                    \
    X(FOLD, "fold")

typedef enum LineSound {
#define X(name, key) LINE_SOUND_##name,
    LINE_SOUNDS(X)
#undef X
        LINE_SOUND_COUNT
} LineSound;

extern const char *const k_line_sound_names[LINE_SOUND_COUNT]; // "error"...

typedef enum SoundsMode {
    SOUNDS_AUTO, // played while a screen reader is told
    SOUNDS_ON,
    SOUNDS_OFF,
} SoundsMode;

#define SOUND_VOLUME_MAX 100

typedef struct AccessibilitySettings {
    u8 screen_reader;     // ScreenReaderMode
    bool tab_moves_focus; // Tab moves to the next control instead of indenting
    bool announce[ANNOUNCE_COUNT];
    u8 sounds;        // SoundsMode
    u32 sound_volume; // 0 to SOUND_VOLUME_MAX
    bool sound[LINE_SOUND_COUNT];
} AccessibilitySettings;

// "modal_editing": Vim's or Helix's keys over Wye's own (editor/modal.h), or neither.
typedef enum ModalEditing {
    MODAL_EDITING_OFF,
    MODAL_EDITING_VIM,
    MODAL_EDITING_HELIX
} ModalEditing;

// "modal": { "system_clipboard" }: whether the unnamed register is the system clipboard.
typedef enum ModalClipboardSetting {
    MODAL_CLIPBOARD_SETTING_ALWAYS,
    MODAL_CLIPBOARD_SETTING_NEVER,
    MODAL_CLIPBOARD_SETTING_ON_YANK,
} ModalClipboardSetting;

// The modes that have a cursor of their own ("modal": { "cursor" }).
typedef enum ModalCursorMode {
    MODAL_CURSOR_NORMAL,
    MODAL_CURSOR_INSERT,
    MODAL_CURSOR_VISUAL,
    MODAL_CURSOR_REPLACE,
    MODAL_CURSOR_OPERATOR,
    MODAL_CURSOR_MODES,
} ModalCursorMode;

#define MODAL_YANK_MS_MAX 2000u

// "modal": how modal editing behaves, when "modal_editing" turns it on.
typedef struct ModalSettings {
    bool start_in_insert;            // "default_mode": "insert"; else "normal"
    u8 system_clipboard;             // ModalClipboardSetting
    bool smartcase_find;             // f t F T ignore case for a lowercase character
    bool literal_search;             // "search": "literal"; else "regex"
    bool substitute_global;          // :s replaces every match of a line without g
    bool relative_numbers_in_normal; // relative numbers except in Insert mode
    u32 highlight_yank_ms;           // 0 (off) to MODAL_YANK_MS_MAX
    u8 cursor[MODAL_CURSOR_MODES];   // CursorShape of each mode
    bool ctrl_keys;                  // Ctrl keys go to modal commands where Cmd is Ctrl
} ModalSettings;

// "large_files": { "background_kb", "plain_kb", "read_only_kb" }. A file at least that many KB
// is read on the thread pool while its tab shows how far it got; has no syntax tree, so no
// syntax colors, folds or outline, and no language server; opens read-only. Each limit is
// 1 KB to LARGE_FILE_KB_MAX, which is past the largest file a buffer can hold.
#define LARGE_FILE_KB_MAX 4194304u
typedef struct LargeFileSettings {
    u32 background_kb;
    u32 plain_kb;
    u32 read_only_kb;
} LargeFileSettings;

typedef enum LargeFileFlags {
    LARGE_FILE_PLAIN = 1,     // no syntax tree, no language server
    LARGE_FILE_READ_ONLY = 2, // no edits
} LargeFileFlags;
// What is off for a file of this many bytes.
u8 large_file_flags(const LargeFileSettings *l, u64 bytes);
// Whether a file of this many bytes is read on the thread pool.
bool large_file_background(const LargeFileSettings *l, u64 bytes);

// "scrollbar": { "diagnostics" }: the least severe diagnostics still marked on the scroll bar.
typedef enum ScrollbarDiagnostics {
    SCROLLBAR_DIAG_NONE,
    SCROLLBAR_DIAG_ERROR,
    SCROLLBAR_DIAG_WARNING,
    SCROLLBAR_DIAG_INFORMATION,
    SCROLLBAR_DIAG_ALL,
} ScrollbarDiagnostics;

// "minimap": { "show" }
typedef enum MinimapShow { MINIMAP_NEVER, MINIMAP_ALWAYS } MinimapShow;

// "windows": how the windows of the process behave.
typedef enum WindowsOpenIn {
    WINDOWS_OPEN_EXISTING, // a path goes to the window that holds its project, else a new one
    WINDOWS_OPEN_NEW,      // always a new window
} WindowsOpenIn;
typedef enum WindowsRestore {
    WINDOWS_RESTORE_ALL,  // every window that was open
    WINDOWS_RESTORE_LAST, // the one that had the keys
    WINDOWS_RESTORE_NONE,
} WindowsRestore;
typedef enum WindowsQuit {
    WINDOWS_QUIT_AUTO, // as the system's applications do: stays on macOS, quits elsewhere
    WINDOWS_QUIT_YES,
    WINDOWS_QUIT_NO,
} WindowsQuit;
typedef struct WindowsSettings {
    u8 open_in;                      // WindowsOpenIn
    u8 restore;                      // WindowsRestore
    u8 quit_when_last_window_closes; // WindowsQuit
    // `wye PATH` hands the path to the Wye that is running; false starts a process each time.
    bool single_instance;
} WindowsSettings;

// "autosave": "off", "on_focus_change", "on_window_change" or
// { "after_delay": { "milliseconds": 1000 } }.
typedef enum AutosaveMode {
    AUTOSAVE_OFF,
    AUTOSAVE_ON_FOCUS_CHANGE,  // a file is saved when its tab stops being the active one
    AUTOSAVE_ON_WINDOW_CHANGE, // every file is saved when the window loses the focus
    AUTOSAVE_AFTER_DELAY,      // a file is saved once nothing was typed in it for a while
} AutosaveMode;
#define AUTOSAVE_DELAY_MIN_MS 50u
#define AUTOSAVE_DELAY_MAX_MS 600000u

enum { EXTENSION_SAVE_TIMEOUT_MIN_MS = 100, EXTENSION_SAVE_TIMEOUT_MAX_MS = 10000 };

// What is done about newer versions of installed extensions in the registry: said in the
// panel and the status bar (looked for once a day), also installed when that asks nothing of
// the person, or never looked for.
typedef enum ExtensionUpdates {
    EXTENSION_UPDATES_NOTIFY,
    EXTENSION_UPDATES_INSTALL,
    EXTENSION_UPDATES_OFF,
} ExtensionUpdates;

typedef struct Settings {
    f32 font_size;  // points
    char font[512]; // the primary font: a family name or a path; empty for the built-in choice
    char font_fallbacks[4][256]; // tried after it, before the built-in ones
    char font_features[256];     // OpenType features, "calt=0,liga=0"; see fontset_set_features
    f32 line_height;             // times the size; 0 for the default
    char ui_font[512];           // around the text; empty: the system's; UI_FONT_TEXT: the text's
    f32 ui_font_size;            // points; 0: the same as the text
    char ui_font_features[256];
    u8 cursor_shape; // CursorShape
    bool cursor_blink;
    f32 cursor_width; // points, of the bar
    bool sidebar_right;
    u8 panel_dock[PANEL_COUNT];       // DockSide of each panel
    f32 ui_row_padding;               // points added to a line of text in lists, tabs and bars
    f32 ui_radius;                    // points, of rounded corners
    f32 border_width;                 // points, of the lines between panes and around the docks
    AreaFont tab_font;                // "tabs": { "font", "font_size" }
    AreaFont tree_font;               // "file_tree": { "font", "font_size" }
    AreaFont status_font;             // "status_bar": { "font", "font_size" }
    AreaFont terminal_font;           // "terminal": { "font", "font_size" }
    f32 terminal_line_height;         // times the size; 0: the text's
    u8 terminal_cursor;               // TermCursorSetting, unless the program asks for a shape
    u32 terminal_scrollback;          // lines kept above the screen of a new terminal
    u32 serial_baud;                  // "serial": { "baud" }: the speed of a serial monitor
    u8 serial_enter;                  // SerialEnter
    u8 tab_close_button;              // TabCloseButton
    u8 tab_close_position;            // TabClosePosition
    u8 tab_indicator;                 // TabIndicator
    bool tab_git_status;              // tab names in the colors of their git status
    f32 tree_indent;                  // points per level of the file tree; 0: two spaces
    f32 active_pane_border;           // points of a line around the focused pane, when split
    f32 inactive_pane_opacity;        // the other panes are drawn this opaque, 0.2..1
    u32 wrap_guides[WRAP_GUIDES_MAX]; // columns of vertical lines in the text
    u32 wrap_guide_count;
    bool show_wrap_guides;
    bool line_numbers;
    bool relative_line_numbers;    // distance from the cursor's line, which keeps its own number
    u32 min_line_number_digits;    // the gutter is at least this many digits wide
    bool gutter_folds;             // the mark of a folded line
    bool gutter_runnables;         // the triangle of a test or main that can be run
    bool git_gutter;               // the bars of lines changed since the last commit
    bool gutter_coverage;          // the marks of the lines the tests ran, or did not
    u32 vertical_scroll_margin;    // lines kept between the cursor and the top or bottom
    u32 horizontal_scroll_margin;  // columns kept between the cursor and the left or right
    u8 scroll_beyond_last_line;    // ScrollBeyond
    u8 scrollbar_show;             // ScrollbarShow
    bool scrollbar_git_diff;       // the changed lines marked on an editor's scroll bar
    u8 scrollbar_diagnostics;      // ScrollbarDiagnostics: which diagnostics are marked there
    bool scrollbar_search_results; // the matches of the find bar marked there
    bool indent_guides;            // a thin line at each level of indentation, in the text
    bool colorize_brackets;        // brackets in a color by how deep they are nested
    bool inline_diagnostics;       // the first diagnostic of a line written after its text
    bool color_swatches;           // a square of its color before a color written in a stylesheet
    u8 minimap_show;               // MinimapShow
    bool preview_tabs;             // a file opened by one click replaces the last such tab
    bool markdown_mermaid;         // the Markdown preview draws ```mermaid blocks as diagrams
    u32 spreadsheet_max_rows;      // of a spreadsheet or a CSV file shown as a table
    u32 hex_bytes_per_row;         // the hex editor's bytes on a row
    // Of the whole window, 0.3..1: below 1 what is behind it shows through.
    f32 window_opacity;
    u8 current_line_highlight; // LineHighlight
    u8 show_whitespace;        // ShowWhitespace
    bool show_tab_bar;
    bool breadcrumbs;   // the file and the symbols around the cursor, under the tab bar
    bool sticky_scroll; // the headers of the scopes around the top line stay at the top
    bool show_status_bar;
    bool status_meters;          // CPU, memory and frame times at the right end of the status bar
    bool tab_nav_buttons;        // back and forward at the left of an editor pane's tab bar
    bool tab_bar_buttons;        // new file and split at its right
    u8 tree_diagnostics;         // TreeDiagnostics: which problems the file tree marks
    f32 scrollbar_width;         // points
    bool scroll_invert_vertical; // the wheel and the trackpad move the other way
    bool scroll_invert_horizontal;
    u32 tab_width;
    u32 indent_width;
    bool use_tabs;
    bool soft_wrap;
    bool show_sidebar;
    f32 sidebar_width; // points
    bool restore_session;
    // Quitting asks nothing: unsaved changes and untitled tabs are kept with the session.
    bool hot_exit;
    WindowsSettings windows; // "windows"
    LocalHistorySettings local_history;
    LargeFileSettings large_files; // "large_files"
    // A control socket that scripts and agents drive the window through (`wye ctl`).
    bool control_socket;
    bool format_on_save;
    // Applied when saving, before formatting. Markdown keeps two spaces at the end of a line,
    // since they are a line break there.
    bool remove_trailing_whitespace_on_save;
    bool ensure_final_newline_on_save;
    u8 autosave;           // AutosaveMode
    u32 autosave_delay_ms; // AUTOSAVE_AFTER_DELAY: AUTOSAVE_DELAY_MIN_MS..AUTOSAVE_DELAY_MAX_MS
    // Encoding (text/encoding.h): what reads a file whose bytes carry no byte order mark and
    // are not UTF-8. A single-byte encoding, or ENCODING_UTF8, which replaces what is not
    // UTF-8 with U+FFFD.
    u8 fallback_encoding;
    // The rules of the .editorconfig files above a file (indentation, whitespace on save,
    // the wrap guide) win over these settings for that file.
    bool editorconfig;
    bool auto_close_brackets; // typing ( [ { and the language's quotes writes the closer too
    u32 paragraph_width;      // the column Wrap Paragraph fills lines up to
    bool auto_close_tags;     // typing the '>' of an HTML, XML or JSX tag writes its closing tag
    bool linked_edits;        // renaming a tag renames the tag it pairs with as it is typed
    bool emmet_tab;           // "emmet": { "expand_with_tab" }: Tab expands an abbreviation
    bool snippets_tab;        // "snippets": { "expand_with_tab" }: Tab expands a prefix typed whole
    // "diagnostics": { "include_warnings" }: the Problems view lists warnings, not only errors.
    bool problems_include_warnings;
    bool inlay_hints;
    bool semantic_highlighting;
    bool document_highlights; // the other uses of the name at the cursor, from the server
    bool code_lens;           // the servers' notes after a line: "3 references", "Run test"
    bool format_on_type;      // the server formats as its trigger characters are typed
    SpellSettings spell;      // "spell_check"
    // The index of a registry of extensions: https://, file:// or a path (from the project's
    // folder when relative). Empty: none.
    char extension_registry[1024];
    // The Ed25519 public key the index of a registry you host is signed with: 64 hexadecimal
    // digits. Empty: the index is read unsigned.
    char extension_registry_key[65];
    u8 extension_updates; // ExtensionUpdates
    // How long a save waits for the extensions that handle "will-save", before the file is
    // written as it is: EXTENSION_SAVE_TIMEOUT_MIN_MS..EXTENSION_SAVE_TIMEOUT_MAX_MS.
    u32 extension_save_timeout_ms;
    bool download_language_servers;
    bool file_icons;            // in the file tree and the file finder
    bool file_icon_colors;      // each kind in a color of its own
    bool inline_blame;          // who wrote the line of the cursor
    bool tab_icons;             // in the tabs as well
    bool tree_indent_guides;    // a vertical line under each open folder of the file tree
    bool tree_auto_fold;        // a folder whose only entry is a folder shares its row
    bool tree_sizes;            // each entry of the file tree with its size on disk
    KeycastSettings keystrokes; // the keys pressed, shown on screen ("keystrokes")
    u8 modal_editing;           // ModalEditing
    ModalSettings modal;        // "modal"
    ZenSettings zen;            // what zen mode takes away ("zen_mode")
    AccessibilitySettings accessibility;
    RecordSettings record; // screen recording ("record")
    ReviewSettings review;
    CoverageSettings coverage;
    GitSettings git;
    CompareSettings compare;
    TelemetrySettings telemetry;
    UpdateSettings updates;
    ContainersSettings containers;
    KubernetesSettings kubernetes;
    PodmanSettings podman;
    HttpClientSettings http_client;
    RemoteSettings remote;
    PythonSettings python;
    // Left out of the project scan, in .gitignore syntax, one pattern per line; see
    // PROJECT_DEFAULT_EXCLUSIONS.
    char file_scan_exclusions[4096];
    // Shown although a .gitignore hides them, in the same syntax; the exclusions still win.
    char file_scan_inclusions[4096];
    // The theme in use. With "theme": { "mode", "light", "dark" } it is the one of the two the
    // mode picks, which the application writes here once it knows the system's appearance.
    char theme[64];
    u8 theme_mode; // ThemeMode
    char theme_light[64];
    char theme_dark[64];
    // The icon theme: "wye", the built-in one, or the name of a file in icon_themes/ or of an
    // extension's icon theme.
    char icon_theme[64];
} Settings;

// The theme to use: s->theme, or for a mode the light or the dark one; dark_system tells what
// the system's appearance is, for THEME_MODE_SYSTEM.
const char *settings_theme_name(const Settings *s, bool dark_system);

void settings_default(Settings *s);
// Applies the keys present in json on top of *s.
bool settings_load(Settings *s, Str json, Arena *arena, Str *error);
// Writes every key of *s, as members of the object `w` is in, in the form settings_load reads:
// loading what it writes over the defaults gives *s back. The keys other modules read ("ai",
// "voice", "languages"...) are theirs to write.
void settings_write(JsonWriter *w, const Settings *s);

typedef struct KeyBinding {
    char keys[40];    // "cmd-shift-p"
    char context[16]; // "" for anywhere
    char action[48];  // "" unbinds the keys
} KeyBinding;

typedef Array(KeyBinding) Keymap;

// Appends the bindings of a keymap file:
//   [ { "context": "editor", "bindings": { "cmd-d": "select-next-occurrence" } } ]
bool keymap_load(Keymap *km, Str json, Arena *arena, Str *error);

// Theme colors, in a fixed order shared with the application's Theme struct.
// clang-format off
#define THEME_COLORS(X)   \
    X(background)         \
    X(text)               \
    X(dim)                \
    X(gutter_line)        \
    X(scrollbar)          \
    X(panel)              \
    X(panel_border)       \
    X(good)               \
    X(warn)               \
    X(bad)                \
    X(selection)          \
    X(cursor)             \
    X(line_highlight)     \
    X(find_match)         \
    X(find_current)       \
    X(bracket)            \
    X(inlay)              \
    X(sidebar)            \
    X(tab_active)         \
    X(tab_inactive)       \
    X(accent)             \
    X(remote0)            \
    X(remote1)            \
    X(remote2)            \
    X(remote3)            \
    X(remote4)            \
    X(remote5)            \
    X(prediction_added)   \
    X(prediction_removed) \
    X(diff_word_added)    \
    X(diff_word_removed)  \
    X(syn_keyword)        \
    X(syn_string)         \
    X(syn_comment)        \
    X(syn_number)         \
    X(syn_function)       \
    X(syn_type)           \
    X(syn_constant)       \
    X(syn_property)       \
    X(syn_operator)       \
    X(syn_punctuation)    \
    X(syn_escape)         \
    X(syn_label)          \
    X(syn_tag)            \
    X(syn_attribute)      \
    X(syn_title)          \
    X(syn_emphasis)       \
    X(syn_strong)         \
    X(syn_link)           \
    X(syn_literal)        \
    X(graph_background)  \
    X(graph_dot)         \
    X(graph_box0)        \
    X(graph_box1)        \
    X(graph_box2)        \
    X(graph_box3)        \
    X(graph_box4)        \
    X(graph_box5)        \
    X(link_database)     \
    X(link_cache)        \
    X(link_broker)       \
    X(link_proxy)        \
    X(link_other)        \
    X(container_running) \
    X(container_restarting)\
    X(container_stopped) \
    X(meter_cpu)         \
    X(meter_memory)      \
    THEME_DERIVED_COLORS(X)

// Colors a theme may leave out: each one then takes the value of the color it is derived
// from (k_derived in config.c), so a theme written before they existed keeps its look.
#define THEME_DERIVED_COLORS(X)     \
    X(ui_text)                      \
    X(tab_bar)                      \
    X(tab_active_text)              \
    X(tab_inactive_text)            \
    X(tab_border)                   \
    X(tab_indicator)                \
    X(pane_divider)                 \
    X(pane_focused_border)          \
    X(sidebar_border)               \
    X(tree_indent_guide)            \
    X(tree_selection)               \
    X(tree_open_file)               \
    X(status_bar)                   \
    X(status_bar_border)            \
    X(status_bar_text)              \
    X(popup)                        \
    X(popup_border)                 \
    X(gutter_background)            \
    X(line_number)                  \
    X(line_number_active)           \
    X(whitespace)                   \
    X(wrap_guide)                   \
    X(git_added)                    \
    X(git_modified)                 \
    X(git_deleted)                  \
    X(coverage_covered)             \
    X(coverage_uncovered)           \
    X(coverage_partial)             \
    X(conflict_ours)                \
    X(conflict_theirs)              \
    X(conflict_base)                \
    X(diagnostic_error)             \
    X(diagnostic_warning)           \
    X(diagnostic_info)              \
    X(diagnostic_hint)              \
    X(terminal_background)          \
    X(terminal_foreground)          \
    X(terminal_ansi_black)          \
    X(terminal_ansi_red)            \
    X(terminal_ansi_green)          \
    X(terminal_ansi_yellow)         \
    X(terminal_ansi_blue)           \
    X(terminal_ansi_magenta)        \
    X(terminal_ansi_cyan)           \
    X(terminal_ansi_white)          \
    X(terminal_ansi_bright_black)   \
    X(terminal_ansi_bright_red)     \
    X(terminal_ansi_bright_green)   \
    X(terminal_ansi_bright_yellow)  \
    X(terminal_ansi_bright_blue)    \
    X(terminal_ansi_bright_magenta) \
    X(terminal_ansi_bright_cyan)    \
    X(terminal_ansi_bright_white)
// clang-format on

enum {
#define X(name) THEME_##name,
    THEME_COLORS(X)
#undef X
        THEME_COLOR_COUNT
};

// Font styles a theme can give a color's text (only the syn_* colors use them).
enum { THEME_STYLE_SET = 0x80, THEME_STYLE_BOLD = 1, THEME_STYLE_ITALIC = 2 };

#define THEME_MAX_ICONS 64

typedef struct ThemeSpec {
    char name[64];
    u32 colors[THEME_COLOR_COUNT]; // 0xRRGGBBAA
    u8 styles[THEME_COLOR_COUNT];  // THEME_STYLE_*; 0 keeps the built-in style
    // Which colors the theme, or the overrides, gave a value; theme_resolve derives the others.
    bool named[THEME_COLOR_COUNT];
    // Colors of file icons by kind ("rust", "folder", "markdown"...) or by the
    // name of a folder ("src", "tests").
    struct {
        char name[32];
        u32 color;
    } icons[THEME_MAX_ICONS];
    u32 icon_count;
} ThemeSpec;

// Built-in themes: "wye-dark", "wye-light" and the palettes of theme_palettes.c
// ("catppuccin-mocha", "gruvbox-light"...). False for an unknown name.
bool theme_builtin(ThemeSpec *t, Str name);
// The name of the index-th built-in theme, wye-dark first; NULL past the last.
const char *theme_builtin_name(u32 index);
// Applies { "name": "...", "colors": { "background": "#1e2127", ... },
// "styles": { "syn_keyword": "bold", "syn_comment": "italic" },
// "icons": { "rust": "#dea584", "src": "#..." } } on top of *t.
// Colors are "#rgb", "#rrggbb" or "#rrggbbaa"; styles "normal", "bold",
// "italic" or "bold italic". Every part is optional.
bool theme_load(ThemeSpec *t, Str json, Arena *arena, Str *error);
// Applies the "theme_overrides" of the settings for the theme named theme. The
// object can hold a part per theme name, with colors written directly in it:
//   { "colors": {...}, "wye-dark": { "dim": "#dcdcdc", "styles": {...} } }
// The parts outside any theme name apply to every theme, then the theme's own part. Color
// names may also be written directly at the top. A value that is not valid, in any part,
// leaves *t unchanged.
bool theme_apply_overrides(ThemeSpec *t, const JsonValue *over, Str theme, Arena *arena,
                           Str *error);
const char *theme_color_name(u32 index);
// Gives every derived color the theme did not name the value of the color it follows.
// Call it once the theme file and the overrides are applied.
void theme_resolve(ThemeSpec *t);
// The color a derived color follows, or THEME_COLOR_COUNT for one every theme gives.
u32 theme_color_parent(u32 index);
// Whether a theme's background is a dark one: what a list of themes says beside each name.
bool theme_is_dark(const ThemeSpec *t);

// Where a theme a person can choose comes from. The order is also who wins a name, as "theme"
// and "icon_theme" look for it: Wye's own, then a file of the configuration folder, then an
// extension's.
typedef enum ThemeOrigin {
    THEME_ORIGIN_BUILTIN,
    THEME_ORIGIN_FILE,
    THEME_ORIGIN_EXTENSION,
} ThemeOrigin;

typedef struct ThemeChoice {
    char name[64]; // as "theme" holds it
    u8 origin;     // ThemeOrigin
} ThemeChoice;

// The themes, or the icon themes, a person can choose from: each name once. Free it with
// array_free.
typedef Array(ThemeChoice) ThemeChoices;

// Adds a theme to the list. False, with nothing added, for a name the settings cannot hold
// (empty, or 64 bytes or more) and for one the list has: the first to come is the one that
// name loads, so add them in the order of ThemeOrigin.
bool theme_choices_add(ThemeChoices *list, Str name, ThemeOrigin origin);
// Adds the built-in themes, wye-dark first.
void theme_choices_add_builtin(ThemeChoices *list);
// Adds the theme files of a folder (themes/ or icon_themes/ of the configuration folder):
// NAME for each NAME.json, by name. A folder that is not there adds nothing.
void theme_choices_add_files(ThemeChoices *list, const char *dir);
// The place of a name in the list, or list->len when it is not there.
u32 theme_choices_find(const ThemeChoices *list, Str name);

// $WYE_CONFIG_DIR, else $XDG_CONFIG_HOME/wye, else ~/.config/wye.
Str config_dir(Arena *arena);
// Where downloaded programs are kept: $WYE_DATA_DIR, else <$WYE_CONFIG_DIR>/data,
// else $XDG_DATA_HOME/wye, else ~/.local/share/wye.
Str config_data_dir(Arena *arena);
// Whether the person trusted this folder, or one above it, to run its code.
bool config_is_trusted(Str folder);
void config_trust(Str folder);
// Where the session of a project is kept: <config_dir>/sessions/<hash>.json.
Str config_session_path(Arena *arena, Str project_root);
// Where the agent threads of a project are kept: <config_dir>/threads/<hash>.
Str config_threads_dir(Arena *arena, Str project_root);
// Where an extension keeps its state for a project:
// <config_dir>/extension-state/<id>/<hash>.json. The folder goes with the extension.
Str config_extension_state_path(Arena *arena, Str extension_id, Str project_root);

#endif
