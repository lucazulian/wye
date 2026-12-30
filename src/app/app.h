// app: the editor executable. Shared declarations for its source files.
//
//   main.c         start-up, event loop, input routing, the windows and projects of the process
//   script.c       scripted input and application tests: their commands and checks (script.h
//                  is what it shares with main.c)
//   workspace.c    documents, panes and tabs, project, settings, actions
//   settings.c     the default keys, key presses parsed, themes and settings.json read
//   save.c         Save, Save As and Save All, their questions, and the write itself
//   file_tree.c    the file tree: rows, added folders, sizes, a selection of several entries
//   session.c      what a window keeps between two starts: tabs, panes, docks, folders
//                  (workspace.h is what workspace.c, settings.c, file_tree.c and session.c
//                  share)
//   panels.c       tab bars, file tree, picker, find bar, status bar
//   editor_view.c  the text view
//   menus.c        the menu bar and the context menus
//   files.c        file commands: new, rename, trash, open dialogs, recent folders
//   local_history.c  revisions of the project's files, labels, restoring them; undo kept
//                  across restarts
//   large_files.c  files read on the thread pool, with their progress; what is off for large ones
//   multi.c        tabs of excerpts: project search, references, problems
//   terminal.c     terminals in the dock below the editors, tasks
//   tests.c        what a ▶ in the gutter runs or debugs, and what a test run reports
//   bookmarks.c    lines marked to come back to: their mark in the gutter, list and file
//   coverage.c     which lines the tests ran: reports loaded, marks in the gutter, totals, the
//                  Coverage tab
//   color_picker.c a color of the text chosen with a square, a bar of hues and one of opacity
//   hex_view.c     a file's bytes in a tab of their own, edited a byte at a time (text/hex.h)
//   python.c       the project's Python interpreter: found, shown, chosen, and given to what runs
//   it notebook.c     Jupyter notebooks as cells; notebook_kernel.c  the kernel that runs them
//   data_view.c    a DataFrame, an array or a list of a kernel or of the debugger as a table
//   sheet_view.c   a spreadsheet (.xlsx, .xls, .ods) or a CSV file as a table, read-only
//   git.c          change marks, staging, blame, the git panel, stashes, the log and its graph
//   preview.c      image files; markdown_view.c  Markdown and receipts (.rel) as they read;
//                  pdf_view.c  PDF pages
//   pcb_view.c     circuit boards drawn from their Gerber, drill and KiCad files
//   mesh_view.c    3D models drawn from their STL files, turned with the pointer
//   about.c        the About panel
//   cleanup.c      the files Wye keeps for itself: their size, the warning, Clean Up Files…
//   tray.c         the icon in the system's menu bar and its menu
//   defaults.c     the default settings and keys, as read-only tabs
//   keymap_edit.c  the list of key bindings: keys recorded and written to keymap.json
//   assist.c       what language servers offer: completion (with user snippets), hover...
//   lsp_more.c     more of it: highlights, code lenses, links, hierarchies, file renames...
//   spell.c        spell checking: dictionaries, the words each view marks, suggestions
//   debug.c        the debugger: breakpoints, stack, variables, console
//   device.c       a board on USB: flashing a UF2 file, choosing a serial monitor's port
//   collab.c       sharing a project with other people, and joining one; remote projects
//                  over ssh and in containers (collab/remote.h)
//   agent.c        the agent's threads: models, agents, worktrees, the changes they propose
//                  (agent.h is what the agent files share)
//   agent_ghost.c  inline completions: the model's next words as ghost text at the cursor
//   agent_panel.c  the agent panel drawn, and the pointer, keys and text it takes
//   agent_api.c    what the rest asks of agent threads: queries, control socket, plans,
//                  delegation, checkpoints, browsers
//   control.c      the control socket, and its client `wye ctl`
//   control_mcp.c  `wye ctl mcp`: the browser's tools as an MCP server for an external agent
//   predict.c      edit predictions: what a local model would change next
//   extensions.c   extensions: languages, themes and commands added at run time
//   outline.c      the symbols of a file: the Outline panel, breadcrumbs
//   ui.c           theme, text drawing, frame-time meter
//   widgets.c      buttons, checkboxes, badges and cards, and the spacings they share
//   keycast.c      the keys being pressed, shown on screen as KeyCastr does
//   hints.c        shortcut hints: the key of each button, over it
//   zen.c          zen mode: the text alone, in a column in the middle of the window
//   modal_editing.c  Vim's and Helix's keys (editor/modal.h): routed, and the mode drawn
//   macros.c       macros: keys, menus and typed text recorded, played back, saved by name
//   autosave.c     saving files by themselves ("autosave"), and the rules of .editorconfig files
//   encoding.c     a file's encoding: in the status bar, Reopen and Save with Encoding
//   hot_exit.c     unsaved changes and untitled tabs kept on disk, so that quitting asks nothing
//   tab_switcher.c Ctrl+Tab: the tabs in the order they were last used
//   assistant.c    the inline assistant: a selection rewritten, a terminal command written
//   tags.c         HTML, XML and JSX tags closed and renamed in pairs as they are typed; Emmet
//   refactor.c     Wye's own Python tools: inspections and their fixes, Extract Method, Change
//                  Signature, Move, live and postfix templates
//   agent_web.c    the web for the agents: the rules about sites, the question about one
//   agent_browser.c  the Browser tab: the page a thread's browser is on, taking it over,
//                  its pictures and recordings
//   agent_context.c  @-mentions and slash commands in the agent's message box, the rules
//                  library, agent profiles, checkpoints
//   database.c     data sources: the Database panel, connections, passwords, the catalog
//   grid.c         tables and query results as a grid, in panes and in the dock
//   plan_view.c    a query plan as a tree, with its baseline, in a grid's tab
//   console.c      SQL consoles: running statements, safety questions, results, history
//   http_client.c  request files (.http, .rest): sending one, the answer in the dock
//   review.c       reviewing a change against any base: files, comments, the guide
//                  (review.h is what the review files share)
//   review_cards.c a review's cards built from its files: excerpts, folds, the rows between
//   review_draw.c  a review's cards, bar, side column and guide drawn
//   review_pages.c a review's Commits and Discussion pages
//   review_api.c   what the rest asks of a review: tests, previews, hosting, actions, agent
//   review_agent.c talking with the agent about a review: its proposals, explanations
//   merge.c        the merge editor: the two sides of a file in conflict beside it
//   hosting.c      the hosting service: pull requests, their threads, viewed marks and checks
//   compare.c      two files, or a file and a text, as a diff: unified or side by side
//   conflicts.c    merge conflicts in a file: their colors, the buttons above each, the choices
//   telemetry.c    what the editor measures about itself: its panel and status bar button
//   containers.c   Docker containers as a graph, by Compose project
//   kube.c         a Kubernetes cluster as a graph by namespace, and an object's detail
//   container_detail.c  a container's detail in the dock, its logs, shell and actions
//   stats_view.c   statistics of the project or a folder: languages, lines, folders, files
//   settings_view.c  the Settings tab: every key of settings.json with a control
//   voice.c        voice input: dictation and spoken commands through a Whisper server
//   mic.c          the microphone, shared by voice input and screen recording
//   record.c       screen recording: the window or a tab as a video, the status bar's controls
//   update.c       whether a newer Wye exists: the check, its item of the status bar, its card
//   query.c        what the application holds and where its parts are, for application tests
//   a11y.c         what a screen reader is told: the window's tree made as it is drawn, moving
//                  between regions and controls with the keyboard, announcements, Read as Text
//
// The declarations of the larger areas are in four files this one includes at its end:
// app_git.h, app_ai.h, app_data.h and app_tools.h. Their files include app.h, never these.
//
// One process holds every window, so nothing here lives in a global. State belongs to one
// of three things: Wye, the process (its windows and projects, the thread pool, the fonts,
// the menu bar, the socket other `wye` commands reach it through); App, a project open in
// it (documents, language servers, git, agents: once, whatever the number of its windows);
// AppWindow, a window on a project (panes, tabs, docks, focus). App.win is the window being
// handled. Which windows there are and where a path opens is workspace/windows.h's to say.
#ifndef WYE_APP_H
#define WYE_APP_H

#include "a11y/a11y.h"
#include "base/array.h"
#include "base/base.h"
#include "base/css_color.h"
#include "base/map.h"
#include "base/pool.h"
#include "editor/editor.h"
#include "collab/share.h"
#include "gfx/font.h"
#include "gfx/gfx.h"
#include "language/lsp.h"
#include "platform/os.h"
#include "platform/watch.h"
#include "platform/window.h"
#include "telemetry/cpu.h"
#include "telemetry/memory.h"
#include "telemetry/telemetry.h"
#include "text/document.h"
#include "text/multibuffer.h"
#include "ui/layout.h"
#include "workspace/config.h"
#include "workspace/keymap.h"
#include "workspace/python_env.h"
#include "workspace/conflict.h"
#include "workspace/disk_usage.h"
#include "workspace/storage.h"
#include "workspace/editorconfig.h"
#include "workspace/git.h"
#include "workspace/rebase.h"
#include "workspace/review.h"
#include "workspace/coverage.h"
#include "workspace/icon_theme.h"
#include "workspace/ignore.h"
#include "workspace/project.h"
#include "workspace/test_results.h"
#include "workspace/user_snippets.h"
#include "workspace/windows.h"
#include "workspace/macro.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>

// The target: a frame is produced in under 8 ms.
#define FRAME_BUDGET_MS 8.0f

// One Color per name in THEME_COLORS, in the same order as ThemeSpec.colors.
typedef struct Theme {
#define X(name) Color name;
    THEME_COLORS(X)
#undef X
} Theme;

extern Theme g_theme;
extern ThemeSpec g_theme_spec; // as loaded: styles and icon colors too
void theme_apply(const ThemeSpec *spec);

// What the settings say about how things are drawn, for code that has no App.
typedef struct Look {
    u8 cursor_shape; // CursorShape
    bool cursor_blink;
    f32 cursor_width; // points
    bool line_numbers;
    bool relative_line_numbers;
    u32 min_line_number_digits;
    bool gutter_folds;
    bool gutter_runnables;
    bool git_gutter;
    bool blame_gutter;             // who last changed each line, in a column after the line numbers
    bool scrollbar_git_diff;       // marks of the changed lines on the scroll bar
    u8 scrollbar_diagnostics;      // ScrollbarDiagnostics: marks of the diagnostics there
    bool scrollbar_search_results; // marks of the find bar's matches there
    bool indent_guides;            // a line at each level of indentation
    bool colorize_brackets;        // brackets colored by depth
    bool inline_diagnostics;       // a line's first diagnostic written after its text
    bool color_swatches;           // a square of its color before a color in a stylesheet
    bool minimap;                  // the whole file in small beside the scroll bar
    u32 vertical_scroll_margin;    // lines
    u32 horizontal_scroll_margin;  // columns
    u8 scroll_beyond_last_line;    // ScrollBeyond
    u8 scrollbar_show;             // ScrollbarShow
    u8 current_line_highlight;     // LineHighlight
    u8 show_whitespace;            // ShowWhitespace
    f32 row_padding;               // points
    f32 scrollbar_width;           // points; 0 for the default
    bool sticky_scroll;            // headers of the scopes around the top line stay at the top
    u32 wrap_guides[WRAP_GUIDES_MAX]; // columns; none when "show_wrap_guides" is false
    u32 wrap_guide_count;
} Look;
extern Look g_look;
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
// The text as it fits in `room`: whole, or cut at a character and ended with an ellipsis,
// allocated in arena. Empty when not even the ellipsis fits.
Str text_fit(Arena *arena, FontSet *fonts, Str text, f32 room);
// A cross centred on (cx, cy), each arm reaching `half` from the centre, `thick` wide: drawn
// one device pixel at a time, so it is the same at every size and in every font.
void draw_cross(Renderer *r, f32 cx, f32 cy, f32 half, f32 thick, Color color);
// The width of a digit: what a column of a font is, where the interface's may be
// proportional and its space narrower than its letters. A space in a monospaced font.
f32 digit_width(FontSet *fonts);
// Color of a SyntaxStyle in the current theme.
Color theme_syntax(u8 style);

// --- editor view --------------------------------------------------------------

typedef struct OpenDoc OpenDoc;
typedef struct EditorView EditorView;

// A row of the view that can be run, with its command filled in.
typedef struct ViewRun {
    u32 row;    // in the buffer
    u8 results; // TestFormat: what a run reports
    char name[96], parent[96];
    char command[512]; // a shell command; {junit} is still to be filled
    char debug[1024];  // a debug configuration as JSON, or ""
    // The command of Run with Coverage, or "": {coverage} is still to be filled.
    char coverage[512];
} ViewRun;

// What a view of excerpts lets its owner draw (the review, review.c). Offsets are the view's.
typedef struct ViewHooks {
    void *user;
    // A row that shows no text of a file: a header or blank rows of EXCERPT_SPACE. Returns
    // false to let the view draw its own header.
    bool (*gap_row)(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset, f32 y);
    // Parts of a removed or added row drawn stronger: the words that changed. Returns how many
    // ranges it wrote, at most cap.
    u32 (*words)(void *user, EditorView *view, u32 row_start, u32 row_end, u32 *starts, u32 *ends,
                 u32 cap);
} ViewHooks;

#define BAND_LENS UINT32_MAX // ViewBand.conflict of a band that holds a line's code lenses
typedef struct ViewBand {
    u32 row, conflict;
    u32 line; // of a band of code lenses: the line of the text they are about
} ViewBand;

// A button drawn in a band: what it does to which conflict (ConflictAct).
#define VIEW_BUTTONS 64
typedef struct ViewButton {
    RectF rect;
    u32 conflict;
    u8 act;
} ViewButton;

#define TAB_BAR_BUTTONS 5

// Where an agent is or was in a document, as it is drawn (agent_mark_of): lines first to last
// of the buffer, tinted by `tint` (0 to 1), with a bar in the gutter, and the label that names
// the agent at the first one when `label` is not empty.
typedef struct AgentMark {
    bool shown;
    bool read; // it read these lines; else it wrote them
    bool bar;
    u32 first, last;
    f32 tint;
    char label[32];
} AgentMark;

typedef struct EditorView {
    struct App *app;        // the project it shows a text of
    const ViewHooks *hooks; // NULL for none
    // Set by the owner before each draw: where an agent is in the text. The view then says
    // where the first of those lines was drawn, for the label (agent_label_shown): its top
    // agent_label_y, the end of its text agent_label_x, the right edge of the text area
    // agent_label_right.
    AgentMark agent;
    bool agent_label_shown;
    f32 agent_label_x, agent_label_y, agent_label_right;
    // The ▶ of the gutter, as of syntax generation run_gen of run_syntax.
    ViewRun *runs;
    u32 run_count;
    u64 run_gen;
    const void *run_syntax;
    OpenDoc *od; // not owned; NULL for text that is no document
    Editor *ed;  // not owned
    // Sticky lines of the last frame: where each header starts, and their height in pixels.
    u32 sticky_offsets[5];
    u32 sticky_count;
    f32 sticky_h;
    Syntax *syntax;         // not owned; NULL for plain text
    const LspDoc *lsp;      // not owned; its diagnostics are drawn
    const LspToken *tokens; // semantic colors, painted over the syntax's
    u32 token_count;
    f64 scroll_x, scroll_y; // current, pixels
    f64 target_x, target_y; // where smooth scrolling is heading
    f64 max_x;              // how far it goes sideways, as last updated (0: it fits)
    // Cells of the longest line, which is how far the text goes sideways;
    // looked for again when the text changes (wide_key 0: never looked for).
    usize wide_key;
    const Editor *wide_ed;
    u32 wide_tab, wide_cols;
    u64 seen_revision;
    // The squares of color (color swatches) of a stylesheet, or of the colors a language
    // server finds in another file: whether this view has them, whether they are the
    // server's, and the text edits and the server's answer they account for.
    bool swatches, swatch_server;
    u32 swatch_count;
    usize swatch_edits, swatch_version;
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
    // Rows left empty for whole lines that are offered and not in the text (a predicted
    // edit, predict.c, which draws them): ghost_rows rows under the line of the offset
    // ghost_offset, or over it with ghost_above. They are above the display row ghost_at,
    // and above its gap and bands.
    u32 ghost_rows, ghost_offset, ghost_at;
    bool ghost_above;
    // A band of one row above the first line of each conflict, for its buttons (conflicts.c),
    // and above each line a language server has code lenses for (lsp_more.c), in the order
    // of the text: the display row it is above, and the conflict's index or BAND_LENS.
    ViewBand *bands;
    u32 band_count, band_cap;
    // The buttons of the bands drawn in the last frame, for clicks; for the text they were
    // drawn for (buf_text_edit_count).
    ViewButton buttons[VIEW_BUTTONS];
    u32 button_count;
    usize button_edits;
    // Where the pointer is, set before each frame: the button under it is drawn lit.
    f32 pointer_x, pointer_y;
    u32 tab_width;
    u32 ec_guide;  // a wrap guide at this column, from an .editorconfig's max_line_length; 0: none
    u32 path_skip; // length of the project's path, left out of excerpt headers
    bool wrap;
    bool focused;
    f32 scrollbar_alpha; // 1 drawn, 0 hidden, between while fading (app_scrollbar_alpha)
    usize git_marks;     // changes marked on the scroll bar's track in the last frame
    int drag; // 0 none, 1 by character, 2 by word, 3 by line, 4 by column, 5 in the minimap
    DisplayPoint col_tail; // where an Alt-drag column selection started
    f32 drag_x, drag_y;
    char composing[256]; // text being composed by an input method
    // Geometry of the last layout, in framebuffer pixels.
    RectF area;
    f32 gutter_w, text_x, cell_w, line_h;
    f32 blame_w; // the part of gutter_w that is the blame column; 0 without one
    // The minimap ("minimap": { "show": "always" }): where it is (no width: there is none) and
    // the height of one of its lines; while it is dragged, where the pointer took it and how
    // far down the text was scrolled then (0 to 1).
    RectF minimap;
    FontSet *minimap_fonts; // what it is written in; a view without them has no minimap
    f32 minimap_line;
    f32 minimap_grab_y;
    f64 minimap_grab_scrolled;
    f32 cursor_x, cursor_y;
    // What modal editing changes in the drawing, set before each frame (modal_editing.c); all
    // zero when it is off.
    struct {
        bool on;
        u8 cursor_shape;          // CursorShape of the mode
        const struct Modal *m;    // where the cursors are drawn (modal_cursor)
        bool relative;            // relative line numbers, whatever "relative_line_numbers" says
        u32 yank_start, yank_end; // the text just yanked, highlighted; empty for none
    } modal;
} EditorView;

