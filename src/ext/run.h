// ext/run: one run of a function of an extension's module. Headless.
//
// A run is one call of one exported function, a command or an event handler,
// in a fresh instance. It reads the documents it was given as they were when
// it started, each an immutable BufferSnapshot, so it can execute on another
// thread; what it asks to change is recorded and handed back as ExtEffects
// when the function returns. A run that traps, runs out of fuel or is freed
// before its end changes nothing.
//
// What needs the editor or the person (a file that is not open, the list of
// the project's files, a prompt) suspends the run: ext_run_step returns
// EXT_STEP_ASKS, the caller answers ext_run_request with ext_run_answer and
// calls ext_run_step again. To the module the import is an ordinary call that
// returns the answer.
//
//   ExtRun *run = ext_run_new(ext, S("sort_lines"), S("Sort Lines"), &input, NULL);
//   for (;;) {
//       ExtStep step = ext_run_step(run);          // on any one thread
//       ... ext_run_tellings(run, &count) ...      // messages so far
//       if (step != EXT_STEP_ASKS) break;
//       ext_run_answer(run, &answer);
//   }
//   if (step == EXT_STEP_DONE) ... ext_run_effects(run) ...
//   ext_run_free(run);
//
// A run belongs to one thread at a time: nothing here locks.
#ifndef WYE_EXT_RUN_H
#define WYE_EXT_RUN_H

#include "ext/extension.h"

// What a run can ask for at most. One table, the same numbers as the page.
enum {
    EXT_MAX_OPENED = 64,           // documents opened or created by one run
    EXT_MAX_EDITS = 100000,        // replacements, over every document
    EXT_MAX_SELECTIONS = 1000,     // ranges of one wye_doc_select
    EXT_MAX_ASKS = 32,             // prompts, pickers and confirmations
    EXT_MAX_PICK_ITEMS = 2000,     // lines of one picker
    EXT_MAX_PATH = 1024,           // bytes of a path or a glob
    EXT_MAX_TITLE = 160,           // bytes of a prompt's or picker's title
    EXT_MAX_MESSAGE = 300,         // bytes of a status bar message
    EXT_MAX_LOG = 4096,            // bytes of one log line
    EXT_MAX_FILES = 20000,         // files one wye_files lists
    EXT_MAX_ACTIONS = 32,          // named actions one run asks for
    EXT_MAX_EXECS = 16,            // programs one run starts
    EXT_MAX_REQUESTS = 16,         // HTTP requests of one run
    EXT_MAX_ARGS = 64,             // arguments of a program, its name among them
    EXT_MAX_URL = 2048,            // bytes of a URL
    EXT_MAX_WAITS = 1000,          // times one run waits for the editor or the person
    EXT_MAX_STATE_KEY = 64,        // bytes of a state key
    EXT_MAX_STATE_VALUE = 64 << 10 // bytes of one state value
};
#define EXT_MAX_INSERTED (64ull << 20) // bytes of text inserted by one run
#define EXT_MAX_OUTPUT (1u << 20)      // bytes one run appends to its Output tab
#define EXT_MAX_ANSWER (1u << 20)      // bytes of a prompt's answer, a list of files or of items
#define EXT_MAX_STATE (1u << 20)       // bytes of an extension's whole state for a project
#define EXT_MAX_INPUT (1u << 20)       // bytes of a program's input, or of a request's body
#define EXT_CANCELLED (-1)             // WYE_CANCELLED: the person closed what was asked
#define EXT_DENIED (-2)                // WYE_DENIED: not granted, or the folder is not trusted
#define EXT_FAILED (-3)                // WYE_FAILED: it could not be done, or took too long

// A document as a run gets it. The run takes the snapshot over and frees it.
typedef struct ExtDocInput {
    u64 id;              // the host's name for it, given back with its effects
    BufferSnapshot snap; // the text the run reads
    Str path;            // as wye_path gives it: absolute, empty for an untitled document
    Str relative;        // inside the project's folder: what wye_doc_path gives; else empty
    Str language;
    const ExtRange *selections; // the primary one first
    u32 selection_count;
    bool dirty;
} ExtDocInput;

