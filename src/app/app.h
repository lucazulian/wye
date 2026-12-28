// app: the editor executable. Shared declarations for its source files.
//
//   main.c         start-up, event loop, input routing, scripted input
//   workspace.c    documents, panes and tabs, project, settings, session, actions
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
//   defaults.c     the default settings and keys, as read-only tabs
//   assist.c       what language servers offer: completion (with user snippets), hover...
//   lsp_more.c     more of it: highlights, code lenses, links, hierarchies, file renames...
//   spell.c        spell checking: dictionaries, the words each view marks, suggestions
//   debug.c        the debugger: breakpoints, stack, variables, console
//   device.c       a board on USB: flashing a UF2 file, choosing a serial monitor's port
//   collab.c       sharing a project with other people, and joining one; remote projects
//                  over ssh and in containers (collab/remote.h)
//   agent.c        inline completions and the agent panel
//   control.c      the control socket, and its client `wye ctl`
//   control_mcp.c  `wye ctl mcp`: the browser's tools as an MCP server for an external agent
//   predict.c      edit predictions: what a local model would change next
//   extensions.c   extensions: languages, themes and commands added at run time
//   ext_run.c      an extension's function run on the thread pool, answered and applied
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
#include "workspace/python_env.h"
#include "workspace/conflict.h"
#include "workspace/disk_usage.h"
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

typedef struct ViewBand {
    u32 row, conflict;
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
    // The squares of color of a stylesheet (color swatches): whether this view has them,
    // and the text edits they account for.
    bool swatches;
    u32 swatch_count;
    usize swatch_edits;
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
    // A band of one row above the first line of each conflict, for its buttons (conflicts.c),
    // in the order of the text: the display row it is above, and the conflict's index.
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
    int drag; // 0 none, 1 by character, 2 by word, 3 by line, 4 by column, 5 in the minimap
    DisplayPoint col_tail; // where an Alt-drag column selection started
    f32 drag_x, drag_y;
    char composing[256]; // text being composed by an input method
    // Geometry of the last layout, in framebuffer pixels.
    RectF area;
    f32 gutter_w, text_x, cell_w, line_h;
    f32 blame_w; // the part of gutter_w that is the blame column; 0 without one
    // The minimap ("minimap": { "show": "always" }): where it is (no width: there is none),
    // the first row it showed in the last frame and the height of one of its lines.
    RectF minimap;
    u32 minimap_first;
    f32 minimap_line;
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
    Syntax *syntax;      // the document's syntax tree, shared by its views
    u64 syntax_seen;     // generation of the tree last drawn
    char *path;          // absolute; NULL for a file that was never saved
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
    // Extensions' events (ext_run.c).
    u64 will_save;         // a save waiting for the will-save handlers: their turn; 0 for none
    bool ext_opened;       // "open" was fired for it
    u32 ext_seen;          // the edits of this replica "change" was fired for
    u32 ext_typed;         // those there were at the last look
    u64 ext_change_due_ns; // when the text has been left alone long enough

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
    PICK_SECRET,          // a password: typed into `secret`, drawn as dots, wiped once used
} PickerKind;

typedef struct PickItem {
    char label[320];
    char detail[64];
    char sub[200]; // a second, dimmer line under the label, in a picker with two_lines
    u8 icon;       // a UiIcon + 1 before the label; 0 for none
    i32 score;
    u32 ref; // what the item stands for: action index, entry index, choice number
} PickItem;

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
    bool search_sub; // a list whose items are also found by their second line
    const char *tabs[4];
    u32 tab_count, tab;
    void (*on_tab)(App *app, u32 tab); // called when another tab is chosen
    char header[64];
    char create_hint[64];
    RectF anchor;
    RectF rect, list, tab_rects[4];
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

// One key press, or a sequence of two ("cmd-k cmd-s"): then mods1 and key1 are the first press
// and mods and key the second; key1 is 0 for a single press.
typedef struct Binding {
    u32 mods1, key1;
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
    FontSet *fonts;    // the text's
    FontSet *ui_fonts; // lists, tabs, bars and menus; the same set unless the settings differ
    // Parts of the window with a font of their own in the settings; otherwise the same set
    // as ui_fonts (term_fonts: as fonts).
    FontSet *tab_fonts, *tree_fonts, *status_fonts, *term_fonts;
    UiLayout layout;
    // The first press of a sequence of keys, waiting for the second (key 0 when none). The text
    // of a key the sequence took is not typed: eat_text drops the text event that follows it.
    struct {
        u32 mods, key;
        char keys[40];
        bool eat_text;
    } chord;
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
    ContextMenu ctx;
    bool about_open;
    int about_button;       // 0 OK, 1 Copy
    RectF about_buttons[2]; // where they were drawn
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
        } spell;              // spell.c: the misspelled word the suggestions are for
        Tab *close_tab;       // workspace.c: the tab with unsaved changes being closed
        char switch_to[4096]; // workspace.c: the folder to open once the unsaved files are dealt
                              // with
        bool recent_in_new_window; // files.c: the list of recent folders opens in a new window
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
    f32 title_inset;    // pixels from its left edge that the buttons take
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
    // the writes started so far; what could not be brought back, to say at the next tick.
    struct {
        bool closing;
        u64 jobs;
        char note[256];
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
    struct ExtRuns *ext_runs;               // ext_run.c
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
    // update.c: the check for a newer Wye and what it found. NULL until it is first needed.
    struct UpdateCheck *update;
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
// The window after `w` in that order, around the end.
AppWindow *wye_window_after(Wye *wye, AppWindow *w, App **app);
// The windows of `app` show its folder from now on: after it was opened, or switched to
// another (workspace.c).
void wye_app_rooted(App *app);
// Writes the list of the process's windows, sessions/windows.json: their folders, where they
// are, which had the keys. Nothing in a run that keeps no session, and nothing while the
// process is closing its windows to quit, which would leave the list empty.
void wye_save_windows(Wye *wye);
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
// Writes the file, without formatting it first.
bool app_save_now(App *app, OpenDoc *od);
// The rest of a save once the extensions' will-save handlers are done: the formatter, then
// the write.
void app_save_handled(App *app, OpenDoc *od);
// A save that was asked for and waits, for the formatter or for extensions.
static inline bool app_save_waits(const OpenDoc *od) {
    return od->format_deadline_ns || od->will_save;
}
// Saves it as the Save command does: formatted first where that is set, written then.
bool app_save_doc(App *app, OpenDoc *od);
// A document for a file that does not exist yet, with no views: written when it is saved.
// NULL when the file exists or is open.
OpenDoc *app_new_file_doc(App *app, const char *path);
// Typing in a field updates what it drives: the matches of the find bar, the list of a
// picker. Once a frame, and after each step of a macro, whose steps have no frame between them.
void app_refresh_fields(App *app);
void picker_open(App *app, PickerKind kind, const char *title, PickAccept accept);
// Opens a list made of picker.all, which the caller has filled.
void picker_open_list(App *app, const char *title, PickAccept accept);
// Chooses one of the picker's tabs, as a click on it does.
void picker_set_tab(App *app, u32 tab);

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

// git.c
void git_tick(App *app);
// Something may have changed: look again shortly.
void git_refresh(App *app);
// The folder git looks at: the project's own, or one added to it (see Git.root).
const char *git_folder(const App *app);
bool git_on_project(const App *app); // that folder is the project's own
void git_doc_free(OpenDoc *od);
GitMark git_mark_at(const OpenDoc *od, u32 row);
// The blame column. Whether a document has one to show (its file is committed and who wrote
// it is known), and a row's cell: false for a row that shows nothing, which is one written by
// the same commit as the row above.
bool git_blame_shown(const OpenDoc *od);
bool git_blame_cell(const OpenDoc *od, u32 row, char *out, usize cap);
// A click in the blame column shows the commit of the row. False when it was not there.
bool git_blame_click(App *app, Tab *t, f32 x, f32 y);
// The changes since the last commit, in order of their rows; none when git does not know the file.
const GitHunk *git_hunks_of(const OpenDoc *od, usize *count);
// The marks an editor's scroll bar shows (editor_view.c); none when it cannot scroll.
usize eview_scrollbar_git(EditorView *view, GitScrollMark *out, usize max);
// The matches of the find bar and the diagnostics marked on the scroll bar, as the settings
// "scrollbar.search_results" and "scrollbar.diagnostics" ask: matches first, then diagnostics,
// each in the order of the text.
usize eview_scrollbar_marks(EditorView *view, ScrollMark *out, usize max);
// What the minimap shows, for tests: false without one; else the rows of the text, the
// first and last row in the strip and the first and last row on screen, all from 1.
bool eview_minimap(EditorView *view, u32 *rows, u32 *first, u32 *last, u32 *top, u32 *bottom);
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
// The color of a file's or a folder's name, from its absolute path: changed, added, in conflict.
Color git_tree_color(App *app, Str abs, bool is_dir, Color normal);
// Adds what changed in a document to a tab of excerpts: around each hunk a few
// lines as they are, the lines of `old` it replaces, and the new ones. `rows`
// is where the lines of the document end. Returns the number of hunks. The
// agent's review uses it too.
u32 git_add_changes(MultiBuffer *m, OpenDoc *od, Str old, const GitHunk *hunks, usize count,
                    u32 rows);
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
    GIT_AMEND,              // the staged changes and the message, into the last commit
    GIT_STAGE_LINES,        // the changed lines of the selection
    GIT_STASH,              // every change, untracked files included, into a new stash
    GIT_STASH_POP,          // a stash chosen from a list: applied, then dropped
    GIT_STASH_APPLY,        // applied, and kept
    GIT_STASH_DROP,         // dropped, after asking
    GIT_MARK_RESOLVED,      // the file of a merge conflict, staged once its markers are gone
    GIT_CONTINUE,           // the merge, rebase, cherry-pick or revert under way
    GIT_ABORT,              // the same, given up after asking
    GIT_LOG,                // the history with its graph, in a tab
    GIT_LOG_SHOW,           // in the log: the commit of the cursor's line, in the review
    GIT_LOG_CHERRY_PICK,    // in the log: that commit, onto the branch checked out
    GIT_LOG_COPY_HASH,      // in the log: its hash, to the clipboard
    GIT_PUSH_FORCE,         // push --force-with-lease, asked first
    GIT_PULL_BY_REBASE,     // pull, with the local commits again on top
    GIT_PULL_BY_MERGE,      // pull, with a merge commit
    GIT_GENERATE_MESSAGE,   // the commit message, asked of the model
    GIT_REBASE_INTERACTIVE, // the list of an interactive rebase, from a commit chosen
    GIT_REBASE_SET,         // b: the RebaseAction the cursor's commit gets
    GIT_REBASE_MOVE,        // b: -1 up, 1 down
    GIT_REBASE_START,       // run the rebase with the list as it is
    GIT_LOG_SEARCH,         // the log again, with only the commits a search finds
    GIT_LOG_COMPARE,        // in the log: the two ends of the selection, compared in a review
    GIT_LINE_HISTORY,       // git log -L of the selected lines, in a terminal
    GIT_MERGE_BRANCH,       // merge a branch chosen from a list into this one
    GIT_REBASE_BRANCH,      // rebase this branch onto one chosen from a list
    GIT_LINE_COMMIT,        // the commit that last changed the cursor's line, in a review
    GIT_TOGGLE_BLAME,       // the blame column, on or off until the settings are read again
};
void act_git(App *app, int what, int b);
// Whether a git action can run now, for the menus.
bool git_enabled(App *app, const char *action);
// The tab of the interactive rebase's list.
bool git_is_rebase(App *app, const OpenDoc *od);
// A document is being closed: what git.c kept about it goes.
void git_doc_closing(App *app, OpenDoc *od);
// The model was asked for a commit message and has not answered yet.
bool git_writing_message(const App *app);
// merge.c: the merge editor, the two sides of a file in conflict beside the file.
enum { MERGE_TOGGLE, MERGE_RESET };
void act_merge(App *app, int what, int b);
bool merge_enabled(App *app, const char *action);
void merge_tab_free(App *app, Tab *t);
// The part of a tab's content the file itself takes: all of it without the editor.
RectF merge_layout(App *app, Tab *t, RectF content);
void merge_draw(App *app, Tab *t);
bool merge_scroll(App *app, Tab *t, const Event *ev);
bool merge_mouse_down(App *app, Tab *t, const Event *ev);
bool merge_query(App *app, Str name, Arena *arena, Str *out);
// The queries "git.message", "git.pull"...: false when the name is not one of them.
bool git_query(App *app, Str name, Str arg, Arena *arena, Str *out);
// The tab is the history of git_log: a context of its own for keys and its menu.
bool git_is_log(App *app, const OpenDoc *od);
// A command that changes the repository, run after the ones before it; `done` is said when it
// worked. The arguments end with NULL.
void git_run_change(App *app, const char *const *args, const char *done);
// Shows the history of a file of the repository in a terminal.
void git_show_history(App *app, Str rel);