// Where the cursor of selection `index` is drawn: its head, or where modal editing says.
u32 eview_cursor(const EditorView *view, u32 index);
// `app`: the project the view is of.
void eview_init(struct App *app, EditorView *view, Editor *ed);
// The runnable row whose ▶ is at x, y in the window, or NULL.
const ViewRun *eview_run_at(const EditorView *view, f32 x, f32 y, f32 scale);
// Whether the ▶ of a code cell is at x, y in the window, and the buffer row of its marker.
bool eview_cell_at(const EditorView *view, f32 x, f32 y, f32 scale, u32 *row);
// The runnable of a buffer row, or NULL.
const ViewRun *eview_run_on_row(EditorView *view, u32 row);
// A runnable of the file at path, its templates filled for that file.
void eview_fill_run(const Runnable *f, const char *path, ViewRun *out);
// Lays out, follows the cursor and advances animations. True while moving.
// The width of a character in the minimap, in pixels.
f32 eview_minimap_cell(f32 scale);
bool eview_update(EditorView *view, f64 dt, FontMetrics metrics, RectF area, f32 scale, u64 now_ns);
void eview_draw(EditorView *view, Renderer *r, FontSet *fonts, f32 scale, u64 now_ns);
void eview_scroll_by(EditorView *view, f64 dx, f64 dy, bool smooth);
f64 eview_max_scroll(EditorView *view);
// Where a display row is, and which one is there, from the top of the text.
f64 eview_row_y(const EditorView *view, u32 row);
// Where the view's ghost rows start, as eview_row_y.
f64 eview_ghost_y(const EditorView *view);
u32 eview_row_at(const EditorView *view, f64 y, bool *in_gap);
// The band of code lenses at a window height: the line of the text it is about. False
// elsewhere.
bool eview_lens_band_at(const EditorView *view, f32 y, u32 *line);
// The middle of the band of code lenses above a line of the text, in the window. False when
// the line has none.
bool eview_lens_band_place(const EditorView *view, u32 line, f32 *x, f32 *y);
// Buffer offset under a point.
u32 eview_hit(EditorView *view, f32 x, f32 y);
void eview_mouse_down(EditorView *view, f32 x, f32 y, u32 clicks, bool extend, bool add);
void eview_mouse_drag(EditorView *view, f32 x, f32 y);
void eview_mouse_up(EditorView *view);

// A one-line text field backed by an Editor (find bar, picker), for a window of this scale.
// Returns where it drew the cursor and where its text ends, x in pixels. A screen reader is
// told of it as a text field labelled with its placeholder.
typedef struct FieldDrawn {
    f32 cursor_x, text_end_x;
} FieldDrawn;
// The same with `inset` pixels at the right end left free of text, for buttons drawn there.
FieldDrawn field_draw_inset(struct App *app, Renderer *r, FontSet *fonts, Editor *ed, RectF box,
                            f32 inset, bool focused, Str placeholder, f32 scale, u64 now_ns);
FieldDrawn field_draw(struct App *app, Renderer *r, FontSet *fonts, Editor *ed, RectF box,
                      bool focused, Str placeholder, f32 scale, u64 now_ns);

// --- frame-time meter ---------------------------------------------------------

#define METER_SAMPLES 120

typedef struct FrameMeter {
    f32 work_ms[METER_SAMPLES]; // time spent producing each frame
    u32 head, count;
    f32 shown_work_ms, shown_fps; // refreshed a few times per second
    u32 frames_since_refresh;
    f64 interval_sum_ms;
    // Since the last usage sample: how many frames, their total and longest time.
    u32 period_frames;
    f32 period_work_ms, period_max_ms;
} FrameMeter;

void meter_push(FrameMeter *m, f32 work_ms, f32 interval_ms);

// What the application itself uses, sampled twice a second: the status bar
// shows the last half minute, the performance panel all of it.
#define USAGE_SAMPLES 60
#define USAGE_HISTORY 240
#define USAGE_PERIOD_S 0.5
// The shares of the processor are taken over this many samples (two seconds), so they read
// steadily.
#define USAGE_PARTS_SPAN 4
typedef struct UsageMeter {
    f32 cpu[USAGE_HISTORY];    // percent of one core; above 100 with several threads busy
    f32 memory[USAGE_HISTORY]; // megabytes
    f32 fps[USAGE_HISTORY];    // frames drawn per second: few when nothing moves
    f32 frame_ms[USAGE_HISTORY], frame_max_ms[USAGE_HISTORY]; // mean and longest frame
    u32 head, count;                                          // ring over USAGE_HISTORY
    u64 last_ns, last_cpu_ns;
    // Who used the processor, while the performance panel is open: a sample of each part's
    // time every period, the shares over the last USAGE_PARTS_SPAN of them.
    u64 draw_cpu_ns; // the main thread's time spent drawing frames
    CpuSample parts[USAGE_PARTS_SPAN + 1];
    u32 parts_head, parts_count;
    CpuShare shares[CPU_PARTS_MAX];
    u32 share_count;
    f32 wye_percent, processes_percent; // over the same span
    // What holds the memory, sampled with the parts (perf_sample_memory).
    u64 last_memory;           // bytes: Wye's footprint at the last sample
    OsChildUsage children[24]; // the programs it started, at the last sample of the parts
    u32 child_count;
    MemoryPart memory_parts[MEMORY_PARTS_MAX + 1];
    u32 memory_count;
    u64 memory_programs; // bytes the programs it started hold
} UsageMeter;
// Takes a sample when half a second has passed; returns whether it did. With pool, it also
// samples who used the processor (usage_sample_parts).
bool usage_sample(UsageMeter *u, FrameMeter *frames, u64 now_ns);
// The processor time of the parts of Wye and of the programs it started, and the shares since
// USAGE_PARTS_SPAN samples ago. Called on the main thread, after usage_sample took a sample.
void usage_sample_parts(UsageMeter *u, ThreadPool *pool, u64 now_ns);
// Forgets the parts: they are sampled again from nothing (when the panel opens).
void usage_parts_reset(UsageMeter *u);
// The i-th of the last n samples (0 the oldest of them); n <= count.
f32 usage_at(const UsageMeter *u, const f32 *series, u32 n, u32 i);
f32 usage_draw(const UsageMeter *u, Renderer *r, FontSet *fonts, f32 right, f32 top, f32 scale);
// Draws the meter with its top-right corner at (right, top).
// Returns its left edge.
f32 meter_draw(const FrameMeter *m, Renderer *r, FontSet *fonts, f32 right, f32 top, f32 scale,
               f32 budget_ms);

// The telemetry panel above the status bar, and what the application measures for it.
#define TEL_VIEW_HITS 96
typedef struct TelViewHit {
    RectF rect;
    u8 kind, group; // TelHit; a series' group
    u32 index;
    char name[TEL_NAME_MAX]; // a series'
} TelViewHit;
// The card that says what a newer Wye brings, above the status bar (update.c).
#define UPDATE_BUTTONS 3
typedef struct UpdateCard {
    bool open;
    RectF rect, buttons[UPDATE_BUTTONS]; // of the last frame; a button not drawn is empty
} UpdateCard;

typedef struct TelemetryView {
    bool open;
    RectF rect;   // of the last frame
    u8 page;      // TelPage
    u8 sel_group; // the series shown in the chart, by name: the list is re-sorted
    char sel_name[TEL_NAME_MAX];
    f32 scroll; // rows of the page's list scrolled past
    f32 row_h;  // of the last frame
    RectF list; // of the last frame
    TelViewHit hits[TEL_VIEW_HITS];
    u32 hit_count;
    // Refreshed at most twice a second, for the status bar: warnings and errors logged since
    // the panel was last open, and the 95th percentile of input to frame.
    u64 seen_uptime, problem_uptime;
    u32 unseen;
    f64 input_p95;
    u64 checked_generation, checked_ns, usage_ns;
    u64 input_ns;          // the first input not yet answered by a frame, from tel_now
    u32 hang_ms;           // as last applied
    TelReport previous[4]; // sessions that did not end cleanly, found at start
    u32 previous_count;
} TelemetryView;

// --- workspace ----------------------------------------------------------------

// One per file, however many tabs show it.
typedef struct MarkRange {
    Anchor start, end;
} MarkRange;

struct OpenDoc {
    struct App *app; // the project it is open in
    Document *doc;
    Syntax *syntax;  // the document's syntax tree, shared by its views
    u64 syntax_seen; // generation of the tree last drawn
    // Absolute; NULL for a file that was never saved. The file Document.path names too, except
    // for a document only shown (binary), which has none. Changed by app_doc_set_path.
    char *path;
    u32 views;           // tabs showing this document
    struct HexView *hex; // a hex tab's bytes and file (hex_view.c); its document is virtual
    bool conflict;       // changed on disk while it had unsaved changes
    bool missing;        // deleted on disk
    // Shown, never read as text (preview_is_binary when it opened): the document is empty.
    bool binary;

    bool language_chosen;     // by the person, not by the name of the file
    const Language *language; // then this one; NULL for plain text
    // For a file whose name names no language: the one its text names ("#!/bin/sh", a mode
    // line), as of the text whose edit count gave detected_key (0: never looked at).
    const Language *detected;
    u64 detected_key;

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
    u32 refs;         // such documents showing parts of this one
    bool light;       // loaded for that only: no syntax tree, no language server
    bool want_syntax; // a part of it is on screen
    // Read on the thread pool (large_files.c): its tab shows how far it got, and the text is
    // read-only until it is in. NULL once loaded.
    DocLoad *load;
    u8 large; // LargeFileFlags: what is off for a file this large
    struct GitDoc *git;
    struct LspMore *more; // highlights, lenses, links and folds from its server (lsp_more.c)
    // The conflicts of a merge in the text, for the text of conflict_edits (conflicts.c).
    ConflictRegions conflicts;
    usize conflict_edits;
    struct Review *review; // this is the tab of a review (review.c)
    // This is the tab of a comparison, or its split's left column (compare.c).
    struct Compare *compare;
    // Where an agent last was in this text (agent.c): the lines from agent_from to agent_to,
    // which it read (agent_read) or wrote, tinted for agent_fade_ns from agent_ns on. What it
    // wrote through Wye is also marked in the gutter (agent_bar) until the change is accepted
    // or rejected. agent_mark_of says what is drawn.
    bool agent_mark, agent_read, agent_bar;
    Anchor agent_from, agent_to;
    u64 agent_ns, agent_fade_ns;
    // The symbols of the outline query, for the syntax generation outline_gen (outline.c).
    Outline outline;
    Arena *outline_arena;
    u64 outline_gen;
    // Wye's own Python inspections, for the text they were found in (refactor.c).
    struct Inspections *inspections;
    // The code cells of the cells query, for the syntax generation cells_gen (outline.c).
    CodeCells cells;
    Arena *cells_arena;
    u64 cells_gen;
    // autosave.c: the text edits seen, and when the file is due to be saved after them.
    usize autosave_edits;
    u64 autosave_due_ns;
    // hot_exit.c: the text kept on disk while this has unsaved changes. hot_exit_id numbers
    // an untitled tab's (0: none yet). hot_exit_kept: the file is there, with the text of
    // hot_exit_edits edits, the language hot_exit_language and the encoding
    // hot_exit_encoding, with a byte order mark or not. hot_exit_due_ns: when it is
    // written again; hot_exit_job: the write under way on the thread pool (0: none).
    u32 hot_exit_id;
    bool hot_exit_kept, hot_exit_failed; // failed: it could not be written, and is not counted
    usize hot_exit_edits;
    const Language *hot_exit_language;
    Encoding hot_exit_encoding;
    bool hot_exit_bom;
    u64 hot_exit_due_ns, hot_exit_job;
    // The rules of the .editorconfig files above the file (editorconfig_rules), and what they
    // were read for: 0 when not yet.
    EditorConfig ec;
    u64 ec_key;
};

typedef enum TabKind {
    TAB_TEXT,
    TAB_MARKDOWN, // the document as it reads
    TAB_IMAGE,
    TAB_TERMINAL,    // only in the dock
    TAB_GRID,        // a table or a query result (grid.c)
    TAB_CONTAINERS,  // the containers of the machine as a graph (containers.c), one per window
    TAB_CONTAINER,   // one container's detail, in the dock (container_detail.c)
    TAB_STATS,       // what the files of a folder are made of (stats_view.c), one per window
    TAB_NOTEBOOK,    // a Jupyter notebook as its cells (notebook.c); TAB_TEXT shows its JSON
    TAB_SETTINGS,    // every setting with a control (settings_view.c), one per project
    TAB_KUBE,        // a Kubernetes cluster as a graph, read only (kube.c), one per project
    TAB_KUBE_OBJECT, // the selected Kubernetes object's detail, in the dock (kube.c)
    TAB_HEX,         // a file's bytes, edited one at a time (hex_view.c)
    TAB_BROWSER,     // the page an agent thread's browser is on (agent_browser.c), one per window
} TabKind;

typedef struct TermView TermView;

typedef struct MarkdownView MarkdownView;

typedef struct Grid Grid;
typedef struct NotebookView NotebookView;

// The engines the containers' graph is drawn for, each in a tab of its own (containers.c).
typedef enum ContainerEngine {
    CONTAINER_DOCKER,
    CONTAINER_PODMAN,
    CONTAINER_ENGINES
} ContainerEngine;

typedef struct ContainerDetail ContainerDetail;

typedef struct MergeView MergeView;

typedef struct Pcb Pcb;
typedef struct MeshTab MeshTab;

typedef struct Tab {
    TabKind kind;
    MarkdownView *md;
    Pcb *pcb;      // the circuit board this tab draws (pcb_view.c)
    MeshTab *mesh; // the 3D model this tab draws (mesh_view.c)
    TermView *term;
    Grid *grid;
    NotebookView *notebook;
    ContainerDetail *cdetail; // TAB_CONTAINER
    // Images: zoom 0 fits the picture to the pane. TAB_CONTAINERS: the graph's zoom, and where
    // its origin is from the pane's corner, in pixels.
    f32 zoom, pan_x, pan_y;
    bool panning;
    OpenDoc *od;
    Editor *ed;
    EditorView view;
    // Inlay hints: the rows they were asked for, and when to ask again.
    u32 hint_first, hint_last;
    usize hint_edits;
    u64 hint_request, hint_due_ns;
    OpenDoc *indent_from; // excerpts: the file whose indentation applies
    // Where to go once a file still loading is in (large_files.c): a line from 1, or a byte
    // offset and a scroll in points (a restored session); 0 for neither.
    u32 load_line, load_offset;
    f64 load_scroll;
    bool pinned; // kept at the left, not closed by Close Others and Close All
    // A preview ("preview_tabs"): opened by one click in the file tree, its name in italics,
    // and replaced by the next file opened that way until it is edited, clicked twice or pinned.
    bool preview;
    struct MergeView *merge; // the two sides of a file in conflict, beside it; NULL for none
    u64 used;                // App.tab_use_count when it was last the active tab
    struct Modal *modal;     // modal editing's interpreter of `ed`, once met (modal_editing.c)
    u64 yank_serial, yank_until_ns; // the yank highlighted, and until when
} Tab;

typedef Array(Tab *) Tabs;

// An action, or a file to open (`open`), that modal editing asked for.
typedef struct ModalRequest {
    bool open;
    char text[256];
} ModalRequest;
typedef Array(RectF) Rects;

// A part of the breadcrumbs under a tab bar: the file, or a symbol around the cursor.
typedef struct Crumb {
    RectF rect;
    i64 offset; // where the symbol starts; -1 for the file
} Crumb;
typedef Array(Crumb) Crumbs;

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
    RectF new_button;     // the dock's: a new terminal; empty elsewhere
    // An editor pane's: back and forward at the left of the bar, new file and split at its
    // right ("tab_bar" in the settings); empty when they are off, and in the dock.
    RectF bar_button[TAB_BAR_BUTTONS];
    Rects tab_rects;
    // A pane with no tab: the rows that start something, and the actions they run; a row of a
    // recent project holds its folder (an entry of App.recent) and opens it.
    RectF hints[12];
    const char *hint_actions[12];
    bool hint_project[12];
    u32 hint_count;
    RectF crumbs;       // the breadcrumbs, under the tab bar; empty when there are none
    Crumbs crumb_items; // of the last frame
};

typedef enum Focus {
    FOCUS_EDITOR,
    FOCUS_FIND,
    FOCUS_REPLACE,
    FOCUS_PICKER,
    FOCUS_TREE,
    FOCUS_PROJECT_FIND,
    FOCUS_GIT,    // the list of changed files
    FOCUS_COMMIT, // the message
    // The side panels of the later features. Each keeps track by itself of which
    // of its parts has the keyboard.
    FOCUS_DEBUG,
    FOCUS_COLLAB,
    FOCUS_AGENT,
    FOCUS_EXTENSIONS,
    FOCUS_OUTLINE,
    FOCUS_DATABASE,
    FOCUS_REVIEW,  // the review's list of files, its filter, or a comment being written
    FOCUS_COMPARE, // the left (old) column of a split comparison
} Focus;

// What the sidebar shows.
typedef enum SidePanel {
    SIDE_FILES,
    SIDE_GIT,
    SIDE_DEBUG,
    SIDE_COLLAB,
    SIDE_AGENT,
    SIDE_EXTENSIONS,
    SIDE_OUTLINE,
    SIDE_DATABASE,
    SIDE_COUNT
} SidePanel;

// A side of the window that holds side panels ("panel_positions" in the
// settings): it shows one of them at a time, with tabs for the others.
// app->win->docks is indexed by DockSide - 1.
#define SIDE_DOCKS 4
typedef struct SideDock {
    bool visible;
    SidePanel side; // what it shows
    f32 size;       // pixels: the width at the left and the right, the height above and below
    RectF rect;     // of the last layout; empty when hidden
    RectF tabs[SIDE_COUNT];
    SidePanel tab_panel[SIDE_COUNT]; // where each tab of the header leads
    u32 tab_count;
    int tab_hovered; // the icon of its header under the pointer; -1 (or 0) for none
} SideDock;

typedef struct FindBar {
    bool open;
    Buffer *query_buf, *replace_buf;
    Editor *query, *replace;
    u32 flags;
    usize seen_query_edits;
    u32 origin; // where the cursor was when the search began
    const char *error;
    bool agent;      // it searches the agent's conversation, not the active tab
    RectF rect;      // the bar as drawn last; empty while it is closed
    RectF field[2];  // its fields: what to find, what to put there
    RectF option[3]; // its buttons: case, whole words, regular expression
} FindBar;

typedef struct ProjectSearch ProjectSearch;

