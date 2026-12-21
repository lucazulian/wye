// wye.h: what Wye offers to an extension's WebAssembly module.
//
// A command is a function of the module, taking and returning nothing, exported under the
// name the manifest gives it ("function", or the command's id with _ for -). An event
// handler is the same, named by "events" of the manifest. Wye runs each in a fresh instance
// of the module: nothing in memory is kept from one run to the next (wye_state_set keeps
// what must last), and memory taken with wye_alloc needs no freeing.
//
// A run sees the project's documents as they were when it started. Offsets are bytes of
// their UTF-8 text. What it asks to change (replacements, selections, files created, saves,
// documents shown) is applied together when the function returns: edits as one undo step per
// document, then selections, then saves, then documents shown. Replacements refer to the
// original text and must not overlap. If the run fails (a trap, or too long a stretch)
// nothing is changed.
//
// A function that asks the person something (wye_prompt, wye_pick, wye_confirm) returns
// when they have answered: the run waits, without using its time.
//
// Two versions of the API exist. The manifest's "api": 2 gives all of this file; without it
// a module may import the ten functions of version 1 alone, marked (1) below, which work on
// the active document.
//
// Build with a clang that has the wasm32 target, see tidy/build.sh:
//   clang --target=wasm32 -O2 -nostdlib -ffreestanding -c mine.c
//   wasm-ld --no-entry --strip-all mine.o -o mine.wasm
// Any language that compiles to plain WebAssembly imports can use the same functions: the
// module "wye", the names below without the wye_ prefix, every argument and result an i32.
// The interpreter has no reference types, no SIMD, no threads and no exceptions.
#ifndef WYE_H
#define WYE_H

#include <stddef.h>
#include <stdint.h>

#define WYE_IMPORT(name) __attribute__((import_module("wye"), import_name(#name)))
// WYE_COMMAND(shout) { ... } defines the function a command named "shout" runs.
#define WYE_COMMAND(name) __attribute__((export_name(#name))) void name(void)

// WYE_EVENT(on_save) { ... } defines the function an event of the manifest runs.
#define WYE_EVENT(name) __attribute__((export_name(#name))) void name(void)

// --- version 1: the active document ------------------------------------------------

// (1) Bytes in the active document; 0 when there is none.
WYE_IMPORT(text_len) uint32_t wye_text_len(void);
// (1) Copies up to `len` bytes starting at `offset` into `to`. Returns how many.
WYE_IMPORT(text_read) uint32_t wye_text_read(uint32_t offset, char *to, uint32_t len);
// (1) The document's whole path and the name of its language ("c", "python"; empty for
// plain text). What fits in `cap` is copied; the whole length is returned.
WYE_IMPORT(path) uint32_t wye_path(char *to, uint32_t cap);
WYE_IMPORT(language) uint32_t wye_language(char *to, uint32_t cap);
// (1) The selections, the primary one first. A cursor is a selection with
// start == end. There is always at least one when there is a document.
WYE_IMPORT(selection_count) uint32_t wye_selection_count(void);
WYE_IMPORT(selection_start) uint32_t wye_selection_start(uint32_t index);
WYE_IMPORT(selection_end) uint32_t wye_selection_end(uint32_t index);
// (1) Replaces [start, end) with `len` bytes of UTF-8. Returns 1 when the change
// was taken, 0 when it cannot be: no document, a range outside the text or
// through the middle of a character, text that is not UTF-8.
WYE_IMPORT(replace) uint32_t wye_replace(uint32_t start, uint32_t end, const char *text, uint32_t len);
// (1) One line for the status bar (300 bytes at most).
WYE_IMPORT(message) void wye_message(const char *text, uint32_t len);
// (1) For the extension's author: goes to Wye's standard error (4096 bytes at most).
WYE_IMPORT(log) void wye_log(const char *text, uint32_t len);