// conflicts.c: the regions a merge left in a file, each with a band of buttons above it.
typedef enum ConflictAct {
    CONFLICT_ACT_OURS, // CONFLICT_OURS...CONFLICT_BASE: the same numbers
    CONFLICT_ACT_THEIRS,
    CONFLICT_ACT_BOTH,
    CONFLICT_ACT_BASE,
    CONFLICT_ACT_AGENT, // a thread of the agent is asked to resolve it
    CONFLICT_ACT_NEXT,
    CONFLICT_ACT_PREVIOUS,
    CONFLICT_ACT_NONE, // the rest of a band: nothing
} ConflictAct;
// The conflicts of a document's text as it is now; NULL and 0 for none, and for documents made
// of excerpts.
const ConflictRegion *conflicts_of(OpenDoc *od, u32 *count);
// The band above a conflict, at y, its buttons recorded in view->buttons.
void conflict_draw_band(EditorView *view, Renderer *r, FontSet *fonts, u32 index, f32 y, f32 scale);
// The color behind a row of a conflict, or false when the offset is in none.
bool conflict_row_color(const ConflictRegion *regions, u32 count, u32 offset, Color *out);
// A click on a band; false when it is elsewhere.
bool conflict_click(App *app, Tab *t, f32 x, f32 y);
// The pointer moved: true when it went onto a button of a band, or off one, so the frame is
// drawn again.
bool conflict_hover(App *app, f32 x, f32 y);
// The button of a band under the pointer ("ours", "theirs", "both", "base", "agent"), or "".
const char *conflict_hovered(App *app);
// What names a marker line of a conflict, drawn after its text, and its color; NULL for
// any other line.
const char *conflict_note(const ConflictRegion *regions, u32 count, u32 offset, Color *color);
// Whether an offset is inside a conflict: what a server says about it is not drawn.
bool conflict_holds(const ConflictRegion *regions, u32 count, u32 offset);
// Whether the cursor is in a conflict, or (for the next and previous) the file has one.
bool conflict_enabled(App *app, const char *action);
void act_conflict(App *app, int what, int b);
// The number of conflicts in the active text tab, for app_query.
u32 conflict_count(App *app);

// review.c: a change read file by file against a base, with comments and a guide.
typedef struct Review Review;
// Opens the review tab against a base ("head", "main", "A..B"...), or asks for one when spec is
// NULL. `jump` (may be empty) is a file, relative to the repository, to go to.
void review_open(App *app, const char *spec, Str jump);
void review_tick(App *app);
void review_doc_free(App *app, OpenDoc *od);
// Whether the tab is a review, and then where its text view goes inside the pane.
bool review_is(const Tab *t);
RectF review_layout(App *app, Tab *t, RectF content);
void review_draw(App *app, Tab *t, bool focused);
bool review_mouse_down(App *app, Tab *t, const Event *ev);
// The button let go: a press on the + of the gutter starts its comment.
void review_mouse_up(App *app, Tab *t);
bool review_scroll(App *app, Tab *t, const Event *ev);
// Text typed while a review has the keyboard; true when it was the review's.
bool review_type(App *app, Str text);
Editor *review_editor(App *app);
// The keymap context of FOCUS_REVIEW: "review-comment" or "review-list".
const char *review_context(App *app);
bool review_enabled(App *app, const char *action);
// An edit was refused in the review's excerpts: says why.
bool review_refused(App *app, OpenDoc *od);
// What the review holds, for application tests: the queries named "review.*" (query.c).
bool review_query(App *app, Str name, Str arg, Arena *arena, Str *out, Str *error);
// Where a part of the review's bar is drawn: "branch", "base", "guide", "diff", "files",
// "comments", "unified", "split", "older-side", "newer-side". False when there is no review,
// or it does not show that part.
bool review_target(App *app, Str name, RectF *out);
// For hosting.c. The base of the review as its tab names it, NULL until its files are listed;
// a number that moves whenever a change is marked as read or not; the files and whether each
// is wholly read; a file marked from outside.
const char *review_spec(App *app);
const char *review_top(App *app); // the open review's repository; NULL without a review
u64 review_marks_serial(App *app);
u32 review_file_count(App *app);
Str review_file_state(App *app, u32 index, bool *reviewed);
void review_mark_path_reviewed(App *app, Str path, bool on);
// The service's threads (ReviewComment.host set, rows from 0), in place of those given before;
// returns how many are on files and sides the review has.
u32 review_set_host_threads(App *app, const ReviewComment *threads, u32 count);
// The comments written here and not resolved, copied; and those that were sent, dropped.
u32 review_drafts(App *app, Arena *arena, ReviewComment **out);
void review_drafts_sent(App *app, const u64 *ids, u32 count);

// For review_agent.c. A comment the agent proposes, as the review shows it under its lines.
typedef struct ReviewProposal {
    u32 number;
    Str path;
    bool left;       // on removed lines, numbered as in the older side
    u32 first, last; // lines from 1
    Str text;
    bool rewritten;
} ReviewProposal;
// The proposals still waiting for the person, of the agent's thread about the review open with
// this base, in place of those given before. Copied.
void review_set_proposals(App *app, const char *spec, const ReviewProposal *list, u32 count);
// Makes a proposal a comment of the person's on its lines. False, with why, when the review
// does not show that file, side or lines; for a pull request, lines its diff does not have.
bool review_accept_proposal(App *app, const ReviewProposal *p, Arena *arena, Str *why);
// What the agent is told about the review: what is compared, the files and the diff, at most
// `budget` bytes of it (*cut says whether more was left out); the comments written so far.
Str review_agent_context(App *app, Arena *arena, usize budget, bool *cut);
// What the cursor or the selection of the review is on, for the agent: where (a file and its
// lines, a file, the whole change) and the lines themselves as a diff. False when the review
// is not the active tab.
bool review_selection(App *app, Arena *arena, Str *where, Str *lines);
// What is written in the review's comment on lines being written (empty for none, or for a
// reply), and the comment closed without being added.
Str review_comment_draft(App *app, Arena *arena);
void review_comment_drop(App *app);
// The number of the agent's proposal the review's cursor is on, 0 for none.
u32 review_proposal_here(App *app);

struct Transcript;
// review_agent.c: talking with the agent about the review open. A thread of the agent panel
// belongs to the review's base; its first message carries the diff, the comments the agent
// proposes (ai/proposal.h) show as cards in the panel and under their lines in the review.
// The text a message of a thread about review `spec` is sent as: the first one also tells the
// agent what it is reviewing.
Str review_agent_wrap(App *app, const char *spec, const struct Transcript *t, Str text,
                      Arena *arena);
// An answer of the agent in that thread, as the panel lays it out: its proposals as cards
// with their buttons (links "wye-proposal:VERB:N"). `streaming`: the answer is still coming.
Str review_agent_markdown(App *app, const char *thread, u32 note, Str text, bool streaming,
                          Arena *arena);
// Moves when what the cards show changes other than with the transcript.
u64 review_agent_revision(App *app);
// A card's button was pressed.
void review_agent_link(App *app, const char *spec, const char *thread, Str href);
void review_agent_shutdown(App *app);
// Every frame: the review open gets the proposals waiting of its thread.
void review_agent_tick(App *app);
// "review-proposal-VERB:N" (accept, discuss, dismiss, restore, copy, summary).
bool review_agent_proposal_action(App *app, const char *name);
enum {
    REVIEW_AGENT_OPEN,    // the thread about the review open
    REVIEW_AGENT_REVIEW,  // asks it for a review
    REVIEW_AGENT_EXPLAIN, // asks it to explain the change
    REVIEW_AGENT_EXPLAIN_SELECTION,
    REVIEW_AGENT_ASK_SELECTION,
    REVIEW_AGENT_REVIEW_SELECTION, // a review of the selection, the file or the change
    REVIEW_AGENT_PROPOSAL,         // b: 0 accept, 1 discuss, 2 dismiss the proposal at the cursor
};
void act_review_agent(App *app, int what, int b);
bool review_agent_enabled(App *app, const char *action);

// hosting.c: the pull requests of the service the repository is hosted on, their review
// threads, viewed marks and checks. Nothing is asked unless git.hosting names a service.
enum {
    HOSTING_PULLS,
    HOSTING_REFRESH,
    HOSTING_SUBMIT,
    HOSTING_CHECKS,
    HOSTING_RERUN,
    HOSTING_OPEN_LOG_LINE,
    HOSTING_MENU,    // what can be done with the pull request under review
    HOSTING_COMMENT, // a comment on the pull request itself, asked for and sent
};
void act_hosting(App *app, int what, int b);
bool hosting_enabled(App *app, const char *action);
void hosting_tick(App *app);
void hosting_shutdown(App *app);
// A request is out, or an answer has something left to apply (the tests wait for it).
bool hosting_busy(const App *app);
// The review listed its files for the first time: if it is a pull request's, its viewed marks
// and threads are applied.
void hosting_review_listed(App *app);
// What the review's bar says when `spec` is the pull request under review: "#15" and its
// checks in a few words (empty until they are known). False when it is not.
bool hosting_review_bar(App *app, const char *spec, char *pull, usize pull_cap, char *checks,
                        usize checks_cap);
// The branch the bar names as the newer side when `spec` is that pull request: its head branch
// on the service, rather than the commit it is compared by.
bool hosting_review_branch(App *app, const char *spec, char *out, usize cap);
// The pull request under review with this base, as the review's header shows it. The strings
// are the hosting state's own: valid until the next answer of the service.
typedef struct HostingPull {
    u32 number;
    const char *title, *author, *head, *base, *checks;
    bool draft;
    bool linked; // found for a branch under review, not opened from the list
    bool mine;   // written by the person signed in
} HostingPull;
bool hosting_review_pull(App *app, const char *spec, HostingPull *out);
// The review tab's title when `spec` is that pull request: "Review: #15 Its title".
bool hosting_review_title(App *app, const char *spec, char *out, usize cap);
// What Submit Review proposes as the summary of the pull request `spec`, in place of the last;
// false when `spec` is not the pull request reviewed.
bool hosting_set_summary(App *app, const char *spec, Str text);
// The description of the pull request `spec`, empty when not known.
Str hosting_review_body(App *app, const char *spec);
// A comment of the pull request's conversation, the oldest first; false past the last.
bool hosting_review_note(App *app, const char *spec, u32 index, Str *author, Str *body, i64 *time);
// A reply to, and the resolved state of, a thread of the service shown in the review.
void hosting_thread_reply(App *app, u64 thread, Str text);
void hosting_thread_resolve(App *app, u64 thread, bool resolved);
// Whether the tab's document is a check's log.
bool hosting_is_log(App *app, const OpenDoc *od);
void hosting_doc_closing(App *app, OpenDoc *od);
// The queries named "hosting.*" (query.c).
bool hosting_query(App *app, Str name, Str arg, Arena *arena, Str *out);

