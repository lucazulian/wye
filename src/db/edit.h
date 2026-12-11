// db/edit: changes made to the cells of a table grid, kept until they are submitted, and the
// UPDATE statements that submit them. Headless.
//
// A change is a row of the grid (by its position), a column, and the new value or NULL. Rows
// are found again on the server by their primary key as it was read, so a key column can be
// changed too. The statements go to the server as one simple query, which PostgreSQL runs as
// one transaction: all of them happen, or none.
#ifndef WYE_DB_EDIT_H
#define WYE_DB_EDIT_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

typedef struct DbCellChange {
    u64 row;
    u32 col;
    bool null;
    char *value; // owned, len bytes (not NUL-terminated); NULL when null
    usize len;
} DbCellChange;

typedef struct DbChangeSet {
    Array(DbCellChange) items; // in the order they were made
} DbChangeSet;

// Sets a cell. A value that is the one read from the server takes the change away.
void db_changes_set(DbChangeSet *cs, u64 row, u32 col, Str value, bool null, Str original,
                    bool original_null);
// The change of a cell, if it has one.
const DbCellChange *db_changes_get(const DbChangeSet *cs, u64 row, u32 col);
// Takes the change of one cell away; false when it had none.
bool db_changes_revert(DbChangeSet *cs, u64 row, u32 col);
// How many rows have changes.
u32 db_changes_rows(const DbChangeSet *cs);
void db_changes_clear(DbChangeSet *cs);

// The value of a cell as it was read: false for NULL.
typedef bool (*DbCellFn)(void *user, u64 row, u32 col, Str *value);

// One UPDATE per changed row, in the order of the rows:
//   UPDATE "schema"."table" SET "a" = E'1', "b" = NULL WHERE "id" = E'7';
// key_cols are the columns of the primary key, as indices into names. False with a reason when
// there is nothing to submit, the table has no primary key, or a column is out of range.
bool db_changes_sql(Arena *arena, const DbChangeSet *cs, Str schema, Str table, const Str *names,
                    u32 col_count, const u32 *key_cols, u32 key_count, DbCellFn original,
                    void *user, Str *sql, Str *error);

#endif
