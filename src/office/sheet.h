// office/sheet: the sheets of a spreadsheet as cells, for a view of the file as a table: Excel
// workbooks (.xlsx, and the .xls of Excel 97-2003), OpenDocument spreadsheets (.ods) and CSV
// text. Headless.
//
//   OfficeBook book;
//   Str error;
//   if (office_book(arena, bytes, max_cells, &book, &error))
//       for (u32 i = 0; i < book.count; i++) ... book.sheets[i].cells ...
//
// A cell's text is what office_text writes of it for a model: numbers as the file holds them,
// dates and times as 2024-03-15 12:30:00, formulas as their last computed value, booleans as
// TRUE and FALSE. The input is hostile: a malformed file gives false and a reason, and at most
// max_cells cells of each sheet are kept.
#ifndef WYE_OFFICE_SHEET_H
#define WYE_OFFICE_SHEET_H

#include "base/arena.h"
#include "base/str.h"

// A cell of a sheet, row and column from 0.
typedef struct OfficeCell {
    u32 row, col;
    Str text;
} OfficeCell;

typedef struct OfficeSheet {
    Str name; // "" for CSV text
    bool hidden;
    Str absent; // why the sheet has no cells: "a chart", "not a worksheet", "missing"; else ""
    OfficeCell *cells; // none blank, in the order of the file
    usize count;
    u32 max_row;   // the last row that held something, kept or not
    bool too_many; // cells after max_cells were left out
} OfficeSheet;

typedef struct OfficeBook {
    OfficeSheet *sheets;
    u32 count;
} OfficeBook;

// Every sheet of a workbook, told by its content (not by its name), in arena. False, and why,
// when it cannot be read or is not a spreadsheet.
bool office_book(Arena *arena, Str bytes, usize max_cells, OfficeBook *book, Str *error);
// "A", "Z", "AA"... for column 0, 25, 26.
Str office_column_name(Arena *arena, u32 col);
// CSV text as a book of one sheet: a row per record, a cell per field. False, and why with
// its line, when a quoted field is not closed or goes on after its closing quote.
bool office_csv(Arena *arena, Str text, usize max_cells, OfficeBook *book, Str *error);

#endif