enum {
    REVIEW_OPEN,
    REVIEW_COMPARE,
    REVIEW_REFRESH,
    REVIEW_NEXT_FILE,
    REVIEW_PREVIOUS_FILE,
    REVIEW_NEXT_UNREVIEWED,
    REVIEW_TOGGLE_REVIEWED,
    REVIEW_COLLAPSE_ALL,
    REVIEW_EXPAND_ALL,
    REVIEW_TOGGLE_FILE,
    REVIEW_NEXT_CHANGE,
    REVIEW_PREVIOUS_CHANGE,
    REVIEW_COMMENT,
    REVIEW_COMMENT_SAVE,
    REVIEW_COMMENT_CANCEL,
    REVIEW_NEXT_COMMENT,
    REVIEW_EXPORT_COMMENTS,
    REVIEW_SEND_COMMENTS,
    REVIEW_GUIDE,
    REVIEW_DIFF,
    REVIEW_REGENERATE_GUIDE,
    REVIEW_NEXT_STEP,
    REVIEW_PREVIOUS_STEP,
    REVIEW_TOGGLE_FILES,
    REVIEW_FOCUS_FILES,
    REVIEW_LIST_UP,
    REVIEW_LIST_DOWN,
    REVIEW_LIST_OPEN,
    REVIEW_LIST_LEAVE,
    REVIEW_OPEN_FILE,
    REVIEW_COPY_PATH,
    REVIEW_STAGE_FILE,
    REVIEW_REVERT_FILE,
    REVIEW_FILE_HISTORY,
    REVIEW_PREVIEW_FILE,
    REVIEW_COMMENT_RESOLVE,
    REVIEW_COMMENT_REPLY,
    REVIEW_COMMENT_DELETE,
    REVIEW_SHOW_HIDDEN,
    REVIEW_TOGGLE_STEP,
    REVIEW_CHOOSE_NEWER,
    REVIEW_CHOOSE_OLDER,
    REVIEW_LAYOUT_UNIFIED,
    REVIEW_LAYOUT_SPLIT,
    REVIEW_TOGGLE_LAYOUT,
    REVIEW_SECTION,          // b: 0 the changes, 1 the commits, 2 the discussion
    REVIEW_FILTER,           // b: 0 unreviewed, 1 reviewed, 2 all
    REVIEW_TOGGLE_UNCHANGED, // every unchanged line, or only those around the changes
    REVIEW_TOGGLE_HUNK,      // the change the cursor is in: reviewed, or not
};
void act_review(App *app, int what, int b);

// compare.c: two files, or a file and a text taken once, as a diff in a tab of their own.
// Opens a comparison of two files (paths absolute, relative to the project, or from ~/). False,
// with the reason in the status bar, when one of them cannot be compared.
bool compare_files(App *app, const char *old_path, const char *new_path);
// The new side is a document (a file, open or not); the old one a text taken once, titled.
void compare_with_text(App *app, Str old_text, const char *old_title, OpenDoc *new_doc);
void compare_tick(App *app);
void compare_doc_free(App *app, OpenDoc *od);
bool compare_is(const Tab *t);
// Where the text view of the tab goes inside the pane: for a comparison, below its bar (and
// right of the old column when split); for a review, review_layout; else all of it.
RectF compare_layout(App *app, Tab *t, RectF content);
void compare_draw(App *app, Tab *t, bool focused);
bool compare_mouse_down(App *app, Tab *t, const Event *ev);
// A drag that started in the split's old column; false when it is not one.
bool compare_mouse_drag(App *app, Tab *t, f32 x, f32 y);
void compare_mouse_up(App *app, Tab *t);
// The old column's editor, which has the keyboard with FOCUS_COMPARE.
Editor *compare_editor(App *app);
bool compare_enabled(App *app, const char *action);
// An edit was refused in a comparison's excerpts: says why.
bool compare_refused(App *app, OpenDoc *od);
// For app_query and app_target: "LAYOUT OLD → NEW +A -R", the number of changes, the text of
// the old column, where a row and column of it are, and the buttons of the bar.
Str compare_state(App *app, Arena *arena);
u32 compare_changes(App *app);
Str compare_left_text(App *app, Arena *arena);
bool compare_left_point(App *app, u32 row, u32 col, f32 *x, f32 *y);
bool compare_button(App *app, Str name, RectF *out);
enum {
    COMPARE_FILES,
    COMPARE_WITH_FILE,
    COMPARE_WITH_SAVED,
    COMPARE_WITH_CLIPBOARD,
    COMPARE_SELECT,
    COMPARE_WITH_SELECTED,
    COMPARE_SELECTED_FILES,
    COMPARE_SWAP,
    COMPARE_TOGGLE_LAYOUT,
    COMPARE_TOGGLE_WHITESPACE,
    COMPARE_NEXT_CHANGE,
    COMPARE_PREVIOUS_CHANGE,
    COMPARE_SHOW_ALL,
    COMPARE_COPY_PATCH,
    COMPARE_OPEN_FILE,
};
void act_compare(App *app, int what, int b);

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

