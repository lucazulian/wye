// Code cells in a source file: the stretches of a script between lines such as `# %%`, each of
// which can be run by itself in a console. Where the marker lines are is the language's
// cells.scm (syntax_cells in language.h); this file is what follows from their offsets, and
// what a cell's code looks like when it is typed into an interpreter. Nothing here runs
// anything.
#ifndef WYE_CELLS_H
#define WYE_CELLS_H

#include "base/array.h"
#include "base/str.h"
#include "text/rope.h"

typedef struct CodeCell {
    Str title;     // what follows the marker, arena-owned, one line; "" when it says nothing
    u32 offset;    // start of the marker line, or 0 for what comes before the first marker
    u32 body;      // start of the line after the marker
    u32 end;       // start of the next marker, or the end of the text
    u32 row;       // of the marker
    bool marked;   // false for what comes before the first marker
    bool markdown; // `# %% [markdown]`: prose, not run
} CodeCell;

typedef Array(CodeCell) CodeCells;

// A marker line: `# %%` or `#%%` at the start, then an optional `[markdown]` (or `[md]`) and a
// title. False for any other line.
bool cell_marker_parse(Str line, Str *title, bool *markdown);

// The cells of a text whose marker lines start at `markers` (in any order; offsets that are
// not the start of a marker line are left out). What comes before the first marker is a cell
// too when it holds more than blank lines. No markers, no cells.
void cells_build(const Rope *rope, const u32 *markers, usize count, Arena *arena, CodeCells *out);

// The cell an offset is in, or UINT32_MAX. An offset before the first cell (blank lines) is
// in the first, and the end of the text is in the last.
u32 cells_find(const CodeCell *cells, usize count, u32 offset);

// What a cell runs: its lines without the marker, the blank lines before and after, and the
// spaces every line starts with when the whole cell is indented. "" for a Markdown cell.
Str cell_code(const Rope *rope, const CodeCell *cell, Arena *arena);

// The bytes that type `code` into an interactive Python. With bracketed paste the code goes
// as one paste; the Enter that runs it (CELL_PASTE_ENTER) is for the caller to send a moment
// later, because an interpreter that reads a paste takes an Enter that comes with it for a
// line of the paste. Without, the code goes line by line as a person would have to type it,
// and runs: no blank line inside a block, one after a block. Control characters never go.
#define CELL_PASTE_ENTER "\r"
Str cell_paste(Arena *arena, Str code, bool bracketed);

#endif