typedef struct ExtStateEntry {
    Str key, value;
} ExtStateEntry;

// What a run is not allowed, by what started it: the call returns as a failed one does (0, or
// EXT_CANCELLED for a question) and the run goes on.
enum {
    EXT_NO_EDITS = 1 << 0,   // wye_doc_replace, wye_doc_create
    EXT_NO_ASKING = 1 << 1,  // wye_prompt, wye_pick, wye_confirm
    EXT_NO_SAVES = 1 << 2,   // wye_doc_save
    EXT_NO_ACTIONS = 1 << 3, // wye_action
};
// What the handler of an event is refused: no edits where the event's table says "no", no
// question while a save waits, no save from inside one.
u32 ext_event_refuses(ExtEventKind kind);

typedef struct ExtRunInput {
    const ExtDocInput *docs; // the open documents
    u32 doc_count;
    u32 active;  // index + 1 of the active document; 0 for none
    u32 event;   // index + 1 of the document the event is about; 0 for none, and for a command
    u32 refuses; // EXT_NO_...
    // The project's folder is trusted: without it wye_exec and wye_http are denied whatever
    // the manifest declares.
    bool trusted;
    const ExtStateEntry *state; // what the extension kept for this project
    u32 state_count;
    // The person's values for the extension's settings, a JSON object; NULL for none. Keys the
    // manifest does not declare are not readable.
    const JsonValue *settings;
    // What a search provider's function reads with wye_input_read, and the count of results
    // wye_search_count writes: extension_search_request and extension_search_results.
    Str search_input; // copied
    u32 search_count;
} ExtRunInput;

typedef enum ExtStep {
    EXT_STEP_DONE,   // it returned: ext_run_effects
    EXT_STEP_FAILED, // ext_run_error says why; nothing is to be applied
    EXT_STEP_ASKS,   // ext_run_request, then ext_run_answer and another step
} ExtStep;

typedef enum ExtAsk {
    EXT_ASK_OPEN,    // text: a path of the project. Answer: the document, or none
    EXT_ASK_CREATE,  // text: a path. Answer: value 1 when no such file exists
    EXT_ASK_FILES,   // text: a glob. Answer: the paths, one per line
    EXT_ASK_PROMPT,  // text: the title, detail: what the field starts with. Answer: text
    EXT_ASK_PICK,    // text: the title, detail: the items, one per line. Answer: value, an index
    EXT_ASK_CONFIRM, // text: the question. Answer: value 1 or 0
    // What the manifest's permissions were checked for before the run asks:
    EXT_ASK_EXEC, // text: a program and its arguments, one a line; detail: its standard input.
                  // Answer: value, its exit status, and text, what it wrote
    EXT_ASK_HTTP, // text: "METHOD URL"; detail: the body. Answer: value, the status, and text
} ExtAsk;

typedef struct ExtRequest {
    ExtAsk kind;
    Str text, detail;
} ExtRequest;

typedef struct ExtAnswer {
    bool cancelled; // closed by the person, or not possible here
    i32 value;
    Str text;               // copied
    const ExtDocInput *doc; // EXT_ASK_OPEN: copied, its snapshot taken over; NULL for none
} ExtAnswer;

typedef enum ExtTellKind { EXT_TELL_MESSAGE, EXT_TELL_LOG, EXT_TELL_OUTPUT } ExtTellKind;

typedef struct ExtTelling {
    ExtTellKind kind;
    Str text;
} ExtTelling;

// What a run changed in one document.
typedef struct ExtDocEffects {
    u64 id;                     // 0 for a document the run created
    Str path;                   // of a created one, inside the project
    const BufferSnapshot *snap; // what its offsets refer to; NULL for a created one (empty)
    // Sorted, not overlapping, as offsets of the text the run read. Two of them may touch:
    // ext_join_edits makes them one.
    const Replacement *edits;
    u32 edit_count;
    // What wye_doc_select asked for, as offsets of the text the run read: ext_map_range
    // carries them through the edits.
    const ExtRange *selections;
    u32 selection_count;
    bool save;
    u32 show; // 0 when it is not to be shown; else its turn among those shown, from 1
} ExtDocEffects;

