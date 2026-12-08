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

static inline uint32_t wye_strlen(const char *s) {
    uint32_t n = 0;
    while (s[n]) n++;
    return n;
}

static inline void wye_say(const char *text) {
    wye_message(text, wye_strlen(text));
}

#endif
