// office/receipt: the receipts the Agenzia delle Entrate sends back for a file filed through
// its telematic channels (the .rel files of Entratel and Fisconline, F24 payments among them),
// made into the text they print, as Markdown. Headless.
//
// A receipt is one record a line. A record starts with the 17 digits of a protocol and a
// capital letter, its type; its fields run to column 160, and from there comes the printed
// text in pieces of 80 characters, each a mark and 79 characters of one line; the mark F ends
// the text. Characters are counted as code points, so a file that was decoded from Latin-1
// keeps its columns. Only the text is read: the fields before it are not named here.
//
// The input is hostile: a line that is not a record gives false and says which, never a crash.
#ifndef WYE_OFFICE_RECEIPT_H
#define WYE_OFFICE_RECEIPT_H

#include "base/arena.h"
#include "base/str.h"

typedef struct Receipt {
    // Each record's text as a fenced block, in the order of the file; a record with no text
    // has no block.
    Str markdown;
    // For each block: the line of the file its record is on, and the line of markdown the
    // block starts on.
    u32 *file_rows, *markdown_rows;
    u32 blocks;
} Receipt;

// The receipt in text, in arena. False, and why, when a line is not a record or there is none.
bool receipt_read(Arena *arena, Str text, Receipt *out, Str *error);
// The line of the file a line of the Markdown comes from: that of the record whose block it is
// in, or of the block before when it is between two; 0 when there is no block.
u32 receipt_file_row(const Receipt *r, u32 markdown_row);

#endif
