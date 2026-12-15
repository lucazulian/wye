// The line counter of the Statistics tab on arbitrary bytes, as any file of a project may hold:
// every line is of one kind for every language, the blank ones are the same whatever the
// language, and a language is found for any name without reading past it.
#include "base/arena.h"
#include "workspace/code_stats.h"

#include <string.h>

static const char *const k_paths[] = {
    "a.c",   "a.rs",   "a.py",  "a.lua", "a.hs",      "a.ml",   "a.html",         "a.sql",
    "a.php", "a.jl",   "a.css", "a.nim", "a.ps1",     "a.lisp", "CMakeLists.txt", "Makefile",
    "a.txt", "a.json", "a.go",  "a.kt",  "a.unknown",
};

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str text = str_dup(a, (Str){(const char *)data, size});
    u64 lines = 0, blank = 0;
    for (usize i = 0; i < text.len;) {
        usize end = i;
        bool empty = true;
        for (; end < text.len && text.ptr[end] != '\n'; end++)
            empty &= memchr(" \t\r\f\v", text.ptr[end], 5) != NULL;
        lines++;
        blank += empty;
        i = end + 1;
    }
    for (usize k = 0; k < ARRAY_LEN(k_paths); k++) {
        CodeLines l = code_count_lines(text, code_syntax_for_path(str_from_cstr(k_paths[k])));
        ASSERT(code_lines_total(l) == lines);
        ASSERT(l.blank == blank);
    }
    CodeLines plain = code_count_lines(text, NULL);
    ASSERT(plain.comment == 0 && plain.code + plain.blank == lines);
    // The bytes as a file name, too.
    const CodeSyntax *syn = code_syntax_for_path(text);
    if (syn) ASSERT(syn->name && syn->name[0]);
    (void)code_is_binary(text);
    arena_free(a);
    return 0;
}
