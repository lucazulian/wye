// text/search: finding text, the same way in one buffer and in a project.
#ifndef WYE_SEARCH_H
#define WYE_SEARCH_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"

enum { FIND_CASE = 1, FIND_WORD = 2, FIND_REGEX = 4 };

typedef struct Search Search;

typedef struct SearchHit {
    u32 start, end;
} SearchHit;
typedef Array(SearchHit) SearchHits;

// NULL for an empty query, or an invalid regular expression (*error, which
// may be NULL, then says why). One Search can be used by several threads.
Search *search_new(Str query, u32 flags, const char **error);
void search_free(Search *s);
// Appends the matches in text, in order, stopping when hits holds max.
void search_all(const Search *s, Str text, u32 max, SearchHits *hits);
// The same, with the empty matches of a regular expression such as ^ or x* kept, for a
// substitution that inserts there.
void search_all_with_empty(const Search *s, Str text, u32 max, SearchHits *hits);
// What a match is replaced with: for regular expressions $0 to $9 stand for
// the match and its groups, and $$ for a dollar sign.
Str search_expand(const Search *s, Str text, SearchHit hit, Str replacement, Arena *arena);

#endif
