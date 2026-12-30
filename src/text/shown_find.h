// text/shown_find: finding text in what a view shows of it. A view that wraps its lines lays
// them out as rows, so a match may begin on one row and end on the next: the rows of a line
// are searched as the line they are, and a match is given back as its part on each row, for
// the view to mark there. Lines are searched one at a time: a match never holds a line break.
#ifndef WYE_SHOWN_FIND_H
#define WYE_SHOWN_FIND_H

#include "text/markdown_cells.h"
#include "text/search.h"

typedef struct ShownRow {
    Str text;
    u32 pad; // bytes at its start that only indent: not part of a line that goes on
    u8 join; // MdRowJoin: how it follows the row before. The first row is always a new line
} ShownRow;

// The part of a match on one row, in bytes of the row's text. A match on several rows has a
// part on each, one after the other, all with the same `match`.
typedef struct ShownSpan {
    u32 match, row, start, end;
} ShownSpan;
typedef Array(ShownSpan) ShownSpans;

// Appends the parts of the matches in the rows, in order, and returns how many matches there
// are: `max` at most. Matches are numbered from 0.
u32 shown_find(const Search *s, const ShownRow *rows, usize count, u32 max, ShownSpans *out);

#endif
