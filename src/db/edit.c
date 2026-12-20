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
    bool added = (row & DB_ROW_ADDED) != 0;
    if (!added && (null ? original_null : (!original_null && str_eq(value, original)))) return;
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
        if (cs->items.items[i].row & DB_ROW_ADDED) continue;
        bool seen = false;
        for (usize k = 0; k < i && !seen; k++)
            seen = cs->items.items[k].row == cs->items.items[i].row;
        n += !seen;
    }
    return n;
}

bool db_changes_any(const DbChangeSet *cs) {
    return cs->items.len || cs->deleted.len || cs->added;
}

u64 db_changes_add_row(DbChangeSet *cs) {
    return DB_ROW_ADDED | cs->added++;
}

bool db_changes_is_deleted(const DbChangeSet *cs, u64 row) {
    for (usize i = 0; i < cs->deleted.len; i++)
        if (cs->deleted.items[i] == row) return true;
    return false;
}

void db_changes_delete_row(DbChangeSet *cs, u64 row) {
    for (usize i = cs->items.len; i-- > 0;)
        if (cs->items.items[i].row == row) drop(cs, i);
    if (!(row & DB_ROW_ADDED)) {
        if (!db_changes_is_deleted(cs, row)) array_push(&cs->deleted, row);
        return;
    }
    u64 index = row & ~DB_ROW_ADDED;
    if (index >= cs->added) return;
    for (usize i = 0; i < cs->items.len; i++) {
        u64 r = cs->items.items[i].row;
        bool later = (r & ~DB_ROW_ADDED) > index; // mutate: ignore (its own cells are gone)
        if ((r & DB_ROW_ADDED) && later) cs->items.items[i].row--;
    }
    cs->added--;
}

bool db_changes_undelete(DbChangeSet *cs, u64 row) {
    for (usize i = 0; i < cs->deleted.len; i++)
        if (cs->deleted.items[i] == row) {
            array_remove(&cs->deleted, i);
            return true;
        }
    return false;
}

void db_changes_clear(DbChangeSet *cs) {
    // A value not freed is a leak, which LeakSanitizer does not see on macOS.
    for (usize i = 0; i < cs->items.len; i++) free(cs->items.items[i].value); // mutate: ignore
    array_free(&cs->items);
    array_free(&cs->deleted);
    cs->added = 0;
}

// --- statements ----------------------------------------------------------------------------

static Str append(Arena *arena, Str out, Str line) {
    return str_fmt(arena, "%.*s%.*s", STR_ARG(out), STR_ARG(line));
}

// "a" = 'x' AND "b" IS NULL: the row as it was read, by its primary key.
static Str key_condition(Arena *arena, const DbTable *t, DbCellFn original, void *user, u64 row) {
    Str where = S("");
    for (u32 k = 0; k < t->key_count; k++) {
        Str v;
        bool present = original(user, row, t->key_cols[k], &v);
        Str name = sql_quote_ident(arena, t->dialect, t->names[t->key_cols[k]]);
        Str cond = present ? str_fmt(arena, "%.*s = %.*s", STR_ARG(name),
                                     STR_ARG(sql_quote_literal(arena, t->dialect, v)))
                           : str_fmt(arena, "%.*s IS NULL", STR_ARG(name));
        where = str_fmt(arena, "%.*s%s%.*s", STR_ARG(where), k ? " AND " : "", STR_ARG(cond));
    }
    return where;
}

static Str value_of(Arena *arena, SqlDialect d, const DbCellChange *c) {
    return c->null ? S("NULL") : sql_quote_literal(arena, d, (Str){c->value, c->len});
}

Str db_insert_defaults(SqlDialect d) {
    return d == SQL_MYSQL ? S("() VALUES ()") : S("DEFAULT VALUES");
}

