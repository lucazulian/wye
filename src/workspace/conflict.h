// workspace/conflict: the regions git writes into a file it could not merge.
//
//   <<<<<<< HEAD                 the marker of our side, and its label
//   our lines
//   ||||||| 3c86260              the common ancestor's (merge.conflictStyle diff3 or zdiff3)
//   the lines both started from
//   =======
//   their lines
//   >>>>>>> env/prod             the marker of their side, and its label
//
// conflict_parse finds every complete region of a text; conflict_resolve gives what replaces a
// region for a choice. Offsets are bytes of the text parsed, valid for that text only: the
// editor parses again after every edit. The text is untrusted: markers out of order or never
// closed make no region, and nothing is read outside the text.
#ifndef WYE_CONFLICT_H
#define WYE_CONFLICT_H

#include "base/array.h"
#include "base/arena.h"
#include "base/str.h"

typedef struct ConflictSpan {
    u32 start, end;
} ConflictSpan;

typedef struct ConflictRegion {
    // From the start of the `<<<<<<<` line to the end of the `>>>>>>>` line, its newline
    // included when it has one.
    ConflictSpan whole;
    // The lines of each side, each with its newline. base is empty when has_base is false.
    ConflictSpan ours, base, theirs;
    // What follows each marker on its line, "HEAD" or "env/prod"; often empty for the base.
    ConflictSpan ours_label, base_label, theirs_label;
    bool has_base;
    bool open_end; // the last marker ends the text, without a newline
} ConflictRegion;

typedef Array(ConflictRegion) ConflictRegions;

// Every complete region of text, in order; they never overlap. `out` is cleared first. A text
// longer than a u32 can count has none.
void conflict_parse(Str text, ConflictRegions *out);

typedef enum ConflictChoice {
    CONFLICT_OURS,
    CONFLICT_THEIRS,
    CONFLICT_BOTH, // ours, then theirs
    CONFLICT_BASE, // what both sides started from; ours' lines when the region has no base
} ConflictChoice;

// What replaces r->whole for a choice: a part of text, or for CONFLICT_BOTH a string in arena.
// A region whose last marker has no newline (the end of the file) gives a text without its
// last newline, so that the file keeps ending as it did.
Str conflict_resolve(Str text, const ConflictRegion *r, ConflictChoice choice, Arena *arena);

// Which part of a region a byte is in, for colors: a marker line belongs to the side it opens
// (the separator and the last marker to theirs).
typedef enum ConflictPart {
    CONFLICT_PART_NONE, // outside the region
    CONFLICT_PART_OURS,
    CONFLICT_PART_BASE,
    CONFLICT_PART_THEIRS,
} ConflictPart;
ConflictPart conflict_part_at(const ConflictRegion *r, u32 offset, bool *marker);

// The marker line that starts at offset, so that it can be named beside the text.
typedef enum ConflictMarker {
    CONFLICT_MARKER_NONE, // no marker line starts there
    CONFLICT_MARKER_OURS, // <<<<<<<
    CONFLICT_MARKER_BASE, // |||||||
    CONFLICT_MARKER_SEPARATOR,
    CONFLICT_MARKER_THEIRS, // >>>>>>>
} ConflictMarker;
ConflictMarker conflict_marker_at(const ConflictRegion *r, u32 offset);

// The index of the region holding offset, or -1. A region holds the offsets from its start to
// its end; the end too when the region is open-ended (nothing comes after it).
i32 conflict_index_at(const ConflictRegion *regions, u32 count, u32 offset);

#endif
