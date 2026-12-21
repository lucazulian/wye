// db/export: rows of a result written out as CSV, TSV, JSON, SQL INSERT statements, Markdown
// or HTML. It appends to a ByteBuf a row at a time, so that a caller can write a large result
// to a file in pieces; nothing here opens a file.
//
//   DbExport e = {.format = DB_EXPORT_CSV, .cols = cols, .col_count = n, .header = true};
//   db_export_begin(&e, &out);
//   for (each row) db_export_row(&e, &out, values, nulls); // col_count of each
//   db_export_end(&e, &out);
#ifndef WYE_DB_EXPORT_H
#define WYE_DB_EXPORT_H

#include "base/array.h"
#include "base/base.h"
#include "base/str.h"
#include "db/pg_proto.h"
#include "db/sql.h"

typedef enum DbExportFormat {
    DB_EXPORT_CSV,      // RFC 4180 with a header line; NULL is an empty field, "" an empty text
    DB_EXPORT_TSV,      // PostgreSQL's COPY text format with a header line: \t \n \r \\, NULL \N
    DB_EXPORT_JSON,     // an array of objects; numbers and booleans as such, NULL as null
    DB_EXPORT_SQL,      // one INSERT statement a row
    DB_EXPORT_MARKDOWN, // a table, numbers aligned right; NULL is an empty cell
    DB_EXPORT_HTML,     // a page with one table; NULL is an empty cell
    DB_EXPORT_COUNT
} DbExportFormat;

typedef struct DbExport {
    DbExportFormat format;
    const PgColumn *cols; // names and types
    u32 col_count;
    bool header;        // CSV: the names first (TSV, Markdown and HTML always have them)
    Str target;         // SQL: the table, already quoted ("public"."users")
    SqlDialect dialect; // SQL: how names and values are quoted
    Str title;          // HTML: the page's title
    u64 rows;           // written so far
} DbExport;

void db_export_begin(DbExport *e, ByteBuf *out);
void db_export_row(DbExport *e, ByteBuf *out, const Str *values, const bool *nulls);
void db_export_end(DbExport *e, ByteBuf *out);

// "CSV", "TSV", "JSON", "SQL INSERT", "Markdown", "HTML".
const char *db_export_name(DbExportFormat f);
// The usual extension, without the dot: "csv", "tsv", "json", "sql", "md", "html".
const char *db_export_extension(DbExportFormat f);
// A format by its extension or its name, in any case ("csv", "Markdown", "md", "insert").
bool db_export_parse(Str word, DbExportFormat *out);

// PostgreSQL types by their oid, for how a value is written.
bool db_type_number(u32 oid); // int2, int4, int8, oid, float4, float8, money, numeric
bool db_type_bool(u32 oid);
bool db_type_json(u32 oid); // json, jsonb
// Text that JSON would read as a number (NaN, Infinity and money values are not).
bool db_json_number(Str v);

#endif