// device.c: a board on USB. Flashing a UF2 file, then the serial monitor.
typedef struct DeviceJob {
    char label[256];        // of the task it belongs to; "" for none
    char flash[1024];       // the UF2 file, absolute; "" for no flash
    char port[256];         // the board's serial port, as device_pick_port takes it
    char volume[128];       // its bootloader drive; "" for the only one
    bool monitor;           // then (or at once, without a flash) the serial monitor
    char monitor_port[256]; // of the monitor; "" for the only one on USB
    u32 monitor_baud;       // 0: the settings'
} DeviceJob;
void device_init(App *app);
void device_shutdown(App *app);
// Starts the job. One flash at a time: another is refused while one is under way.
void device_run(App *app, const DeviceJob *job);
void device_tick(App *app);
u32 device_wait_ms(App *app, u32 ms);
// Where serial ports and bootloader drives are looked for: NULL for the system's places, or
// the "dev" and "volumes" folders of WYE_DEVICES_DIR (the tests' stand-in for a board).
const char *device_ports_dir(void);
const char *device_volumes_dir(void);
// "flash: ..." (how the last flash stands) and a line per monitor, for scripted tests.
Str device_state(App *app, Arena *arena);
enum { DEVICE_MONITOR, DEVICE_FLASH, DEVICE_STOP };
void act_device(App *app, int what, int b);
enum {
    TERMINAL_TOGGLE,
    TERMINAL_NEW,
    TERMINAL_HERE,
    TERMINAL_COPY,
    TERMINAL_PASTE,
    TERMINAL_CLEAR,
    TERMINAL_RENAME,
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

// pcb_view.c: a circuit board drawn from the text of its file, on the thread pool, at the
// size it is shown. The tab's zoom 0 fits the board to the pane and 1 is its real size; pan_x
// and pan_y are how far its middle is from the pane's, in pixels.
void pcb_draw(App *app, Tab *t, RectF area);
void pcb_zoom_at(App *app, Tab *t, f32 factor, f32 x, f32 y);
void pcb_set_zoom(App *app, Tab *t, f32 zoom);
void pcb_status(App *app, Tab *t, char *out, usize cap);
void pcb_tab_free(App *app, Tab *t);
void pcbs_shutdown(App *app);
// Whether the active tab shows a board, which is what the pcb- actions need.
bool pcb_enabled(App *app);
enum {
    PCB_FLIP,   // the other side
    PCB_WHOLE,  // with or without the other files of the board
    PCB_TOGGLE, // show or hide a kind of layer: 0 copper, 1 mask, 2 silkscreen, 3 paste,
                // 4 outline, 5 holes, 6 drawings, 7 inner layers
};
void act_pcb(App *app, int what, int kind);

// mesh_view.c: an STL file's model drawn on the thread pool, as large as its pane, from
// where the tab's viewer stands. The tab's zoom 0 fits the model to the pane and is 100%;
// pan_x and pan_y are how far the model's middle is from the pane's, in pixels.
void mesh_draw(App *app, Tab *t, RectF area);
void mesh_zoom_at(App *app, Tab *t, f32 factor, f32 x, f32 y);
void mesh_fit(App *app, Tab *t);
// A drag starts: it turns the model, or moves it as any picture is moved.
void mesh_drag_start(App *app, Tab *t, bool turn);
// The pointer moved by (dx, dy) pixels in a drag. False when the drag does not turn the model.
bool mesh_drag(Tab *t, f32 dx, f32 dy);
void mesh_status(App *app, Tab *t, char *out, usize cap);
void mesh_tab_free(App *app, Tab *t);
void meshes_shutdown(App *app);
// Whether the active tab shows a model, which is what the mesh- actions need.
bool mesh_enabled(App *app);
// Puts the viewer at one of the views: 0 where it is when a model opens, then the front, the
// back, the left, the right, the top, the bottom. The model fits the pane again.
void act_mesh(App *app, int view, int b);

// pdf_view.c: a PDF file as its pages, one under the other, drawn by the system on the
// thread pool. The tab's zoom 0 fits the widest page to the pane; pan_y is how far the pages
// have moved up, pan_x how far right.
void pdf_draw(App *app, Tab *t, RectF area);
void pdf_zoom_at(App *app, Tab *t, f32 factor, f32 x, f32 y);
// A zoom of 0 fits the width, keeping the page at the top of the pane in view.
void pdf_set_zoom(App *app, Tab *t, f32 zoom);
// PREVIEW_UP, PREVIEW_DOWN, PREVIEW_PAGE_UP, PREVIEW_PAGE_DOWN, PREVIEW_TOP, PREVIEW_BOTTOM.
void pdf_move(App *app, Tab *t, int what);
void pdf_status(App *app, Tab *t, char *out, usize cap);
void pdfs_tick(App *app);
void pdfs_shutdown(App *app);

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
// What the rules change of the settings, written only where they say something: indentation,
// and what saving does to whitespace.
void editorconfig_indent(App *app, OpenDoc *od, u32 *indent, u32 *tab, bool *use_tabs);
void editorconfig_on_save(App *app, OpenDoc *od, bool *trim, bool *newline);
// The encoding and byte order mark the file's "charset" rule makes of the document as it is.
// False when no rule names one.
bool editorconfig_charset(App *app, OpenDoc *od, Encoding *encoding, bool *bom);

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

// assistant.c: the inline assistant.
void act_inline_assist(App *app, int a, int b);
void act_inline_assist_cancel(App *app, int a, int b);
void inline_assist_tick(App *app);
bool inline_assist_busy(App *app);
void inline_assist_shutdown(App *app);
// agent.c: new text for a file, proposed as the agent's own changes are (Agent Changes, the
// lines tinted); NULL, or why it cannot be.
const char *agent_propose_file(App *app, const char *abs, Str text);
// The id of the thread shown; "" when there is none.
const char *agent_shown_thread(App *app);
// The person's message the panel's context menu was opened on, else their last one.
bool agent_menu_user_note(App *app, u32 *note);
// Puts a file back as a checkpoint has it: its text, and the deletion or new name proposed then.
// False when it could not be opened.
struct CheckpointFile;
bool agent_restore_file(App *app, const struct CheckpointFile *f);

// agent_web.c: the web for the agents: the rules about sites, the question about one.
struct SiteRules;
struct WebSearchConfig;
struct WebSearchProvider;
struct WebEnv;
void agent_web_configure(App *app, const JsonValue *settings);
void agent_web_shutdown(App *app);
// The person's rules and the project's, as the web tools are given them.
const struct SiteRules *agent_web_rules(App *app);
// The search service the person chose (ai.web.search) and those the extensions bring.
const struct WebSearchConfig *agent_web_search(App *app);
// The choices of the question about a site, "Deny" first; returns how many (4, or 2 in a folder
// that is not trusted, where no rule is kept). And what the one chosen does: "Always for This
// Project" and "Always" keep a rule. True when it allows the site.
u32 agent_web_site_choices(App *app, const char **choices);
bool agent_web_site_chosen(App *app, Str site, u32 choice);
// "agent-web-rules": the allowed and denied sites, the one chosen removed.
void act_agent_web_rules(App *app, int a, int b);
// For tests: the rules, as "project:a,b allowed:c denied:d".
Str agent_web_state(App *app, Arena *arena);
// The search service chosen, "(not there)" when it cannot search, and the providers the
// extensions bring: "brave providers:brave", for tests.
Str agent_web_search_state(App *app, Arena *arena);
// agent.c: whether the person trusted the project's folder, and the web of the thread shown.
bool agent_trusted(App *app);
// ai.browser.*: the browser program found on this machine and the size of its pages; NULL when
// it is turned off or there is none (agent_web_browser_why says which).
const char *agent_web_browser(App *app, u32 *width, u32 *height);
const char *agent_web_browser_why(App *app);
bool agent_web_browser_records(App *app);     // ai.browser.record
u32 agent_web_browser_idle_close(App *app);   // ai.browser.idle_close, seconds; 0: never
bool agent_web_browser_offered_out(App *app); // ai.browser.offer_to_external_agents

// A thread that has a browser, for the Browser tab (agent.c).
struct Browser;
typedef struct AgentBrowserThread {
    char id[40];
    char title[96];
    struct Browser *browser;
    const char *dir; // the thread's folder for it
    bool current;    // the thread shown in the agent panel
    bool working;    // its agent is at work
} AgentBrowserThread;
u32 agent_browser_threads(App *app, AgentBrowserThread *out, u32 cap);
// The thread's browser is ended and forgotten; its next call starts another.
void agent_browser_close_of(App *app, const char *id);
// A line added to a thread's conversation, for the person alone.
void agent_browser_note(App *app, const char *id, Str text);
const char *agent_current_thread(App *app); // the id of the thread shown; "" before it has one
// The environment a thread's tools run in, with its mode and its browser; NULL when no open
// thread has that id.
struct ToolEnv;
const struct ToolEnv *agent_thread_env(App *app, Str id);
// For a script: a thread's browser recorded or not, and ended. False with why.
bool agent_browser_record_of(App *app, const char *id, bool on, char *why, usize cap);
bool agent_browser_close_thread(App *app, const char *id, char *why, usize cap);
// control_mcp.c: `wye ctl mcp THREAD`, an MCP server on standard input and output that
// offers the browser's tools to an external agent, each call sent on to the control socket.
int control_mcp_main(const char *socket, const char *thread);
bool agent_following(App *app); // the editors follow the thread shown

// agent_browser.c: the Browser tab, and every thread's browser moved on once a frame.
enum {
    AGENT_BROWSER_SHOW,
    AGENT_BROWSER_TAKE_OVER,
    AGENT_BROWSER_SCREENSHOT,
    AGENT_BROWSER_RECORD,
    AGENT_BROWSER_CLOSE,
};
void act_agent_browser(App *app, int what, int b);
bool agent_browser_enabled(App *app, const char *action);
bool agent_browser_checked(App *app, const char *action);
bool agent_browser_is(const Tab *t);
void agent_browser_tick(App *app);
// A call of a browser, a picture or a recording's file is under way (scripted tests settle).
bool agent_browser_busy(App *app);
bool agent_browser_recording(App *app);
void agent_browser_tab_free(App *app, Tab *t);
// A thread is being deleted: what the tab and the recording hold of it is let go.
void agent_browser_thread_gone(App *app, const char *thread);
void agent_browser_shutdown(App *app);
void agent_browser_draw(App *app, Tab *t, RectF area);
void agent_browser_mouse_down(App *app, Tab *t, const Event *ev);
void agent_browser_mouse_up(App *app, Tab *t, f32 x, f32 y);
void agent_browser_mouse_move(App *app, f32 x, f32 y);
void agent_browser_scroll(App *app, Tab *t, const Event *ev);
// While the person has taken the page over: a key or typed text goes to the page alone.
bool agent_browser_takes_keys(App *app);
bool agent_browser_key(App *app, const Event *ev, bool down);
bool agent_browser_text(App *app, const Event *ev);
// The browsers of the threads and the tab, as text (scripted tests): the query "browser".
Str agent_browser_state(App *app, Arena *arena);
// The targets "browser-take-over", "browser-screenshot", "browser-record", "browser-system"
// and "browser-page X,Y" (a point of the page, in its points).
bool agent_browser_target(App *app, Str what, Str arg, RectF *out);

// agent_context.c: @-mentions, slash commands, the rules library, profiles and checkpoints.
void agent_context_configure(App *app, const JsonValue *settings);
void agent_context_tick(App *app);
bool agent_context_busy(App *app); // a page being fetched for a message
void agent_context_shutdown(App *app);
// A character was typed in the message box: '@' and '/' open their lists. True when one did.
bool agent_context_typed(App *app, Str s);
void act_agent_mention(App *app, int tab, int b);
void act_agent_slash(App *app, int a, int b);
void act_agent_rules_library(App *app, int a, int b);
void act_agent_new_rule(App *app, int a, int b);
void act_agent_toggle_default_rule(App *app, int a, int b);
void act_agent_profile(App *app, int a, int b);
void act_agent_reasoning(App *app, int a, int b);
void act_mcp_servers(App *app, int sign_out, int b);
void act_agent_restore_checkpoint(App *app, int a, int b);
// The profile chosen and the person's default rules, into a thread's tools (agent.c env_apply).
struct ToolEnv;
void agent_profile_apply(App *app, struct ToolEnv *env);
const char *agent_profile_name(App *app);
// "Profile: Ask" for the panel; "" for a profile that offers every tool.
const char *agent_profile_label(App *app);
u32 agent_default_rule_count(App *app);
// A file of the rules library was saved: the rules are read again.
void agent_context_rules_changed(App *app);
// The agent of `thread` is about to change a file: what it is now, for the checkpoints.
void agent_checkpoint_touch(App *app, const char *thread, const char *abs, bool existed, Str text,
                            bool deleting, const char *to);
// The messages from `note` on were taken out of a thread (an edited message sent again).
void agent_checkpoints_forget(App *app, const char *thread, u32 note);
bool agent_context_query(App *app, Str name, Str arg, Arena *arena, Str *out);

// tags.c: closing and renaming HTML, XML and JSX tags, and Emmet.
void tags_typed(App *app, Str s); // after text was typed in the editor
// Expand Selection to Tag in the tab's HTML, XML or JSX; says so in the status bar elsewhere.
void tags_expand_selection(App *app, Tab *t);
void tags_tick(App *app);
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
// The file a command is about: the file tree's selection while the tree has
// the focus, the active tab's file otherwise. False when there is none.
bool files_target(App *app, Arena *arena, Str *abs, bool *is_dir, bool *is_root);

// local_history.c: revisions of the project's files recorded at save, on a change on disk and
// at opening; labels at moments of the project; browsing, comparing and restoring them; files
// brought back; undo kept across restarts. Everything is under the data folder.
enum { LOCALHIST_SHOW, LOCALHIST_DELETED, LOCALHIST_LABEL };
void localhist_init(App *app);
void localhist_shutdown(App *app);
// Records the document's file as it is on disk now, on the thread pool, under a label ("Saved").
void localhist_record(App *app, OpenDoc *od, const char *label);
// A document changed on disk is read again when it has no unsaved changes, or marked as in
// conflict (workspace.c). True when it was read again.
bool app_follow_disk(App *app, OpenDoc *od);
// Records a file that is about to go to the Trash, as it is now.
void localhist_trashing(App *app, const char *abs);
// Marks this moment of the project: a test run, a change of an agent accepted.
void localhist_label(App *app, const char *label);
// A document just read from disk gets back the undo kept when it was last let go, when its
// text is still the one that was kept; a kept undo for another text is removed.
void localhist_restore_undo(App *app, Document *doc);
// A document just read from disk whose kept text `text` is about to come back (hot exit)
// takes the buffer the kept undo rebuilds, when that undo is the one of this text: the
// document then holds `text`, with unsaved changes, and its undo. False, and nothing done,
// when there is no such undo.
bool localhist_restore_unsaved(App *app, Document *doc, Str text);
// Keeps the undo of a document that is let go, when what it holds is what is on disk, or is
// kept for the next start (hot exit).
void localhist_doc_dropped(App *app, OpenDoc *od);
bool localhist_enabled(App *app, const char *action);
void act_local_history(App *app, int what, int b);
// Puts the open project first in the list of recent folders and saves it.
void files_recent_add(App *app);
void files_shutdown(App *app);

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

// tests.c: running what the gutter's ▶ stands for, and what a test run reports.
typedef enum TestMark {
    TEST_MARK_NONE,
    TEST_MARK_PASSED,
    TEST_MARK_FAILED,
    TEST_MARK_SKIPPED
} TestMark;
void tests_init(App *app);
void tests_shutdown(App *app);
// How the tests a ▶ stands for went in the last run; NONE when it said nothing about them.
TestMark tests_mark(const OpenDoc *od, const ViewRun *run);
// Runs a runnable of the file at path in the dock, keeping what it reports. With `coverage`,
// under the language's coverage tool, whose report is loaded when the run ends.
void tests_run(App *app, const char *path, const ViewRun *run, bool coverage);
// Debugs it with its debug configuration, when it has one.
void tests_debug(App *app, const char *path, const ViewRun *run);
// The end of a run watched with terminal_watch: its exit code and everything it printed.
void tests_finished(App *app, bool closed, u32 serial, int code, Str output);
// "running", "none", or "N passed, N failed, N skipped" for the last run (application tests).
Str tests_summary(App *app, Arena *arena);
bool tests_enabled(App *app, const char *action);
enum {
    TESTS_RUN_HERE,
    TESTS_COVERAGE_HERE,
    TESTS_DEBUG_HERE,
    TESTS_AGAIN,
    TESTS_FAILED_AGAIN,
    TESTS_RESULTS,
    TESTS_FAILURES,
};
void act_tests(App *app, int what, int b);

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

// coverage.c: which lines the tests ran, from coverage reports (workspace/coverage.h).
void coverage_init(App *app);
void coverage_shutdown(App *app);
void coverage_tick(App *app);
// The disk was looked at: reports written again are read again; `changed` says the watcher
// saw a change, so the files "coverage.files" names are looked for anew.
void coverage_disk_changed(App *app, bool changed);
// The document is about to be freed: its marks go.
void coverage_doc_dropped(App *app, const OpenDoc *od);
// Reads a report (a path from the project's folder, or absolute) in the background; what it
// holds takes the place of what that file gave before. `announce` says so when it is in.
void coverage_load_file(App *app, const char *path, bool announce);
// The report of a Run with Coverage: read, then removed; it takes the place of the last
// run's.
void coverage_load_run(App *app, const char *path);
// A report is being looked for or read (tests wait for it).
bool coverage_busy(App *app);
// What the text view draws for a document: its marks (NULL for none), and how.
typedef struct CoverageShown {
    const CoverageMarks *marks;
    bool gutter;    // the marks in the gutter ("gutter.coverage")
    bool dim;       // the file changed after its report
    bool branches;  // partial lines told from covered ones
    bool highlight; // the lines' background tinted too
} CoverageShown;
CoverageShown coverage_shown(const OpenDoc *od);
// A mark at the right end of `at`: a thin bar for a line that ran, a wide one for one that
// did not, a wide one in pieces for one that ran in part.
void coverage_draw_mark(Renderer *r, CoverageMarkKind kind, RectF at, f32 scale, bool dim);
Color coverage_line_tint(CoverageMarkKind kind, bool dim);
// The active file's percentage for the status bar, in the color of the thresholds; false when
// there is nothing to say.
bool coverage_status_text(App *app, const OpenDoc *od, char *out, usize cap, Color *color);
// The same for a file or a folder of the tree, by its path from the project's folder.
bool coverage_tree_text(App *app, Str rel, char *out, usize cap, Color *color);
// "changed lines: 18 of 25 covered" for the rows (from 0) of a document that a change added
// or modified; false when the report says nothing of them. `all`: none is left uncovered.
bool coverage_changed_text(App *app, const OpenDoc *od, const u32 *rows, u32 count, char *out,
                           usize cap, bool *all);
// The Coverage tab's grid: a header was clicked, a row was opened, Refresh was asked.
void coverage_grid_sorted(App *app, Grid *g);
void coverage_grid_open(App *app, Grid *g);
void coverage_grid_reload(App *app);
bool coverage_enabled(App *app, const char *action);
enum {
    COVERAGE_LOAD,
    COVERAGE_CLEAR,
    COVERAGE_TOGGLE,
    COVERAGE_SUMMARY,
    COVERAGE_NEXT,
    COVERAGE_PREVIOUS,
    COVERAGE_SHOW_LINE,
    COVERAGE_FILTER,
    COVERAGE_EXPORT,
};
void act_coverage(App *app, int what, int b);
// For application tests: "coverage" (each mark of the text in front, "3:covered:12,
// 4:uncovered:0, 7:partial:1/2"), "coverage.summary", "coverage.stale" and the others of
// documentation/testing.md.
Str coverage_query(App *app, Str what, Arena *arena);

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

// hex_view.c: a file's bytes in a tab of their own (TAB_HEX), edited one at a time.
typedef struct HexView HexView;
bool hex_view_is(const Tab *t);
// Whether the bytes differ from the file's; the document's hex view let go (app_drop_doc).
bool hex_view_modified(const OpenDoc *od);
void hex_view_free(OpenDoc *od);
// Writes the bytes to the file; false when they were not (the file changed on disk meanwhile
// asks first).
bool hex_view_save(App *app, OpenDoc *od);
enum {
    HEX_OPEN, // the file of the tree's row, or of the active tab
    HEX_LEFT,
    HEX_RIGHT,
    HEX_UP,
    HEX_DOWN,
    HEX_PAGE_UP,
    HEX_PAGE_DOWN,
    HEX_ROW_START,
    HEX_ROW_END,
    HEX_FILE_START,
    HEX_FILE_END,
    HEX_SWITCH_COLUMN,
    HEX_GO_TO_OFFSET,
};
void act_hex(App *app, int what, int b);
bool hex_view_enabled(App *app, const char *action);
// Typing, undo and Go to Line when a hex tab is active: false when it is not, and the text's
// own takes over.
bool hex_view_type(App *app, Str s);
bool hex_view_undo(App *app, bool redo);
bool hex_view_go_to_offset(App *app);
void hex_view_draw(App *app, Tab *t, RectF area, bool focused);
void hex_view_mouse_down(App *app, Tab *t, const Event *ev);
void hex_view_scroll(App *app, Tab *t, const Event *ev);
// The status bar's offset and byte, for the active hex tab.
bool hex_view_status(App *app, char *out, usize cap);
// For tests: the active hex tab as text, and where "hex-byte N" and "hex-char N" are.
Str hex_view_text(App *app, Arena *arena);
bool hex_view_target(App *app, Str kind, Str arg, RectF *out);

// notebook.c: a Jupyter notebook shown as its cells (text/notebook.h reads them).
bool notebook_is_path(const char *path);
bool notebook_is(const Tab *t);
void notebook_tab_free(App *app, Tab *t);
void notebook_draw(App *app, Tab *t, RectF area, bool focused);
void notebook_mouse_down(App *app, Tab *t, const Event *ev);
void notebook_mouse_drag(App *app, Tab *t, f32 x, f32 y);
void notebook_mouse_up(App *app, Tab *t);
void notebook_scroll(App *app, Tab *t, const Event *ev);
// The editor of the cell being typed in. *is_notebook says the active tab is a notebook,
// whose keys then go to that editor or, with none, to no text at all.
Editor *notebook_editor(App *app, bool *is_notebook);
// "notebook" for a notebook tab, "notebook-cell" while a cell is typed in; NULL for others.
const char *notebook_context(App *app, const Tab *t);
enum {
    NOTEBOOK_RUN,
    NOTEBOOK_RUN_ADVANCE,
    NOTEBOOK_ADD_ABOVE,
    NOTEBOOK_ADD_BELOW,
    NOTEBOOK_DELETE,
    NOTEBOOK_MOVE_UP,
    NOTEBOOK_MOVE_DOWN,
    NOTEBOOK_TO_CODE,
    NOTEBOOK_TO_MARKDOWN,
    NOTEBOOK_CLEAR_OUTPUTS,
    NOTEBOOK_CLEAR_ALL,
    NOTEBOOK_TOGGLE_RAW,
    NOTEBOOK_SELECT_PREVIOUS,
    NOTEBOOK_SELECT_NEXT,
    NOTEBOOK_EDIT_CELL,
    NOTEBOOK_LEAVE_CELL,
};
void act_notebook(App *app, int what, int b);
bool notebook_enabled(App *app, const char *action);
// Shows a notebook's tab as its JSON, or the JSON as the notebook again.
void notebook_toggle_raw(App *app, Tab *t);
// Undoes or redoes the last change to the notebook, when no cell is being typed in. False
// when the active tab is not a notebook, or a cell is.
bool notebook_undo(App *app, bool redo);
// For what runs cells (notebook_kernel.c). A code cell's text; false for a cell that is not
// code or not there.
bool notebook_cell(App *app, Tab *t, u32 cell, Str *source, Arena *arena);
typedef enum NotebookChange {
    NOTEBOOK_CHANGE_CLEAR,  // no outputs, no count
    NOTEBOOK_CHANGE_COUNT,  // the count becomes `count`
    NOTEBOOK_CHANGE_OUTPUT, // one more output: `output` is its JSON object
    NOTEBOOK_CHANGE_STDOUT, // more text printed: `output` is the text
    NOTEBOOK_CHANGE_STDERR,
} NotebookChange;
// Changes a code cell of the file, as an edit of the document. False when nothing changed.
bool notebook_change(App *app, Tab *t, u32 cell, NotebookChange what, Str output, i64 count);
u32 notebook_cell_count(App *app, Tab *t);
// A place inside a cell that stays in it as the file changes, and the cell such a place is
// in now (UINT32_MAX when there is none).
bool notebook_cell_anchor(App *app, Tab *t, u32 cell, Anchor *at);
u32 notebook_cell_of(App *app, Tab *t, Anchor at);
// The kernel the notebook names (metadata.kernelspec.name), or "".
Str notebook_kernel_name(App *app, Tab *t, Arena *arena);
// "mode" (command, edit, error, json, none), "error", "selected" (from 1), "cells", "outputs"
// and "text" of the selected cell (application tests).
Str notebook_state(App *app, Str what, Arena *arena);
// "cell N": the first line of the Nth cell's text; "cell-prompt N": beside it.
bool notebook_target(App *app, Str what, Str arg, RectF *out);

// notebook_kernel.c: the kernels that run the cells of notebooks.
// Queues a code cell for the notebook's kernel, which is started when there is none (after
// the folder is trusted).
void notebook_run_cell(App *app, Tab *t, u32 cell);
// What stands for a cell's count while it runs or waits to ("[*]:"), or "".
Str notebook_cell_state(App *app, Tab *t, u32 cell);
void notebook_kernel_tick(App *app);
void notebook_kernel_shutdown(App *app);
// A tab is closing: the kernel of its notebook ends when no other tab shows it.
void notebook_kernel_tab_closed(App *app, Tab *t);
// "not started", "starting", "idle", "busy", "waiting for input", "ended: why".
Str notebook_kernel_status(App *app, Tab *t, Arena *arena);
// Whether the running cell's code waits for a line of input: the cell, the question, and the
// editor the line is typed in.
bool notebook_kernel_asks(App *app, Tab *t, u32 *cell, Str *prompt, bool *password, Editor **ed);
enum {
    NOTEBOOK_KERNEL_RUN_ALL,
    NOTEBOOK_KERNEL_INTERRUPT,
    NOTEBOOK_KERNEL_RESTART,
    NOTEBOOK_KERNEL_RESTART_RUN_ALL,
    NOTEBOOK_KERNEL_SHUT_DOWN,
    NOTEBOOK_KERNEL_SUBMIT_INPUT,
    NOTEBOOK_KERNEL_VIEW_AS_TABLE,
};
void act_notebook_kernel(App *app, int what, int b);
bool notebook_kernel_enabled(App *app, const char *action);
// Runs code in a notebook's kernel without a trace in the notebook: no count, no output.
// `fn` is called once with what the code printed, or with why there is nothing (ok false).
// False, and fn is not called, when the notebook has no kernel that is ready.
typedef void (*NotebookEvalFn)(App *app, u64 tag, bool ok, Str printed);
bool notebook_kernel_evaluate(App *app, const OpenDoc *od, Str code, NotebookEvalFn fn, u64 tag);
// The name at the cursor of the cell being edited, or what is selected in it; "" otherwise.
Str notebook_name_at_cursor(App *app, Arena *arena);

// data_view.c: a Python value (a DataFrame, an array, a list of records) as a table in the
// dock, read a page at a time from a notebook's kernel or from the debugger.
void data_view_open(App *app, bool from_debugger, OpenDoc *od, Str expr);
void data_view_more(App *app, Grid *g);
void data_view_reload(App *app, Grid *g);
void data_view_closed(App *app, Grid *g);
void data_view_shutdown(App *app);
// The state of the data tab in front, as grid_state_text gives it; "" when there is none.
Str data_view_text(App *app, Arena *arena);

// sheet_view.c: a spreadsheet's workbook (.xlsx, .xls, .ods) as a table in its own tab, a
// sheet at a time; a CSV file's tab turned into a table by Preview. Read-only.
bool sheet_is_workbook(const char *path);
bool sheet_is_csv(const OpenDoc *od);
// Makes the tab a table (TAB_GRID) of its file and starts reading it; a CSV tab's grid is kept
// while it shows the text again.
void sheet_view_attach(App *app, Tab *t);
// A CSV file's tab between its text and its table.
void sheet_view_toggle(App *app, Tab *t);
// Whether a tab shows a spreadsheet's table.
bool sheet_view_tab(App *app, const Tab *t);
void sheet_view_reload(App *app, Grid *g);
void sheet_view_closed(App *app, Grid *g);
void sheet_view_shutdown(App *app);
void sheet_view_tick(App *app);
void sheet_view_select(App *app, Grid *g, u32 sheet);
bool sheet_view_enabled(App *app, const char *action);
void act_sheet(App *app, int step, int b);
// The grid with the bar of the workbook's sheets below it.
void sheet_view_draw(App *app, Tab *t, RectF area, bool focused);
// A click on the bar of sheets; false when it is elsewhere.
bool sheet_view_mouse_down(App *app, Tab *t, const Event *ev);
// Where the button of a sheet of the tab in front is, for a script's `sheet NAME`.
bool sheet_view_target(App *app, Str name, RectF *out);
// The sheets of the tab in front, then its grid as grid_state_text gives it.
Str sheet_view_text(App *app, Arena *arena);

// python.c: the project's Python interpreter (workspace/python_env.h).
void python_init(App *app);
void python_shutdown(App *app);
void python_tick(App *app);
// Detects again: at once from the files, then in the background with what poetry, conda and
// the interpreter itself say. After the settings, trust or the choice changed.
void python_refresh(App *app);
// The same when one of the files that say which Python it is changed on disk.
void python_disk_changed(App *app);
// The answer in use; never NULL.
const PythonEnv *python_env(App *app);
// The interpreter to run: the answer's, or "python3" when there is none.
const char *python_path(App *app);
// Asks whether to trust the folder when its own environment waits for that. False when
// nothing waits.
bool python_ask_trust(App *app);
// For a Python file, what the status bar says: ".venv 3.12.4". False for other files.
bool python_status_text(App *app, const OpenDoc *od, char *out, usize cap);
typedef enum PythonFill {
    PYTHON_FILL_SHELL, // a word for the shell
    PYTHON_FILL_JSON,  // the inside of a JSON string
    PYTHON_FILL_LABEL, // "python", for what a person reads
} PythonFill;
// Replaces every "{python}" of a runnable's template.
Str python_fill(App *app, Arena *arena, Str text, PythonFill how);
// What makes a terminal or a task run in the environment, when the settings ask for it and
// there is one. For a POSIX shell, `prefix` is text to put before the command; for another,
// `vars` are "NAME=value" for its environment, ending with NULL. False when there is nothing.
bool python_activation(App *app, Arena *arena, bool posix, Str *prefix, char *vars[3]);
enum {
    PYTHON_CHOOSE,
    PYTHON_REFRESH,
    PYTHON_CREATE_ENV,
    PYTHON_INSTALL_DEPS,
    PYTHON_INSTALL_PACKAGE,
    PYTHON_SHOW_PACKAGES,
    PYTHON_UPGRADE_PACKAGE,
    PYTHON_UNINSTALL_PACKAGE,
    PYTHON_RUN_CELL,
    PYTHON_RUN_CELL_ADVANCE,
    PYTHON_RUN_ALL_CELLS,
    PYTHON_RESTART_CONSOLE,
};
// Whether a tab shows a Python file that has code cells (`# %%`).
bool python_has_cells(App *app, const Tab *t);
// Runs the cell whose marker is on a row of a tab's file, in the console.
void python_run_cell_at(App *app, Tab *t, u32 row);
// What the console's terminal holds, "" when there is none (application tests).
Str python_console_text(App *app, Arena *arena);
// The cells of the active file: "0; 3 Load; 8 [markdown] Notes", each with the row of its
// marker from 1 (0 for what is above the first) and its title (application tests).
Str python_cells_text(App *app, Arena *arena);
void act_python(App *app, int what, int b);
bool python_enabled(App *app, const char *action);
// A task of this file's ended: the environment and the list of packages are read again.
void python_task_ended(App *app, const char *label, int code);
// Whether a tab is the list of packages.
bool python_packages_tab(const Tab *t);
// Reads the list of packages again, into its tab when it is open.
void python_packages_reload(App *app);
// "loading", the error, or "name version[ -> latest]; ..." (application tests).
Str python_packages_text(App *app, Arena *arena);
// Offers to install a module the environment lacks (debugpy, ipykernel): a question, then
// the task. `what_for` ends the question: "to debug".
void python_offer_install(App *app, const char *module, const char *what_for);
// The folder was trusted: what waited for that starts.
void app_trust_changed(App *app);

// debug.c: the debugger.
void debug_init(App *app);
void debug_shutdown(App *app);
void debug_configure(App *app, const JsonValue *settings);
// Starts a debug configuration given as JSON (a ▶'s), as if chosen from the list.
bool debug_start_json(App *app, Str json);
void debug_tick(App *app);
void debug_panel_draw(App *app, RectF area);
void debug_panel_click(App *app, const Event *ev);
void debug_panel_scroll(App *app, f64 dy);
void debug_panel_context(App *app, const Event *ev);
Editor *debug_editor(App *app);
bool debug_enabled(App *app, const char *action);
enum {
    DEBUG_PANEL,
    DEBUG_START,
    DEBUG_CONTINUE,
    DEBUG_PAUSE,
    DEBUG_STOP,
    DEBUG_RESTART,
    DEBUG_STEP_OVER,
    DEBUG_STEP_IN,
    DEBUG_STEP_OUT,
    DEBUG_TOGGLE_BREAKPOINT,
    DEBUG_CLEAR_BREAKPOINTS,
    DEBUG_RUN_TO_CURSOR,
    DEBUG_ADD_WATCH,
    DEBUG_VIEW_AS_TABLE,
    DEBUG_CONSOLE,
    DEBUG_EDIT_CONFIGURATIONS,
    DEBUG_PANEL_UP,
    DEBUG_PANEL_DOWN,
    DEBUG_PANEL_EXPAND,
    DEBUG_PANEL_COLLAPSE,
    DEBUG_PANEL_ACTIVATE,
    DEBUG_PANEL_REMOVE,
    DEBUG_EVALUATE,
    DEBUG_EDIT_BREAKPOINT,
    DEBUG_ADD_LOGPOINT,
    DEBUG_ADD_FUNCTION_BREAKPOINT,
    DEBUG_BREAK_ON_VALUE_CHANGE,
    DEBUG_SET_VALUE,
    DEBUG_DISASSEMBLY,
    DEBUG_INSTRUCTION_STEPS,
    DEBUG_HISTORY_PREVIOUS,
    DEBUG_HISTORY_NEXT,
};
void act_debug(App *app, int what, int b);
// The console's document: Enter evaluates there.
bool debug_is_console(App *app, const OpenDoc *od);
// Up and Down in the console's last line go through what was evaluated before.
bool debug_history_applies(App *app);
// The document is about to be freed: its breakpoints become rows again.
void debug_doc_dropped(App *app, const OpenDoc *od);
// A click beside the line numbers sets or removes a breakpoint.
bool debug_gutter_click(App *app, Tab *t, f32 x, f32 y);
// What the gutter shows on a row of a file, and the drawing of it.
enum {
    DEBUG_MARK_BREAK = 1,   // a breakpoint
    DEBUG_MARK_PENDING = 2, // one the adapter could not place
    DEBUG_MARK_HERE = 4,    // the program stands here
    DEBUG_MARK_FRAME = 8,   // a caller's frame, chosen in the panel, is here
    DEBUG_MARK_COND = 16,   // the breakpoint has a condition or a hit count
    DEBUG_MARK_LOG = 32,    // the breakpoint logs instead of stopping
};
u32 debug_row_marks(const OpenDoc *od, u32 row);
void debug_draw_marks(Renderer *r, u32 marks, RectF line, f32 gutter_w, f32 scale);
// The bug in the status bar says whether a program is running or stopped.
Color debug_icon_color(App *app, Color normal);
// Whether a program is being debugged.
bool debug_running(App *app);
// Everything the debugger shows, as text (scripted tests).
Str debug_state_text(App *app, Arena *arena);
// Evaluates an expression in the program being debugged, in the frame that is shown. `fn` is
// always called, once. For what is not typed by the person: nothing is written in the console.
typedef void (*DebugEvalFn)(void *user, bool ok, Str result);
void debug_evaluate(App *app, Str expr, DebugEvalFn fn, void *user);
// The value of an expression under the pointer in a file, while the program is stopped. False
// when the debugger has nothing to say about it, and fn is then not called.
bool debug_hover(App *app, const OpenDoc *od, Str expr, DebugEvalFn fn, void *user);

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

// agent.c: inline completions and the agent panel.
void agent_init(App *app);
void agent_shutdown(App *app);
void agent_configure(App *app, const JsonValue *settings);
// Opens again the threads that were open when the project was last closed (their files are
// under config_threads_dir). Call once the settings are read.
void agent_restore_threads(App *app);
void agent_tick(App *app);
// What of an agent's place in this document is drawn now (OpenDoc.agent_mark): false when
// nothing is.
bool agent_mark_of(App *app, const OpenDoc *od, AgentMark *out);
// A document was read again from disk while it had no unsaved changes; `before` is its text
// until then. When an agent at work said it changes that file, what changed is its doing:
// marked, and gone to when it is followed.
void agent_disk_changed(App *app, OpenDoc *od, const Rope *before);
// The label of an agent's place over a view just drawn (EditorView.agent_label_shown).
void agent_label_draw(App *app, const EditorView *view, RectF clip);
// About how many bytes the agent's threads hold: their conversations and the rows laid out
// from them. For the performance panel.
usize agent_memory(App *app);
// What the agent's threads are doing, the most pressing first: one that asks
// outranks one at work. For marks outside the panel.
typedef enum AgentActivity { AGENT_IDLE, AGENT_WORKING, AGENT_ASKING } AgentActivity;
AgentActivity agent_activity(App *app);
// From 0 to 1 and back, every two seconds, for a mark that pulses while a thread works.
f32 agent_pulse(App *app);
// `ms`, or less while a thread works, so that the loop wakes for the next step of its marks.
u32 agent_wait_ms(App *app, u32 ms);
void agent_panel_draw(App *app, RectF area);
void agent_panel_click(App *app, const Event *ev);
bool agent_panel_hover(App *app, f32 x, f32 y);
// A drag that selects text of the conversation or moves a thread's tab along the strip;
// false when none is under way.
bool agent_panel_drag(App *app, f32 x, f32 y);
void agent_panel_release(App *app);
// Adds a text file to what the next message carries. False (and the status
// bar says why) for a folder, a file that is not text, or one too large.
bool agent_add_file(App *app, const char *path);
// Adds a picture copied to the clipboard (PNG, JPEG, GIF or WebP bytes) to what the next
// message carries, keeping it as a file so the conversation can draw it. False (and the
// status bar says why) when the agent takes no pictures, or it is not one.
bool agent_paste_image(App *app, Str bytes);
// The model settings of the agent, for others who ask a model (the review's guide).
typedef struct AiConfig AiConfig;
const AiConfig *agent_config(App *app);
// Remembers that `text` was just copied from the selection of a tab, so that pasting it in
// the agent's field can name its file and lines. Anything else copied forgets it.
void agent_note_copy(App *app, Tab *t, Str text);
// Pasting `text` in the agent's field: true when it was lines copied from a file, which then
// go with the next message as an attachment instead of as text.
bool agent_paste_reference(App *app, Str text);
// Text that goes with the next message of the agent panel, under a name; shows the panel.
void agent_attach_text(App *app, Str name, Str block);
void agent_drop_hover(App *app, bool over);
void agent_panel_scroll(App *app, f64 dy);
void agent_panel_context(App *app, const Event *ev);
Editor *agent_editor(App *app);
bool agent_enabled(App *app, const char *action);
// A control of the panel as drawn in the last frame, by name ("stop", "send", "follow"), for tests.
bool agent_target(App *app, Str name, RectF *out);
// The queries "agent.*" of app_query (documentation/testing.md lists them).
bool agent_query(App *app, Str name, Str arg, Arena *arena, Str *out, Str *error);
// Threads by their id, for the control socket (control.c). The state is a ThreadState
// (ai/thread_file.h), -1 for no such thread.
Str agent_threads_json(App *app, Arena *arena);
bool agent_thread_new(App *app, Str agent, Str worktree, Str prompt, char *id_out, Arena *arena,
                      Str *error);
bool agent_thread_send(App *app, Str id, Str text, Arena *arena, Str *error);
// The same, with what the transcript shows of the message (empty: all of it).
bool agent_thread_send_shown(App *app, Str id, Str text, Str shown, Arena *arena, Str *error);
// For review_agent.c. The open thread about the review with this base (the last one opened),
// without showing it; false when there is none.
bool agent_find_review_thread(App *app, const char *spec, char *id_out);
// That thread, made when there is none and `create` (a thread that only reads, in plan mode),
// shown in the panel. id_out holds 40 bytes.
bool agent_review_thread(App *app, const char *spec, bool create, char *id_out);
// What a thread shows, and whether a turn is under way; NULL for no such thread.
const struct Transcript *agent_thread_transcript(App *app, Str id, bool *working);
// The thread's record of what became of its proposals, to read and change in place; kept with
// the thread. NULL for no such thread.
char *agent_thread_proposals(App *app, Str id, usize *cap);
// Shows the panel with the keyboard in its field.
void agent_focus_field(App *app);
int agent_thread_state(App *app, Str id);
bool agent_thread_text(App *app, Str id, bool whole, Arena *arena, Str *out);
bool agent_thread_diff(App *app, Str id, Arena *arena, Str *out);
bool agent_thread_stop(App *app, Str id);
bool agent_thread_answer(App *app, Str id, bool allow, Arena *arena, Str *error);
bool agent_thread_set_mode(App *app, Str id, Str mode, Arena *arena, Str *error);
enum {
    AGENT_PANEL,
    AGENT_NEW_THREAD,
    AGENT_CLOSE_THREAD,
    AGENT_NEXT_THREAD,
    AGENT_MOVE_THREAD_LEFT,
    AGENT_MOVE_THREAD_RIGHT,
    AGENT_RENAME_THREAD,
    AGENT_THREADS,
    AGENT_NEW_WORKTREE_THREAD,
    AGENT_OPEN_WORKTREE,
    AGENT_REVIEW_WORKTREE,
    AGENT_TAKE_WORK,
    AGENT_PERMISSION_MODE,
    AGENT_TOGGLE_PLAN_MODE,
    AGENT_TRUST_FOLDER,
    AGENT_NEXT_ATTENTION,
    AGENT_DELETE_THREAD,
    AGENT_SEND,
    AGENT_STOP,
    AGENT_QUEUE_SEND_NOW,
    AGENT_QUEUE_EDIT,
    AGENT_QUEUE_REMOVE,
    AGENT_QUEUE_CLEAR,
    AGENT_COPY,
    AGENT_COPY_MESSAGE,
    AGENT_COPY_CODE,
    AGENT_OPEN_IMAGE,
    AGENT_COPY_THREAD,
    AGENT_EDIT_MESSAGE,
    AGENT_EDIT_CANCEL,
    AGENT_ADD_SELECTION,
    AGENT_REVIEW,
    AGENT_ACCEPT_HUNK,
    AGENT_REJECT_HUNK,
    AGENT_ACCEPT_ALL,
    AGENT_REJECT_ALL,
    AGENT_ACCEPT_COMPLETION,
    AGENT_TOGGLE_COMPLETIONS,
    AGENT_DISMISS_COMPLETION,
    AGENT_CHOOSE,
    AGENT_REMOVE_ATTACHMENT,
    AGENT_PASTE_TEXT,
    AGENT_OPEN_ATTACHMENT,
    AGENT_SIGN_IN,
    AGENT_OPTIONS,
    AGENT_UNDO_CHANGE,
    AGENT_FOLLOW,
    AGENT_PLAN_PROCEED,
    AGENT_PLAN_PROCEED_IN_THREADS,
    AGENT_PLAN_REVISE,
    AGENT_PLAN_COMMENT,
    AGENT_PLAN_OPEN,
};
void act_agent(App *app, int what, int b);

// control.c: the control socket and `wye ctl`.
void control_init(App *app);
void control_shutdown(App *app);
void control_tick(App *app);
// Where the window's control socket is; NULL when it has none.
const char *control_socket(App *app);
// `ms`, or less when a wait of a client times out sooner.
u32 control_wait_ms(App *app, u32 ms);
// `wye ctl ...`: argv after "ctl". Returns the process's exit status.
int control_main(int argc, char **argv);

// predict.c: edit predictions.
void predict_init(App *app);
void predict_shutdown(App *app);
// From the person's own settings ("edit_predictions"); a project cannot turn them on.
void predict_configure(App *app, const JsonValue *settings);
void predict_tick(App *app);
// How long the loop may sleep: `ms`, or less when a request is due sooner.
u32 predict_wait_ms(App *app, u32 ms);
// The modifiers held, for the mode that shows predictions only while Alt is down.
void predict_mods(App *app, u32 mods);
// Turned on: the model provider's inline completions then stay out of the way.
bool predict_enabled(App *app);
// A change is on screen: the keys of the "prediction" context are its.
bool predict_visible(App *app);
// Whether a key bound to `action` in that context is taken, or goes on to the editor.
bool predict_key_applies(App *app, const char *action, u32 mods);
// The next edits of a document are not the person typing (a reload, a formatter).
void predict_not_typing(App *app, OpenDoc *od);
// Over the text of a tab: the box of a change, or the hint at the edge.
void predict_draw(App *app, Tab *t);
// The status bar's segment, full or short; empty when off. tone: 0 plain, 1 dim, 2 bad.
const char *predict_status_text(App *app, bool narrow, int *tone);
enum {
    PREDICT_ACCEPT,
    PREDICT_ACCEPT_WORD,
    PREDICT_ACCEPT_LINE,
    PREDICT_DISMISS,
    PREDICT_SHOW,
    PREDICT_TOGGLE,
    PREDICT_STATS,
    PREDICT_MODEL,
    PREDICT_RESTART,
    PREDICT_DELETE_MODELS,
    PREDICT_MENU,
};
void act_predict(App *app, int what, int b);

// mic.c: the microphone, shared. Voice input and a recording each open it and each read every
// sample (16-bit mono at VOICE_RATE); the first to open it chooses the device. With a script's
// audio set (voice-audio), that plays instead and no device is opened.
enum { MIC_VOICE, MIC_RECORD, MIC_USERS };
void mic_init(App *app);
void mic_shutdown(App *app);
bool mic_open(App *app, u32 user, const char *device, bool *fell_back, char *error, usize cap);
void mic_close(App *app, u32 user);
bool mic_is_open(App *app, u32 user);
// The window closes: a microphone opened on it is let go (its users hear nothing more).
void mic_window_closing(App *app, Window *window);
usize mic_read(App *app, u32 user, i16 *out, usize cap);
// Takes the samples over (malloc'd).
void mic_set_script(App *app, i16 *samples, usize count);

// record.c: screen recording.
void record_init(App *app);
// Ends a recording that runs, and waits for its file.
void record_shutdown(App *app);
void record_tick(App *app);
// `ms`, or less while recording: the elapsed time shown, a frame owed, the microphone.
u32 record_wait_ms(App *app, u32 ms);
// After a frame is drawn and before it is shown: takes it when a recording wants it.
void record_frame(App *app);
// Over everything else: the outline of a recorded tab, and the controls when there is no status
// bar to hold them.
void record_draw(App *app);
bool record_mouse_down(App *app, f32 x, f32 y);
// The floating controls of the last frame, for tests: "mark", "pause" or "stop"; empty when
// they are not shown.
RectF record_control_rect(App *app, Str which);
// What the status bar shows: false when nothing is recorded. *paused, the elapsed time as text,
// and whether the red mark is lit (it blinks once a second).
bool record_status(App *app, bool *paused, char *elapsed, usize cap, bool *lit);
bool record_enabled(App *app, const char *action);
// A recording was stopped and its file is not written yet.
bool record_finishing(App *app);
// A recording runs, or is paused.
bool record_active(App *app);
// The window is closing: a recording of it stops and is written.
void record_window_closing(App *app, AppWindow *w);
// For application tests: "idle", "recording window 640x400 frames 3"...; the last file.
Str record_state_text(App *app, Arena *arena);
Str record_last_file(App *app, Arena *arena);
// For scripts: "state ...\nfile PATH\nframes N\ndropped N\nerror ...\n", the file in full.
Str record_script_text(App *app, Arena *arena);
enum { RECORD_WINDOW, RECORD_TAB, RECORD_PAUSE, RECORD_STOP, RECORD_MENU, RECORD_REVEAL };
void act_record(App *app, int what, int b);

// voice.c: voice input.
void voice_init(App *app);
void voice_shutdown(App *app);
// From the person's own settings ("voice"); a project cannot turn it on.
void voice_configure(App *app, const JsonValue *settings);
void voice_tick(App *app);
// `ms`, or less while recording, so that the loop wakes to take the microphone's samples.
u32 voice_wait_ms(App *app, u32 ms);
// Recording: the keys of the "voice" context are its.
bool voice_listening(App *app);
// Around a key press: which key started a recording, for push-to-talk. voice_key_down returns
// true when the key is the held shortcut repeating, which then goes nowhere else.
bool voice_key_down(App *app, u32 key, bool repeat);
void voice_key_dispatched(App *app);
void voice_key_up(App *app, u32 key);
// The status bar's segment; empty when voice input is off. tone: 0 plain, 1 dim, 2 bad.
const char *voice_status_text(App *app, int *tone);
// Scripts: a WAV file played instead of the microphone; the state, as text.
bool voice_set_script_audio(App *app, const char *path);
Str voice_state_text(App *app, Arena *arena);
bool voice_action_enabled(App *app, const char *action);
enum {
    VOICE_DICTATE,
    VOICE_COMMAND,
    VOICE_STOP,
    VOICE_CANCEL,
    VOICE_RESTART,
    VOICE_DELETE_MODELS,
    VOICE_MENU,
    VOICE_MICROPHONE,
    VOICE_LANGUAGE,
};
// The language voice input transcribes: "auto" or a code such as "it".
const char *voice_language(App *app);
// The Whisper model for that language: its own from "models", else "model".
const char *voice_model(App *app);
// The recording device voice input uses: a name, or "" for the system's default.
const char *voice_microphone(App *app);
void act_voice(App *app, int what, int b);
// A completion is shown as ghost text: Tab and Escape are its keys.
bool agent_ghost_shown(App *app);
// Whether the external agent of the thread shown is still opening its session: it ends by
// itself, ready or failed, and a test waits for it.
bool agent_starting(App *app);
// An MCP server of the settings is starting (or renewing its token).
bool agent_mcp_starting(App *app);
// Whether the external agent of the thread shown was asked for another model or option and
// has not answered: it answers by itself, and a test waits for it.
bool agent_changing(App *app);
// Something else set the inlays of a view; the ghost text is put back.
void agent_inlays_replaced(App *app, Tab *t);

// extensions.c: extensions.
void ext_init(App *app);
void ext_shutdown(App *app);
void ext_configure(App *app, const JsonValue *settings);
void ext_tick(App *app);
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
    EXT_INSTALL_DEV, // a folder loaded in place, and again when its files change
    EXT_RELOAD,
    EXT_REMOVE,
    EXT_MOVE,          // the panel's selection, by b
    EXT_BROWSE,        // the registry's extensions, to install one
    EXT_CHECK_UPDATES, // the registry asked for newer versions of the installed ones
    EXT_UPDATE,        // the panel's extension, to the registry's version
    EXT_TOGGLE,        // the panel's extension, turned off or on
};
void act_ext(App *app, int what, int b);
// ext_run.c: runs of extension functions.
struct Extension;
void ext_runs_init(App *app);
void ext_runs_shutdown(App *app);
// "extensions" of the settings: what each extension's wye_setting reads.
void ext_runs_configure(App *app, const JsonValue *settings);
// Asks the person what the next run in line wants to know, and notices a question closed.
void ext_runs_tick(App *app);
// Whether there is an active document for a command: the file in front, or the file of the
// excerpt the cursor is in.
bool ext_runs_has_document(App *app);
// The Output tabs of the extensions, as text: "Output · Name" and what it holds, one after
// the other (scripted tests).
Str ext_runs_output(App *app, Arena *arena);
// A run is computing or about to ask. One that waits for the person's answer is not busy.
bool ext_runs_busy(App *app);
// An event, for the extensions whose manifests ask for it: their handlers run one after the
// other. `od` is the document it is about; NULL for EXT_ON_PROJECT_OPEN. The kind is an
// ExtEventKind of ext/extension.h.
void ext_runs_event(App *app, int kind, OpenDoc *od);
// A save of `od` asked for: true when extensions handle "will-save" for it. The save then
// waits (od->will_save) and goes on with app_save_handled when they are done.
bool ext_runs_will_save(App *app, OpenDoc *od);
// What the handlers that failed said, a line each; of one extension, or of all (NULL).
Str ext_runs_failures(App *app, const char *id, Arena *arena);
u32 ext_runs_wait_ms(App *app, u32 ms);
// The workspace is closing: every run ends and no event starts another.
void ext_runs_stop(App *app);
// The installed extensions in the order of their ids; NULL for one that is off or broken.
// A number that changes whenever the list of installed extensions is made again.
u64 ext_generation(App *app);
u32 ext_installed_count(App *app);
const struct Extension *ext_installed(App *app, u32 index, const char **id);
// Runs a function of an extension's module: in the background, applied when it returns.
void ext_runs_start(App *app, const struct Extension *ext, const char *id, Str function, Str title);
// Ends the runs of one extension, or of all (NULL), with nothing applied. Before a module
// is freed: it waits for a run that is computing to leave it.
void ext_runs_cancel(App *app, const char *id);
// Removes what an extension kept, for every project: it goes with the extension.
void ext_runs_forget(App *app, const char *id);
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
// What each installed extension was granted, a line each: "tidy may run clang-format".
Str ext_permissions_summary(App *app, Arena *arena);
// "install-extension:<folder>": the same without a dialog.
void ext_install_folder(App *app, const char *path);
// "install-extension-dev:<folder>": the folder loaded where it is, for its author.
void ext_install_dev_folder(App *app, const char *path);
// workspace.c: reads settings, keymap and theme again now (extensions add to them).
void app_reload_config(App *app);
// defaults.c: the default settings, as Open Default Settings shows them.
Str app_default_settings(App *app, Arena *arena);