// The fields at the top of the project search: what, with what, and where.
typedef struct ProjectFind {
    Buffer *buf[3];
    Editor *field[3];
    RectF rect[3];
    RectF option[3]; // the buttons: case, whole words, regular expression
    bool show[3];    // the rows in view: the replacement and the files come and go
    RectF toggle[2]; // the buttons that show them
    RectF replace_all;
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
// A change since the last commit on an editor's scroll bar: where it starts and how tall it
// is, as fractions of the track.
typedef struct GitScrollMark {
    GitMarkKind kind;
    bool staged;
    f32 top, height;
} GitScrollMark;

// A diagnostic or a match of the find bar on an editor's scroll bar: where it is, as a
// fraction of the track. kind: an LspSeverity, or 0 for a match.
#define SCROLL_MARK_UNCOVERED 5 // a line the tests did not run (coverage.c)
typedef struct ScrollMark {
    u8 kind; // 0 a match of the find bar, 1..4 a diagnostic's LspSeverity, or the above
    f32 top;
} ScrollMark;

typedef struct ModelCall ModelCall; // ai/provider.h

typedef struct Git {
    bool checked, repo, refreshing, refresh_again, busy, closing;
    // A fetch, pull or push under way in the background, and the last one that failed: its
    // name and command, to run it again in a terminal.
    bool remote_busy;
    char remote_label[16], remote_command[96];
    bool blame_gutter; // the blame column: "git.blame_gutter", until Show Blame Column flips it
    bool bases_stale;  // the commit or the index is not the one the documents were compared with
    int wanted; // GIT_STAGE_HUNK, _UNSTAGE_HUNK or _STAGE_LINES, as soon as what we know is current
    char git_dir[4096]; // HEAD and index are in it
    i64 stamp;          // of those two files
    bool blame_anew;
    // The line the inline blame last rested on, and since when (blame_tick).
    struct Tab *blame_tab;
    u32 blame_row;
    usize blame_edits;
    u64 blame_since;
    u64 next_stamp_ns;
    u64 refresh_due_ns, generation;
    char top[4096]; // the repository's folder
    // Why git is not run here: a command the repository's configuration names, in a folder
    // that is not trusted. Empty when it is run.
    char refused[400];
    bool trust_asked; // the question about it was put, once
    // The folder of the project git is asked about: the project's own, or one added to it,
    // that of the file tree's selection or of the file in front, whichever moved last. Empty
    // for the project's own.
    char root[4096];
    u64 seen_tree, seen_doc; // hashes of what was followed last: a change is followed once
    Arena *arena;
    GitStatus status;
    char restore[4096]; // file being asked about
    // The panel.
    u32 selected;
    f64 scroll;
    f32 row_h;
    RectF list, box, button;
    RectF generate;          // "Write Message", in the box's corner; empty when it is not offered
    bool message_asking;     // the staged changes are being read for the model
    ModelCall *message_call; // the model is writing the message
    Buffer *message_buf;
    Editor *message;
    EditorView message_view;
    u32 stash_mode; // GIT_STASH_POP, _APPLY or _DROP: what the list of stashes is for
    u32 stash_chosen;
    // The log: its read-only tab, and the commit of each of its lines.
    OpenDoc *log_doc;
    Arena *log_arena;
    Str *log_hashes;
    u32 log_count;
    char log_filter[200]; // what the log was searched for; empty for all of it
    // The interactive rebase being prepared: its read-only tab, the list as git wrote it
    // (the entries point into rebase_text), what it rebases onto, and where HEAD was.
    OpenDoc *rebase_doc;
    Arena *rebase_arena;
    Str rebase_text;
    RebaseTodo rebase_todo;
    char rebase_onto[80]; // "HASH^", or "--root" for a list that starts at the first commit
    char rebase_head[80];
    bool onto_rebase; // the list of branches is for a rebase, not a merge
} Git;

typedef enum PickerKind {
    PICK_COMMANDS,        // the command palette
    PICK_FILES,           // the fuzzy file finder
    PICK_CHOICE,          // a question with fixed answers
    PICK_SYMBOLS,         // the outline of the current file
    PICK_INPUT,           // free text (a line number, a file name)
    PICK_LIST,            // a prepared list that typing filters
    PICK_PROJECT_SYMBOLS, // asked of the language server as one types
    PICK_THREAD_SEARCH,   // the messages of the agent's threads, searched as one types
    PICK_SECRET,          // a password: typed into `secret`, drawn as dots, wiped once used
} PickerKind;

typedef struct PickItem {
    char label[320];
    char detail[64];
    char sub[200]; // a second, dimmer line under the label, in a picker with two_lines
    u8 icon;       // a UiIcon + 1 before the label; 0 for none
    u8 group;      // the group of rows it is in, an index + 1 into the picker's `groups`; 0: none
    bool buttons;  // the picker's buttons of a row (`alt_label`, `remove`) are for this one
    i32 score;
    u32 ref; // what the item stands for: action index, entry index, choice number
} PickItem;

typedef enum AboutButton { ABOUT_OK, ABOUT_COPY, ABOUT_CLEAN_UP, ABOUT_BUTTONS } AboutButton;

typedef struct App App;
typedef struct AppWindow AppWindow;
typedef struct Wye Wye;
typedef struct FontGroup FontGroup; // main.c: font sets shared by windows of one density
typedef void (*PickAccept)(App *app, const PickItem *item, Str text);

// The color picker's part of the picker (color_picker.c): the field holds the color as text,
// and the body below it shows the same color as a square, a bar of hues and one of opacity.
typedef struct PickerColor {
    bool on;
    CssColor value, original; // in the notation it is written in
    f32 h, s, v;              // what the square and the bar show, kept for greys and black
    u8 held;                  // the part the mouse holds
    char written[64];         // the field's text when it was last written or read
    OpenDoc *od;              // where the color goes: between two anchors of its text
    Anchor start, end;
    RectF body, square, hue, alpha;
} PickerColor;

// The most rows a picker shows at once; rows of two lines are two thirds as many.
#define PICKER_ROWS 12

// A button under a picker's list: its label and the action it runs once the picker is closed.
typedef struct PickerFooter {
    const char *label, *action;
} PickerFooter;

typedef struct ThreadMatch {
    char id[40];
    u32 note;
} ThreadMatch;

typedef struct Picker {
    bool open;
    PickerKind kind;
    char title[160];
    Buffer *buf;
    Editor *query;
    usize seen_edits;
    Array(PickItem) items;
    Array(PickItem) all; // PICK_LIST: what `items` is filtered from
    // PICK_THREAD_SEARCH: windows share threads but each has its own search.
    struct ThreadIndex *thread_index;
    Array(ThreadMatch) thread_matches; // the choice survives picker_close until accepted
    u32 selected, first_visible;
    u32 preselect; // PICK_LIST: the item selected while nothing is typed
    PickAccept accept;
    bool free_text; // a list where what is typed can be an answer too
    // PICK_SECRET: what is typed goes here and nowhere else (not into a Buffer, whose history
    // would keep it); the answer gets it, and it is wiped as soon as the answer returns.
    char secret[256];
    u32 secret_len;
    Focus return_focus;
    // Optional parts, cleared by picker_open: rows of two lines, tabs above the field (whose
    // placeholder the title then is), a header above the list, what Enter does to free text
    // when nothing matches ("Create branch"), and a rect to hang under rather than float in
    // the middle of the window.
    bool two_lines;
    bool match_detail; // a list whose rows are found by their detail too: the keys of a binding
    const char *tabs[4];
    u32 tab_count, tab;
    void (*on_tab)(App *app, u32 tab); // called when another tab is chosen
    char header[64];
    char create_hint[64];
    RectF anchor;
    // More optional parts, cleared by picker_open. The titles of groups of rows: a title is
    // drawn above the first row of its group while nothing is typed, when the list is in the
    // order it was given. Buttons under the list. On the row under the pointer, or else the
    // selected one, of an item that has `buttons`: one that says what Enter with Cmd does (a
    // click on it sets `alt` and accepts), and a cross that calls `remove`, which takes the
    // item out of `all`.
    const char *groups[3];
    PickerFooter footer[3];
    u32 footer_count;
    const char *alt_label;
    bool alt;
    void (*remove)(App *app, const PickItem *item);
    RectF rect, list, tab_rects[4];
    // As drawn in the last frame: the rows, the first of which is item first_visible; the
    // footer's buttons; the buttons of a row and the item they are on.
    RectF rows[PICKER_ROWS];
    u32 row_count;
    RectF footer_rects[3], alt_rect, remove_rect;
    u32 button_item;
    f32 row_h;
    FieldDrawn field; // of the last frame
    RectF none_row;   // the row that says nothing matches, in the last frame; empty for none
    PickerColor color;
} Picker;

// A panel's scrolling area as drawn in a frame (scrollbar_draw).
typedef struct ScrollArea {
    const void *what;
    RectF area;
    f64 y, x;            // where it is scrolled to
    bool down, sideways; // it can scroll that way
} ScrollArea;

typedef struct FileTree {
    Map expanded;  // hash of a folder's path -> 1
    U32Array rows; // visible entries, as indices into the project snapshot
    // For each row: the first folder of the chain it shows ("a / b / c" when a holds only b
    // and b only c; the row's entry is the last, c, which every command acts on), and the
    // level it is drawn at, which is less than its entry's depth below such a chain.
    U32Array row_first, row_depth;
    u64 rows_stamp; // what the rows were computed from
    u64 revision;   // bumped when folders are opened or closed
    u32 selected;   // index into rows
    bool at_root;   // commands apply to the project folder, not to the selection
    // Entries chosen together, with Cmd and Shift clicks or Shift and the arrows, as paths of
    // the project (malloc'd). Empty when the selection is the row `selected` alone. Paths
    // rather than rows, so that they survive folders being opened and closed.
    Array(char *) marked;
    u32 anchor; // the row a Shift click or Shift and an arrow extends the selection from
    f64 scroll;
    f64 target;             // where a wheel notch is taking `scroll`, which glides there
    f64 scroll_x, target_x; // sideways, for names wider than the panel
    // The width of the widest row, kept until the rows or their font change.
    f32 content_w;
    u64 content_key;
    // The row last scrolled into view: the view follows the selection when it moves, and is
    // otherwise left where the wheel or the trackpad put it.
    u32 followed;
    RectF rect;
    f32 row_h;
} FileTree;

// The sizes the file tree shows beside its entries ("file_tree": { "sizes": true }). Folders
// are weighed by a walk on the thread pool, after every scan of the project; files are asked
// their length when a row first shows them.
typedef struct TreeSizes {
    DiskUsage *usage; // the last walk that finished; NULL before the first
    bool scanning, wanted;
    bool announce;      // the next walk to finish says what the project weighs
    atomic_bool cancel; // stops a walk nobody waits for any more
    Map files;          // hash of a file's project path -> its length, for this `usage`
} TreeSizes;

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
    int density; // pixels per point: an SVG is drawn at twice its size
    u64 bytes;
    u32 texture;
    i64 mtime_ns;
    u64 used_ns;
    // Drawn from the text of an open document rather than from the file: an SVG being edited.
    bool from_text;
    bool busy;  // a decode is running; the next one waits for it
    bool stale; // the latest text did not draw: the picture is of an earlier one
    u64 text_version;
} Image;

#define STATUS_ITEMS 24
// The actions of an editor pane's tab bar buttons, in the order of Pane.bar_button.
extern const char *const k_tab_bar_actions[TAB_BAR_BUTTONS];

// The header of a file in a tab of excerpts (search results, references, problems): the row
// it was drawn on, its Open button, and where it is in the text of the tab.
#define MULTI_HEADS 96
typedef struct MultiHead {
    const EditorView *view;
    RectF row, open;
    u32 offset;
} MultiHead;
#define HINT_SPOTS 96
typedef struct HintSpot {
    RectF rect;
    char action[64];
} HintSpot;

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

// Where a binding comes from, in the order bindings are looked up.
typedef enum BindingSource {
    BINDING_USER,      // keymap.json
    BINDING_BASE,      // the keymap of another editor, "base_keymap"
    BINDING_DEFAULT,   // Wye's own
    BINDING_EXTENSION, // asked for by an extension
} BindingSource;

// One key press, or a sequence of up to KEY_SEQUENCE_MAX ("cmd-k cmd-s"): its presses in
// order.
typedef struct Binding {
    KeyPress press[KEY_SEQUENCE_MAX];
    u32 count;
    char context[16];
    char action[48];
    char keys[40];
    BindingSource source;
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
    // The list on its way: `request` and `more_requests` are the ids of the requests still
    // unanswered, one per server of the file that completes (`request` is 0 once all have
    // answered), `waiting` how many, `parts` how many answers the list on screen is made of.
    u64 request, resolve_request;
    u64 more_requests[LSP_ASK_MAX - 1];
    u32 waiting, parts;
    // `arena` holds the items and `reply_arena` the first answer; `more` what the answers of
    // the other servers added.
    Arena *arena, *reply_arena;
    Arena *more[2 * (LSP_ASK_MAX - 1)];
    u32 more_count;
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
    // Hover: the requests to the file's other servers, and how many answers are still to
    // come.
    u64 more_requests[LSP_ASK_MAX - 1];
    u32 waiting;
    char *text;
    u32 strong_start, strong_end; // part drawn in the accent color
    bool markdown;                // what follows that part is Markdown
    RectF box;                    // where it was drawn; empty while it is not
    f32 word_y, word_h;           // the row of the word it is about
    f64 scroll, max_scroll;       // pixels; text longer than the box scrolls
    Anchor at;
    u32 start, end; // hover: the word it is about
    u64 seen_revision;
    bool by_mouse;
    bool debug; // hover: the value comes from the debugger, not from a language server
} Popup;

// A link drawn in a hover or in completion documentation: where it is, its text and target.
typedef struct DocLink {
    RectF rect;
    char text[200];
    char href[1024];
} DocLink;

// The colors of a code block in documentation, kept while the same code is shown.
typedef struct DocCodeStyles {
    u64 key; // of its language and text
    u8 *styles;
} DocCodeStyles;

// A code action a server offered, and that server's document of the file.
typedef struct CodeAction {
    const JsonValue *action;
    struct LspDoc *doc;
    u32 server; // the server's place among the file's (0 its own)
} CodeAction;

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
    // What the servers asked about the hover's place said so far, one under the other.
    char *hover_said;
    bool hover_said_markdown;
    u32 debug_hovers_asked, debug_hovers_answered; // the debugger answers in order
    f32 mouse_x, mouse_y;
    u64 symbols_request;            // the last workspace/symbol request, cancelled by the next
    LspDoc *symbols_doc;            // and the document it was asked through
    const LspManager *folders_told; // the servers that know the project's folders,
    u64 folders_hash;               // and which folders those were
    u64 mouse_ns;                   // when the pointer last moved; 0 once it has been dealt with
    Array(Place) places;            // behind the open list
    Array(Place) back, forward;
    // Code actions, gathered from every server of the file before they are listed: the
    // replies' arenas, each action with the server's document it goes back to, how many
    // replies are still to come for the round (the tag of its requests, shifted by 8).
    Array(DocLink) links;             // in the documentation drawn this frame
    Array(DocLink) link_choices;      // those Go > Open Link listed
    Array(DocCodeStyles) code_styles; // of its code blocks, the latest last
    u32 code_colored;                 // runs of code drawn in a color of syntax, this frame
    Array(Arena *) actions_arenas;
    Array(CodeAction) actions;
    u32 actions_waiting;
    u64 actions_round;
    Tab *actions_tab;
    OpenDoc *actions_od;
    usize actions_edits;
    Array(EditGroup) groups;
    bool trust_asked;      // once per project and run
    UserSnippets snippets; // the person's and the project's, read again when they change
    // The Problems tab, made again when the diagnostics it lists change: its document, and a
    // hash of the files, severities and messages it was made of.
    OpenDoc *problems_od;
    u64 problems_hash;
    bool problems_warnings; // "diagnostics.include_warnings" when it was made
} Assist;

typedef struct Options {
    const char *path, *screenshot, *script, *host, *join;
    const char *diff_old, *diff_new; // --diff OLD NEW: a comparison of two files
    f32 size_pt;                     // 0: from settings
    f64 bench_seconds;
    u32 start_line;
    bool continuous, no_vsync, wrap, demo_peer, no_session, hidden, bench_type, bench_lsp, no_lsp;
    bool bench_record;     // --bench-record: the window is recorded while the benchmark runs
    bool bench_containers; // --bench draws the container graph of a generated scene
    u32 bench_windows;     // --bench-windows N: what N more windows on the project cost
    bool new_window;       // --new-window: the path opens in a window of its own
    bool new_process;      // --new-process: never hand the path to a Wye that is running
    bool wait;             // -w, --wait: the command ends once what it opened is closed
    const char *test;      // --test FILE: an application test, with a controlled clock
    bool watch;            // with --test: the real file watchers run (its header says "watcher")
} Options;

// a11y.c: a text node of the tree, and the editor it was made from.
typedef struct A11yEditorRef {
    u64 id;
    Editor *ed;
} A11yEditorRef;

