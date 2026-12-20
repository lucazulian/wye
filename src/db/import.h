// db/import: rows read from a CSV, TSV or JSON file, matched to the columns of a table, and the
// INSERT statements that put them there. Headless; nothing here opens a file.
//
//   DbImportOptions o = {.format = db_import_format_of(path), .header = true, .empty_null = true};
//   DbImportData data;
//   if (db_import_read(arena, text, &o, &data, &error)) {
//       db_import_map(&data, table_names, table_cols, map); // map[table column] = file column
//       db_import_batches(arena, &table, &data, map, 500, MB(1), &sql, &batches);
//   }
//
// The file is not trusted: every reader returns false with the line where it went wrong rather
// than reading past what it was given, and the number of columns and rows is bounded.
#ifndef WYE_DB_IMPORT_H
#define WYE_DB_IMPORT_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"
#include "db/edit.h"

#define DB_IMPORT_MAX_COLUMNS 1600
#define DB_IMPORT_MAX_BYTES MB(256)

typedef enum DbImportFormat {
    DB_IMPORT_CSV,        // RFC 4180; ',' or, when the first line has more of them, ';'
    DB_IMPORT_TSV,        // PostgreSQL's COPY text format, as Wye exports it: \t \n \r \\, \N
    DB_IMPORT_JSON,       // an array of objects
    DB_IMPORT_JSON_LINES, // one object per line
    DB_IMPORT_FORMAT_COUNT
} DbImportFormat;

typedef struct DbImportOptions {
    DbImportFormat format;
    bool header;     // CSV and TSV: the first row names the columns (JSON always has names)
    bool empty_null; // CSV: an empty field that is not quoted is NULL (else an empty text)
} DbImportOptions;

typedef enum DbCellKind {
    DB_CELL_TEXT,
    DB_CELL_NUMBER, // a JSON number, kept as it was written
    DB_CELL_BOOL,   // a JSON true or false: the text "true" or "false"
} DbCellKind;

typedef struct DbImportData {
    Str *names; // cols of them: the header's, the keys of the objects in the order they first
                // appear, or "column1", "column2"... without a header
    u32 cols;
    u32 rows;
    Str *cells; // rows * cols, row by row; a JSON object without a key has NULL there
    bool *nulls;
    u8 *kinds;  // DbCellKind, the same shape
    u32 *lines; // rows of them: the line of the file each row starts on, from 1
} DbImportData;

// "CSV", "TSV", "JSON", "JSON lines".
const char *db_import_name(DbImportFormat f);
// By the file's extension: .tsv and .tab, .json, .jsonl and .ndjson; anything else is CSV.
DbImportFormat db_import_format_of(Str path);
// Reads the whole file. False, with the reason and its line in error, when it is not of the
// format, has a row with another number of fields than the first, more than
// DB_IMPORT_MAX_COLUMNS columns, or is larger than DB_IMPORT_MAX_BYTES.
bool db_import_read(Arena *arena, Str text, const DbImportOptions *o, DbImportData *out,
                    Str *error);
// Whether the first row of a CSV or TSV file names its columns: it does when one of its fields
// is the name of a column of the table, or when none of them is a number while the row after
// has one in the same column.
bool db_import_guess_header(Arena *arena, Str text, DbImportFormat format, const Str *table_names,
                            u32 table_cols);
// For each column of the table, the column of the file that fills it, or -1: by name (exactly,
// else ignoring case, spaces and '_'); without a header, by position.
void db_import_map(const DbImportData *data, bool by_name, const Str *table_names, u32 table_cols,
                   i32 *map);
// The INSERT statements of every row, batch_rows rows (or batch_bytes of SQL) to a statement,
// one per line of `sql`; the row each statement starts at goes to starts (a malloc'd array of
// *count + 1 entries, the last being data->rows; the caller frees it). Columns that map to no
// file column are left out, so they take their defaults.
Str db_import_batches(Arena *arena, const DbTable *t, const DbImportData *data, const i32 *map,
                      u32 batch_rows, usize batch_bytes, u32 **starts, u32 *count);

#endif