// http_client.c: request files (.http, .rest) sent from the editor.
bool http_client_is_request_file(const OpenDoc *od);
// A request is on its way (tests wait for it to end).
bool http_client_busy(App *app);
void http_client_tick(App *app);
void http_client_shutdown(App *app);
bool http_client_enabled(App *app, const char *action);
// For application tests: "idle" or "sending <request>"; the Response tab's text, "" without one.
Str http_client_state(App *app, Arena *arena);
Str http_client_response(App *app, Arena *arena);
enum {
    HTTP_SEND,        // the request under the cursor
    HTTP_CANCEL,      // the one on its way
    HTTP_ENVIRONMENT, // which environment of http-client.env.json the variables come from
};
void act_http(App *app, int what, int b);

// database.c: data sources, the Database panel, connections and passwords.
void database_init(App *app);
void database_shutdown(App *app);
// The person's settings ("data_sources"), and the project's .wye/data_sources.json once the
// folder is trusted.
void database_configure(App *app, const JsonValue *settings);
void database_tick(App *app);
void database_panel_draw(App *app, RectF area);
void database_panel_click(App *app, const Event *ev);
void database_panel_scroll(App *app, f64 dy);
void database_panel_context(App *app, const Event *ev);
// Typed text goes into the panel's filter while it has the keyboard.
void database_type(App *app, Str text);
bool database_enabled(App *app, const char *action);
// The colour of the data source of a grid or a console, and whether it is a production one.
bool database_tab_color(App *app, const Tab *t, Color *color, bool *production);
// The panel, the active grid and the Output tab, as text (scripted tests).
Str database_state_text(App *app, Arena *arena);
void database_doc_dropped(App *app, OpenDoc *od);
enum {
    DB_PANEL,
    DB_UP,
    DB_DOWN,
    DB_EXPAND,
    DB_COLLAPSE,
    DB_ACTIVATE,
    DB_ERASE,
    DB_ESCAPE,
    DB_CONNECT,
    DB_DISCONNECT,
    DB_REFRESH,
    DB_NEW_CONSOLE,
    DB_OPEN_TABLE,
    DB_SHOW_DDL,
    DB_IMPORT,
    DB_COPY_NAME,
    DB_COPY_QUALIFIED,
    DB_PROPERTIES,
    DB_ADD_SOURCE,
    DB_OUTPUT,
};
void act_database(App *app, int what, int b);