// What belongs to one window: what draws it, its panes, tabs and docks, what has the
// keyboard, its pickers, bars and popups, and where its parts were drawn last. A project
// (App) is shown by one window or more; App.win is the one being handled or drawn.
struct AppWindow {
    App *app;     // the project it shows
    u32 id;       // in Wye.set, which knows the windows in the order they were opened
    bool closing; // to be closed at the end of this turn of the loop (close-window)
    Window *window;
    Renderer *renderer;
    // The sets below are those of this group, which other windows may draw with too.
    FontGroup *font_group;
    FontSet *fonts;         // the text's
    FontSet *minimap_fonts; // the text's, in the size of the minimap's cells
    FontSet *ui_fonts;      // lists, tabs, bars and menus; the same set unless the settings differ
    // Parts of the window with a font of their own in the settings; otherwise the same set
    // as ui_fonts (term_fonts: as fonts).
    FontSet *tab_fonts, *tree_fonts, *status_fonts, *term_fonts;
    UiLayout layout;
    // The presses of a sequence of keys made so far, waiting for the next (count 0 when
    // none). The text of a key the sequence took is not typed: eat_text drops the text event
    // that follows it.
    struct {
        KeyPress press[KEY_SEQUENCE_MAX];
        u32 count;
        char keys[40];
        bool eat_text;
    } chord;
    // keymap_edit.c: the keys being pressed for an action, to be written as its binding in a
    // context; `replaces` is the binding they take the place of, "" for none.
    struct KeyRecord {
        bool on;
        char action[48], context[16], replaces[40];
        BindingSource replaces_source;
        KeyPress press[KEY_SEQUENCE_MAX];
        u32 count;
    } key_record;
    u32 key_down_mods; // the modifiers of the key press being dispatched, 0 outside one
    u8 test_window_focus;
    // tab_switcher.c: the tabs listed, in the order last used; `held` while it was opened with
    // Ctrl down and Ctrl was not let go yet.
    struct {
        bool open, held;
        Array(Tab *) tabs;
    } switcher;
    Tab *tab_use_last;
    Pane *root_pane, *active_pane;
    Pane *last_pane; // the editor pane used last, while the dock has the focus
    Pane *dock;      // terminals; outside the tree of panes
    bool dock_visible;
    f32 dock_h; // pixels: its height below or above the editors, its width beside them
    Focus focus;
    FindBar find;
    Picker picker;
    FileTree tree;
    struct {
        const void *what; // the Tab, or panel, whose scroll bars show (app_scrollbar_alpha)
        u64 at_ns;        // when it last scrolled, or the pointer left its scroll bar
        bool hover;       // the pointer is over the edge its scroll bar is drawn on
        // What scrollbar_draw drew this frame and the last: a change of position between
        // the two shows the bars, and the pointer over an edge finds its owner here.
        ScrollArea seen[16], last[16];
        u32 seen_count, last_count;
    } bars;
    // The button of a conflict's band under the pointer, as last seen; empty for none.
    RectF conflict_hot;
    // The same for the buttons of a change opened in place.
    RectF peek_hot;
    ContextMenu ctx;
    bool about_open;
    int about_button;                   // an AboutButton
    RectF about_buttons[ABOUT_BUTTONS]; // where they were drawn
    struct {
        bool on;
        bool reveal;            // the hidden status bar is shown under the pointer
        bool docks[SIDE_DOCKS]; // which docks were visible when it began
        bool terminal;          // and whether the terminals were
        bool made_full_screen;  // it made the window full screen, and undoes that
    } zen;                      // zen.c
    // A pane zoomed takes the room of every pane and dock, as long as it is the active pane and
    // no dock is shown or hidden: panels_layout ends it otherwise.
    struct {
        Pane *pane;             // NULL when none is
        bool docks[SIDE_DOCKS]; // which docks were visible when it began
        bool terminal;          // and whether the terminals were
    } zoom;
    // What a question this window asks is about, kept until it is answered: its list of
    // choices only says which was taken.
    struct {
        char thread[40];          // agent.c: the thread "Delete" was asked about
        char compare_first[4096]; // compare.c: the old side, while the new one is asked for
        // console.c: the console a source is chosen for (0: the active tab), and what runs
        // once it is: as run_in's `explain`.
        u64 console;
        bool console_run;
        int console_explain;
        struct {
            char project[128];
            char verb[96];
            char service[128];
            char dir[1024];
        } compose;          // containers.c: the Compose command waiting for the folder's trust
        char container[80]; // containers.c: the container "Remove" was asked about
        char source[64];    // database.c: the data source whose password is asked for
        char path[4096];    // files.c: the folder a new entry goes in, or what is renamed
        bool folder;
        OpenDoc *lens_od; // lsp_more.c: the document whose code lenses are listed
        char rename_word[256];
        char hierarchy_name[160];
        struct {
            OpenDoc *od;
            u32 start, end;
            usize edits; // of the text the word was found in
            char word[128];
        } spell;        // spell.c: the misspelled word the suggestions are for
        Tab *close_tab; // workspace.c: the tab with unsaved changes being closed
        // workspace.c, hex_view.c: the document a question about saving it is about (NULL once
        // answered, or when the document is let go), the file it names, and that file as it
        // was when asked.
        OpenDoc *save_od;
        char save_path[4096];
        FileInfo save_seen;
        char switch_to[4096]; // workspace.c: the folder to open once the unsaved files are dealt
                              // with
        bool recent_in_new_window; // files.c: the list of recent folders opens in a new window
        // files.c: the recent folders the list of projects shows, as paths (malloc'd), which
        // a row's PickItem.ref numbers.
        Array(char *) projects;
    } asked;
    struct {
        bool on;
        // The buttons that have an action, as drawn this frame; their keys are shown over them.
        HintSpot spots[HINT_SPOTS];
        u32 count;
        char shown[1024]; // "action keys" of each badge drawn last frame, for the tests
    } hints;              // hints.c
    RectF perf_rect;      // of the last frame
    // a11y.c: what a screen reader is told. `tree` is made while a frame is drawn, when `on`;
    // `last` is the frame before's, which the platform layer reads between frames.
    struct {
        bool on;       // this frame makes a tree
        bool keyboard; // the person moved between controls: made even with no screen reader
        bool building; // between a11y_frame_begin and a11y_frame_end
        A11yTree *tree, *last;
        u64 control;      // the control the keyboard is on (focus-next-control); 0 for none
        i32 pending;      // a move between controls asked for before there was a tree
        u64 pending_into; // a region to put the keyboard on the first control of, at frame end
        bool tab_focus;   // Tab moves the focus ("tab_moves_focus", or toggled)
        bool tab_focus_from_settings; // as the settings said when tab_focus was last set
        // The editors drawn this frame and their nodes, for what a screen reader asks of them.
        A11yEditorRef texts[16];
        u32 text_count;
        // Announcements made, the newest last, for the tests and Accessibility Help.
        char said[16][200];
        u32 said_count;
        // The sounds played for the lines reached (A11ySound), the newest last, for the tests.
        u8 sounds[16];
        u32 sound_count;
        // What the watchers of a11y_frame_end said last, one per kind, so that it is said once;
        // the status bar's message by when it was set.
        char seen[8][200];
        u64 status_seen;
    } a11y;

    SideDock docks[SIDE_DOCKS];
    RectF panes_rect, status_rect;
    RectF title_rect;   // the band under the window's buttons; empty when the system draws it
    RectF title_branch; // the branch in it, which opens the branch picker; empty when not drawn
    // The project's name in it, which opens the list of projects, and whether the pointer was
    // on it when it last moved.
    RectF title_project;
    bool title_project_hot;
    f32 title_inset;                       // pixels from its left edge that the buttons take
    StatusItem status_items[STATUS_ITEMS]; // of the last frame
    // The file headers of the tabs of excerpts drawn in the last frame, for clicks.
    MultiHead multi_heads[MULTI_HEADS];
    u32 multi_head_count;
    u32 status_count;
    bool status_hover;
    // A trackpad gesture keeps to the axis it began on: 1 vertical, 2
    // horizontal, 0 free. scroll_ns is when its last event arrived. Until
    // scroll_begun the axis follows the distance covered so far, in scroll_sum.
    u8 scroll_axis;
    bool scroll_begun;
    f32 scroll_sum_x, scroll_sum_y;
    u64 scroll_ns;
    u32 tree_press; // row + 1 of the file the button went down on in the tree; 0 for none
    Pane *drag_divider;
    u8 drag_side; // the DockSide whose edge is being dragged; 0 for none
    bool drag_dock;
    Tab *drag_tab; // the tab whose view is being dragged in
    // A tab being dragged by its title, to another place, another pane or a pane's edge.
    struct {
        Tab *tab; // NULL when none
        Pane *from;
        f32 x0, y0;  // where the button went down
        bool moving; // the pointer has gone far enough to be a drag
        f32 x, y;    // where it is now
    } tab_drag;
    struct OutlinePanel {
        char filter[64];
        u32 selected; // index into rows
        f64 scroll;
        RectF list;
        f32 row_h;
        Array(u32) rows;    // indices into the outline, as listed
        const OpenDoc *doc; // the document listed last
        u32 cursor_seen;    // the cursor offset followed last
    } outline_panel;

    char status[256];
    u64 status_until_ns;
    u32 status_serial;  // counts the messages set, so that the same words twice are two
    u8 status_category; // AnnounceCategory: what turns off announcing it
    f32 scale;
    int fb_w, fb_h;
};

struct App {
    // The window being handled or drawn: the one an event is for, the one a frame is
    // made for, and otherwise the one of this project the person used last. Never NULL
    // while the project is open.
    AppWindow *win;
    Array(AppWindow *) windows;
    // The window the parts of the project that are drawn (its panels, its popups) were laid
    // out for last: they keep one geometry, which is this window's. An event for another
    // window lays that one out first (app_set_window).
    AppWindow *laid_out;
    Wye *wye;
    bool start_empty;            // opened with no folder (New Window): nothing to scan
    char compare_selected[4096]; // compare.c: the file "Select for Compare" chose
    char default_branch[200];    // review.c: the repository's, once git has said
    struct Refactor *refactor;   // refactor.c: what a refactoring asked so far, and its change
    Str user_sources_text;       // database.c: "data_sources" of the settings, as JSON; malloc'd
    // large_files.c: the document whose text has just come in, while its tabs are told.
    OpenDoc *loaded_doc;
    bool closing;       // the project is to be closed, at the end of this turn of the loop
    bool animating;     // something of the last frame was still moving
    u64 frame_clock_ns; // a test's controlled clock at the last frame
    Options opt;
    ThreadPool *pool;

    Settings settings;
    LanguageRegistry *languages;
    Array(Binding) keymap;
    i64 settings_mtime, keymap_mtime, theme_mtime;
    // A theme and an icon theme drawn instead of the ones the settings name, while a list of
    // themes is open with one of them selected (settings_view.c); empty for none. They are no
    // part of the settings, so that reading settings.json again leaves nothing of them behind.
    char theme_preview[64], icon_theme_preview[64];
    // autosave.c: the document of the tab that was active, and whether the window had the
    // focus, at the last look; a test or a script sets the window's focus (1: has it, 2: lost
    // it, 0: as the window says).
    struct {
        OpenDoc *last;
        bool had_focus, looked;
    } autosave;
    // hot_exit.c: the workspace is shutting down, so the texts kept stay for the next start;
    // the writes started so far; what could not be brought back, to say at the next tick. A
    // test's "hold-hot-exit": writes wait in `held` until it is turned off.
    struct {
        bool closing;
        u64 jobs;
        char note[256];
        bool hold;
        Array(struct KeepJob *) held;
    } hot_exit;
    u32 ec_generation; // goes up when a .editorconfig file may have changed
    u64 tab_use_count; // tabs made active so far; Tab.used is this count at its last time
    // The icon theme "icon_theme" names, NULL for Wye's own; its file's time, 0 when it is an
    // extension's or there is none. The generation changes with every load, for the drawings
    // kept in the atlas.
    IconTheme *icon_theme;
    i64 icon_theme_mtime;
    u32 icon_theme_generation;

    char *root;      // project folder, absolute
    bool no_project; // started without a folder (from the Dock): nothing to scan
    ProjectSnapshot *project;
    Watcher *watcher;
    char **folders; // added to the project ("Add Folder to Project"), absolute
    Watcher **folder_watchers;
    u32 folder_count;
    bool adding_folder;        // the folder dialog is open for that
    bool folder_in_new_window; // the folder dialog is open for Open Folder in New Window
    atomic_bool fs_changed;    // something the scan shows may have changed: scan again
    atomic_bool git_changed;   // only excluded paths changed (.git among them): ask git again
    // The exclusions, for the watchers' threads to tell changes the scan would not see.
    IgnoreSet *watch_exclude;
    pthread_mutex_t watch_lock;
    // Paths that changed below the project's folder, for the language servers; under watch_lock.
    Array(char *) changed_paths;
    bool scanning, rescan_wanted;

    Array(OpenDoc *) docs;
    char last_task[256];
    bool last_task_typed; // a command typed in the list, not one of its tasks
    ProjectFind pfind;
    Git git;
    struct Hosting *hosting; // hosting.c; NULL until the service is first asked
    TreeSizes tree_sizes;
    DemoPeer peer;
    LspManager *lsp;
    Assist assist;
    // Modal editing (modal_editing.c): the registers and the rest the editors share; the tab
    // whose key is being handled; what it asked for, done once the key has been.
    struct {
        struct ModalShared *shared;
        Tab *tab;
        ModalRequest queue[8];
        u32 queued;
    } modal;
    Array(Image *) images;
    u32 image_revision;       // changes when an image has been loaded
    Array(struct Pdf *) pdfs; // PDF files being shown (pdf_view.c)
    Array(Pcb *) pcbs;        // circuit boards being shown (pcb_view.c)
    u64 pcb_serial;
    Array(MeshTab *) meshes; // 3D models being shown (mesh_view.c)
    u64 mesh_serial;
    Share *share; // a buffer shared with another Wye on this machine
    OpenDoc *share_od;
    ShareState share_state;
    struct Spell *spell;     // spell.c: the dictionary its views are checked against
    struct InlineAssist *ia; // assistant.c: the one rewrite under way
    // What one file keeps for the project, made when first asked for and freed with it.
    struct AgentContext *agent_context;     // agent_context.c
    struct AgentWeb *agent_web;             // agent_web.c
    struct ControlState *control;           // control.c
    struct ConsoleConfirm *console_confirm; // console.c
    struct HttpClient *http_client;         // http_client.c
    struct GridExport *grid_export;         // grid.c
    struct GridEdit *grid_edit;             // grid.c
    struct ReviewAgent *review_agent;       // review_agent.c
    struct TagLink *tag_link;               // tags.c
    Array(char *) many_paths;               // files.c: the files a question about several is on
    struct Debug *debug;                    // debug.c
    struct Device *device;                  // device.c
    struct Tests *tests;                    // tests.c
    struct AppBookmarks *bookmarks;         // bookmarks.c
    struct AppCoverage *coverage;           // coverage.c
    struct Python *python;                  // python.c
    struct NotebookKernels *kernels;        // notebook_kernel.c
    struct DataViews *data_views;           // data_view.c
    struct SheetViews *sheet_views;         // sheet_view.c
    struct LocalHist *lhist;                // local_history.c
    struct Collab *collab;                  // collab.c
    struct Agent *agent;                    // agent.c
    struct Extensions *ext;                 // extensions.c
    struct Predict *predict;                // predict.c
    struct Voice *voice;                    // voice.c
    struct Mic *mic;                        // mic.c: the microphone, for voice.c and record.c
    struct Recorder *rec;                   // record.c: one recording of a window at a time
    struct Database *db;                    // database.c, grid.c, console.c
    // containers.c, container_detail.c: one per engine, made when its tab first opens.
    struct Containers *containers[CONTAINER_ENGINES];
    u8 containers_last;  // ContainerEngine: whose tab was used last, for actions from elsewhere
    struct Kube *kube;   // kube.c
    struct Stats *stats; // stats_view.c
    struct AgentBrowserView *agent_browser; // agent_browser.c
    struct SettingsView *settings_view;     // settings_view.c
    FrameMeter meter; // everything from `settings` to here belongs to the open project
    struct {
        Keycast state;
        bool on;
        u8 seen; // the setting last seen: 0 none yet, 1 off, 2 on
    } keycast;
    UsageMeter usage;
    bool perf_open;         // the performance panel above the status bar
    TelemetryView tel;      // telemetry.c
    UpdateCard update_card; // update.c

    // A test's "hold-loads": files to read on the pool wait until released. Kept across a
    // restart, which a test uses to see a session restored.
    bool loads_held;
    Array(char *) recent;   // project folders, the latest first
    u64 disk_checked_ns;    // app_tick: when the disk was last looked at,
    u64 session_saved_ns;   // when the session was last written,
    u64 images_checked_ns;  // and when unused pictures were last let go
    u64 hosting_generation; // hosting.c: moves when its state is dropped; older jobs are void
    ViewHooks multi_hooks;  // multi.c: what a multibuffer's view asks of it
    char *pending_project;  // a folder to switch to at the next tick
    bool switch_confirmed;  // unsaved changes were already asked about
    // Files cut or copied in the file tree, to be pasted into a folder.
    Array(char *) file_clip;
    bool file_clip_cut;
    u64 now_ns;
    u32 untitled_count;
    bool dirty; // a redraw is needed
    bool quit, quit_confirmed;
};

// A `wye -w` waiting on the instance socket: its request "wait" is answered once none of
// its paths is open in a window (main.c).
typedef struct InstanceWaiter {
    u32 client;
    char *id;     // the request's id, as JSON
    char **paths; // as wye_open_path resolves them
    u32 path_count;
} InstanceWaiter;

// The process: the projects that are open, each in one window or more, and what they share.
// main.c holds the only one.
struct Wye {
    Options opt; // the command line
    ThreadPool *pool;
    Array(App *) apps; // in the order they were opened
    // The windows and the folders they show, as workspace/windows.h keeps them: which window a
    // path opens in, which was used last. A project's user there is its App.
    WindowSet *set;
    // The project of the window that had the keys last: what the menu bar, a script and
    // a file opened from outside act on. NULL when no window is open.
    App *front;
    Array(FontGroup *) font_groups;
    bool quit;
    // The menu bar is the process's: it is made again for the window in front when that
    // changes, and when the list of windows does.
    App *menus_for;
    bool menus_stale;
    bool closing_all; // the windows are being closed to quit or restart: their list is kept
    // The instance socket: where a second `wye PATH` says what to open (net/instance.h).
    // NULL when "windows.single_instance" is off or the socket could not be made.
    struct ControlServer *instance;
    bool single_instance; // this run listens there
    Array(InstanceWaiter) waiters;
    // The files wye_keep could not write, each told once: paths, owned.
    Array(char *) unkept;
    // update.c: the check for a newer Wye and what it found. NULL until it is first needed.
    struct UpdateCheck *update;
    // cleanup.c: the bytes Wye's own files take, by StorageKind, as last measured.
    struct {
        bool asked, measured, over;
        u64 bytes[STORAGE_KINDS];
    } storage;
    // tray.c: the icon in the system's menu bar.
    struct {
        bool shown;
        u32 count;    // the number beside it: the threads that want the person
        Arena *arena; // the texts of the menu as last asked for
        Array(MenuItem) items;
    } tray;
    // macros.c: the macro last recorded, played back in whichever window asks.
    struct {
        Macro recorded;
        bool recording;                 // keys, menus and typed text are being added to it
        u32 depth;                      // macros being played, one running another
        char asked[MACRO_MAX_NAME + 1]; // the name a macro is saved under, while Replace is asked
    } macro;
};

// main.c: windows and projects of the process.
// Makes `w`, a window of `app`, the one `app` handles: App.win. The geometry the project's
// panels keep is made that window's, which draws it once more when it was another's.
void app_set_window(App *app, AppWindow *w);
// What the Window menu calls a window: its project's folder, or "No Folder".
Str app_window_name(App *app, AppWindow *w, Arena *arena);
// Another window on the project, with nothing open in it; it becomes App.win. `width` and
// `height` in points; x, y 0 for where the system puts it. NULL when the system refuses.
AppWindow *app_open_window(App *app, int width, int height, int x, int y);
// Closes a window of a project that has others. The last one goes with the project
// (wye_close_app).
void app_close_window(App *app, AppWindow *w);
// A project in a window of its own: `path` is a folder or a file, NULL for no folder.
// NULL when no window can be made.
// `empty`: with no folder even when the working folder is one (New Window).
App *wye_open_app(Wye *wye, const char *path, bool empty, int width, int height);
// Window `n` of the process, from 1, in the order they were opened. NULL past the last.
AppWindow *wye_window_at(Wye *wye, u32 n, App **app);
// The window with that id (AppWindow.id, which no other window of the run ever has) and its
// project; NULL when it was closed.
AppWindow *wye_window(Wye *wye, u32 id, App **app);
// The window after `w` in that order, around the end.
AppWindow *wye_window_after(Wye *wye, AppWindow *w, App **app);
// The windows of `app` show its folder from now on: after it was opened, or switched to
// another (workspace.c).
void wye_app_rooted(App *app);
// Writes the list of the process's windows, sessions/windows.json: their folders, where they
// are, which had the keys. Nothing in a run that keeps no session, and nothing while the
// process is closing its windows to quit, which would leave the list empty.
void wye_save_windows(Wye *wye);
// Writes a file Wye keeps for itself between two runs: a session, a list, a choice, a
// layout. Nobody asked for the write, so nobody is waiting for its answer: one that fails is
// told in the status bar of the window in front and on stderr, once for each file until a
// write of it succeeds again (a session is written every half minute). False, with errno,
// when the file was not written. What a person asked to be written says so itself, every
// time, where they asked.
bool wye_keep(Wye *wye, const char *path, Str data);
// Opens the windows that list names, as "windows.restore" says: every one, the one that had
// the keys, or none. False when it brought back no window.
bool wye_restore_windows(Wye *wye);
// Ends every project and brings the windows back from their sessions, as leaving Wye and
// starting it again would (a script's "restart").
void wye_restart(Wye *wye);
// The windows of `app` other than the one in use are let go, their tabs already freed
// (app_shutdown_workspace): the project is about to be made again.
void app_drop_other_windows(App *app);
// Another window on the project of `app`, the size of the one it has; it is brought to the
// front. NULL when the system refuses.
AppWindow *wye_open_beside(App *app);
// Opens a folder or a file where the windows that are open say (winset_route): a folder that a
// window shows comes to the front, a file goes to the window of its project, the rest to the
// front window or to a new one. `new_window`: never in a window that is open. `line`: where a
// file opens, 0 for its start. NULL when nothing could be opened.
App *wye_open_path(Wye *wye, const char *path, bool new_window, u32 line);
// Brings a window in front of the others, with the keys.
void wye_focus_window(Wye *wye, App *app, AppWindow *w);
// Ends a project: its windows, its documents, its servers. Nothing is asked.
void wye_close_app(Wye *wye, App *app);
// What a part of the application makes from the font sets a window draws with and keeps
// beside them: font sets of other sizes in the same atlas, pictures put in that atlas. A
// block of `size` zeroed bytes the first time it is asked for, the same one after, for every
// window that draws with the same sets; `free_part` is called with it when those sets go.
typedef enum FontPart {
    FONT_PART_MARKDOWN,
    FONT_PART_CONTAINERS,
    FONT_PART_KUBE,
    FONT_PART_STATS,
    FONT_PART_KEYCAST,
    FONT_PART_ABOUT,
    FONT_PART_ICONS,
    FONT_PART_LOGO,
    FONT_PART_COUNT
} FontPart;
void *app_font_part(App *app, FontPart part, usize size, void (*free_part)(void *block));
// Gives the window its fonts back to the process (main.c), when it closes.
void app_release_fonts(App *app);

