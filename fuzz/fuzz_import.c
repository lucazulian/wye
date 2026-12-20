// The readers of files imported into a table, on arbitrary bytes: CSV, TSV, a JSON array of
// objects and JSON lines. The first byte picks the format and the options. What is read is a
// rectangle of cells whose lines only grow, and the INSERTs built from it in every dialect
// cover each row once, in batches that start where the previous one ended.
#include "base/arena.h"
#include "db/import.h"

#include <stdlib.h>

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size < 1 || size > (usize)1 << 20) return 0;
    DbImportOptions o = {
        .format = (DbImportFormat)(data[0] % 4),
        .header = (data[0] >> 2) & 1,
        .empty_null = (data[0] >> 3) & 1,
    };
    Str text = {(const char *)data + 1, size - 1};
    Arena *arena = arena_new(KB(64));
    Str table[3] = {S("id"), S("name"), S("note")};
    db_import_guess_header(arena, text, o.format, table, 3);
    DbImportData d;
    Str error = {0};
    if (!db_import_read(arena, text, &o, &d, &error)) {
        ASSERT(error.len > 0);
        arena_free(arena);
        return 0;
    }
    ASSERT(d.cols <= DB_IMPORT_MAX_COLUMNS);
    ASSERT(d.rows == 0 || d.cols > 0);
    for (u32 r = 1; r < d.rows; r++) ASSERT(d.lines[r] >= d.lines[r - 1]);
    for (usize i = 0; i < (usize)d.rows * d.cols; i++)
        if (d.nulls[i]) ASSERT(d.cells[i].len == 0);
    i32 map[3];
    db_import_map(&d, o.header || o.format >= DB_IMPORT_JSON, table, 3, map);
    for (u32 c = 0; c < 3; c++) ASSERT(map[c] >= -1 && map[c] < (i32)d.cols);
    for (int dialect = 0; dialect < SQL_DIALECT_COUNT && d.rows; dialect++) {
        DbTable t = {(SqlDialect)dialect, S("s"), S("t"), table, 3, NULL, 0};
        u32 *starts = NULL, count = 0;
        Str sql = db_import_batches(arena, &t, &d, map, 1 + data[0] % 7, KB(4), &starts, &count);
        ASSERT(sql.len > 0 && count > 0);
        ASSERT(starts[0] == 0 && starts[count] == d.rows);
        for (u32 b = 0; b < count; b++) ASSERT(starts[b] < starts[b + 1]);
        free(starts);
    }
    arena_free(arena);
    return 0;
}