// grid.c: a table or a query result as a grid (TAB_GRID).
void grid_free(App *app, Tab *t);
void grid_draw(App *app, Tab *t, RectF area, bool focused);
void grid_mouse_down(App *app, Tab *t, const Event *ev);
void grid_mouse_drag(App *app, Tab *t, f32 x, f32 y);
void grid_mouse_up(App *app, Tab *t);
void grid_scroll(App *app, Tab *t, const Event *ev);
// Moves the view towards where the wheel sent it; true while it is still on its way.
bool grid_update(Tab *t, f64 dt);
// The WHERE or ORDER BY field of a table grid while it has the keyboard, or NULL.
Editor *grid_field(Tab *t);
bool grid_enabled(App *app, const char *action);
// Whether the tab is a grid that shows a query plan.
bool grid_is_plan(const Tab *t);
Str grid_state_text(App *app, Tab *t, Arena *arena);
enum {
    GRID_MOVE, // a: GridMotion, b: extend the selection
    GRID_COPY, // b: GridFormat
    GRID_SELECT_ALL,
    GRID_VIEW_VALUE,
    GRID_REFRESH,
    GRID_COUNT_ROWS,
    GRID_FETCH_ALL,
    GRID_FILTER, // b: 0 WHERE, 1 ORDER BY
    GRID_APPLY,  // the field's text
    GRID_LEAVE,  // the field, back to the cells
    GRID_NEXT_FIELD,
    GRID_EXPORT, // asks for a format and a file
    GRID_EDIT_CELL,
    GRID_SET_NULL,     // the selected cells
    GRID_REVERT,       // the changes under the selection, or all of them
    GRID_SUBMIT,       // shows the UPDATEs, then asks
    GRID_PLAN_COMPARE, // a plan: next to its baseline, or alone
    GRID_PLAN_KEEP,    // a plan: it is the baseline of the plans that follow, or no more
    GRID_ADD_ROW,      // b: 1 a copy of the current row
    GRID_DELETE_ROWS,  // the selected rows
    GRID_IMPORT,       // asks for a file and imports it into the table
};
void act_grid(App *app, int what, int b);
// "grid-export:FORMAT:PATH": the active grid's rows to PATH (relative to the project) in FORMAT
// (csv, tsv, json, sql, md, html), without questions; an existing file is not replaced.
bool grid_export_to(App *app, const char *spec);
// grid-import:PATH: the file at PATH imported into the active table grid, once confirmed.
bool grid_import_from(App *app, const char *path);