// workspace.c
// What a window of the project starts with: its docks and an empty pane (App.win's).
void app_window_init(App *app);
// Frees what App.win holds: its tabs first (app_window_free_tabs), the rest once the
// parts of the project that tabs point into are gone too.
void app_window_free_tabs(App *app);
void app_window_free(App *app);
// The window's title, from the project's folder.
void app_window_title(App *app);
void app_init_workspace(App *app, const char *path);
void app_shutdown_workspace(App *app);
void app_set_status(App *app, const char *fmt, ...) WYE_PRINTF(2, 3);
// The same, announced under a category of its own (a file saved) rather than as a notification.
void app_set_status_as(App *app, AnnounceCategory category, const char *fmt, ...) WYE_PRINTF(3, 4);
Tab *app_active_tab(App *app);
// The active tab when it holds text to edit, not a preview; NULL otherwise.
Tab *app_text_tab(App *app);
// Where the text at an offset of a tab is drawn (its top left corner), and whether that is in
// the view.
bool eview_place_on_screen(Tab *t, u32 offset, f32 *x, f32 *y);
// How much the scroll bars of `what` (a Tab, or &app->win->tree) show, from 0 to 1
// ("scrollbar.show"). With "auto", as macOS does: only in what was last scrolled or has the
// pointer over its scroll bar's edge, in a focused window, fading a moment after.
f32 app_scrollbar_alpha(App *app, const void *what);
// `what` scrolled: its scroll bars show again.
void app_scrollbar_touch(App *app, const void *what);
// The pointer moved: shows the scroll bars of what it is over the edge of (panels.c).
void app_scrollbar_hover(App *app, f32 x, f32 y);
// The wheel turned over a panel: shows the scroll bars of the one drawn under x, y.
void app_scrollbar_touch_at(App *app, f32 x, f32 y);
// Draws the scroll bars of panel `what` over `area`, scrolled to y of max_y down and x of
// max_x sideways (0 when it does not scroll that way), as app_scrollbar_alpha says; and keeps
// the area for the pointer and the wheel. Called after the panel's rows.
void scrollbar_draw(App *app, const void *what, RectF area, f64 y, f64 max_y, f64 x, f64 max_x);
// ms, or less when scroll bars have to fade before then.
u32 app_scrollbar_wait_ms(App *app, u32 ms);
// The editor that receives typing: a field of the picker or find bar, or the active tab's.
Editor *app_focused_editor(App *app);
Tab *app_open_path(App *app, const char *path);
// The same, with the cursor on a line and a column, from 1, and the editor focused; line 0
// leaves the cursor where it was. A file still loading gets only the line, once it is in.
Tab *app_open_path_at(App *app, const char *path, u32 line, u32 col);
// The same as a preview tab, which takes the place of the pane's other preview, if it has
// one. A file already open in the pane only comes to the front, and one that is the preview
// in front already is kept: asked for twice, it stays. As app_open_path without
// "preview_tabs".
Tab *app_open_as_preview(App *app, const char *path);
// A path as typed, relative to the project unless it starts with '/'; malloc'd.
char *app_absolute_path(App *app, const char *path);
void app_activate(App *app, Pane *pane, u32 tab_index);
void app_close_tab(App *app, Pane *pane, u32 tab_index, bool force);
// Closes a tab wherever it is, without asking; false when it is in no pane.
bool app_close_view(App *app, Tab *t);
void app_type_text(App *app, Str text);
bool app_run_action(App *app, const char *name);
// A key press through the keymap. key_char is the character the key makes with Shift on this
// layout (0 if none): a key not bound itself is looked up by it, without Shift. Returns whether
// a binding took the key, as the first or second press of a sequence too.
bool app_key_press(App *app, u32 mods, u32 key, u32 key_char);
// Once per loop: finished scans, files changed on disk, config files, the find field.
void app_tick(App *app);
void app_save_session(App *app);
void app_apply_settings(App *app);
// The theme and the icon theme of the settings, loaded again (a preview changes their names).
void app_apply_theme(App *app);
// The name of the icon theme asked for: the one a list of icon themes shows while it is open,
// else the settings'. App.icon_theme holds its drawings, NULL for Wye's own or when it did not
// load.
const char *app_icon_theme_in_use(const App *app);
// The theme `name` as "theme" would load it, before the overrides: a built-in one, a file of
// themes/ in the configuration folder, or an extension's. False with the reason in *error,
// *spec then holding what could be read over wye-dark. *mtime: when its file in themes/ last
// changed, 0 when it is not one.
bool app_read_theme(App *app, Str name, ThemeSpec *spec, i64 *mtime, Arena *arena, Str *error);
// The system switched between light and dark: the theme follows when "theme" has a mode.
void app_appearance_changed(App *app);
void picker_close(App *app);
void picker_accept(App *app);
void picker_move(App *app, int delta);
void tree_rows(App *app);
// The file tree under the pointer scrolled; a wheel notch glides in tree_update.
void tree_scroll(App *app, const Event *ev);
bool tree_update(App *app, f64 dt);
// Folders are closed until opened, except the top-level ones (the project
// folder and those added to it), which are open until closed: those are
// remembered under their path's hash mixed with this.
#define TREE_CLOSED 0x9e3779b97f4a7c15ull
bool tree_is_open(App *app, const ProjectEntry *e);
// Opens the file of a row, or opens and closes its folder. With `preview`, as one click
// does: the file's tab is a preview (Tab.preview) when the settings have them.
void tree_activate(App *app, u32 row, bool preview);
bool tree_row_is_file(App *app, u32 row);
// The name a row shows: the entry's, or "a / b / c" for a chain of folders sharing it.
Str tree_row_name(App *app, u32 row, Arena *arena);
// Whether the tree shows sizes: the setting is on and the files are this machine's.
bool tree_sizes_shown(const App *app);
// Weighs the folders again, when sizes are shown.
void tree_sizes_refresh(App *app);
// The size of an entry, false while it is not known yet. *share is its part of the folder
// that holds it, from 0 to 1, or less than 0 when that says nothing.
bool tree_entry_size(App *app, const ProjectEntry *e, u64 *bytes, f32 *share);
// The same for a row of the tree. Folders that share a row ("a / b / c") weigh what the
// first of them does, and its part is of the folder that holds that one.
bool tree_row_size(App *app, u32 row, u64 *bytes, f32 *share);
// The button went down on the file of a row and comes up at x, y: on the row
// it opens the file, on the agent panel it adds the file to the message.
// The button comes up after going down on a row: on the same row it opens it, on the agent
// panel the file is given to the agent, elsewhere in the tree the entry moves into the folder
// there (or is copied, with `copy`).
void tree_release(App *app, u32 row, f32 x, f32 y, bool copy);
// The folder a drop at a point of the file tree goes into: the folder under the pointer, the
// one holding the file under it, or the project's below the last row. False outside the tree.
bool tree_drop_folder(App *app, f32 x, f32 y, Arena *arena, Str *abs);
// The same as the row of that folder, UINT32_MAX when it is the project's.
bool tree_drop_row(App *app, f32 x, f32 y, u32 *row);
// A press of the left button on a row with Cmd (Ctrl off macOS), which adds the row to the
// selection or takes it out, or with Shift, which selects every row from the anchor to it.
// False for a press without them, which the caller handles as a plain click.
bool tree_click_mods(App *app, u32 row, u32 mods);
// Drops the selection of several entries: the selection is the row `selected` again.
void tree_unmark(App *app);
bool tree_row_marked(App *app, u32 row);
// The number of entries selected together; 0 when the selection is one row or none.
u32 tree_marked_count(App *app);
// The absolute paths of the entries selected together that still exist, in the tree's order,
// without those inside a selected folder and without folders of the project. Returns their
// number: 0 when the selection is one row, which files_target gives.
u32 tree_targets(App *app, Arena *arena, Str **paths);
const char *app_binding_for(App *app, const char *action);
u32 app_action_count(void);
const char *app_action_name(u32 index);
// "select-next-occurrence" as a person reads it: "Select next occurrence".
void app_action_title(const char *name, char *out, usize cap);
// keymap_edit.c: the list of key bindings, and the keys recorded for one. While keys are
// recorded every press is theirs: key_record_press takes it and answers true.
void act_edit_key_bindings(App *app, int a, int b);
bool key_record_on(const App *app);
// The bindings of the default keys and of every base keymap whose action does not exist, as
// "KEYMAP KEYS ACTION" lines: empty when the tables are right.
Str keymap_unknown_actions(Arena *arena);
bool key_record_press(App *app, u32 mods, u32 key);
Str app_display_path(App *app, const OpenDoc *od, Arena *arena);

// Shuts the workspace down and starts it again on the same project and configuration, as a
// quit and a new start would (the `restart` command of application tests).
void app_restart_workspace(App *app);
// Opens another folder as the project, in this window, at the next tick.
// Asks first when files have unsaved changes.
void app_request_project(App *app, const char *path);
// The shortcut the keymap shows for an action.
bool app_binding_keys(App *app, const char *action, u32 *mods, u32 *key);
// The built-in key table, in the order its bindings are tried; context is NULL for anywhere.
u32 app_default_binding_count(void);
void app_default_binding_at(u32 i, const char **keys, const char **context, const char **action);
// defaults.c: Open Default Settings (0) and Open Default Keymap (1), read-only tabs.
void act_open_defaults(App *app, int which, int b);
bool app_key_bound(App *app, u32 mods, u32 key);
bool app_action_exists(const char *name);
void app_rescan(App *app);
void app_add_folder(App *app, const char *path);
bool app_folder_selected(App *app); // a folder added to the project to act on
// The folder of the project, its own or one added to it, that holds `abs`; NULL for none.
const char *app_folder_of(const App *app, const char *abs);
// The folder of the project the file tree's selection is in; NULL before there is a tree.
const char *app_tree_folder(App *app);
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
// A file as a revision has it: read-only text, colored as like_path would be, with no
// language server. It goes away with the last excerpt that holds it (multi_hold).
OpenDoc *app_add_revision(App *app, Str text, const char *title, const char *like_path);
// A new tab for it in the active pane.
Tab *app_show_doc(App *app, OpenDoc *od);
// The document now names `path` (NULL: none), as OpenDoc.path and, unless it is only shown,
// as Document.path. Its syntax and tabs are the caller's to set up again.
void app_doc_set_path(OpenDoc *od, const char *path);
void app_reveal_tab(App *app, Tab *t);
// Gives unsaved sources that only these excerpts hold a tab of their own.
void app_keep_dirty(App *app, OpenDoc *od);
void app_indent_like(App *app, Tab *t, OpenDoc *od);
bool app_is_dirty(const OpenDoc *od);
// Whether the document is a file, or an untitled tab, of this Wye with changes not saved.
bool app_needs_saving(const OpenDoc *od);
// A new untitled document that holds `text`, with a tab in the active pane.
Tab *app_new_untitled(App *app, Str text);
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
// The same for the tabs of the editor panes of every window of the project, and for those of
// their docks. While `fn` runs, App.win is the window of the tab it is given.
void app_each_editor_tab(App *app, void (*fn)(App *, Tab *));
void app_each_dock_tab(App *app, void (*fn)(App *, Tab *));
// The first tab `wanted` says yes to, among those of every window of the project: of their
// editor panes, then (with `docks`) of their docks. NULL when none does. App.win is the
// tab's window while `wanted` runs, and is left as it was.
typedef bool (*TabWanted)(App *app, Tab *t, void *user);
Tab *app_find_tab(App *app, bool docks, TabWanted wanted, void *user);
// A tab of the project that shows a document: the active tab of the window in use when it
// does, else the first found. `text_only` leaves out the tabs that show it as something else
// (a preview). NULL when no tab shows it.
Tab *app_doc_tab(App *app, const OpenDoc *od, bool text_only, bool docks);
// Whether a tab is still open, in a window of the project: what was kept of one, a pointer,
// is checked with this before it is used.
bool app_tab_open(App *app, const Tab *t, bool docks);
// The window of the project that holds a tab, NULL when it is no longer open.
AppWindow *app_tab_window(App *app, const Tab *t);
// save.c. Save asks before writing over a change made on disk, Save As before replacing a
// file; neither writes a file that is only shown (OpenDoc.binary) or still loading.
typedef enum SaveWhat {
    SAVE_FILE,    // the active tab's file; Save As for an untitled tab
    SAVE_AS,      // the active tab's document under a name asked for
    SAVE_ALL,     // every file with changes that needs no question, formatted first
    SAVE_ALL_NOW, // the same without formatting, as when quitting
} SaveWhat;
void act_save(App *app, int what, int b);
// Writes the file, without formatting it first.
bool app_save_now(App *app, OpenDoc *od);
// A file of the settings, a theme, the keymap or an .editorconfig was written: read it again.
void app_config_changed(App *app, const char *path);
// (Re)creates a document's syntax tree for the language its path names.
void app_doc_attach_syntax(App *app, OpenDoc *od);
// A tab takes its document again: indentation like the file's, its syntax tree, its path.
void app_tab_apply_settings(App *app, Tab *t);
// Typing in a field updates what it drives: the matches of the find bar, the list of a
// picker. Once a frame, and after each step of a macro, whose steps have no frame between them.
void app_refresh_fields(App *app);
// Opens the find bar on the conversation the agent panel shows, which takes the keyboard's
// place in the window; with `query` in it when that is not empty, and else what is selected
// of the conversation.
void app_find_in_agent(App *app, Str query);
// How high the find bar is: with its replace field, or with the one row a terminal and a
// conversation have.
f32 app_find_bar_height(App *app, bool replace);
void picker_open(App *app, PickerKind kind, const char *title, PickAccept accept);
// Opens a list made of picker.all, which the caller has filled.
void picker_open_list(App *app, const char *title, PickAccept accept);
// Chooses one of the picker's tabs, as a click on it does.
void picker_set_tab(App *app, u32 tab);
// The row an item of the list was drawn in, in the last frame; false when it is not on screen.
bool picker_row_rect(const Picker *p, u32 item, RectF *out);
// Takes an item out of the list through the picker's `remove`; nothing for an item that has no
// buttons.
void picker_remove(App *app, u32 item);
// A path as it is shown: "~/..." under the home folder.
Str app_home_relative(Arena *arena, const char *path);

// Shows a Markdown document as it reads, in the pane beside it.
void app_open_preview(App *app, Tab *source);
// Fonts in order of preference (main.c). Returns how many there are.
u32 app_font_paths(App *app, const char **out, u32 max);
// Builds the font sets from the settings, or brings them up to date: a family
// changed rebuilds them, a size or line height only resizes. False when no
// font at all could be loaded.
bool app_update_fonts(App *app);
// A font of the settings (a family name or a path) into a file path; false, with a word in
// the status bar, when it is set and cannot be found.
bool app_resolve_font(App *app, const char *name, char *out, usize cap);
// The file of the interface's font: the one "ui_font" names, or the system's when it names
// none. False for UI_FONT_TEXT (the interface in the text's font) and for a font not found.
bool app_ui_font_path(App *app, char *out, usize cap);

// query.c: for application tests (documentation/testing.md).
// A named question about the current state ("cursor", "line 3", "file a.txt"), answered as
// text in `arena`. False with the reason in `error` for an unknown query or one that has no
// answer now.
bool app_query(App *app, Str query, Arena *arena, Str *out, Str *error);
// Every query that takes no argument, with its value, one per line.
Str app_query_dump(App *app, Arena *arena);
// Where a named target of the last frame is ("tab \"a.c\"", "text 3:5", "tree \"src\"",
// "picker 2", "divider 1"...), as the point a click on it lands at, in pixels. False with
// the reason when it is unknown, ambiguous or not on screen.
bool app_target(App *app, Str spec, f32 *x, f32 *y, Arena *arena, Str *error);

// What the title bar says: the project's folder, and the branch checked out when it is a
// repository (empty otherwise). Both empty without a project.
void app_title(App *app, Str *project, Str *branch);

// status_bar.c
void status_bar_draw(App *app);
void status_bar_draw_tip(App *app);
void status_bar_click(App *app, f32 x, f32 y);
void status_bar_mouse_move(App *app, f32 x, f32 y);
f32 status_bar_height(const App *app);        // in pixels, when it is shown (panels.c)
void perf_draw(App *app);                     // the performance panel, when open
bool perf_mouse_down(App *app, f32 x, f32 y); // true when the click was its own
void perf_toggle(App *app);
// What holds Wye's memory and that of the programs it started, for the panel's "Memory by part".
// Called after usage_sample_parts, whose programs it takes.
void perf_sample_memory(App *app);

// telemetry.c
// Applies the "telemetry" settings: the switches, diagnostics started or stopped.
void telemetry_configure(App *app);
void telemetry_shutdown(App *app); // before the process exits
void telemetry_tick(App *app);
// An input event arrived: the next frame answers it.
void telemetry_input(App *app);
// A frame was presented; work_ms is the time spent building it.
void telemetry_frame(App *app, f32 work_ms);
// Its button in the status bar, ending at `right`; returns where it starts.
f32 telemetry_status_item(App *app, f32 right, f32 top, f32 h);
void telemetry_draw(App *app);
bool telemetry_mouse_down(App *app, f32 x, f32 y); // true when the click was its own
bool telemetry_scroll(App *app, f32 x, f32 y, f32 dy);
enum { TELEMETRY_TOGGLE, TELEMETRY_EXPORT, TELEMETRY_CLEAR, TELEMETRY_REPORTS };
void act_telemetry(App *app, int what, int b);