typedef struct ExtEffects {
    const ExtDocEffects *docs; // only those with something to do; created ones in order
    u32 doc_count;
    const ExtStateEntry *state; // keys set, each once with its last value; empty removes
    u32 state_count;
    const Str *actions; // named actions to run last, in the order asked; each was granted
    u32 action_count;
} ExtEffects;

// `title` names the run in errors. `limits` may be NULL. NULL, with the reason in `error`, when
// the module does not export the function or cannot be instantiated.
typedef struct ExtRun ExtRun;
ExtRun *ext_run_new(const Extension *ext, Str function, Str title, const ExtRunInput *input,
                    const WasmLimits *limits, char *error, usize error_cap);
void ext_run_free(ExtRun *run);
// Runs until the function returns, fails or asks. Each stretch has the whole fuel.
ExtStep ext_run_step(ExtRun *run);
const ExtRequest *ext_run_request(const ExtRun *run);
void ext_run_answer(ExtRun *run, const ExtAnswer *answer);
const char *ext_run_error(const ExtRun *run);
const ExtEffects *ext_run_effects(const ExtRun *run);
// What it said since the last call, in order. Valid until the next step.
const ExtTelling *ext_run_tellings(ExtRun *run, u32 *count);

// What a search provider's function wrote, valid until the run is freed. `path` is as it was
// written, not checked; `path_long` when more than EXT_SEARCH_PATH_MAX bytes were.
typedef struct ExtSearchWritten {
    Str path;
    bool path_long;
    const ExtSearchResult *results;
    u32 result_count;
} ExtSearchWritten;
ExtSearchWritten ext_run_search(const ExtRun *run);

// Where an offset of the original text is once `edits` (sorted, not overlapping) are made.
// The start of a replaced range stays before the new text and its end goes after it, so a
// range that was replaced becomes its replacement; a cursor counts as an end.
ExtRange ext_map_range(const Replacement *edits, u32 count, ExtRange range);
// Edits that touch made one, so that what is left are separate places.
Replacement *ext_join_edits(Arena *arena, const Replacement *edits, u32 count, u32 *out_count);
// Carries a run's edits from the text it read to the text as it is now, as a concurrent
// replica's would be: each end is an anchor on `read`, resolved on `now`. What was typed
// meanwhile inside a replaced range is not replaced with it, so an edit may come back as
// several; a range whose text was deleted meanwhile becomes the place that is left. The
// result is sorted and not overlapping, as ExtDocEffects.edits are.
Replacement *ext_rebase(Arena *arena, const BufferSnapshot *read, const BufferSnapshot *now,
                        const Replacement *edits, u32 count, u32 *out_count);
// The same for a range: its start holds on to the text before it, its end to the text after.
ExtRange ext_rebase_range(const BufferSnapshot *read, const BufferSnapshot *now, ExtRange range);

// What an extension keeps for a project, as its file holds it: a JSON object of strings. A file
// that is not one, or holds more than EXT_MAX_STATE, is no state at all.
ExtStateEntry *ext_state_parse(Arena *arena, Str json, u32 *count);
// The file once a run's changes are made to it: keys set, and removed by an empty value.
Str ext_state_apply(Arena *arena, Str json, const ExtStateEntry *changes, u32 count);

// Whether the module can be instantiated with the imports its extension's API version has:
// what extension_load checks, so that a missing import shows before a command is run.
bool ext_module_links(const Extension *ext, char *error, usize error_cap);
// The imports of module "wye": those of version 1, the ten of a command and the six of a
// search provider, then those of version 2.
const WasmImport *ext_api(u32 version, u32 *count);

#endif
