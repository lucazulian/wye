// text/merge3: a three-way merge of lines, for the merge editor of a conflicted file.
//
// Three texts go in: the common ancestor (index stage 1) and the two sides (stages 2 and 3).
// merge3 gives an ordered list of chunks that together cover every line of each text exactly
// once, each saying who changed it; merge3_result writes the merged text for one choice per
// conflict. Nothing here reads a file or runs git.
//
//   Merge3 m;
//   if (merge3(base, ours, theirs, arena, &m)) {
//       Merge3Choice *choices = ...;   // one per conflict, m.conflict_count of them
//       Str text = merge3_result(&m, choices, m.conflict_count, &labels, arena);
//   }
//
// Lines are those of text/diff: separated by '\n', compared by their bytes without it (a '\r'
// before it is part of the line), and a final line without a newline is a line.
//
// The merge is the one `git merge-file --diff3` does (xdiff at its "eager" level):
//   - each side is compared with the base by diff_lines, and a run of changed lines that could
//     sit at several places among equal lines is moved as git moves it: as far down as it goes,
//     then back up to meet a change of the other text of the same pair when there is one;
//   - a change of one side whose base lines neither overlap nor touch a change of the other
//     side is taken;
//   - two changes of the same base lines to the same lines are taken once;
//   - anything else is a conflict, which grows over every change it overlaps or touches. So
//     the two sides changing adjacent lines conflict, as in git, and a conflict is not split
//     where the two sides happen to agree inside it.
//
// Where this can differ from git:
//   - git compares lines with their newline, so a last line without one differs from the same
//     line with one. Here they are equal, and the result ends as the side that changed the end
//     of the text ends.
//   - When a text can be compared with the base in several equally short ways that are not
//     moves of one run among equal lines ("a b" against "b a a": keep the a, or keep the b),
//     xdiff and diff_lines may each pick another, and what a change touches follows from the
//     pick. Both merges are then valid, but they need not be the same: either may report a
//     conflict where the other has none, a conflict may cover other lines, and now and then
//     both merge cleanly to different texts. It takes lines that repeat near a change. On
//     random texts of ten lines made of two to six distinct ones, about 8 in 100 merges
//     differed in some way, 1 in 100 in whether there is a conflict, 1 in 1000 in a clean
//     result. Texts where no line repeats, and texts where each side makes one change among
//     equal lines, merge exactly as in git: the property tests check both against git itself.
//   - Beyond about 20,000 line edits diff_lines gives one coarse change (see diff.h), which
//     conflicts with whatever the other side did in that range.
#ifndef WYE_MERGE3_H
#define WYE_MERGE3_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

// Texts larger than this are not merged.
#define MERGE3_MAX_BYTES ((usize)16 * 1024 * 1024)

typedef enum Merge3Side { MERGE3_BASE, MERGE3_OURS, MERGE3_THEIRS } Merge3Side;

typedef enum Merge3Kind {
    MERGE3_UNCHANGED,      // the three texts have the same lines
    MERGE3_CHANGED_OURS,   // ours differs; theirs has the base's lines
    MERGE3_CHANGED_THEIRS, // theirs differs; ours has the base's lines
    MERGE3_CHANGED_SAME,   // both changed the base's lines to the same lines
    MERGE3_CONFLICT,
} Merge3Kind;

// Lines [start, start + count) of one text, 0-based; count may be 0.
typedef struct Merge3Range {
    u32 start, count;
} Merge3Range;

typedef struct Merge3Chunk {
    Merge3Kind kind;
    Merge3Range side[3]; // indexed by Merge3Side
} Merge3Chunk;

typedef struct Merge3 {
    // In order; the ranges of each side follow one another from line 0 to its last line. No
    // chunk is empty on all three sides, and two unchanged chunks are never neighbours.
    Merge3Chunk *chunks;
    u32 chunk_count;
    u32 conflict_count;
    // The texts given, which must outlive this, and where their lines are.
    Str text[3];
    u32 line_count[3];
    // line_count + 1 offsets: where each line starts, then one past the last line's newline
    // (one past the end of a text that does not end with one).
    u32 *line_start[3];
} Merge3;

// Fills *out, allocated in arena. Returns false, with *out zeroed, when a text is larger than
// MERGE3_MAX_BYTES. An empty base is two files added with the same name.
bool merge3(Str base, Str ours, Str theirs, Arena *arena, Merge3 *out);

// The lines of a range, as they are in the text: each with its newline, the last line of a
// text without one when the text has none.
Str merge3_lines(const Merge3 *m, Merge3Side side, Merge3Range range);

typedef enum Merge3Choice {
    MERGE3_UNRESOLVED, // written with git's markers
    MERGE3_TAKE_OURS,
    MERGE3_TAKE_THEIRS,
    MERGE3_TAKE_BOTH, // ours, then theirs
    MERGE3_TAKE_BASE,
} Merge3Choice;

// What follows each marker on its line, up to its first line break; an empty one leaves the
// marker alone.
typedef struct Merge3Labels {
    Str ours, base, theirs;
} Merge3Labels;

// The merged text, in arena. choices[i] is for the i-th conflict chunk; conflicts past
// choice_count (choices may be NULL) are unresolved. Chunks that are not conflicts take the
// side that changed. An unresolved conflict is written as
//
//   <<<<<<< labels->ours
//   ours' lines
//   ||||||| labels->base
//   the base's lines
//   =======
//   theirs' lines
//   >>>>>>> labels->theirs
//
// which conflict_parse (workspace/conflict.h) reads back, unless the lines themselves hold
// marker lines. Marker lines end with "\r\n" when the first line of ours does (of theirs, then
// of the base, when ours is empty). labels may be NULL. Every line written gets a newline,
// except the last one when it is the last line of the text it comes from and that text has
// none; for lines the sides share, the side that changed the ending decides.
Str merge3_result(const Merge3 *m, const Merge3Choice *choices, u32 choice_count,
                  const Merge3Labels *labels, Arena *arena);

#endif
