// office/office_parts: what the readers of office/office share, and nothing else includes. The
// Markdown being written (OfficeOut), the XML of a part read by its local names, and the parts
// of a ZIP package and the relationships between them.
//
// office.c tells the kind and writes ZIP listings and EPUB books, office_ooxml.c reads Word,
// Excel and PowerPoint, office_odf.c OpenDocument, office_legacy.c the Office 97-2003 files and
// RTF.
#ifndef WYE_OFFICE_OFFICE_PARTS_H
#define WYE_OFFICE_OFFICE_PARTS_H

#include "office/office.h"
#include "office/sheet.h"
#include "base/array.h"
#include "base/xml.h"
#include "base/zip.h"

// One part of a package (a document's XML) inflated: more than this is refused.
#define OFFICE_PART_MAX MB(64)
// Of one sheet or table: what is beyond is left out, and said so.
#define OFFICE_MAX_ROWS 1000
#define OFFICE_MAX_COLS 64

// Markdown blocks: paragraphs, headings, list items, tables, separated by a blank line, list
// items following each other by a line break.
typedef struct OfficeOut {
    ByteBuf text;
    usize max; // bytes; 0 for no bound (the text of a table's cell, of a note)
    bool cut;  // something did not fit in max
    bool list_item;
} OfficeOut;

// Text added as it is, up to max.
void office_put(OfficeOut *o, Str s);
// A block, trimmed; nothing when it is empty.
void office_block(OfficeOut *o, Str block, bool list_item);
// A block of the writer's own: what was left out and why. Within max, as any block.
void office_note(OfficeOut *o, const char *fmt, ...) WYE_PRINTF(2, 3);
// cells: rows * cols, row by row; the first row is the header.
void office_table(OfficeOut *o, const Str *cells, u32 rows, u32 cols);
Str office_out_str(Arena *arena, const OfficeOut *o);
void office_out_free(OfficeOut *o);
// A "#" line of that level, 1 to 6, with the text on one line.
Str office_heading(Arena *arena, u32 level, Str text);
// "  " for each level, then "- " or "N. ".
Str office_item(Arena *arena, u32 level, u32 number, Str text);
// "[text](url)", or the text alone when there is no url or no text.
Str office_link(Arena *arena, Str text, Str url);

// The blocks of a cell or a note on fewer lines: each break between two blocks, blank or not,
// is `between`.
Str office_joined(Arena *arena, const OfficeOut *o, const char *between);
// The decimal number a string starts with; 0 for none, at most about 10^9.
u32 office_u32(Str s);
void office_buf_put(ByteBuf *b, Str s);

// The name of an element after its prefix: "p" for "w:p".
Str office_local(Str name);
bool office_is(const Xml *x, const char *local);
// The value of an attribute (as named in the file, prefix included), or "" for none.
Str office_attr(const Xml *x, Arena *arena, const char *name);
// The text of an XML_TEXT event, decoded.
Str office_xml_text(const Xml *x, Arena *arena);
// Moves to the next child of the element open at depth (x->depth just after its XML_OPEN):
// true on its XML_OPEN. A child the caller does not read to its end is skipped. False once the
// element closes, or the document ends or is malformed.
bool office_next_child(Xml *x, u32 depth);
// After XML_OPEN: the text of every descendant, decoded, in arena; the reader is left past the
// element.
Str office_inner_text(Xml *x, Arena *arena);

// A ZIP package: an Office Open XML, OpenDocument or EPUB file.
typedef struct OfficePackage {
    Zip zip;
    Arena *arena; // where parts and what is read from them go
    Str error;    // why a reader returned false
} OfficePackage;

// False, and p->error set, when the reader of the part ended in XML_ERROR.
bool office_xml_ok(OfficePackage *p, const Xml *x, Str part);

// What a package is (OFFICE_ZIP when nothing else), and the name of its main part for an
// Office Open XML one.
OfficeKind office_package_kind(OfficePackage *p, Str *main);
// A part by its name in the archive; false (and error set) when it is missing or unreadable.
bool office_part(OfficePackage *p, Str name, Str *bytes);
// A target relative to the part that names it, as a name in the archive: "word/media/a.png"
// for "media/a.png" from "word/document.xml", "/x" from the root, "%20" decoded.
Str office_resolve(Arena *arena, Str from_part, Str target);

typedef struct OfficeRel {
    Str id, type, target; // target resolved, unless external
    bool external;
} OfficeRel;

typedef struct OfficeRels {
    OfficeRel *items;
    u32 count;
} OfficeRels;

// The relationships of a part, from "dir/_rels/name.rels"; none when there is no such file.
OfficeRels office_rels(OfficePackage *p, Str part);
const OfficeRel *office_rel(const OfficeRels *r, Str id);
// The first whose type ends in "/suffix".
const OfficeRel *office_rel_of_type(const OfficeRels *r, const char *suffix);

bool office_word(OfficePackage *p, Str main_part, OfficeOut *o);
bool office_excel(OfficePackage *p, Str main_part, OfficeOut *o);
bool office_powerpoint(OfficePackage *p, Str main_part, OfficeOut *o);
bool office_odf(OfficePackage *p, OfficeKind kind, OfficeOut *o);
// The cells of a sheet as a reader finds them: those that are blank are not kept, nor those
// after `max`.
typedef struct OfficeCells {
    Array(OfficeCell) items;
    usize max;
    u32 max_row; // the last row that held something, kept or not
    bool any;    // some cell held something
    bool too_many;
} OfficeCells;

// Of one sheet, for office_text: what is beyond is left out of the table anyway.
#define OFFICE_TEXT_MAX_CELLS ((usize)OFFICE_MAX_ROWS * OFFICE_MAX_COLS * 4)

void office_add_cell(OfficeCells *c, u32 row, u32 col, Str text);
// A sheet's cells as one table over the rectangle they fill, at most OFFICE_MAX_ROWS by
// OFFICE_MAX_COLS, with notes for what is beyond and for the last row that held something;
// "(empty)" when nothing did.
void office_sheet(Arena *arena, OfficeOut *o, const OfficeCells *cells);
// The sheets of a book being read, each with its name and cells copied into `arena`, which
// outlives the package they were read from.
typedef struct OfficeSheets {
    Array(OfficeSheet) items;
    Arena *arena;
} OfficeSheets;
// Adds a sheet; the cells stay the caller's to free.
void office_sheets_add(OfficeSheets *book, Str name, bool hidden, Str absent,
                       const OfficeCells *cells);
bool office_excel_book(OfficePackage *p, Str main_part, usize max_cells, OfficeSheets *book);
bool office_ods_book(OfficePackage *p, usize max_cells, OfficeSheets *book);
bool office_excel97_book(Arena *arena, Str bytes, usize max_cells, OfficeSheets *book, Str *error);
// Whether an Excel number format writes a date or a time.
bool office_format_is_date(Str code);
// Whether a built-in number format (by its id, below 164) is a date or a time.
bool office_builtin_date(u32 id);
// Excel's serial number of a day as a date: "2024-03-15", "2024-03-15 12:30:00", "12:30:00".
Str office_excel_date(Arena *arena, f64 serial, bool date1904);

// Office 97-2003 files are compound files (CFB): what one holds.
OfficeKind office_cfb_kind(Str bytes);
bool office_legacy(Arena *arena, Str bytes, OfficeKind kind, OfficeOut *o, Str *error);
bool office_rtf(Arena *arena, Str bytes, OfficeOut *o, Str *error);

#endif
