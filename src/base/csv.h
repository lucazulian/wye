// base/csv: CSV text (RFC 4180) read one record at a time, for the import of a table and for
// the view of a CSV file as a table.
//
//   CsvReader r = csv_reader(text);
//   CsvRecord rec = {0};
//   while (csv_next(&r, arena, &rec, max_fields)) ... rec.fields.items[i] ...
//   if (r.error) ... the mistake, at r.line
//   csv_record_free(&rec);
//
// The delimiter is ',' or, when the first line has more of them outside quotes, ';'. A quoted
// field may hold the delimiter, line breaks and "" for a quote. A record ends at "\n", "\r\n"
// or the end of the text; a byte order mark at the start is skipped. The text is not trusted: a
// mistake stops the reader with a reason rather than reading past what it was given.
#ifndef WYE_BASE_CSV_H
#define WYE_BASE_CSV_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"

typedef enum CsvError {
    CSV_OK,
    CSV_UNCLOSED,    // a quoted field is not closed; line is where it opened
    CSV_AFTER_QUOTE, // a quoted field goes on after its closing quote
    CSV_TOO_MANY,    // a record has more fields than csv_next was allowed
} CsvError;

typedef struct CsvReader {
    Str text;
    usize at;
    u32 line; // of `at`, from 1; after a mistake, where it is
    char delim;
    CsvError error;
} CsvReader;

// The fields of one record. `quoted` is 1 for a field written in quotes; the import also uses
// 2 there, for a NULL of its TSV format.
typedef struct CsvRecord {
    Array(Str) fields;
    Array(u8) quoted;
    u32 line; // where the record starts, from 1
} CsvRecord;

// ',' or ';', from the first line.
char csv_delimiter(Str text);
CsvReader csv_reader(Str text);
// The next record, its fields copied into arena. False at the end of the text, or on a mistake
// (r->error set).
bool csv_next(CsvReader *r, Arena *arena, CsvRecord *rec, u32 max_fields);
void csv_record_free(CsvRecord *rec);

#endif
