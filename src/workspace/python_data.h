// A Python value shown as a table: the Python that describes it (a pandas or polars
// DataFrame, a pandas Series, a NumPy array of one or two dimensions, a list of records or of
// rows) a page at a time, as JSON, and the reader of that answer. The Python is one
// expression, so a debugger can evaluate it in a stopped program and a kernel can print it;
// it imports nothing the program has not loaded and leaves no name behind.
//
// The answer comes from the program being looked at, and is untrusted.
#ifndef WYE_PYTHON_DATA_H
#define WYE_PYTHON_DATA_H

#include "base/arena.h"
#include "base/str.h"

#define PYDATA_PAGE 200         // rows asked for at a time
#define PYDATA_MAX_COLS 200     // columns shown; a wider table says how many it has
#define PYDATA_MAX_CELL 200     // characters of a cell; a longer one ends with "…"
#define PYDATA_MARK "wye-table" // in the code, so that a scripted program knows the request

// Whether `expr` is something this evaluates: a name, or names joined by dots ("df",
// "self.frame"). Nothing else is put into code.
bool python_data_is_name(Str expr);
// The expression whose value is the JSON of rows [offset, offset + PYDATA_PAGE) of `expr`,
// ordered by column `sort` (-1: as they are), descending when `desc`. "" when `expr` is not
// a name.
Str python_data_expression(Arena *arena, Str expr, u64 offset, int sort, bool desc);
// The same as code for a kernel, which prints the JSON (or an error as JSON) on one line.
Str python_data_code(Arena *arena, Str expr, u64 offset, int sort, bool desc);
// What a debugger gives back for a string is how Python writes it, in quotes: the string
// itself. A text that is not in quotes is returned as it is.
Str python_data_unquote(Arena *arena, Str shown);

typedef struct PyTable {
    Str kind;       // "DataFrame", "ndarray", "list"...
    u64 total;      // rows of the whole value
    u32 total_cols; // columns of the whole value; col_count of them are here
    u32 col_count;
    Str *names;
    bool *numeric;
    u32 row_count; // of this page
    Str *cells;    // row_count * col_count, row by row
    bool *nulls;
} PyTable;

// Reads an answer. False with *error (in the arena) when it is not one, or when it says why
// the value is not a table.
bool python_data_parse(Arena *arena, Str json, PyTable *out, Str *error);

#endif