// --- search providers ---
//
// A search provider is two functions, named by "request" and "results" in the
// manifest's "search_providers". Neither reaches the network: Wye makes the
// request, to the one host the manifest names.
//
// "request" reads the query as its input and writes the path and query string
// of the request, from "/", in pieces: 4000 bytes at most, printable ASCII with
// no space. "results" reads the answer's body as its input and calls
// wye_search_result once for each result. In a command there is no input, and
// the wye_search_ functions do nothing.
#define WYE_EXPORT(name) __attribute__((export_name(#name)))
// Bytes of the input.
WYE_IMPORT(input_len) uint32_t wye_input_len(void);
// Copies up to `len` bytes of the input starting at `offset` into `to`. Returns how many.
WYE_IMPORT(input_read) uint32_t wye_input_read(uint32_t offset, char *to, uint32_t len);
// Adds bytes to the path as they are.
WYE_IMPORT(search_path) void wye_search_path(const char *text, uint32_t len);
// Adds bytes to the path with everything but letters, digits and "-._~" as
// %XX: what a query, or any text that is not the provider's own, goes through.
WYE_IMPORT(search_path_escaped) void wye_search_path_escaped(const char *text, uint32_t len);
// Adds the number of results asked for, 1 to 20, in decimal.
WYE_IMPORT(search_count) void wye_search_count(void);
// One result. Wye keeps the first 20, cuts each field at 2 KB and drops a
// result whose address is not http:// or https://.
WYE_IMPORT(search_result)
void wye_search_result(const char *title, uint32_t title_len, const char *url, uint32_t url_len,
                       const char *extract, uint32_t extract_len);

// --- version 2 ---------------------------------------------------------------------

// A document of the project, for the length of the run. 0 is no document, and every function
// given 0, or a number that is no document, answers 0.
typedef uint32_t wye_doc;
typedef struct wye_range {
    uint32_t start, end;
} wye_range;
// What wye_prompt, wye_pick and wye_confirm answer when the person closes them. Not an error.
#define WYE_CANCELLED (-1)

// The active document: the file in front, or, in a tab that shows parts of several files,
// the file of the part the cursor is in. The document an event is about; 0 in a command.
WYE_IMPORT(doc_active) wye_doc wye_doc_active(void);
WYE_IMPORT(doc_event) wye_doc wye_doc_event(void);
// The open documents: wye_doc_at(0) to wye_doc_at(wye_doc_count() - 1).
WYE_IMPORT(doc_count) uint32_t wye_doc_count(void);
WYE_IMPORT(doc_at) wye_doc wye_doc_at(uint32_t index);
// A file of the project, read without being shown. `path` is relative to the project's
// folder and cannot leave it. 0 when there is no such file, or it is not text. At most 64
// documents are opened or created in one run.
WYE_IMPORT(doc_open) wye_doc wye_doc_open(const char *path, uint32_t len);
// A new, empty file. 0 when it exists. It is written when the run asks to save it.
WYE_IMPORT(doc_create) wye_doc wye_doc_create(const char *path, uint32_t len);

// The text as it was when the run got the document.
WYE_IMPORT(doc_len) uint32_t wye_doc_len(wye_doc doc);
WYE_IMPORT(doc_read) uint32_t wye_doc_read(wye_doc doc, uint32_t offset, char *to, uint32_t len);
// Its path inside the project (the whole path for a file outside it, nothing for an untitled
// document) and its language. What fits in `cap` is copied; the whole length is returned,
// as by every function here that gives text.
WYE_IMPORT(doc_path) uint32_t wye_doc_path(wye_doc doc, char *to, uint32_t cap);
WYE_IMPORT(doc_language) uint32_t wye_doc_language(wye_doc doc, char *to, uint32_t cap);
// 1 when it has changes that are not saved.
WYE_IMPORT(doc_dirty) uint32_t wye_doc_dirty(wye_doc doc);

// As wye_replace, in any document.
WYE_IMPORT(doc_replace)
uint32_t wye_doc_replace(wye_doc doc, uint32_t start, uint32_t end, const char *text, uint32_t len);

