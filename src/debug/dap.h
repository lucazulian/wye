// debug/dap: the Debug Adapter Protocol client. Headless.
//
// One DapSession lives as long as the project is open. It keeps what outlasts
// a run (breakpoints, watches) and, while an adapter runs as a child process,
// what the adapter says about the program: threads, the call stack, the
// variables of the chosen frame. Everything is driven from one thread by
// dap_poll; nothing here blocks on the adapter.
//
// Rows are counted from 0 here, as everywhere in Wye; the protocol's lines
// (from 1) exist only on the wire.
//
// The adapter is not trusted to be well behaved: every list it sends is
// bounded, every string is cut to a sane length, and a stream that makes no
// sense ends the run, never the editor.
#ifndef WYE_DAP_H
#define WYE_DAP_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/json.h"
#include "base/str.h"
#include "text/buffer.h"

#define DAP_MAX_THREADS 1024
#define DAP_MAX_FRAMES 200
#define DAP_MAX_CHILDREN 2000 // variables shown under one parent
#define DAP_MAX_VARS 20000    // rows of the variables tree
#define DAP_MAX_TEXT 4096     // bytes kept of a name or a value
#define DAP_MAX_WATCHES 64
#define DAP_MAX_BREAK_FILES 512
#define DAP_MAX_BREAKS 1024 // per file

// --- launch configurations -------------------------------------------------------

typedef struct DapConfig {
    Str label;
    Str adapter;        // "lldb-dap", "gdb", "debugpy", or a name of the person's
    Array(Str) command; // the adapter's command line when the file gives one
    bool attach;
    bool project; // from the project's file rather than the person's own
    // debugpy: the interpreter that runs the adapter and the program. From the configuration's
    // "python" when it is a string; else the caller's to set (the project's interpreter);
    // empty for python3 from PATH.
    Str python;
    const JsonValue *raw;
} DapConfig;
typedef Array(DapConfig) DapConfigs;

// Appends the configurations of a file: a list (or { "configurations": [] }) of
//   { "label": "tests", "adapter": "lldb-dap", "request": "launch",
//     "program": "build/debug/wye_tests", "args": ["rope"], "cwd": ".",
//     "env": { "A": "1" }, "stopOnEntry": false }
// Members the client does not know are passed to the adapter as they are.
bool dap_configs_load(DapConfigs *configs, Str json, bool project, Arena *arena, Str *error);
void dap_configs_free(DapConfigs *configs);
// The adapter's command line, ending with NULL: the configuration's own, or
// the one built in for its adapter. NULL (and *error) when there is none or
// the program is not installed.
char **dap_adapter_command(const DapConfig *config, Arena *arena, Str *error);
// Whether the configuration's adapter is debugpy ("debugpy" or "python").
bool dap_config_is_python(const DapConfig *config);
// The arguments of the launch or attach request, as JSON: the configuration
// without the client's own members, "${workspaceFolder}" replaced by root,
// and program and cwd made absolute. debugpy also gets "python", the interpreter that runs
// the program, when the configuration does not give its own.
Str dap_launch_arguments(const DapConfig *config, const char *root, Arena *arena);

// --- the session -----------------------------------------------------------------

typedef struct DapSession DapSession;

typedef enum DapState {
    DAP_OFF,      // no adapter
    DAP_STARTING, // the adapter is being set up
    DAP_RUNNING,
    DAP_STOPPED, // at a breakpoint, after a step, on a crash
    DAP_ENDING,  // asked to end, waiting for the adapter to leave
} DapState;

// What the adapter asks to run in a terminal (the program being debugged).
typedef struct DapTerminal {
    const char *title, *cwd; // may be empty
    char **argv;             // ends with NULL
    char **env;              // "NAME=value", ends with NULL
} DapTerminal;

typedef struct DapHost {
    void *user;
    // From another thread: there is something for dap_poll.
    void (*wake)(void *user);
    // Output of the program ("stdout", "stderr") and of the adapter ("console").
    void (*output)(void *user, const char *category, Str text);
    // False when it cannot be done; the adapter is told so.
    bool (*run_in_terminal)(void *user, const DapTerminal *terminal);
} DapHost;

typedef struct DapLaunch {
    char *const *argv;    // the adapter
    const char *cwd;      // for the adapter; may be NULL
    const char *log_path; // its stderr; may be NULL
    const char *adapter;  // its name, as the protocol's adapterID
    const char *name;     // the session's, among several (a configuration's label); may be NULL
    bool attach;
    Str arguments; // JSON object, see dap_launch_arguments
} DapLaunch;

