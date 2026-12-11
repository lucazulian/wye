#include "db/edit.h"
#include "db/sql.h"

#include <stdlib.h>
#include <string.h>

static i64 find(const DbChangeSet *cs, u64 row, u32 col) {
    for (usize i = 0; i < cs->items.len; i++)
        if (cs->items.items[i].row == row && cs->items.items[i].col == col) return (i64)i;
    return -1;
}

static void drop(DbChangeSet *cs, usize i) {
    // Not freeing is a leak, which LeakSanitizer does not see on macOS.
    free(cs->items.items[i].value); // mutate: ignore, see above
    array_remove(&cs->items, i);
}

void db_changes_set(DbChangeSet *cs, u64 row, u32 col, Str value, bool null, Str original,
                    bool original_null) {
    i64 at = find(cs, row, col);
    if (at >= 0) drop(cs, (usize)at);
    if (null ? original_null : (!original_null && str_eq(value, original))) return;
    DbCellChange c = {.row = row, .col = col, .null = null};
    if (!null) {
        c.value = malloc(value.len + 1); // mutate: ignore (+1 only avoids malloc(0))
        ASSERT(c.value);
        if (value.len) memcpy(c.value, value.ptr, value.len);
        c.len = value.len;
    }
    array_push(&cs->items, c);
}

const DbCellChange *db_changes_get(const DbChangeSet *cs, u64 row, u32 col) {
    i64 at = find(cs, row, col);
    return at < 0 ? NULL : &cs->items.items[at];
}

bool db_changes_revert(DbChangeSet *cs, u64 row, u32 col) {
    i64 at = find(cs, row, col);
    if (at < 0) return false;
    drop(cs, (usize)at);
    return true;
}

static int by_row_then_col(const void *a, const void *b) {
    const DbCellChange *x = a, *y = b;
    // Rows differ on the first line, and a cell has one change: neither compares equal.
    if (x->row != y->row) return x->row < y->row ? -1 : 1; // mutate: ignore (never equal)
    return x->col < y->col ? -1 : x->col > y->col;         // mutate: ignore (never equal)
}

u32 db_changes_rows(const DbChangeSet *cs) {
    u32 n = 0;
    for (usize i = 0; i < cs->items.len; i++) {
        bool seen = false;
        for (usize k = 0; k < i && !seen; k++)
            seen = cs->items.items[k].row == cs->items.items[i].row;
        n += !seen;
    }
    return n;
}

void db_changes_clear(DbChangeSet *cs) {
    // A value not freed is a leak, which LeakSanitizer does not see on macOS.
    for (usize i = 0; i < cs->items.len; i++) free(cs->items.items[i].value); // mutate: ignore
    array_free(&cs->items);
}

bool db_changes_sql(Arena *arena, const DbChangeSet *cs, Str schema, Str table, const Str *names,
                    u32 col_count, const u32 *key_cols, u32 key_count, DbCellFn original,
                    void *user, Str *sql, Str *error) {
    *sql = S("");
    if (!cs->items.len) {
        *error = S("there are no changes");
        return false;
    }
    if (!key_count) {
        *error = S("the table has no primary key: its rows cannot be told apart");
        return false;
    }
    for (u32 k = 0; k < key_count; k++)
        if (key_cols[k] >= col_count) {
            *error = S("a column of the primary key is not in the grid");
            return false;
        }
    usize n = cs->items.len;
    // On the heap rather than in the arena, so that a read past the end is caught.
    DbCellChange *sorted = malloc(n * sizeof *sorted);
    ASSERT(sorted);
    memcpy(sorted, cs->items.items, n * sizeof *sorted);
    qsort(sorted, n, sizeof *sorted, by_row_then_col);
    for (usize i = 0; i < n; i++)
        if (sorted[i].col >= col_count) {
            *error = S("a changed column is not in the grid");
            free(sorted); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
            return false;
        }
    Str target = sql_qualified(arena, schema, table);
    Str out = S("");
    for (usize i = 0; i < n;) {
        u64 row = sorted[i].row;
        Str set = S("");
        for (; i < n && sorted[i].row == row; i++) {
            Str v = sorted[i].null
                        ? S("NULL")
                        : sql_quote_literal(arena, (Str){sorted[i].value, sorted[i].len});
            set = str_fmt(arena, "%.*s%s%.*s = %.*s", STR_ARG(set), set.len ? ", " : "",
                          STR_ARG(sql_quote_ident(arena, names[sorted[i].col])), STR_ARG(v));
        }
        Str where = S("");
        for (u32 k = 0; k < key_count; k++) {
            Str v;
            bool present = original(user, row, key_cols[k], &v);
            Str name = sql_quote_ident(arena, names[key_cols[k]]);
            Str cond = present ? str_fmt(arena, "%.*s = %.*s", STR_ARG(name),
                                         STR_ARG(sql_quote_literal(arena, v)))
                               : str_fmt(arena, "%.*s IS NULL", STR_ARG(name));
            where = str_fmt(arena, "%.*s%s%.*s", STR_ARG(where), k ? " AND " : "", STR_ARG(cond));
        }
        out = str_fmt(arena, "%.*sUPDATE %.*s SET %.*s WHERE %.*s;\n", STR_ARG(out),
                      STR_ARG(target), STR_ARG(set), STR_ARG(where));
    }
    free(sorted); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    *sql = out;
    return true;
}
