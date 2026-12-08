// text/patch: what changed between two moments of a text.
//
// A patch is built by feeding it the buffer's text-edit log; edits that touch
// are merged, so it ends up as the shortest list of separate regions, in both
// the old and the new coordinates. Language servers are kept in step with it.
#ifndef WYE_PATCH_H
#define WYE_PATCH_H

#include "base/array.h"
#include "base/base.h"
#include "text/buffer.h"

typedef struct Hunk {
    u32 old_start, old_end; // in the text before
    u32 new_start, new_end; // in the text now
} Hunk;

// Sorted, and never touching each other.
typedef Array(Hunk) Patch;

// Adds one more change, in the coordinates of the text as the patch leaves it.
void patch_add(Patch *patch, u32 start, u32 old_len, u32 new_len);

#endif
