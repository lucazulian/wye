// The SQL tokenizer and what is built on it, on arbitrary text: tokens tile the text, split
// statements lie inside it and in order, the statement under any cursor is one of them, and
// classifying and quoting never crash.
#include "base/arena.h"
#include "db/sql.h"

#include <string.h>

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size > (usize)1 << 20) return 0;
    Str text = {(const char *)data, size};
    // Tokens follow each other without gaps or overlaps up to the end.
    u32 at = 0;
    for (;;) {
        SqlToken t = sql_token(text, at);
        if (t.kind == SQLT_END) {
            ASSERT(at == size);
            break;
        }
        ASSERT(t.start == at && t.end > t.start && t.end <= size);
        at = t.end;
    }
    SqlRange ranges[64];
    u32 n = sql_split(text, ranges, 64);
    for (u32 i = 0; i < MIN(n, 64u); i++) {
        ASSERT(ranges[i].start < ranges[i].end && ranges[i].end <= size);
        if (i) ASSERT(ranges[i].start >= ranges[i - 1].end);
        Str one = {text.ptr + ranges[i].start, ranges[i].end - ranges[i].start};
        SqlInfo info = sql_classify(one);
        ASSERT(info.kind <= SQL_WRITE);
        ASSERT(memchr(info.verb, 0, sizeof info.verb) && memchr(info.why, 0, sizeof info.why));
        ASSERT(sql_position_offset(one, 1 + (u32)(i * 13) % (one.len + 2)) <= one.len);
    }
    for (u32 cursor = 0; cursor <= size; cursor += 1 + (u32)size / 4) {
        SqlRange r;
        if (sql_statement_at(text, cursor, &r)) ASSERT(r.start < r.end && r.end <= size);
    }
    sql_classify(text);
    const char *why = NULL;
    if (!sql_fragment_ok(text, &why)) ASSERT(why != NULL);
    Arena *arena = arena_new(KB(16));
    Str q = sql_quote_ident(arena, text);
    ASSERT(q.len >= 2 && q.ptr[0] == '"' && q.ptr[q.len - 1] == '"');
    Str l = sql_quote_literal(arena, text);
    ASSERT(l.len >= 2 && l.ptr[l.len - 1] == '\'');
    // A quoted literal is one string token, whatever it holds.
    SqlToken t = sql_token(l, 0);
    ASSERT(t.kind == SQLT_STRING && t.end == l.len);
    arena_free(arena);
    return 0;
}
