// The SQL tokenizer and what is built on it, on arbitrary text, in every dialect: tokens tile
// the text, split statements and batches lie inside it and in order, the statement under any
// cursor is one of them, classifying and quoting never crash, a quoted literal is read back as
// one string and binding never reads past its values.
#include "base/arena.h"
#include "db/sql.h"

#include <string.h>

static void one_dialect(SqlDialect d, Str text, Arena *arena) {
    usize size = text.len;
    // Tokens follow each other without gaps or overlaps up to the end.
    u32 at = 0;
    for (;;) {
        SqlToken t = sql_token(d, text, at);
        if (t.kind == SQLT_END) {
            ASSERT(at == size);
            break;
        }
        ASSERT(t.start == at && t.end > t.start && t.end <= size);
        at = t.end;
    }
    SqlRange ranges[64];
    u32 n = sql_split(d, text, ranges, 64);
    for (u32 i = 0; i < MIN(n, 64u); i++) {
        ASSERT(ranges[i].start < ranges[i].end && ranges[i].end <= size);
        if (i) ASSERT(ranges[i].start >= ranges[i - 1].end);
        Str one = {text.ptr + ranges[i].start, ranges[i].end - ranges[i].start};
        SqlInfo info = sql_classify(d, one);
        ASSERT(info.kind <= SQL_WRITE);
        ASSERT(memchr(info.verb, 0, sizeof info.verb) && memchr(info.why, 0, sizeof info.why));
        ASSERT(sql_position_offset(one, 1 + (u32)(i * 13) % (one.len + 2)) <= one.len);
    }
    n = sql_split_batches(d, text, ranges, 64);
    for (u32 i = 0; i < MIN(n, 64u); i++) {
        ASSERT(ranges[i].start < ranges[i].end && ranges[i].end <= size);
        if (i) ASSERT(ranges[i].start >= ranges[i - 1].end);
    }
    for (u32 cursor = 0; cursor <= size; cursor += 1 + (u32)size / 4) {
        SqlRange r;
        if (sql_statement_at(d, text, cursor, &r)) ASSERT(r.start < r.end && r.end <= size);
    }
    sql_classify(d, text);
    const char *why = NULL;
    if (!sql_fragment_ok(d, text, &why)) ASSERT(why != NULL);
    Str q = sql_quote_ident(arena, d, text);
    ASSERT(q.len >= 2);
    SqlToken t = sql_token(d, q, 0);
    ASSERT(t.kind == SQLT_QUOTED_ID && t.end == q.len);
    Str l = sql_quote_literal(arena, d, text);
    ASSERT(l.len >= 2 && l.ptr[l.len - 1] == '\'');
    // A quoted literal is one string token, whatever it holds (MySQL's hexadecimal form comes
    // after the name of its character set).
    u32 from = 0;
    if (d == SQL_MYSQL && l.ptr[0] == '_') from = (u32)strlen("_utf8mb4 ");
    t = sql_token(d, l, from);
    ASSERT(t.kind == SQLT_STRING && t.end == l.len);
    Str values[2] = {text, S("x")};
    bool nulls[2] = {false, true};
    sql_bind(arena, d, text, values, nulls, 2);
    // With no values, nothing is replaced, NUL bytes included.
    Str same = sql_bind(arena, d, text, values, nulls, 0);
    ASSERT(same.len == size && (!size || !memcmp(same.ptr, text.ptr, size)));
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size > (usize)1 << 20) return 0;
    Str text = {(const char *)data, size};
    Arena *arena = arena_new(KB(16));
    for (int d = 0; d < SQL_DIALECT_COUNT; d++) one_dialect((SqlDialect)d, text, arena);
    arena_free(arena);
    return 0;
}
