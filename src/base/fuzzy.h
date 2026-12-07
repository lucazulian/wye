// base/fuzzy: fuzzy subsequence matching for the file finder and the command
// palette, in the spirit of fzf and Sublime Text.
#ifndef WYE_FUZZY_H
#define WYE_FUZZY_H

#include "base/base.h"
#include "base/str.h"

// True when every byte of pattern appears in candidate, in order. Matching is
// ASCII case-insensitive with smart case: an uppercase pattern character only
// matches itself. An empty pattern matches everything with score 0.
//
// *score (may be NULL): higher is better. Matches at word starts (after
// / _ - . space, camelCase humps), consecutive matches and matches at the
// start of the basename earn bonuses; gaps and long candidates cost points.
//
// positions (may be NULL) receives the byte offset in candidate of each
// pattern byte (pattern.len entries, increasing), for highlighting. The
// alignment is the best-scoring one, except for candidates longer than 1024
// bytes, which get the leftmost one.
bool fuzzy_match(Str pattern, Str candidate, i32 *score, u32 *positions);

#endif
