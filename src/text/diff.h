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

#endif