// update.c: whether there is a newer Wye.
// Takes the answer of the check on its way, and starts the one that is due.
void update_tick(App *app);
bool update_busy(App *app);
// Lets go of what the process knows of updates, and of a check on its way.
void update_forget(Wye *wye);
// What the status bar says when there is something newer the person did not skip.
bool update_status_text(App *app, char *out, usize cap);
void update_draw(App *app);
bool update_mouse_down(App *app, f32 x, f32 y); // true when the click was its own
// For the tests: the state of the check, the words of the card, where a button of it is.
Str update_state_text(App *app, Arena *arena);
Str update_card_text(App *app, Arena *arena);
RectF update_button_rect(App *app, Str label);
enum { UPDATE_CHECK, UPDATE_TOGGLE, UPDATE_VIEW, UPDATE_COPY, UPDATE_SKIP };
void act_update(App *app, int what, int b);
enum { STATUS_FILES, STATUS_GIT, STATUS_SERVERS };
// Shows a side panel and gives it the keyboard; when it has it already, the
// keyboard goes back to the editor. The panels' own "…-panel" actions use it.
void app_toggle_side(App *app, SidePanel panel, Focus focus);
// Where a panel (PANEL_*) goes, never DOCK_DEFAULT.
DockSide app_panel_dock(const App *app, u32 panel);
SideDock *app_side_dock(App *app, SidePanel panel);
// Makes the dock of a panel show it.
void app_show_side(App *app, SidePanel panel);
// Hides the dock that holds a panel, taking the keyboard back from it.
void app_hide_side(App *app, SidePanel panel);
// The visible dock under a point, or NULL.
SideDock *app_dock_at(App *app, f32 x, f32 y);
// The pointer moved over a dock: whether an icon of its header now lights up or goes out.
bool app_dock_header_hover(App *app, SideDock *d, f32 x, f32 y);
// Sets up the docks from the settings, all hidden but the one of the files.
void app_docks_init(App *app);
bool app_side_shown(const App *app, SidePanel panel);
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
    UI_TERMINAL,
    UI_BUG,
    UI_PEOPLE,
    UI_SPARK,
    UI_PUZZLE,
    UI_DATABASE,
    // The container graph's.
    UI_CONTAINER,
    UI_DB,
    UI_CACHE,
    UI_BROKER,
    UI_PROXY,
    UI_WORKER,
    UI_KEY,
    UI_SERVER,
    UI_LOCK,
    UI_FIT_VIEW,
    UI_STASH,
    UI_ZEN,
    // The on/off controls under the agent's message box.
    UI_FOLLOW,
    UI_AGENTS,
    // Screen recording's, in the status bar.
    UI_RECORD,
    UI_PAUSE,
    UI_PLAY,
    UI_STOP,
    // A pinned tab's.
    UI_PIN,
    // Voice input's, in the status bar.
    UI_MIC,
} UiIcon;
void ui_icon_draw(App *app, UiIcon icon, RectF box, Color color);
// The same icon drawn size pixels wide with its top left corner at x, y. Sizes are kept in a
// few slots each, so that a graph being zoomed does not fill the atlas.
void ui_icon_draw_px(App *app, UiIcon icon, f32 x, f32 y, f32 size, Color color);

// --- widgets (widgets.c) ------------------------------------------------------
//
// The spacings and corner radii of the interface, in points. Every control takes them from
// here, so that a button is the same in every panel.
#define UI_RADIUS_MARK 2.0f    // marks smaller than a line: checkboxes, small bars
#define UI_RADIUS 4.0f         // controls: buttons, fields, rows lit under the pointer
#define UI_RADIUS_CARD 6.0f    // boxes that hold other things: cards, popups
#define UI_PAD 8.0f            // between a control's edge and its text
#define UI_GAP 6.0f            // between two controls of a row
#define UI_INSET 4.0f          // between a control and the edge of the bar it is in
#define UI_PANEL_PAD 10.0f     // between a panel's edge and what it holds
#define UI_CHECKBOX_SIDE 13.0f // the side of a checkbox
#define UI_CARD_PAD 12.0f      // between the edge of a card, a popup or a menu and what it holds

// --- accessibility (a11y.c) ----------------------------------------------------------

// The tree being made for the frame being drawn, or NULL when none is (no screen reader, and
// no test or setting asks). Drawing code declares its nodes only when this is not NULL.
A11yTree *a11y_tree(App *app);
// A rectangle of the framebuffer in the points the tree counts in.
A11yRect a11y_rect(const App *app, RectF box);
// A node under the current parent; NULL when no tree is made. `key` is what the node stands
// for (a path, an action, a label), unique among its siblings when it can be.
A11yNode *a11y_node(App *app, Str key, A11yRole role, Str label, RectF box);
// A node that holds others, until a11y_group_end; returns it, or NULL when no tree is made
// (a11y_group_end is called either way).
A11yNode *a11y_group(App *app, Str key, A11yRole role, Str label, RectF box);
void a11y_group_end(App *app);
// Gives the node declared last another label: a button whose text is a sign ("+").
void a11y_label_last(App *app, Str label);
// A button with a named action: the hint's button (app_hint), unless one is declared at the
// same place already. Labelled with the action's words.
void a11y_action_button(App *app, RectF box, const char *action);
// A text node for an editor: its text, selection and lines on screen. `view` may be NULL for
// a one-line field.
A11yNode *a11y_editor(App *app, Str key, A11yRole role, Str label, Editor *ed,
                      const EditorView *view, RectF box, bool focused);
// Begins and ends the tree of a frame of App.win; a11y_frame_end compares it with the last,
// publishes it, and says what changed elsewhere (the watchers).
void a11y_frame_begin(App *app);
void a11y_frame_end(App *app);
// The ring around the control the keyboard is on.
void a11y_draw_focus(App *app);
// A key for the controls: Tab when it moves the focus, Enter and Space on a control, Escape.
// True when it was taken.
bool a11y_key(App *app, u32 mods, u32 key);
// What a screen reader asked (EV_A11Y), carried out as a key or a click would.
void a11y_request(App *app, const Event *ev);
// Whether a screen reader is told anything: the settings, or the system's word.
bool a11y_active(App *app);
// Says something without moving the focus, unless its category is turned off
// ("accessibility": { "announce" }). ANNOUNCE_COUNT for what is always said (a toggle, help).
void app_announce(App *app, AnnounceCategory category, Str text);
void app_announcef(App *app, AnnounceCategory category, const char *fmt, ...) WYE_PRINTF(3, 4);
// The window closes: its trees go.
void a11y_window_free(AppWindow *w);
// For tests: the focused node ("role: label"), the tree as indented lines, what was said.
Str a11y_focus_text(App *app, Arena *arena);
Str a11y_tree_text(App *app, Arena *arena);
Str a11y_said_text(App *app, Arena *arena);
// The sounds played so far, by name, the newest last: "fold breakpoint".
Str a11y_sounds_text(App *app, Arena *arena);
Str a11y_unlabeled_text(App *app, Arena *arena);
// Synthesizes a click (button 1) or a context click (3) at a point of the framebuffer, as the
// mouse would: what a press of a node and the context-menu key do.
void app_click_at(App *app, f32 x, f32 y, u32 button);
// Actions.
void act_a11y(App *app, int what, int b);
// "Project files", "Git"...: what a side panel is called.
const char *app_panel_name(SidePanel side);
// The editor if this window still shows it (a tab, a field of a bar or of the picker), else
// NULL; and the keyboard given to the pane whose tab it is.
Editor *app_editor_alive(App *app, Editor *ed);
bool app_focus_editor(App *app, Editor *ed);
// The agent's last answer in the thread shown, as text; empty when there is none.
Str agent_last_answer(App *app, Arena *arena);
// Where each line of the view starts on screen, for the tree's text node (editor_view.c).
void eview_line_spots(const EditorView *view, A11yTree *t, A11yText *x, f32 scale);
enum {
    A11Y_ACT_NEXT_REGION,
    A11Y_ACT_PREVIOUS_REGION,
    A11Y_ACT_NEXT_CONTROL,
    A11Y_ACT_PREVIOUS_CONTROL,
    A11Y_ACT_TAB_MOVES_FOCUS,
    A11Y_ACT_CONTEXT_MENU,
    A11Y_ACT_READ_AS_TEXT,
    A11Y_ACT_HELP,
    A11Y_ACT_WHERE,
};

// Points to framebuffer pixels, whole.
static inline f32 px(const App *app, f32 points) {
    return roundf(points * app->win->scale);
}
// The width of a border: a point, and never less than a pixel.
static inline f32 ui_hair(const App *app) {
    return MAX(1, px(app, 1));
}
// The baseline of a line of text centred in a box of height h at y.
f32 ui_text_base(FontSet *fonts, f32 y, f32 h);
// Whether the pointer is over a box.
bool ui_hot(const App *app, RectF box);

typedef enum UiButtonKind {
    UI_BUTTON_OUTLINE, // a border: the ordinary button
    UI_BUTTON_FLAT,    // no border until it is on: tabs of a bar, buttons inside a row
    UI_BUTTON_PRIMARY, // filled with the accent: the one action that matters
    UI_BUTTON_DANGER,  // a border in the color of errors
} UiButtonKind;
enum {
    UI_ON = 1,       // the choice in force
    UI_DISABLED = 2, // dim, and not lit under the pointer
    UI_DROPDOWN = 4, // ends with a V: it opens a menu
    UI_HOT = 8,      // lit as under the pointer, for a caller that tracks the pointer itself
    UI_BOLD = 16,
};
// The width a button takes for its label, and the button in a box. The label is in the
// interface's font, centred.
f32 ui_button_width(const App *app, Str label, u32 state);
void ui_button(App *app, RectF box, Str label, UiButtonKind kind, u32 state);
// A flat button whose text has a color of the caller's.
void ui_button_ink(App *app, RectF box, Str label, Color ink, u32 state);
// `label` says what the icon means, to a screen reader.
void ui_icon_button(App *app, RectF box, UiIcon icon, Str label, UiButtonKind kind, u32 state);
void ui_checkbox(App *app, RectF box, Str label, bool on, bool partly);
// A word or a number in a pill of its color: a state, a count. Lit, the pill is tinted.
f32 ui_badge_width(const App *app, Str label);
void ui_badge(App *app, RectF box, Str label, Color color, bool lit);
void ui_card(App *app, RectF box, Color fill, Color border);
// A chart of values over time: its title, the value now, the average and the peak on a line,
// then bars under lines at half and at the top of the scale. The newest value is at the right
// and `slots` values fill the width, so a short history starts part of the way across.
typedef struct UiChart {
    const char *title, *unit; // "MB" turns into GB from 1024
    // count of each, oldest first; a negative value is a gap, neither drawn nor counted. peaks
    // may be NULL: drawn behind, fainter.
    const f32 *values, *peaks;
    u32 count, slots;
    f32 floor_full; // the scale is at least this
    f32 line;       // a line across while it is on the scale, 0 for none; bars above it are red
    const char *line_name; // said after the line's value: "budget", "limit"
    Color color;
    u32 decimals;
} UiChart;
void ui_chart(App *app, const UiChart *c, RectF box);
// The options of a search as three buttons, lit while on: Aa (case), W (whole words) and .*
// (regular expression). Fills where each was drawn, in that order.
f32 ui_find_options_width(const App *app);
void ui_find_options(App *app, f32 x, f32 y, f32 h, u32 flags, RectF out[3]);
// A small triangle at x, pointing down when open and right when not.
// A file named in a header: its icon, the folders of its path dim and its name in `color`,
// from x and no further than `limit`. Returns where the name ends.
f32 ui_file_title(App *app, FontSet *fonts, Str path, f32 x, RectF row, Color color, f32 limit);
void ui_disclosure(App *app, f32 x, f32 cy, f32 size, bool open, Color color);

// The language a document is treated as; NULL for plain text.
const Language *app_doc_language(const App *app, const OpenDoc *od);
void app_set_language(App *app, OpenDoc *od, const char *name); // by the language's name

// menus.c: the keys of an action as the platform writes them, or "".
void menus_keys(App *app, const char *action, char *out, usize cap);
void menus_open_servers(App *app, f32 x, f32 y);
void menus_open_predict(App *app, f32 x, f32 y, bool on);
void menus_open_voice(App *app, f32 x, f32 y, bool listening, const char *microphone,
                      const char *language);

// terminal.c
// Runs a command line in a terminal named after it.
Tab *terminal_run(App *app, const char *label, Str command, const char *cwd, char *const env[]);
// The tab of the task `label` whose program is still running, or NULL.
Tab *terminal_labelled(App *app, const char *label);
// Whether a task's program still runs in a terminal of App.win.
bool terminal_task_running(App *app);
// Whether the program of a terminal takes a paste in brackets now, and how many times it
// has asked for that so far (term_paste_asks).
bool terminal_bracketed(const Tab *t, u32 *asks);
// Gives a terminal tab a number (not 0) to ask about it by.
void terminal_mark(Tab *t, u32 mark);
// Whether the program of the terminal marked so has ended, with its exit code; a terminal
// that was closed, or never was, has ended with -1.
bool terminal_ended(App *app, u32 mark, int *code);
// When the program of a terminal tab ends, tests_finished(serial) gets its output.
void terminal_watch(Tab *t, u32 serial);
void terminal_free(Tab *t);
// About how many bytes the terminals in the dock hold: their screens and scrollback.
usize terminal_memory(App *app);
void terminal_tick(App *app);
void terminal_layout(App *app, Tab *t, RectF area);
void terminal_draw(App *app, Tab *t, bool focused);
void terminal_text(Tab *t, Str text);
// True when the key means something to a terminal.
bool terminal_key(Tab *t, u32 mods, u32 key);
void terminal_mouse(App *app, Tab *t, const Event *ev);
bool terminal_has_selection(const Tab *t);
Str terminal_selected_text(const Tab *t, Arena *arena);
// The find bar on a terminal: query and FIND_ flags, the matches in its screen and scrollback.
// With jump, the newest match is chosen and scrolled to. An empty query clears the matches.
void terminal_find(Tab *t, Str query, u32 flags, bool jump, const char **error);
// Chooses the next match down (or up, backward), wrapping around, and scrolls to it.
bool terminal_find_step(Tab *t, bool backward);
u32 terminal_find_count(const Tab *t);
i32 terminal_find_current(const Tab *t); // -1 when none is chosen
// Everything a terminal tab holds, its scrollback and its screen, as text (scripted tests).
Str terminal_screen_text(const Tab *t, Arena *arena);
// The pictures on a terminal's screen, one per line: "3x2 cells, 30x40 px, at 1:5", then how
// many textures the last frame drew them with (scripted tests).
Str terminal_pictures_text(const Tab *t, Arena *arena);
// A serial monitor in the dock: what a board prints on a serial port, and what is typed sent
// to it. `port` says which (the path, the name or a part of the name; "" for the only one on
// USB) and baud the speed (0: the settings'). The monitor of that port is shown when there is
// one already. The port is opened when it is there, and again each time it comes back.
Tab *terminal_monitor(App *app, const char *port, u32 baud);
// While a flash has the board, monitors let go of their ports and do not open them.
void terminal_monitors_hold(App *app, bool hold);
// Whether a monitor is looking for its port: the loop then comes back to look again.
bool terminal_monitor_waiting(App *app);
// One line per monitor: "monitor: open NAME BAUD", "monitor: waiting PATTERN BAUD"...
Str terminal_monitor_state(App *app, Arena *arena);
// A dimmed line of Wye's own at the end of the tab of the task `label`, when it is there.
void terminal_note(App *app, const char *label, const char *text);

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
// The same in *tab, whose excerpts are replaced, or in a new tab when *tab is NULL and there is
// something to show; *tab is then that tab.
u32 multi_fill_places(App *app, Tab **tab, const char *title, MultiPlace *places, u32 count);
// The document and the offset an offset of a tab stands for.
OpenDoc *multi_source_at(App *app, Tab *t, u32 offset, u32 *source_offset);
void multi_tick(App *app);
bool multi_undo_tab(App *app, Tab *t, bool redo);
enum { MULTI_OPEN, MULTI_EXPAND };
void act_multi(App *app, int what, int b);
enum {
    PFIND_OPEN,
    PFIND_IN_FOLDER,
    PFIND_RUN,
    PFIND_NEXT_FIELD,
    PFIND_TOGGLE,
    PFIND_REPLACE,
    PFIND_SHOW
};
void act_project_find(App *app, int what, int b);
void project_find_open(App *app, Str files, bool replace);
void project_find_tick(App *app);
f32 project_find_height(App *app);
void project_find_draw(App *app, RectF area);
bool project_find_click(App *app, f32 x, f32 y);
// The headers of the files in a tab of excerpts: what draws them, a press on one (its arrow
// folds the file's excerpts, its button opens the file), and for tests where the nth header
// of the active tab or its Open button is, and how many files are folded.
// The rows of the file tree marked with a problem, for tests: "src:error src/a.c:error".
Str tree_problems_text(App *app, Arena *arena);
const ViewHooks *multi_view_hooks(App *app);
bool multi_header_click(App *app, Tab *t, f32 x, f32 y);
bool multi_header_target(App *app, u32 n, bool open, RectF *out);
u32 multi_folded_count(App *app);
void project_find_shutdown(App *app);

// file_icons.c
// Draws the icon of a file or folder, centered in a row of height h. Returns
// the width it takes up, 0 when icons are off.
f32 file_icon_draw(App *app, Str path, bool is_dir, bool open, f32 x, f32 y, f32 h, Color color);
f32 file_icon_width(const App *app);
// A file's icon `size` pixels high and wide, its top left at (x, y); nothing when icons are off.
void file_icon_draw_px(App *app, Str path, f32 x, f32 y, f32 size, Color color);
// The button that switches a Markdown tab: an eye, or a pencil to go back.
void preview_icon_draw(App *app, bool editing, RectF box, Color color);

