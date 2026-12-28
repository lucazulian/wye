// wye.h: what Wye offers to the commands of an extension.
//
// A command is a function of a WebAssembly module, taking and returning
// nothing, exported under the name the manifest gives it ("function", or the
// command's id with _ for -). Wye runs it in a fresh instance of the module
// each time: nothing is kept from one run to the next, and memory taken with
// wye_alloc needs no freeing.
//
// The command sees the active document as it was when it started. Offsets
// are bytes of its UTF-8 text. Changes asked for with wye_replace are applied
// together when the command returns, as one undo step; they all refer to the
// original text, and must not overlap. If the command fails (a trap, or too
// long a run) nothing is changed.
//
// Build with a clang that has the wasm32 target, see example/build.sh:
//   clang --target=wasm32 -O2 -nostdlib -ffreestanding -c mine.c
//   wasm-ld --no-entry --strip-all mine.o -o mine.wasm
#ifndef WYE_H
#define WYE_H

#include <stddef.h>
#include <stdint.h>

#define WYE_IMPORT(name) __attribute__((import_module("wye"), import_name(#name)))
// WYE_COMMAND(shout) { ... } defines the function a command named "shout" runs.
#define WYE_COMMAND(name) __attribute__((export_name(#name))) void name(void)

// Bytes in the active document; 0 when there is none.
WYE_IMPORT(text_len) uint32_t wye_text_len(void);
// Copies up to `len` bytes starting at `offset` into `to`. Returns how many.
WYE_IMPORT(text_read) uint32_t wye_text_read(uint32_t offset, char *to, uint32_t len);
// The document's path and the name of its language ("c", "python"; empty for
// plain text). What fits in `cap` is copied; the whole length is returned.
WYE_IMPORT(path) uint32_t wye_path(char *to, uint32_t cap);
WYE_IMPORT(language) uint32_t wye_language(char *to, uint32_t cap);
// The selections, the primary one first. A cursor is a selection with
// start == end. There is always at least one when there is a document.
WYE_IMPORT(selection_count) uint32_t wye_selection_count(void);
WYE_IMPORT(selection_start) uint32_t wye_selection_start(uint32_t index);
WYE_IMPORT(selection_end) uint32_t wye_selection_end(uint32_t index);
// Replaces [start, end) with `len` bytes of UTF-8. Returns 1 when the change
// was taken, 0 when it cannot be: no document, a range outside the text or
// through the middle of a character, text that is not UTF-8.
WYE_IMPORT(replace) uint32_t wye_replace(uint32_t start, uint32_t end, const char *text, uint32_t len);
// One line for the status bar (300 bytes at most).
WYE_IMPORT(message) void wye_message(const char *text, uint32_t len);
// For the extension's author: goes to Wye's standard error.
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

#endif