// The selections as they were, the primary one first.
WYE_IMPORT(doc_selection_count) uint32_t wye_doc_selection_count(wye_doc doc);
WYE_IMPORT(doc_selection_start) uint32_t wye_doc_selection_start(wye_doc doc, uint32_t index);
WYE_IMPORT(doc_selection_end) uint32_t wye_doc_selection_end(wye_doc doc, uint32_t index);
// Sets the selections (1000 at most), the primary one first, in a tab that shows the
// document. The offsets are of the original text and follow the run's own replacements: the
// start of a replaced range stays before the new text and its end goes after it, so a range
// that was replaced selects its replacement; a cursor counts as an end. 1 when taken.
WYE_IMPORT(doc_select) uint32_t wye_doc_select(wye_doc doc, const wye_range *ranges, uint32_t count);
// Opens the document in a tab, in front, with its primary selection in view.
WYE_IMPORT(doc_show) uint32_t wye_doc_show(wye_doc doc);
// Saves it once the edits are made, as Save does. 0 for a document with no file.
WYE_IMPORT(doc_save) uint32_t wye_doc_save(wye_doc doc);
// The project's files whose path the glob takes (as in .gitignore: "**/*.c"), one per line,
// as the file tree has them: what the project ignores is not listed.
WYE_IMPORT(files)
uint32_t wye_files(const char *glob, uint32_t glob_len, char *to, uint32_t cap);

// A line of text typed by the person. Returns its length, or WYE_CANCELLED.
WYE_IMPORT(prompt)
int32_t wye_prompt(const char *title, uint32_t title_len, const char *initial, uint32_t initial_len,
                   char *to, uint32_t cap);
// One of `items` (lines separated by '\n', 2000 at most). Returns its index, or WYE_CANCELLED.
WYE_IMPORT(pick)
int32_t wye_pick(const char *title, uint32_t title_len, const char *items, uint32_t items_len);
// A question answered with Yes (1) or No (0), or WYE_CANCELLED. A run asks 32 times at most.
WYE_IMPORT(confirm) int32_t wye_confirm(const char *text, uint32_t len);

// Appends to the Output tab named after the extension (1 MiB a run).
WYE_IMPORT(output) void wye_output(const char *text, uint32_t len);

// What the extension keeps for this project from one run to the next: values by key (a key
// of 64 bytes, a value of 64 KiB, 1 MiB in all). An empty value removes the key. Written
// when the run returns.
WYE_IMPORT(state_get)
uint32_t wye_state_get(const char *key, uint32_t key_len, char *to, uint32_t cap);
WYE_IMPORT(state_set)
uint32_t wye_state_set(const char *key, uint32_t key_len, const char *value, uint32_t value_len);
// A setting the manifest declares, as text: the person's value from "extensions" of
// settings.json, or the manifest's default. Numbers and booleans as JSON writes them.
WYE_IMPORT(setting) uint32_t wye_setting(const char *key, uint32_t key_len, char *to, uint32_t cap);

// --- what the manifest's "permissions" allow ----------------------------------------

// What these return besides a status: not granted by the manifest or the folder is not
// trusted, and it could not be done or took too long.
#define WYE_DENIED (-2)
#define WYE_FAILED (-3)

// Runs a named action ("toggle-comment", "open-project:/path") that "actions" lists, once
// the command has returned and its own changes are made. 1 when it will be run. A command
// only: the handler of an event runs no actions.
WYE_IMPORT(action) uint32_t wye_action(const char *name, uint32_t len);
// Runs a program that "exec" lists, in the project's folder, confined as an agent's command
// is: it writes inside the project only, and reaches the network only when "net" names a
// host. `args` are the program and its arguments, one a line, started as they are with no
// shell; `input` is its standard input. Its output (64 KiB at most, standard error with it)
// is copied to `to`, and its whole length written to `*len`. Returns its exit status. It
// has 10 seconds, and a run starts 16 at most.
WYE_IMPORT(exec)
int32_t wye_exec(const char *args, uint32_t args_len, const char *input, uint32_t input_len,
                 char *to, uint32_t cap, uint32_t *len);
// An HTTPS request to a host that "net" lists: `method` is GET, POST, PUT, PATCH, DELETE or
// HEAD, `url` starts with https://. The response's body (1 MiB at most) is copied to `to`
// and its whole length written to `*len`. Returns the status, 200 and the like. A run makes
// 16 at most.
WYE_IMPORT(http)
int32_t wye_http(const char *method, uint32_t method_len, const char *url, uint32_t url_len,
                 const char *body, uint32_t body_len, char *to, uint32_t cap, uint32_t *len);

// --- helpers -----------------------------------------------------------------------