// console.c: SQL consoles and statements run from SQL files.
enum {
    CONSOLE_RUN,
    CONSOLE_STOP,
    CONSOLE_HISTORY,
    CONSOLE_SOURCE,
    CONSOLE_SCHEMA,
    CONSOLE_EXPLAIN, // b: 1 with ANALYZE, which runs the statement
};
void act_console(App *app, int what, int b);
bool console_enabled(App *app, const char *action);
// Whether a document is SQL, where Cmd+Enter runs a statement.
bool console_is_sql(App *app, const OpenDoc *od);
// The status bar's segment for the active console ("dev · public"), or false.
bool console_status_text(App *app, char *out, usize cap);
// Completion from the catalog of the console's source. False when the document is not bound
// to a data source; otherwise the items, in the arena, none while the catalog is being read.
bool console_complete(App *app, Tab *t, Arena *arena, LspCompletionItem **items, u32 *count);
// Called once per loop (database_tick does).
void console_tick(App *app);
void console_shutdown(App *app);

// containers.c: the containers of the machine as a graph, Docker's in the Containers tab and
// Podman's in the Podman tab. Nothing talks to an engine before its tab opens, and everything
// stops when it closes.
void containers_init(App *app);
void containers_shutdown(App *app);
void containers_tick(App *app);
// `ms`, or less when the engine has something due sooner, or a card is flashing.
u32 containers_wait_ms(App *app, u32 ms);
// While Docker's first answers, a list, an inspect or stats are on their way: a test settles
// after them.
bool containers_busy(App *app);
// Its font sets share the atlas of app->win->fonts: freed before those.
// A tab of either kind is going away.
void containers_tab_free(App *app, Tab *t);
// TAB_CONTAINERS and TAB_CONTAINER alike.
void containers_draw(App *app, Tab *t, RectF area, bool focused);
void containers_mouse_down(App *app, Tab *t, const Event *ev);
void containers_mouse_drag(App *app, Tab *t, f32 x, f32 y);
void containers_mouse_up(App *app, Tab *t, f32 x, f32 y);
void containers_scroll(App *app, Tab *t, const Event *ev);
// True while something moves (a card's flash): the loop keeps drawing.
bool containers_update(App *app, Tab *t);
void containers_context(App *app, Tab *t, const Event *ev);
// Typed text, while the graph has the keyboard: the filter. True when taken.
bool containers_type(App *app, Str text);
bool containers_enabled(App *app, const char *action);
// The engine of a tab of either kind; CONTAINER_ENGINES when it is not one.
ContainerEngine containers_tab_engine(App *app, Tab *t);
// The status bar's segment, "31/34 containers" ("3/4 Podman"), once the engine's tab has been
// opened.
bool containers_status_text(App *app, ContainerEngine engine, char *out, usize cap);
// Boxes, cards, links, the selection and the detail, as text (scripted tests). Never an
// environment value.
Str containers_state_text(App *app, ContainerEngine engine, Arena *arena);
// "container-select:NAME": selects a container by name in the tab actions are about
// (containers_current) and brings it into view.
bool containers_select_named(App *app, const char *name);
// --bench with --bench-containers: a generated scene of 200 containers, and a step per frame
// that pans and zooms between the overview and zoom 1.
void containers_bench_start(App *app);
void containers_bench_step(App *app, u64 frame);
enum {
    CONTAINERS_SHOW, // b: ContainerEngine
    CONTAINERS_FIT,
    CONTAINERS_ZOOM_IN,
    CONTAINERS_ZOOM_OUT,
    CONTAINERS_LOCK,
    CONTAINERS_RESET_LAYOUT,
    CONTAINERS_CHOOSE_PROJECTS,
    CONTAINERS_REFRESH,
    CONTAINERS_MOVE, // b: 0 left, 1 right, 2 up, 3 down
    CONTAINERS_OPEN, // the detail, then the logs
    CONTAINERS_ERASE,
    CONTAINERS_ESCAPE,
    CONTAINERS_CONTEXT_MENU,
    CONTAINER_START,
    CONTAINER_STOP,
    CONTAINER_RESTART,
    CONTAINER_RECREATE,
    CONTAINER_REBUILD,
    CONTAINER_LOGS,
    CONTAINER_SHELL,
    CONTAINER_OPEN_PORT,
    CONTAINER_OPEN_COMPOSE_FILE,
    CONTAINER_COPY_NAME,
    CONTAINER_COPY_ID,
    CONTAINER_REMOVE,
    COMPOSE_UP,
    COMPOSE_RESTART,
    COMPOSE_PULL,
    COMPOSE_DOWN,
    CONTAINERS_FIT_PROJECT,
    CONTAINER_DETAIL_VIEW, // b: 0 Info, 1 Stats, 2 Env, 3 Config
};
void act_containers(App *app, int what, int b);

