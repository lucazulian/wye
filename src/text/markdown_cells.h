// text/markdown_cells: Markdown laid out on a grid of monospace cells, as a
// conversation or a terminal shows it. The result is rows of text no wider
// than the grid, each with the parts of it that are bold, code or a link, so
// that drawing a row is drawing its text in a few styles.
//
// What Markdown marks with size or with lines is said with characters here:
// list marks, a bar before each line of a quote, rules and the borders of a
// table. A row's text is therefore also what a copy of it should give.
#ifndef WYE_MARKDOWN_CELLS_H
#define WYE_MARKDOWN_CELLS_H

#include "text/markdown.h"

// Flags of a run, beside MD_BOLD, MD_ITALIC, MD_CODE and MD_STRIKE.
enum {
    MDC_LINK = 16,    // href says where it leads
    MDC_DIM = 32,     // marks, borders, rules
    MDC_HEADING = 64, // with MD_BOLD
};

typedef struct MdCellRun {
    u32 from, to; // bytes of the row's text
    u8 flags;
    Str href;
} MdCellRun;

typedef enum MdRowKind {
    MDC_TEXT,
    MDC_CODE,  // a line of a code block
    MDC_IMAGE, // an image alone in its paragraph: the text is its description
} MdRowKind;

// How a row follows the one before it in a copy.
typedef enum MdRowJoin {
    MDC_NEW_LINE,
    MDC_AFTER_SPACE, // the same line, wrapped at a space
    MDC_JOINED,      // the same line, cut where the grid ends
} MdRowJoin;

typedef struct MdCellRow {
    Str text; // valid UTF-8 without line breaks
    // In order and apart from each other; the text outside them is plain.
    MdCellRun *runs;
    u32 run_count;
    u8 kind; // MdRowKind
    u8 join; // MdRowJoin
    u32 pad; // bytes at the start that only indent: not part of a wrapped line
    // Code rows: the block, and where in its text the row's code (after pad) begins.
    u32 code, code_at;
    Str src; // image rows
} MdCellRow;

typedef struct MdCellCode {
    Str text, language;
} MdCellCode;

typedef struct MdCells {
    Array(MdCellRow) rows;
    Array(MdCellCode) codes;
} MdCells;

// Appends the rows of `text` for a grid `cols` cells wide (8 at least).
// Everything is allocated in the arena, except the two arrays.
void markdown_cells(Arena *arena, Str text, u32 cols, MdCells *out);
void markdown_cells_free(MdCells *cells);
// Cells a text takes on the grid.
u32 markdown_cells_width(Str text);
// The rows as one text: wrapped lines are whole again.
Str markdown_cells_text(Arena *arena, const MdCells *cells);

#endif