// preview.c
// A file shown as a picture, never read as text: an image or a PDF.
bool preview_is_image(const char *path);
// A file shown, never read as text: an image, a PDF, a spreadsheet's workbook or an STL file
// in its binary form, which its first bytes tell from the text one. Its document stays empty,
// and nothing saves over the file.
bool preview_is_binary(const char *path);
bool preview_is_pdf(const char *path);
// An SVG file, open as text: its preview is the picture the text draws.
bool preview_is_svg(const OpenDoc *od);
// A circuit board's file (Gerber, drill, KiCad), open as text: its preview is the board.
bool preview_is_pcb(const OpenDoc *od);
// A receipt of the Agenzia delle Entrate (.rel), open as text: its preview is the text it
// prints, in the Markdown view (office/receipt.h).
bool preview_is_receipt(const OpenDoc *od);
// An STL file, in either form: its picture is the model in 3D. In the text form it is open as
// text and the model is its preview; in the binary one (od->binary) the model is all there is.
bool preview_is_mesh(const OpenDoc *od);
// Text whose preview is a picture: an SVG, a circuit board or an STL file in its text form.
bool preview_is_drawn(const OpenDoc *od);
// The kind of tab that shows a document as it reads: TAB_IMAGE for text that is drawn
// (preview_is_drawn), TAB_GRID for a CSV file, else TAB_MARKDOWN.
TabKind preview_kind(const OpenDoc *od);
// Turns a tab into the preview of its document (preview_kind).
void preview_turn_on(App *app, Tab *t);
// Whether a tab shows its document's preview rather than its text.
bool preview_is_shown(const Tab *t);
// An image file, being loaded or ready. Valid until the next images_tick.
const Image *image_get(App *app, const char *path);
// The same for the text of a document, redrawn when `version` changes. The last picture
// stays until the next one is ready, and when the text no longer draws.
const Image *image_get_text(App *app, const char *path, const Rope *text, u64 version);
void images_tick(App *app);
void images_shutdown(App *app);
bool preview_update(App *app, Tab *t, f64 dt, RectF area);
void preview_draw(App *app, Tab *t, RectF area);
void preview_scroll(App *app, Tab *t, const Event *ev);
void preview_mouse_down(App *app, Tab *t, const Event *ev);
void preview_mouse_drag(Tab *t, f32 x, f32 y);
void preview_mouse_up(App *app, Tab *t, f32 x, f32 y);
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
// A line of text in the middle of a tab, such as "loading...".
void preview_draw_message(App *app, RectF area, Str text);

// markdown_view.c
bool markdown_update(App *app, Tab *t, f64 dt, RectF area);
void markdown_draw(App *app, Tab *t, RectF area);
void markdown_scroll(Tab *t, f64 by, bool smooth);
// The mouse on the page: ticks a checkbox, selects text, follows a link on a plain click.
void markdown_mouse_down(App *app, Tab *t, f32 x, f32 y, u32 clicks, bool extend);
void markdown_mouse_drag(Tab *t, f32 x, f32 y);
void markdown_mouse_up(App *app, Tab *t, f32 x, f32 y);
// The selection of the page, as text.
bool markdown_has_selection(const Tab *t);
void markdown_select_all(Tab *t);
Str markdown_selected_text(const Tab *t, Arena *arena);
// For tests: all the text of the page as a copy of it would be, and how many flowcharts
// it draws.
Str markdown_page_text(const Tab *t, Arena *arena);
u32 markdown_diagrams(const Tab *t);
bool markdown_copy(Tab *t);
void markdown_view_free(Tab *t);
// Switches a tab between the text and how it reads, staying at the same place.
void markdown_toggle(App *app, Tab *t);
// Colors the code of a block in the language its fence names: a SyntaxStyle
// for each byte of `code`, left as it is when the language is not known.
void markdown_code_styles(App *app, Str language, Str code, u8 *styles);

// hints.c: shortcut hints. While they are on, each button drawn with an action has the key of
// that action shown over its corner, in a badge; buttons whose action has no key have none.
// A button that has an action, drawn this frame.
void app_hint(App *app, RectF rect, const char *action);
void hints_begin(App *app); // at the start of a frame
void hints_draw(App *app);  // over everything else
void hints_toggle(App *app);

// keycast.c
void keycast_key_event(App *app, u32 mods, u32 key);
void keycast_mouse_event(App *app, u32 mods, u32 button);
void keycast_tick_app(App *app);
void keycast_draw(App *app); // over everything else
void keycast_toggle(App *app);
// Whether keys are shown, each bubble with its opacity, and the font: its size and the
// file found for the setting, or "system". One per line, for the scripts' keycast-state.
Str keycast_state_text(App *app, Arena *arena);

// hot_exit.c: with "hot_exit", the text of every file with unsaved changes and of every
// untitled tab is kept in a folder beside the session (workspace/hot_exit.h), written a moment
// after an edit and again when the workspace shuts down, and brought back at the next start.
// Whether a start brings kept texts back: it has a session to restore.
bool hot_exit_restores(const App *app);
// Whether leaving the project loses nothing of this document: it has unsaved changes, and
// they are kept. Such a document is not asked about. Ask after hot_exit_flush.
bool hot_exit_keeps(const App *app, const OpenDoc *od);
// Writes the texts that are due, and removes those of documents that no longer need one.
void hot_exit_tick(App *app);
// Before leaving is decided: every text that can be kept is on disk when this returns, and
// one that could not be written no longer counts as kept.
void hot_exit_flush(App *app);
// The workspace shuts down: the same, and from now on documents let go keep their texts.
void hot_exit_closing(App *app);
// Whether a text is kept for the file at this absolute path.
bool hot_exit_has(const App *app, const char *abs);
// A document just read from `abs`, which nothing holds yet, takes the text kept for it. True
// when it did: hot_exit_adopted then says so of the OpenDoc made for it.
bool hot_exit_doc_opened(App *app, Document *doc, const char *abs);
void hot_exit_adopted(OpenDoc *od);
// The same for a file read on the thread pool, once its text is in.
void hot_exit_doc_loaded(App *app, OpenDoc *od);
// The untitled tab kept under this number, in the active pane: a tab on its document when
// it is open already. NULL, with a note for the status bar, when its text is not there.
Tab *hot_exit_open_untitled(App *app, u32 id);
// After the session's tabs: every text still kept gets a tab.
void hot_exit_restore(App *app);
// The document was saved, or takes another path: its kept text goes.
void hot_exit_forget(App *app, OpenDoc *od);
// The document is let go: its kept text goes with it, unless the workspace is shutting down.
void hot_exit_doc_dropped(App *app, OpenDoc *od);
// Whether the document goes at shutdown with its text kept: its undo is then kept too.
bool hot_exit_kept_at_exit(const App *app, const OpenDoc *od);
// A test's "hold-hot-exit": on, the texts to keep wait to be written; off, those waiting are
// written newest first, then finished oldest first, the order in which a late write would do
// the most harm. hot_exit_flush also lets them go first.
void hot_exit_hold(App *app, bool on);
// For application tests: the folder of the kept texts, and their names in order, ", " between.
Str hot_exit_folder(const App *app, Arena *arena);
Str hot_exit_state_text(App *app, Arena *arena);

// autosave.c: "autosave" and the rules of .editorconfig files.
void autosave_tick(App *app);
u32 autosave_wait_ms(App *app, u32 ms);
// Whether the window has the keyboard: a test's or a script's word, else the window's own; a
// hidden window counts as having it.
bool app_window_focused(App *app);
// The rules of the .editorconfig files above a document's file, read again when its name, the
// "editorconfig" setting or app->ec_generation changed since they were last read; all unset
// for a document that is not a local file or when the setting is off.
const EditorConfig *editorconfig_rules(App *app, OpenDoc *od);
// Only the indentation, line endings and encoding the rules specify are changed.
void editorconfig_indent(App *app, OpenDoc *od, u32 *indent, u32 *tab, bool *use_tabs);
void editorconfig_file_format(const EditorConfig *ec, Document *doc);
// The encoding and byte order mark the file's "charset" rule makes of the document as it is.
// False when no rule names one.
bool editorconfig_charset(const EditorConfig *ec, const Document *doc, Encoding *encoding,
                          bool *bom);

// encoding.c: the encoding of a file. app_choose_encoding lists the encodings, to read the
// active file again as one (Reopen with Encoding) or, with `save`, to write it in one (Save
// with Encoding); app_encoding_action runs "reopen-with-encoding:NAME" and
// "save-with-encoding:NAME", where NAME is an encoding's name, with "-bom" after it for a
// byte order mark, and returns false for any other action.
void app_choose_encoding(App *app, bool save);
bool app_encoding_action(App *app, const char *name);
// The name of a document's encoding, as those actions take it ("utf-8", "utf-16le-bom").
void app_encoding_name(const OpenDoc *od, char *out, usize cap);
// What the status bar says of it; false for UTF-8 without a mark, which is said by nothing.
bool app_encoding_status(const OpenDoc *od, char *out, usize cap);
// True, with the reason in the status bar, when the document's encoding cannot write its
// text: the save that asked must not happen.
bool app_refuse_unencodable(App *app, OpenDoc *od);
// Bytes of a file (from disk, from git, from the local history) as text: read as `od` reads
// its file when that was chosen, else as the settings say. `od` may be NULL.
Str app_decode_like(App *app, Arena *arena, Str raw, const OpenDoc *od);
// A .editorconfig file may have changed: every document reads its rules again when next asked.
void editorconfig_forget(App *app);

// tags.c: closing and renaming HTML, XML and JSX tags, and Emmet.
void tags_typed(App *app, Str s); // after text was typed in the editor
// Expand Selection to Tag in the tab's HTML, XML or JSX; says so in the status bar elsewhere.
void tags_expand_selection(App *app, Tab *t);
void tags_tick(App *app);
// The text at the cursor that is typed in two places at once (linked edits); "" when none is.
const char *tags_linked_text(App *app);
// Whether Tab would expand an Emmet abbreviation before the cursor ("emmet" key context).
bool emmet_tab_applies(App *app);
void act_emmet_expand(App *app, int from_tab, int b);

// tab_switcher.c: Ctrl+Tab, the tabs in the order they were last used.
void act_tab_switcher(App *app, int backward, int b);
// Ctrl let go while the switcher was opened with it held: goes to the tab chosen.
void tab_switcher_mods(App *app, u32 mods);
// Notes which tab is active now, for the order of the switcher (each frame).
void tab_switcher_note_active(App *app);

// macros.c
bool macro_recording(const App *app);
// The steps of the macro last recorded, or of the one being recorded.
u32 macro_step_count(const App *app);
// What a key or a menu is about to run, and what was typed: steps of the macro being
// recorded. Nothing while none is, and nothing of what a macro being played does.
void macro_note_action(App *app, const char *action);
void macro_note_text(App *app, Str text);
// Starts or stops recording; plays the macro last recorded; asks a name and writes it as
// macros/NAME.json; lists the saved macros to run one.
enum { MACRO_TOGGLE_RECORDING, MACRO_PLAY, MACRO_SAVE, MACRO_RUN };
void act_macro(App *app, int what, int b);
// Runs the saved macro of that name. False when there is none, when its file is not a
// macro, and when one of its steps could not run.
bool macro_run_named(App *app, const char *name);
bool macro_enabled(App *app, const char *action);
// The names of the saved macros, separated by blanks.
Str macro_saved_text(Arena *arena);

// zen.c
void act_zen(App *app, int a, int b);

// modal_editing.c
// A key press, or typed text, for the editor with the keyboard in a keymap `context`: true when
// modal editing took it.
bool modal_editing_key(App *app, const char *context, u32 mods, u32 key, u32 key_char);
bool modal_editing_text(App *app, const char *context, Str text);
void modal_editing_settings(App *app); // the settings changed
void modal_editing_tick(App *app);
u32 modal_editing_wait_ms(App *app, u32 ms);
void modal_editing_view(App *app, Tab *t); // before the tab is drawn
// The mode for the status bar ("NORMAL", "INS"...), empty when modal editing is off; *line is
// the command being written, or the command line itself when *command.
Str modal_editing_status(App *app, Arena *arena, Str *line, bool *command);
void modal_editing_tab_free(Tab *t);
void modal_editing_shutdown(App *app);
void act_modal_editing(App *app, int a, int b);
void act_modal_mode(App *app, int a, int b);
// Leaves zen mode, putting the docks and the window back as they were; nothing when it is off.
void zen_leave(App *app);
// What the settings say, and what zen mode takes away from it while it is on.
bool zen_tab_bar_shown(const App *app);
bool zen_status_bar_shown(const App *app);
// The settings' look, less what zen mode hides: line numbers and the gutter's marks.
void zen_apply_look(App *app);
// The part of a pane's content a text view takes: all of it, or the column in the middle.
RectF zen_text_rect(App *app, const Pane *p, RectF content);
// The status bar hidden by zen mode comes back while the pointer is at the bottom of the window.
void zen_mouse_move(App *app, f32 x, f32 y);

// tray.c: the icon in the system's menu bar (macOS), "windows.menu_bar_icon".
// Shows or takes away the icon as the setting of the window in front says, and keeps the
// number beside it. Once for every turn of the main loop; nothing in a hidden run.
void tray_tick(Wye *wye);
// The items of the icon's menu, kept until asked again (a TrayMenu; `user` is the Wye): the
// threads that are not idle, the windows, what opens another, Quit.
u32 tray_menu(void *user, const MenuItem **items);
// How many threads of the process want the person: the number beside the icon.
u32 tray_count(Wye *wye);
// Chooses the item of the menu with that title, as a click on it would, for scripted tests;
// false when the menu has none.
bool tray_choose(App *app, const char *title);
// For the documentation's pictures: the icon with its number and its menu open, as the
// system draws them, saved as a BMP file. In a hidden run the icon is shown for as long as
// that takes. False where there is no such icon, or the file was not written.
bool tray_shot(Wye *wye, const char *path);
void tray_shutdown(Wye *wye);

// about.c
void act_about(App *app, int a, int b);
void about_draw(App *app);
// True when the open panel took the event.
bool about_event(App *app, const Event *ev);
// "0.6.0+release.7.c976cc0a1b2c"
void about_version(char *out, usize cap);

// cleanup.c
// The first call of the process measures the files Wye keeps. Any measure that finds them gone
// over "storage.limit_mb" warns in the status bar.
void cleanup_tick(App *app);
// Measures them again, in the background.
void cleanup_measure(App *app);
// "6.4 MB", or "2.6 GB, over the limit of 50 MB" and true.
bool cleanup_usage_text(const App *app, char *out, usize cap);
void act_clean_up_files(App *app, int a, int b);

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
// Opens a context menu made by the caller: "-" as a label is a separator.
typedef struct MenuRowDef {
    const char *label, *action;
} MenuRowDef;
void menus_open_rows(App *app, f32 x, f32 y, const MenuRowDef *rows, usize count);
// For tests: the open context menu's rows as text, and where a row is.
Str menus_context_text(App *app, Arena *arena);
RectF menus_context_row(App *app, Str label);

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
    FILE_DUPLICATE,
    FILE_CUT,
    FILE_COPY,
    FILE_PASTE,
};
// Moves a file or folder into a folder, or copies it there. Nothing is written over: a move
// onto a taken name is refused, a copy takes the name "name copy". Says what happened in the
// status bar.
bool files_transfer(App *app, const char *from, const char *dir, bool copy);
void act_file(App *app, int what, int b);
// The list of recent folders read again from the configuration folder, where every project of
// the process and every other Wye writes it.
void files_recent_reload(App *app);
// A file a command opens for a person to fill in (tasks.json, launch.json, settings.json):
// made with `text` when it is not there. False, with why in the status bar, when it is not
// there and cannot be made, so that the command does not open a file that does not exist.
bool files_make_starter(App *app, const char *path, Str text);
// Lets go of what the window's list of projects kept (asked.projects).
void files_project_list_free(App *app);
// The file a command is about: the file tree's selection while the tree has
// the focus, the active tab's file otherwise. False when there is none.
bool files_target(App *app, Arena *arena, Str *abs, bool *is_dir, bool *is_root);

// large_files.c
// A document for a file of info.size bytes that is read on the thread pool, or NULL (and
// *load NULL) when it is small enough to be read at once. The document is empty and refuses
// edits until large_tick has moved the text in.
Document *large_doc_new(App *app, const char *abs, FileInfo info, DocLoad **load);
// Sets od->large from the size and makes the text read-only when it is that large.
void large_doc_added(App *app, OpenDoc *od, u64 bytes);
// Starts loads (unless held), and moves the text of finished ones into their documents.
void large_tick(App *app);
// Whether a load is running: settling waits for it. Loads held by a test are not.
bool large_loading(const App *app);
// The load's place in the tab, instead of the text; false when the document is loaded.
bool large_draw(App *app, Tab *t, RectF area);
// What the status bar says about the active document: "loading 42%", "large file: ...".
Str large_status(App *app, const OpenDoc *od, Arena *arena);
// "true"/"false", and "no", "plain", "read-only" or "plain, read-only", for app_query.
Str large_query(const OpenDoc *od, bool loading, Arena *arena);

// assist.c
void assist_init(App *app);
void assist_shutdown(App *app);
void assist_tick(App *app);
void assist_draw(App *app);
// Reads "lsp" from the settings file and reconnects the documents if it changed.
void assist_configure(App *app, const JsonValue *settings);
void assist_attach(App *app, OpenDoc *od);
void assist_detach(App *app, OpenDoc *od);
// The document is about to be freed: nothing of the assistant names it after.
void assist_doc_dropped(App *app, const OpenDoc *od);
void assist_tab_closed(App *app, Tab *tab);
// After typing in the active editor.
void assist_typed(App *app, Str text);
void assist_close(App *app); // the menu and the popups
bool assist_mouse_down(App *app, const Event *ev);
// The wheel over a box of documentation scrolls it. False when it is elsewhere.
bool assist_scroll(App *app, const Event *ev);
// Go > Open Link while a hover or completion documentation shows links: opens the one there
// is, or lists them. False when the documentation shows none.
bool assist_open_doc_link(App *app);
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
// Opens the person's snippets file of the active file's language, made from a template.
void act_configure_snippets(App *app, int a, int b);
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
// Applies an edit a server sent; places: how many edits were made. False when it was refused.
bool assist_apply_edit(App *app, const LspWorkspaceEdit *we, u32 *places);
// The snippets of the person, of the project and Wye's own templates.
const UserSnippets *assist_snippets(App *app);
// Expands a snippet's body at the cursor of `t`, over the `before` bytes before it.
void assist_insert_snippet(App *app, Tab *t, u32 before, Str body);
// The rename picker, with a name to start from.
void assist_ask_rename(App *app, Str name);

