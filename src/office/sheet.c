// The sheets of a spreadsheet as cells: what kind of file it is, and CSV text.
#include "office/office_parts.h"

#include "base/csv.h"

#include <string.h>

// A CSV record with more fields than a spreadsheet has columns is a mistake.
#define CSV_MAX_FIELDS 16384

void office_sheets_add(OfficeSheets *book, Str name, bool hidden, Str absent,
                       const OfficeCells *cells) {
    Arena *a = book->arena;
    OfficeSheet s = {
        .name = str_dup(a, name),
        .hidden = hidden,
        .absent = str_dup(a, absent),
        .count = cells->items.len,
        .max_row = cells->max_row,
        .too_many = cells->too_many,
    };
    s.cells = arena_alloc_n(
        a, OfficeCell, MAX(s.count, 1)); // mutate: ignore (an empty sheet's cells are never read)
    for (usize i = 0; i < s.count; i++) {
        OfficeCell c = cells->items.items[i];
        s.cells[i] = (OfficeCell){c.row, c.col, str_dup(a, c.text)};
    }
    array_push(&book->items, s);
}

static void finish(OfficeSheets *sheets, OfficeBook *book) {
    book->count = (u32)sheets->items.len;
    book->sheets =
        arena_alloc_n(sheets->arena, OfficeSheet, MAX(book->count, 1)); // mutate: ignore (as above)
    if (book->count) memcpy(book->sheets, sheets->items.items, book->count * sizeof *book->sheets);
    array_free(&sheets->items); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
}

static bool too_large(Arena *arena, Str bytes, Str *error) {
    if (bytes.len <= OFFICE_FILE_MAX) return false;
    *error = str_fmt(arena, "it is larger than %u MB", (u32)(OFFICE_FILE_MAX >> 20));
    return true;
}

bool office_book(Arena *arena, Str bytes, usize max_cells, OfficeBook *book, Str *error) {
    *book = (OfficeBook){0};
    *error = S("");
    if (too_large(arena, bytes, error)) return false;
    OfficeSheets sheets = {.arena = arena};
    OfficeKind kind = office_kind(bytes);
    if (kind == OFFICE_EXCEL97) {
        bool ok = office_excel97_book(arena, bytes, max_cells, &sheets, error);
        finish(&sheets, book);
        return ok;
    }
    if (kind != OFFICE_EXCEL && kind != OFFICE_ODS) {
        *error = kind == OFFICE_PROTECTED ? S("it is protected by a password")
                                          : S("it is not a spreadsheet Wye reads");
        return false;
    }
    ArenaMark scratch = scratch_begin(arena);
    OfficePackage p = {.arena = scratch.arena};
    Str main = S("");
    bool ok = zip_open(&p.zip, p.arena, bytes, &p.error);
    if (ok && office_package_kind(&p, &main) == OFFICE_EXCEL)
        ok = office_excel_book(&p, main, max_cells, &sheets);
    else if (ok)
        ok = office_ods_book(&p, max_cells, &sheets);
    if (!ok) *error = str_fmt(arena, "the file is malformed: %.*s", STR_ARG(p.error));
    finish(&sheets, book);
    scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
    return ok;
}

bool office_csv(Arena *arena, Str text, usize max_cells, OfficeBook *book, Str *error) {
    *book = (OfficeBook){0};
    *error = S("");
    if (too_large(arena, text, error)) return false;
    ArenaMark scratch = scratch_begin(arena);
    CsvReader r = csv_reader(text);
    CsvRecord rec = {0};
    OfficeCells cells = {.max = max_cells};
    u32 row = 0;
    while (csv_next(&r, scratch.arena, &rec, CSV_MAX_FIELDS)) {
        for (usize c = 0; c < rec.fields.len; c++)
            office_add_cell(&cells, row, (u32)c, rec.fields.items[c]);
        row++;
    }
    bool ok = r.error == CSV_OK;
    OfficeSheets sheets = {.arena = arena};
    if (ok)
        office_sheets_add(&sheets, S(""), false, S(""), &cells);
    else if (r.error == CSV_TOO_MANY)
        *error = str_fmt(arena, "line %u: more than %d fields", r.line, CSV_MAX_FIELDS);
    else
        *error =
            str_fmt(arena, "line %u: a quoted field %s", r.line,
                    r.error == CSV_UNCLOSED ? "is not closed" : "goes on after its closing quote");
    finish(&sheets, book);
    csv_record_free(&rec);    // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&cells.items); // mutate: ignore (the same)
    scratch_end(scratch);     // mutate: ignore (the scratch arena is reused, not leaked)
    return ok;
}
