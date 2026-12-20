// db/edit: changes made to a table grid, kept until they are submitted, and the statements
// that submit them. Headless.
//
// Rows read from the server are known by their position in the grid, from 0. A change to one of
// their cells is the row, a column, and the new value or NULL; such a row is found again on the
// server by its primary key as it was read, so a key column can be changed too. A row read can
// also be marked for deletion. Rows added are known as DB_ROW_ADDED + 0, 1... in the order they
// were added; their cells that were never set take the column's default (they are left out of
// the INSERT).
//
// The statements go to the server as one request that runs as one transaction: all of them
// happen, or none. DELETEs come first, then UPDATEs, then INSERTs, so that a row deleted and
// added again with the same key does not clash with itself.
#ifndef WYE_DB_EDIT_H
#define WYE_DB_EDIT_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"
#include "db/sql.h"

#define DB_ROW_ADDED (1ull << 63)

typedef struct DbCellChange {
    u64 row;
    u32 col;
    bool null;
    char *value; // owned, len bytes (not NUL-terminated); NULL when null
    usize len;
} DbCellChange;

typedef struct DbChangeSet {
    Array(DbCellChange) items; // in the order they were made
    Array(u64) deleted;        // rows read, marked for deletion, in the order they were marked
    u32 added;                 // rows added: DB_ROW_ADDED + 0 .. added - 1
} DbChangeSet;

// Sets a cell. On a row read, a value that is the one read from the server takes the change
// away; on a row added, every value is kept (an empty text is not the default).
void db_changes_set(DbChangeSet *cs, u64 row, u32 col, Str value, bool null, Str original,
                    bool original_null);
// The change of a cell, if it has one.
const DbCellChange *db_changes_get(const DbChangeSet *cs, u64 row, u32 col);
// Takes the change of one cell away; false when it had none. A cell of a row added goes back to
// its default.
bool db_changes_revert(DbChangeSet *cs, u64 row, u32 col);
// How many rows read have changed cells (rows marked for deletion are not counted).
u32 db_changes_rows(const DbChangeSet *cs);
// Whether anything waits: a changed cell, a row deleted or added.
bool db_changes_any(const DbChangeSet *cs);
// A new row at the end of those added; its id.
u64 db_changes_add_row(DbChangeSet *cs);
// A row read is marked for deletion and its changed cells go; a row added is taken away, and
// the rows added after it move down by one (their ids too).
void db_changes_delete_row(DbChangeSet *cs, u64 row);
bool db_changes_is_deleted(const DbChangeSet *cs, u64 row);
// Takes back the deletion of a row read; false when it was not marked.
bool db_changes_undelete(DbChangeSet *cs, u64 row);
void db_changes_clear(DbChangeSet *cs);

// The value of a cell as it was read: false for NULL.
typedef bool (*DbCellFn)(void *user, u64 row, u32 col, Str *value);

// The table the statements are for, and its columns as the grid has them.
typedef struct DbTable {
    SqlDialect dialect;
    Str schema, table;
    const Str *names; // col_count of them
    u32 col_count;
    const u32 *key_cols; // the columns of the primary key, as indices into names
    u32 key_count;
} DbTable;

// The statements, one per line, in PostgreSQL for instance:
//   DELETE FROM "schema"."table" WHERE "id" = E'3';
//   UPDATE "schema"."table" SET "a" = E'1', "b" = NULL WHERE "id" = E'7';
//   INSERT INTO "schema"."table" ("a") VALUES (E'x');
//   INSERT INTO "schema"."table" DEFAULT VALUES;
// False with a reason when there is nothing to submit, a row read changes or goes while the
// table has no primary key, or a column is out of range.
bool db_changes_sql(Arena *arena, const DbChangeSet *cs, const DbTable *t, DbCellFn original,
                    void *user, Str *sql, Str *error);

// What follows INSERT INTO table for a row of defaults only: DEFAULT VALUES, "() VALUES ()" in
// MySQL.
Str db_insert_defaults(SqlDialect d);

#endif