// lsp_more.c: what more the language servers offer. The other uses of the name at the cursor,
// a server's notes after lines (code lenses) and its links, folds and wider selections from the
// server where the language has no grammar, who calls a function and what it calls,
// supertypes and subtypes, formatting a selection or as one types, renames the server prepares,
// and the servers told about files that change on disk or are renamed.
typedef struct LspMore LspMore; // per document, behind OpenDoc.more
void lspx_tick(App *app);
void lspx_doc_free(OpenDoc *od);
// The ranges to tint: the uses of the name at the cursor.
const MarkRange *lspx_highlights(const OpenDoc *od, u32 *count);
// What the code lenses of a row say, "1 reference | Run"; NULL when it has none.
const char *lspx_lens(const OpenDoc *od, u32 row);
// The lines that have code lenses to show, in order.
const u32 *lspx_lens_lines(const OpenDoc *od, u32 *count);
// A click on the band of a line's code lenses runs the one it has, or lists them.
bool lspx_lens_click(App *app, Tab *t, f32 x, f32 y);
// After a character was typed in a tab: formatting by the server if it asks for that one.
void lspx_typed(App *app, Tab *t, char c);
// The fold of the cursor's line from the server's ranges; false when it has none for this file
// (the language has a grammar, or the server gave none) and the editor's own folding applies.
bool lspx_toggle_fold(App *app, Tab *t);
// A wider (or narrower) selection from the server's ranges; false as for folds.
bool lspx_select(App *app, Tab *t, bool smaller);
// Asks a server that prepares renames whether the name at offset can be renamed, while the
// rename picker shows `word`: the answer closes the picker, or puts the server's name in it.
// False when nothing was asked.
bool lspx_prepare_rename(App *app, Tab *t, OpenDoc *od, u32 offset, Str word);
// Before a file or folder of the project is renamed or moved: the edits servers want (imports),
// waited for a moment. After: the servers are told.
void lspx_will_rename(App *app, const char *from, const char *to, bool folder);
void lspx_did_rename(App *app, const char *from, const char *to, bool folder);
// Opens what a link points at: a file: URI in Wye (#L12 at that line), a web address in the
// browser; anything else is refused with a message.
void lspx_open_target(App *app, Str target);
// From a watcher's thread: paths below the project's folder changed.
void lspx_paths_changed(App *app, const char *const *paths, u32 count);
// Opens the link the server reports at an offset of a tab; false when there is none.
bool lspx_open_link_at(App *app, Tab *t, u32 offset);
// The colors the document's server finds in the text (textDocument/documentColor), in its
// order: how many, with a number that changes when they do; where one is now; and the color
// written at an offset, false when none is.
u32 lspx_colors(const OpenDoc *od, usize *version);
u32 lspx_color_offset(const OpenDoc *od, u32 index);
bool lspx_color_at(const OpenDoc *od, u32 offset, Color *out);
// The links the document's server reports, for the view to underline: how many, and where
// the one at `index` is now.
u32 lspx_link_count(const OpenDoc *od);
void lspx_link(const OpenDoc *od, u32 index, u32 *start, u32 *end);
void act_lspx(App *app, int what, int b);

// spell.c: spell checking of comments, strings and text (workspace/spell.h does the words).
struct SpellWord;
// Reads the dictionaries again, in the background, after the settings were read.
void spell_configure(App *app);
void spell_shutdown(App *app);
// The misspelled words of the bytes [start, end) of a view's text, with their styles (NULL for
// none), except the one ending at `typing`, which is still being written.
u32 spell_marks(const EditorView *view, const Rope *rope, u32 start, u32 end, const u8 *styles,
                u32 typing, Arena *arena, struct SpellWord **out);
// Whether the word at offset of a tab is misspelled, and where it is.
bool spell_misspelled_at(App *app, Tab *t, u32 offset, u32 *start, u32 *end);
// The misspelled words of the active tab, comma separated (the test query "misspelled").
Str spell_misspelled_list(App *app, Arena *arena);
bool spell_enabled(App *app, const char *action);
void act_spell(App *app, int what, int b);
enum { SPELL_SUGGEST, SPELL_ADD, SPELL_ADD_PROJECT, SPELL_NEXT, SPELL_PREVIOUS, SPELL_TOGGLE };
enum {
    LSPX_INCOMING_CALLS,
    LSPX_OUTGOING_CALLS,
    LSPX_SUPERTYPES,
    LSPX_SUBTYPES,
    LSPX_FORMAT_SELECTION,
    LSPX_CODE_LENS,
    LSPX_OPEN_LINK,
};

// The debugger, collaboration, agent and extensions panels share one shape. Each file keeps its
// state behind the pointer of its name in App, and offers:
//
//   X_init, X_shutdown    with the workspace (a project switch runs both)
//   X_configure           the settings file was read; NULL when there is none
//   X_tick                once per loop
//   X_panel_draw          the sidebar shows the panel: draw it in `area`
//   X_panel_click         a press of the left or middle button inside it
//   X_panel_scroll        the wheel, in pixels
//   X_panel_context       the right button: open a menu with menus_open_rows
//   X_editor              the field that receives typing while the panel has
//                         the focus, or NULL
//   X_enabled             whether one of its actions can do something now
//   act_X                 its actions, by the numbers below

// color_picker.c: a color of the text, or a new one, chosen in the picker.
void act_pick_color(App *app, int a, int b);
// A click on the square of color drawn before a color in a stylesheet opens the picker on it.
bool color_picker_swatch_click(App *app, Tab *t, f32 x, f32 y);
// Where the square of the nth color (from 1) of the text in front is, for a script's
// `swatch N`.
bool color_picker_swatch_target(App *app, u32 n, f32 *x, f32 *y);
// How tall the body under the field is, and its drawing.
f32 color_picker_height(App *app);
void color_picker_draw(App *app, RectF body);
bool color_picker_mouse_down(App *app, f32 x, f32 y);
bool color_picker_mouse_drag(App *app, f32 x, f32 y);
void color_picker_mouse_up(App *app);
// Where a point of the body is, for a script's `color-square S,V`, `color-hue H`,
// `color-alpha A`.
bool color_picker_target(App *app, Str kind, Str arg, f32 *x, f32 *y);
// "closed", or the field's text and the hue, saturation and value shown (application tests).
Str color_picker_text(App *app, Arena *arena);

// bookmarks.c: lines marked to come back to (workspace/bookmarks.h), kept per project.
void bookmarks_init(App *app);
void bookmarks_shutdown(App *app);
void bookmarks_tick(App *app);
// The document is about to be freed: its bookmarks keep their rows.
void bookmarks_doc_dropped(App *app, const OpenDoc *od);
// Whether a row of a file has a bookmark, and the drawing of its mark in the gutter.
bool bookmark_on_row(const OpenDoc *od, u32 row);
void bookmark_draw_mark(Renderer *r, RectF at);
bool bookmarks_enabled(App *app, const char *action);
enum {
    BOOKMARK_TOGGLE,
    BOOKMARK_NEXT,
    BOOKMARK_PREVIOUS,
    BOOKMARK_LIST,
    BOOKMARK_CLEAR_FILE,
    BOOKMARK_CLEAR_ALL,
};
void act_bookmark(App *app, int what, int arg);
// Every bookmark as "path:line; ...", paths relative to the project (application tests).
Str bookmarks_text(App *app, Arena *arena);

// collab.c: sharing a project over the network.
void collab_init(App *app);
void collab_shutdown(App *app);
void collab_configure(App *app, const JsonValue *settings);
void collab_tick(App *app);
void collab_panel_draw(App *app, RectF area);
void collab_panel_click(App *app, const Event *ev);
void collab_panel_scroll(App *app, f64 dy);
void collab_panel_context(App *app, const Event *ev);
Editor *collab_editor(App *app);
bool collab_enabled(App *app, const char *action);
enum {
    COLLAB_PANEL,
    COLLAB_SHARE,
    COLLAB_JOIN,
    COLLAB_LEAVE,
    COLLAB_FOLLOW,
    COLLAB_COPY_INVITE,
    COLLAB_TOGGLE_READ_ONLY,
    COLLAB_SELECT, // b: 1 the next person, -1 the previous
    COLLAB_OPEN_REMOTE,
};
void act_collab(App *app, int what, int b);
// "open-remote-project:TARGET" (collab/remote.h): opens it without asking.
void collab_open_remote(App *app, const char *target);
// In a remote project, the program a terminal runs instead of a local shell: a login shell
// in the remote folder, or one that runs `command`. False when the project is not remote.
bool collab_remote_shell(App *app, Arena *arena, Str command, char ***argv);
// "user@host:/path" while a remote project is open, else NULL.
const char *collab_remote_label(App *app);
// The remote project's target while one is open, else NULL.
struct RemoteTarget;
const struct RemoteTarget *collab_remote_target(App *app);
// A guest's documents are the host's files: these are where the rest of the
// application asks. All are harmless when nothing is shared.
bool collab_is_guest(const App *app);
bool collab_is_remote(const OpenDoc *od);
bool collab_remote_dirty(const OpenDoc *od, bool *dirty);
bool collab_read_only(App *app, const OpenDoc *od);
// True when the path is a file of the host: *tab is its tab, or NULL while it loads.
bool collab_open_path(App *app, const char *path, Tab **tab);
void collab_doc_dropped(App *app, OpenDoc *od);
bool collab_save(App *app, OpenDoc *od);
// True when it took the snapshot: a guest's tree shows the host's files.
bool collab_keep_scan(App *app, ProjectSnapshot *snap);
void collab_input(App *app, const Event *ev);
// The same for following the agent (agent.c). agent_input, before an event is handled, says
// whether it may be the person doing something in the editors; agent_acted, after it, ends
// the following when it was.
bool agent_input(App *app, const Event *ev);
void agent_acted(App *app);
// kind is a SessionLspKind. 0 when the document is not the host's.
u64 collab_lsp_request(App *app, Tab *t, int kind, u32 offset, char trigger);
void collab_definition(App *app, Tab *t, u32 offset);
u32 collab_diagnostics(const OpenDoc *od, Arena *arena, LspDiagnostic **out);
struct SessionCompletion;
void assist_remote_hover(App *app, u64 request, Str text);
void assist_remote_completion(App *app, u64 request, const struct SessionCompletion *items,
                              u32 count, bool incomplete);

// extensions.c: extensions.
void ext_init(App *app);
void ext_shutdown(App *app);
void ext_configure(App *app, const JsonValue *settings);
void ext_tick(App *app);
struct WebSearchProvider;
// The web search services of the extensions that are on (ext/extension.h), as a search takes
// them; returns how many, `cap` at most.
u32 ext_search_providers(App *app, struct WebSearchProvider *out, u32 cap);
void ext_panel_draw(App *app, RectF area);
void ext_panel_click(App *app, const Event *ev);
void ext_panel_scroll(App *app, f64 dy);
void ext_panel_context(App *app, const Event *ev);

// refactor.c: Wye's own Python tools.
// The document's problems: its language server's (`lsp`, or the host's for a shared one) and
// Wye's own inspections, sorted by where they start.
u32 app_diagnostics(App *app, OpenDoc *od, const LspDoc *lsp, Arena *arena, LspDiagnostic **out);
// The problems of the active text as "row:col message; ...", for tests.
Str refactor_problems_text(App *app, Arena *arena);
// Fixes of the inspections between start and end, as code actions; returns how many.
u32 refactor_code_actions(App *app, Tab *t, u32 start, u32 end, Arena *arena, const JsonValue **out,
                          u32 cap);
// The SNIPPET_CONTEXT bits at `at` in `text` (every one outside Python).
u32 templates_context(App *app, Tab *t, Str text, u32 at);
// Postfix templates for the text before `at`, as completion items.
u32 templates_postfix(App *app, Tab *t, Str text, u32 at, Arena *arena, LspCompletionItem **out);
// Tab expands a template: one's abbreviation is before the cursor, where it may be expanded.
bool template_tab_applies(App *app);
void act_extract_method(App *app, int a, int b);
void act_change_signature(App *app, int a, int b);
void act_move_definition(App *app, int a, int b);
void act_expand_template(App *app, int from_tab, int b);
void act_insert_template(App *app, int a, int b);
void act_surround_with_template(App *app, int a, int b);
// Whether one of refactor.c's actions, or Code Actions for its fixes, can be used now.
bool refactor_enabled(App *app, const char *action);
void refactor_doc_free(OpenDoc *od);
void refactor_shutdown(App *app);

// outline.c: the symbols of a file, the Outline panel and the breadcrumbs.
// The outline of a document, recomputed when its syntax tree changes; NULL without one.
const Outline *outline_of(OpenDoc *od);
// The code cells of a document (language/cells.h), as of its last parse; NULL without syntax.
const CodeCells *cells_of(OpenDoc *od);
void outline_doc_free(OpenDoc *od);
void outline_panel_draw(App *app, RectF area);
void outline_panel_click(App *app, const Event *ev);
void outline_panel_scroll(App *app, f64 dy);
// Typed text goes into the panel's filter while it has the keyboard.
void outline_type(App *app, Str text);
enum { OUTLINE_PANEL, OUTLINE_NEXT, OUTLINE_PREVIOUS, OUTLINE_OPEN, OUTLINE_ERASE, OUTLINE_ESCAPE };
void act_outline(App *app, int what, int b);
f32 crumbs_height(const App *app);
void crumbs_draw(App *app, Pane *p);
bool crumbs_click(App *app, Pane *p, f32 x, f32 y);
Editor *ext_editor(App *app);
bool ext_enabled(App *app, const char *action);
enum {
    EXT_PANEL,
    EXT_INSTALL,
    EXT_RELOAD,
    EXT_REMOVE,
    EXT_MOVE,          // the panel's selection, by b
    EXT_BROWSE,        // the registry's extensions, to install one
    EXT_CHECK_UPDATES, // the registry asked for newer versions of the installed ones
    EXT_UPDATE,        // the panel's extension, to the registry's version
    EXT_TOGGLE,        // the panel's extension, turned off or on
};
void act_ext(App *app, int what, int b);
// An extension's command, "ext:<extension>.<command>" without the prefix.
bool ext_action_exists(App *app, const char *name);
bool ext_run_action(App *app, const char *name);
// The commands of every extension, for the palette, the keymap and the menus.
typedef struct ExtCommandInfo {
    const char *action; // "ext:<extension>.<command>"
    char title[64], owner[64];
    char keys[40]; // the shortcut it asks for; may be empty
    char menu[32]; // the menu it asks to be in; may be empty
} ExtCommandInfo;
u32 ext_command_count(App *app);
bool ext_command_at(App *app, u32 index, ExtCommandInfo *out);
// The "lsp" settings with the servers of extensions' languages put before
// what the person wrote, which is applied on top.
const JsonValue *ext_lsp_config(App *app, const JsonValue *user, Arena *arena);
// The file of a theme an extension brings. False when none has that name.
bool ext_theme_path(App *app, Str name, char *out, usize cap);
// The same for an icon theme.
bool ext_icon_theme_path(App *app, Str name, char *out, usize cap);
// Adds the themes (or the icon themes) of the extensions that are on to a list of the ones to
// choose from, in the order "theme" looks for them.
void ext_theme_choices(App *app, bool icons, ThemeChoices *list);
// A folder chosen in the dialog of "install-extension": true when it was
// taken as the extension to install.
bool ext_take_folder(App *app, const char *path);
// The installed extensions, "example 1.0.0, quill 0.1.0 (off) (update 0.2.0)", for the test
// query "extensions".
Str ext_summary(App *app, Arena *arena);
// "install-extension:<folder>": the same without a dialog.
void ext_install_folder(App *app, const char *path);
// workspace.c: reads settings, keymap and theme again now (extensions add to them).
void app_reload_config(App *app);
// defaults.c: the default settings, as Open Default Settings shows them.
Str app_default_settings(App *app, Arena *arena);

// settings_view.c: the Settings tab, every setting with a control, written into settings.json
// with the file's comments and layout kept (base/jsonc_edit.h).
enum {
    SETTINGS_VIEW_OPEN,
    SETTINGS_VIEW_FOCUS_SEARCH,
    SETTINGS_VIEW_RESET,     // the row being edited, or under the pointer, back to its default
    SETTINGS_VIEW_EDIT_JSON, // settings.json opened at that row's key
    SETTINGS_VIEW_APPLY,     // what the field holds, written
    SETTINGS_VIEW_ESCAPE,    // the field closed, else the search emptied
    SETTINGS_VIEW_LANGUAGE,  // choose the language whose settings are shown
    SETTINGS_VIEW_SCROLL,    // b: ±1 a line, ±2 a page
};
void act_settings_view(App *app, int what, int b);
bool settings_view_enabled(App *app, const char *action);
// "choose-theme" and "choose-icon-theme": the list of the themes there are, the one selected
// in it drawn at once; Enter writes it to settings.json, anything else goes back.
void act_choose_theme(App *app, int icons, int b);
// "choose-theme:NAME": that theme written to settings.json, when there is one of that name.
void settings_view_set_theme(App *app, Str name, bool icons);
// Writes a value of a setting to settings.json, as typed in its row (`key` dotted).
void settings_view_set(App *app, const char *key, Str value);
// Keeps the theme drawn the one selected in an open list of themes; once a frame.
void settings_view_tick(App *app);
bool settings_view_is(const Tab *t);
// A value of the menu of the row last opened ("settings-choose:N").
void settings_view_choose(App *app, u32 index);
void settings_view_draw(App *app, Tab *t, RectF area);
bool settings_view_update(App *app, Tab *t);
void settings_view_mouse_down(App *app, Tab *t, const Event *ev);
void settings_view_mouse_up(App *app, Tab *t, f32 x, f32 y);
void settings_view_mouse_move(App *app, f32 x, f32 y);
void settings_view_scroll(App *app, Tab *t, const Event *ev);
// The field that has the keys while the tab is shown (the search, or a value), or NULL.
Editor *settings_view_editor(App *app);
// "settings-field" while a value is edited, else "settings".
const char *settings_view_context(App *app);
void settings_view_tab_free(App *app, Tab *t);
void settings_view_shutdown(App *app);
// For tests: the rows shown as "key = value", and where a part of the tab is (see the comment
// of settings_view_target); the keys of the defaults no row covers, or "none".
Str settings_view_state(App *app, Arena *arena);
bool settings_view_target(App *app, Str what, Str arg, RectF *out);
Str settings_view_unlisted(App *app, Arena *arena);
Str settings_view_absent(App *app, Arena *arena);

// panels.c
void panels_layout(App *app);
void panels_draw(App *app);
// Mouse press outside the text views. True when a panel took it.
bool panels_mouse_down(App *app, const Event *ev);
// panels.c: the action of the row under (x, y) in a pane with no tab, or NULL; a recent
// project's row gives "open-project:FOLDER", in arena.
const char *pane_hint_at(const Pane *p, f32 x, f32 y, Arena *arena);
// The pointer's shape at x, y: an arrow, or what says that an edge drags.
MouseCursor panels_cursor_at(App *app, f32 x, f32 y);
Pane *pane_at(Pane *pane, f32 x, f32 y);
// The pane under a point, the dock included.
Pane *app_pane_at(App *app, f32 x, f32 y);
// Moves a tab to a place in a pane (the same or another), on its side of the pinned ones.
// A pane left empty goes away. Tabs do not move between the dock and the editors.
bool app_move_tab(App *app, Pane *from, u32 index, Pane *to, u32 at);
// Moves a tab of this window's editor panes to another window of the project: into `pane` of
// it at `at`, or its active pane when `pane` is NULL; `to` NULL makes a new window for it. The
// window it went to is brought to the front. False, with the reason in the status bar, when
// the tab stays: a tab of the dock, or the only tab of a window asked to make another.
bool app_move_tab_to_window(App *app, Pane *from, u32 index, AppWindow *to, Pane *pane, u32 at);
// Splits target at an edge (DOCK_LEFT...) and moves the tab into the new half.
bool app_split_with_tab(App *app, Pane *from, u32 index, Pane *target, DockSide edge);
// Dragging tabs by their titles (panels.c): the drop and what is drawn meanwhile.
void tab_drag_move(App *app, f32 x, f32 y);
void tab_drag_drop(App *app, f32 x, f32 y);
void tab_drag_draw(App *app);

// The APIs of the larger areas, kept apart so that this file stays readable.
#include "app/app_git.h"
#include "app/app_ai.h"
#include "app/app_data.h"
#include "app/app_tools.h"

#endif