typedef struct DapThread {
    i64 id;
    const char *name;
} DapThread;

typedef struct DapFrame {
    i64 id;
    const char *name;
    const char *path; // "" when the adapter knows no source file
    u32 row;
} DapFrame;

typedef struct DapVar {
    const char *name, *value, *type;
    u32 depth;
    bool scope;    // "Locals", "Globals"... rather than a variable
    bool parent;   // it has members to show
    bool expanded; // and they are shown (or on their way)
} DapVar;

typedef struct DapWatch {
    const char *expr, *value; // value: "" until there is one
    bool failed;              // value says why
} DapWatch;

typedef void (*DapEvalFn)(void *user, bool ok, Str result);

DapSession *dap_new(DapHost host);
void dap_free(DapSession *s);
// Starts the adapter and the run. False (see dap_status) when the adapter
// cannot be started or a run is under way.
bool dap_start(DapSession *s, const DapLaunch *launch);
// Reads what the adapter sent. True when something to show has changed.
bool dap_poll(DapSession *s);
DapState dap_state(const DapSession *s);
// Whether the adapter of this session or of a child still owes an answer: what the session
// shows may change without anything more being asked.
bool dap_awaiting(const DapSession *s);
// One line about the run: "running", "stopped: breakpoint", "exited with code 1"...
const char *dap_status(const DapSession *s);
// Why the program stopped ("breakpoint", "step", "exception"...) and what the
// adapter adds to that; "" while it runs.
const char *dap_stop_reason(const DapSession *s);
const char *dap_stop_text(const DapSession *s);
// Changes whenever there is a new place to show: the stack of a stop has
// arrived, or another frame or thread was chosen.
u64 dap_place_serial(const DapSession *s);
bool dap_exit_code(const DapSession *s, i64 *code);

void dap_continue(DapSession *s);
void dap_pause(DapSession *s);
void dap_step_over(DapSession *s);
void dap_step_in(DapSession *s);
void dap_step_out(DapSession *s);
// Continues to a row, as if a breakpoint were there for this once.
void dap_run_to(DapSession *s, const char *path, u32 row);
// Ends the program and the adapter. The session is DAP_OFF shortly after.
void dap_stop(DapSession *s);

// Sessions: this one (0) and the children the adapter asked for with startDebugging, each a
// new instance of the adapter started the same way, with the configuration it gave. The
// threads, frames, variables, steps and evaluations above are those of the session in focus:
// the last that stopped, or the one chosen. Stopping stops them all.
u32 dap_session_count(const DapSession *s);
const char *dap_session_name(const DapSession *s, u32 index);
DapState dap_session_state(const DapSession *s, u32 index);
u32 dap_session_focus(const DapSession *s);
void dap_session_select(DapSession *s, u32 index);

u32 dap_thread_count(const DapSession *s);
DapThread dap_thread(const DapSession *s, u32 index);
i64 dap_current_thread(const DapSession *s);
void dap_select_thread(DapSession *s, i64 id);
u32 dap_frame_count(const DapSession *s);
DapFrame dap_frame(const DapSession *s, u32 index);
// The frame whose variables are shown: at a stop, the innermost one that has
// a source file.
u32 dap_current_frame(const DapSession *s);
void dap_select_frame(DapSession *s, u32 index);

// The variables of the current frame as the rows of a tree.
u32 dap_var_count(const DapSession *s);
DapVar dap_var(const DapSession *s, u32 index);
// Shows or hides the members of a row; they are asked of the adapter then.
void dap_var_toggle(DapSession *s, u32 index);
// Gives the variable of a row a new value, written in the program's language. fn gets the
// value the adapter shows then, or why it could not.
bool dap_can_set_variable(const DapSession *s);
void dap_var_set(DapSession *s, u32 index, Str value, DapEvalFn fn, void *user);

// Watches are evaluated in the current frame at every stop.
bool dap_watch_add(DapSession *s, Str expr);
void dap_watch_remove(DapSession *s, u32 index);
u32 dap_watch_count(const DapSession *s);
DapWatch dap_watch(const DapSession *s, u32 index);
// Evaluates what was typed in the console. fn is always called, once: with
// the answer, or with the reason there is none.
void dap_evaluate(DapSession *s, Str expr, DapEvalFn fn, void *user);
// The same for a value the editor reads itself: whole, where the adapter can give it so
// (the "clipboard" context), rather than shortened for a console.
void dap_evaluate_whole(DapSession *s, Str expr, DapEvalFn fn, void *user);
// The value of an expression under the pointer, while the program is stopped.
void dap_evaluate_hover(DapSession *s, Str expr, DapEvalFn fn, void *user);