// kube.c: a Kubernetes cluster as a graph, read only, through `kubectl proxy`. Nothing talks
// to the cluster before the tab opens, and everything stops when it closes.
void kube_shutdown(App *app);
void kube_tick(App *app);
// `ms`, or less when the engine has something due sooner.
u32 kube_wait_ms(App *app, u32 ms);
// While kubectl starts and the first lists come: a test settles after them.
bool kube_busy(App *app);
// A tab of either kind is going away.
void kube_tab_free(App *app, Tab *t);
// TAB_KUBE and TAB_KUBE_OBJECT alike.
void kube_draw(App *app, Tab *t, RectF area, bool focused);
void kube_mouse_down(App *app, Tab *t, const Event *ev);
void kube_mouse_drag(App *app, Tab *t, f32 x, f32 y);
void kube_mouse_up(App *app, Tab *t, f32 x, f32 y);
void kube_scroll(App *app, Tab *t, const Event *ev);
void kube_context(App *app, Tab *t, const Event *ev);
// Typed text, while the graph has the keyboard: the filter, or + - 0. True when taken.
bool kube_type(App *app, Str text);
bool kube_enabled(App *app, const char *action);
// The engine, boxes, cards, links, the selection and the detail, as text (scripted tests).
Str kube_state_text(App *app, Arena *arena);
// "kube-select:NAME": a card by "Kind/namespace/name", "namespace/name" or name.
bool kube_select_named(App *app, const char *name);
// "kube-context:NAME": follows another context of kubectl's configuration.
bool kube_use_context(App *app, const char *name);
enum {
    KUBE_SHOW,
    KUBE_FIT, // the selected card's namespace, else everything
    KUBE_ZOOM_IN,
    KUBE_ZOOM_OUT,
    KUBE_REFRESH,
    KUBE_CHOOSE_CONTEXT,
    KUBE_OPEN,
    KUBE_VIEW_INFO,
    KUBE_VIEW_PODS,
    KUBE_VIEW_EVENTS,
    KUBE_LOGS,
    KUBE_DESCRIBE,
    KUBE_YAML,
    KUBE_COPY_NAME,
    KUBE_LEFT,
    KUBE_RIGHT,
    KUBE_UP,
    KUBE_DOWN,
    KUBE_ESCAPE,
    KUBE_BACKSPACE,
};
void act_kube(App *app, int what, int b);

// agent.c: how long the lines an agent wrote stay tinted (ai.change_highlight_ms), and at most.
#define AGENT_TINT_MS 2000
#define AGENT_TINT_MAX_MS 60000
// ai.max_delegates: the delegated threads one thread may have at work at once.
#define AGENT_DELEGATES 4
#define AGENT_DELEGATES_MAX 8

// stats_view.c: the Statistics tab, what the files of the project or of one of its folders are
// made of, counted on the thread pool (workspace/code_stats.h).
enum {
    STATS_SHOW_PROJECT,
    STATS_SHOW_FOLDER, // the file tree's selection, or the active file's folder
    STATS_REFRESH,
    STATS_IGNORED, // count what .gitignore hides too, or not
    STATS_UP,      // the folder above
    STATS_SCROLL,  // b: ±1 a line, ±2 a page, ±3 to an end
};
void act_stats(App *app, int what, int b);
bool stats_enabled(App *app, const char *action);
bool stats_is(const Tab *t);
void stats_draw(App *app, Tab *t, RectF area);
void stats_mouse_down(App *app, Tab *t, const Event *ev);
void stats_mouse_up(App *app, Tab *t, f32 x, f32 y);
void stats_mouse_move(App *app, f32 x, f32 y);
void stats_scroll(App *app, Tab *t, const Event *ev);
void stats_tab_free(App *app, Tab *t);
void stats_shutdown(App *app);
// For tests: what the tab shows, as text, and where a part of it is ("folder 1", "file 2",
// "crumb 0", "refresh", "ignored", "more").
Str stats_state(App *app, Arena *arena);
bool stats_target(App *app, Str what, Str arg, RectF *out);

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

#endif
