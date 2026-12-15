// A line of gdb's machine interface on arbitrary bytes: parsing never crashes, what parses
// stays within its bounds, and any text survives being quoted for a command and read back.
#include "base/arena.h"
#include "base/array.h"
#include "debug/gdbmi.h"

#include <string.h>

static u32 g_values;

static void check_value(const MiValue *v, u32 depth) {
    ASSERT(depth <= MI_MAX_DEPTH + 1);
    ASSERT(++g_values <= MI_MAX_VALUES + 1);
    if (v->type == MI_STRING) {
        ASSERT(!v->count);
        return;
    }
    for (u32 i = 0; i < v->count; i++) {
        ASSERT(v->items[i]);
        // In a tuple everything has a name.
        if (v->type == MI_TUPLE && depth > 0) ASSERT(v->items[i]->name.len);
        check_value(v->items[i], depth + 1);
    }
    mi_get(v, "frame");
    mi_text(v, "reason");
    mi_int(mi_get(v, "line"), 0);
}

static void check_line(Arena *arena, Str line) {
    MiRecord r;
    if (!mi_parse(arena, line, &r)) return;
    g_values = 0;
    check_value(&r.results, 0);
    if (r.kind == MI_PROMPT || r.kind == MI_OTHER) ASSERT(!r.results.count);
    if (r.kind == MI_OTHER) ASSERT(r.token == -1);
    mi_int(mi_get(&r.results, "thread-id"), -1);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *arena = arena_new(0);
    // gdb's lines hold no line end; neither do those given to the reader.
    Str line = {(const char *)data, size};
    usize nl = str_find_char(line, '\n');
    if (nl != STR_NPOS) line.len = nl;
    check_line(arena, line);
    // The same bytes as the pieces records are made of, so that nesting is reached.
    static const char *const pieces[] = {"^done",
                                         "*stopped",
                                         "=notify",
                                         "+download",
                                         "~",
                                         "@",
                                         "&",
                                         "(gdb)",
                                         ",",
                                         "{",
                                         "}",
                                         "[",
                                         "]",
                                         "=",
                                         "\"",
                                         "\\",
                                         "\\n",
                                         "\\303",
                                         "name",
                                         "frame",
                                         "reason",
                                         "line",
                                         "0",
                                         "7",
                                         "0x1f",
                                         "-",
                                         " ",
                                         "a=\"b\"",
                                         "x=[",
                                         "y={",
                                         "\"\"",
                                         "9",
                                         "^error,msg=\"",
                                         "thread-id=\"1\""};
    ByteBuf made = {0};
    for (usize i = 0; i < size && made.len < 4096; i++) {
        const char *piece = pieces[data[i] % ARRAY_LEN(pieces)];
        array_append(&made, (const u8 *)piece, strlen(piece));
    }
    check_line(arena, (Str){(const char *)made.items, made.len});
    array_free(&made);

    ByteBuf quoted = {0};
    array_push(&quoted, (u8)'~');
    mi_quote(&quoted, (Str){(const char *)data, size});
    for (usize i = 0; i < quoted.len; i++)
        ASSERT(quoted.items[i] >= 0x20 || quoted.items[i] > 0x7f);
    MiRecord back;
    ASSERT(mi_parse(arena, (Str){(const char *)quoted.items, quoted.len}, &back));
    ASSERT(back.kind == MI_CONSOLE);
    ASSERT(back.text.len == size && (!size || !memcmp(back.text.ptr, data, size)));
    array_free(&quoted);
    arena_free(arena);
    return 0;
}