// The INSERT of one row added: the cells that were set, in the order of the columns.
static Str insert_added(Arena *arena, const DbTable *t, const DbCellChange *cells, usize n) {
    Str target = sql_qualified(arena, t->dialect, t->schema, t->table);
    if (!n)
        return str_fmt(arena, "INSERT INTO %.*s %.*s;\n", STR_ARG(target),
                       STR_ARG(db_insert_defaults(t->dialect)));
    Str cols = S(""), vals = S("");
    for (usize i = 0; i < n; i++) {
        cols = str_fmt(arena, "%.*s%s%.*s", STR_ARG(cols), i ? ", " : "",
                       STR_ARG(sql_quote_ident(arena, t->dialect, t->names[cells[i].col])));
        vals = str_fmt(arena, "%.*s%s%.*s", STR_ARG(vals), i ? ", " : "",
                       STR_ARG(value_of(arena, t->dialect, &cells[i])));
    }
    return str_fmt(arena, "INSERT INTO %.*s (%.*s) VALUES (%.*s);\n", STR_ARG(target),
                   STR_ARG(cols), STR_ARG(vals));
}

static int by_value(const void *a, const void *b) {
    u64 x = *(const u64 *)a, y = *(const u64 *)b;
    return x < y ? -1 : x > y; // mutate: ignore (rows are marked once: never equal)
}

bool db_changes_sql(Arena *arena, const DbChangeSet *cs, const DbTable *t, DbCellFn original,
                    void *user, Str *sql, Str *error) {
    *sql = S("");
    if (!db_changes_any(cs)) {
        *error = S("there are no changes");
        return false;
    }
    bool by_key = cs->deleted.len > 0;
    for (usize i = 0; i < cs->items.len; i++) {
        if (cs->items.items[i].col >= t->col_count) {
            *error = S("a changed column is not in the grid");
            return false;
        }
        by_key |= !(cs->items.items[i].row & DB_ROW_ADDED);
    }
    if (by_key && !t->key_count) {
        *error = S("the table has no primary key: its rows cannot be told apart");
        return false;
    }
    for (u32 k = 0; by_key && k < t->key_count; k++)
        if (t->key_cols[k] >= t->col_count) {
            *error = S("a column of the primary key is not in the grid");
            return false;
        }
    Str target = sql_qualified(arena, t->dialect, t->schema, t->table);
    Str out = S("");
    // On the heap rather than in the arena, so that a read past the end is caught.
    usize nd = cs->deleted.len;
    u64 *gone = malloc((nd ? nd : 1) * sizeof *gone); // mutate: ignore (malloc(0) is not read)
    ASSERT(gone);
    if (nd) memcpy(gone, cs->deleted.items, nd * sizeof *gone);
    qsort(gone, nd, sizeof *gone, by_value);
    for (usize i = 0; i < nd; i++)
        out = append(arena, out,
                     str_fmt(arena, "DELETE FROM %.*s WHERE %.*s;\n", STR_ARG(target),
                             STR_ARG(key_condition(arena, t, original, user, gone[i]))));
    free(gone); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    usize n = cs->items.len;
    DbCellChange *sorted = malloc((n ? n : 1) * sizeof *sorted); // mutate: ignore (as above)
    ASSERT(sorted);
    if (n) memcpy(sorted, cs->items.items, n * sizeof *sorted);
    qsort(sorted, n, sizeof *sorted, by_row_then_col);
    usize i = 0;
    // Rows read come first in that order: DB_ROW_ADDED is the highest bit.
    while (i < n && !(sorted[i].row & DB_ROW_ADDED)) {
        u64 row = sorted[i].row;
        Str set = S("");
        for (; i < n && sorted[i].row == row; i++)
            set = str_fmt(arena, "%.*s%s%.*s = %.*s", STR_ARG(set), set.len ? ", " : "",
                          STR_ARG(sql_quote_ident(arena, t->dialect, t->names[sorted[i].col])),
                          STR_ARG(value_of(arena, t->dialect, &sorted[i])));
        out = append(arena, out,
                     str_fmt(arena, "UPDATE %.*s SET %.*s WHERE %.*s;\n", STR_ARG(target),
                             STR_ARG(set), STR_ARG(key_condition(arena, t, original, user, row))));
    }
    for (u32 a = 0; a < cs->added; a++) {
        usize from = i;
        while (i < n && sorted[i].row == (DB_ROW_ADDED | a)) i++;
        out = append(arena, out, insert_added(arena, t, sorted + from, i - from));
    }
    free(sorted); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    *sql = out;
    return true;
}
