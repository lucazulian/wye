// base/fuzzy: fuzzy subsequence matching for the file finder and the command
// palette.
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

// What a list someone searches by name (files, commands, symbols) matches: the query's words,
// split at spaces, each found by fuzzy_match anywhere in candidate, in any order. A word of
// FUZZY_TYPO_MIN bytes or more that is not found that way is still found when one mistake (a
// byte changed, added or left out, or two next to each other swapped) turns it into a stretch
// of candidate; from FUZZY_TYPO_TWO bytes, two mistakes. Such a match scores below every match
// without one, the fewer mistakes the higher. A query with no words matches everything with
// score 0.
#define FUZZY_TYPO_MIN 4
#define FUZZY_TYPO_TWO 8
bool fuzzy_find(Str query, Str candidate, i32 *score);

#endif