// The instructions around the current frame, for a frame without a source file or when asked.
// dap_disassemble asks for them; they come with a new dap_disassembly_serial.
typedef struct DapInstruction {
    const char *address, *bytes, *text, *symbol; // "" when not given
    bool current;                                // where the frame is
} DapInstruction;
bool dap_can_disassemble(const DapSession *s);
bool dap_disassemble(DapSession *s);
u32 dap_instruction_count(const DapSession *s);
DapInstruction dap_instruction(const DapSession *s, u32 index);
u64 dap_disassembly_serial(const DapSession *s);
// Steps go one instruction at a time, where the adapter can, while this is on.
void dap_step_by_instruction(DapSession *s, bool on);

// --- breakpoints -----------------------------------------------------------------
// Per file. While the file is open (dap_breaks_attach) they are Anchors in
// its buffer and move with the text; dap_poll sends them again when their
// rows have changed. Otherwise they are rows.

// Returns whether the row has a breakpoint now.
bool dap_break_toggle(DapSession *s, const char *path, u32 row);
void dap_breaks_attach(DapSession *s, const char *path, const Buffer *buf);
// The buffer is going away (or the file was written): the rows are kept.
void dap_breaks_detach(DapSession *s, const char *path);
void dap_breaks_clear(DapSession *s);
// The rows of a file, in order. Returns how many there are.
u32 dap_break_rows(DapSession *s, const char *path, Arena *arena, u32 **rows);
// Whether a row has one: cheap enough to ask for every row drawn.
bool dap_break_at(DapSession *s, const char *path, u32 row);
// 1 when the adapter placed it, 0 when it could not (yet), -1 when no adapter
// was asked.
int dap_break_verified(DapSession *s, const char *path, u32 row);
// The files that have breakpoints.
u32 dap_break_file_count(const DapSession *s);
const char *dap_break_file(const DapSession *s, u32 index);
// Changes whenever a breakpoint was set, removed or moved to another row.
u64 dap_breaks_serial(const DapSession *s);

// What a breakpoint does besides stopping; empty for none. The adapter reads each in its own
// language: the condition is an expression, the hit count something like "3" or ">= 5", the
// log message text whose {expression} parts it evaluates. A breakpoint with a log message
// logs instead of stopping. What the adapter does not take is ignored and said in the console.
typedef struct DapBreakSettings {
    Str condition, hit, log;
} DapBreakSettings;
// The settings of the breakpoint at a row; false when the row has none.
bool dap_break_settings(DapSession *s, const char *path, u32 row, DapBreakSettings *out);
// Puts a breakpoint on a row with these settings, replacing the ones it had. False when the
// file has too many.
bool dap_break_set(DapSession *s, const char *path, u32 row, const DapBreakSettings *settings);

// Breakpoints on functions, by name, kept between runs. settings' log is not used.
typedef struct DapFuncBreak {
    const char *name, *condition, *hit; // "" for none
    int verified;                       // 1, 0, or -1 when no adapter was asked
} DapFuncBreak;
bool dap_func_break_add(DapSession *s, Str name, const DapBreakSettings *settings);
void dap_func_break_remove(DapSession *s, u32 index);
u32 dap_func_break_count(const DapSession *s);
DapFuncBreak dap_func_break(const DapSession *s, u32 index);

// Breakpoints on data: the program stops when the variable of a row of the variables tree is
// written. They last as long as the run. fn says what is watched, or why it cannot be.
typedef struct DapDataBreak {
    const char *description;
    int verified;
} DapDataBreak;
bool dap_can_data_break(const DapSession *s);
void dap_data_break_add(DapSession *s, u32 var_index, DapEvalFn fn, void *user);
void dap_data_break_remove(DapSession *s, u32 index);
u32 dap_data_break_count(const DapSession *s);
DapDataBreak dap_data_break(const DapSession *s, u32 index);

// Breakpoints and watches as JSON, to keep them between runs of the editor.
void dap_save(DapSession *s, ByteBuf *out);
bool dap_load(DapSession *s, Str json);

// --- for tests and the fuzz target ---------------------------------------------
// A run without a process: what the adapter would send is given to dap_feed,
// and what the client sends is collected for dap_take_sent.
void dap_start_detached(DapSession *s, const DapLaunch *launch);
void dap_feed(DapSession *s, Str bytes);
void dap_take_sent(DapSession *s, ByteBuf *out);

#endif