// Memory that lasts until the command returns. NULL when there is no more
// (Wye gives a module 16 MiB).
extern unsigned char __heap_base;
static inline void *wye_alloc(uint32_t size) {
    static uint32_t top;
    if (!top) top = (uint32_t)(uintptr_t)&__heap_base;
    uint32_t at = (top + 7u) & ~7u, end = at + size;
    if (end < at) return NULL;
    uint32_t have = (uint32_t)__builtin_wasm_memory_size(0) * 65536u;
    if (end > have && __builtin_wasm_memory_grow(0, (end - have + 65535u) / 65536u) == (size_t)-1)
        return NULL;
    top = end;
    return (void *)(uintptr_t)at;
}

// The whole text of the document, in memory from wye_alloc. NULL when there
// is not enough memory.
static inline char *wye_text(uint32_t *len) {
    *len = wye_text_len();
    char *text = wye_alloc(*len + 1);
    if (!text) return NULL;
    *len = wye_text_read(0, text, *len);
    text[*len] = 0;
    return text;
}

// The whole input, in memory from wye_alloc. NULL when there is not enough
// memory.
static inline char *wye_input(uint32_t *len) {
    *len = wye_input_len();
    char *input = wye_alloc(*len + 1);
    if (!input) return NULL;
    *len = wye_input_read(0, input, *len);
    input[*len] = 0;
    return input;
}

static inline uint32_t wye_strlen(const char *s) {
    uint32_t n = 0;
    while (s[n]) n++;
    return n;
}

static inline void wye_say(const char *text) {
    wye_message(text, wye_strlen(text));
}

// The whole text of a document, in memory from wye_alloc. NULL when there is not enough
// memory, or no such document.
static inline char *wye_doc_text(wye_doc doc, uint32_t *len) {
    *len = wye_doc_len(doc);
    char *text = doc ? wye_alloc(*len + 1) : NULL;
    if (!text) return NULL;
    *len = wye_doc_read(doc, 0, text, *len);
    text[*len] = 0;
    return text;
}

// wye_prompt with strings that end in 0, and one written to `to` (which holds `cap` bytes).
// Returns its length, or WYE_CANCELLED.
static inline int32_t wye_prompt_text(const char *title, const char *initial, char *to,
                                      uint32_t cap) {
    if (!cap) return WYE_CANCELLED;
    int32_t n = wye_prompt(title, wye_strlen(title), initial, wye_strlen(initial), to, cap - 1);
    if (n < 0) return n;
    if ((uint32_t)n > cap - 1) n = (int32_t)(cap - 1);
    to[n] = 0;
    return n;
}

// wye_setting with a key that ends in 0, and a value that does. Returns the value's length.
static inline uint32_t wye_setting_text(const char *key, char *to, uint32_t cap) {
    if (!cap) return 0;
    uint32_t n = wye_setting(key, wye_strlen(key), to, cap - 1);
    if (n > cap - 1) n = cap - 1;
    to[n] = 0;
    return n;
}

// Four strings one after the other in `to`, ended by 0 and cut to what fits. Returns the
// length.
static inline uint32_t wye_join(char *to, uint32_t cap, const char *a, const char *b, const char *c,
                                const char *d) {
    const char *parts[4] = {a, b, c, d};
    uint32_t n = 0;
    for (int i = 0; i < 4; i++)
        for (const char *p = parts[i]; *p && n + 1 < cap; p++) to[n++] = *p;
    if (cap) to[n] = 0;
    return n;
}

// An item for wye_pick: "path: the line of `text` that holds offset `at`", then '\n'.
// Returns the bytes written; 0 when it does not fit in `cap`.
static inline uint32_t wye_line_item(char *to, uint32_t cap, const char *path, uint32_t path_len,
                                     const char *text, uint32_t len, uint32_t at) {
    uint32_t start = at, end = at;
    while (start > 0 && text[start - 1] != '\n') start--;
    while (end < len && text[end] != '\n') end++;
    while (start < end && (text[start] == ' ' || text[start] == '\t')) start++;
    if (path_len + 2 + (end - start) + 1 > cap) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < path_len; i++) to[n++] = path[i];
    to[n++] = ':';
    to[n++] = ' ';
    for (uint32_t i = start; i < end; i++) to[n++] = text[i];
    to[n++] = '\n';
    return n;
}

static inline void wye_print(const char *text) {
    wye_output(text, wye_strlen(text));
}

#endif
