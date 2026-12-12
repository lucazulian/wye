// text/diff: line diff (Myers, "An O(ND) Difference Algorithm and Its
// Variations"), for git gutter marks and reviewable AI edits.
#ifndef WYE_DIFF_H
#define WYE_DIFF_H

#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

// A hunk is a maximal run of changed lines; old_count or new_count may be 0
// (pure insertion or deletion), never both.
typedef struct DiffHunk {
    u32 old_start, old_count; // 0-based line range in the old text
    u32 new_start, new_count; // 0-based line range in the new text
} DiffHunk;

typedef Array(DiffHunk) DiffHunks;

// Lines are separated by '\n'; a final line without a newline counts as a
// line; an empty text has zero lines. Lines compare by their bytes without the
// '\n', so a missing final newline alone is not a difference.
//
// Appends hunks in order to *out. The result is a shortest edit script as long
// as the two sides are within about 20,000 line edits of each other; beyond
// that the lines between the first and the last change come back as one coarse
// hunk, which keeps time and memory bounded on unrelated inputs.
void diff_lines(Str old_text, Str new_text, DiffHunks *out);
// The same, with lines that differ only in blank characters (spaces, tabs, a '\r') counted as
// equal, as `git diff -w` does.
void diff_lines_ignoring_space(Str old_text, Str new_text, DiffHunks *out);

// A range of bytes of one line.
typedef struct DiffSpan {
    u32 start, end;
} DiffSpan;
typedef Array(DiffSpan) DiffSpans;

// Lines longer than this, or made of more words, are not compared word by word.
#define DIFF_WORDS_MAX_BYTES 2000
#define DIFF_WORDS_MAX_TOKENS 256

// The words changed between a removed line and the added line it became: ranges of each, in
// order, apart and inside the line. A word is a run of letters, digits, '_' and bytes of
// multi-byte characters; a run of blanks counts as one; any other byte is a word of its own.
// Blanks between two changed words are part of the change. Returns false, with nothing
// appended, when the lines are too long, or so different that marking words would only hide
// that the whole line changed.
bool diff_words(Str old_line, Str new_line, DiffSpans *old_out, DiffSpans *new_out);

// What a view of a comparison shows, top to bottom: unchanged lines, changes, and unchanged
// lines folded away. Unchanged lines are as many on both sides, so a block of them has each
// side's place and one count (old_count == new_count).
typedef enum DiffBlockKind {
    DIFF_SAME,   // unchanged lines that are shown
    DIFF_CHANGE, // a hunk: old_count removed lines, then new_count added lines
    DIFF_FOLD,   // unchanged lines folded away
} DiffBlockKind;

typedef enum DiffFoldPlace {
    DIFF_FOLD_ABOVE,   // before the first change
    DIFF_FOLD_BETWEEN, // between two changes
    DIFF_FOLD_BELOW,   // after the last change
} DiffFoldPlace;

typedef struct DiffBlock {
    u8 kind;  // DiffBlockKind
    u8 place; // DIFF_FOLD: DiffFoldPlace
    u32 hunk; // DIFF_CHANGE: its index among the hunks
    u32 old_start, old_count;
    u32 new_start, new_count;
} DiffBlock;
typedef Array(DiffBlock) DiffBlocks;

// The blocks of the hunks diff_lines found between texts of old_rows and new_rows lines.
// Around each change `context` unchanged lines are shown, and so are the rows of the new side
// in `reveal`, pairs [a, b); the other unchanged lines are folded. Every row of each side is
// in exactly one block, in order, no block is empty and no two folds touch. With no hunks
// there are no blocks: the texts are the same. Appends to *out.
void diff_layout(const DiffHunk *hunks, u32 hunk_count, u32 old_rows, u32 new_rows, u32 context,
                 const u32 *reveal, u32 reveal_count, DiffBlocks *out);

#endif
