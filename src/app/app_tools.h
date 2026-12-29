// app/app_tools: part of app.h, which includes it at its end: the functions of the debugger, tests
// and coverage, boards on USB, and the files shown in tabs of their own: circuit boards, 3D models,
// PDFs, notebooks, tables, spreadsheets, Python, hex.
// Include app/app.h, not this file.
#ifndef WYE_APP_APP_TOOLS_H
#define WYE_APP_APP_TOOLS_H

#include "app/app.h"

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
// The person trusts `folder`: remembered, and what waited for it goes on (app_trust_changed).
// False, with why in the status bar, when it could not be remembered.
bool app_trust(App *app, Str folder);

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
// Whether the debug adapter still owes an answer (a test waits for it).
bool debug_awaiting(App *app);
// Everything the debugger shows, as text (scripted tests).
Str debug_state_text(App *app, Arena *arena);
// Evaluates an expression in the program being debugged, in the frame that is shown. `fn` is
// always called, once. For what is not typed by the person: nothing is written in the console.
typedef void (*DebugEvalFn)(void *user, bool ok, Str result);
void debug_evaluate(App *app, Str expr, DebugEvalFn fn, void *user);
// The value of an expression under the pointer in a file, while the program is stopped. False
// when the debugger has nothing to say about it, and fn is then not called.
bool debug_hover(App *app, const OpenDoc *od, Str expr, DebugEvalFn fn, void *user);

#endif
