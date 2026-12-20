// base/regex: regular expressions with guaranteed linear-time matching.
//
// Patterns compile to a Thompson NFA that is simulated as a Pike VM, so there
// is no backtracking and no exponential case: a search costs
// O(text length * program size) whatever the pattern.
//
// Syntax: literals, `.` (any code point except \n), classes `[a-z]` `[^...]`,
// escapes \d \w \s \D \W \S \b \B \n \t \r \f \v and escaped punctuation,
// anchors `^` `$` (always multiline), groups `( )` `(?: )`, alternation `|`,
// quantifiers `* + ?` `{n}` `{n,}` `{n,m}` and their lazy forms with a
// trailing `?`. Text and pattern are UTF-8; \d \w \s \b are ASCII only.
#ifndef WYE_REGEX_H
#define WYE_REGEX_H

#include "base/base.h"
#include "base/str.h"

typedef struct Regex Regex;
// Byte offsets into the searched text.
typedef struct RegexMatch {
    usize start, end;
} RegexMatch;

// Case-insensitive: code points are compared by Unicode's simple case folding (unicode_fold).
enum { REGEX_ICASE = 1 };

// NULL on a syntax error; *error (may be NULL) then points to a static message.
Regex *regex_compile(Str pattern, u32 flags, const char **error);
void regex_free(Regex *re);
// Capture groups, excluding group 0.
u32 regex_group_count(const Regex *re);

// Leftmost match starting at or after `from`; among those, the one Perl would
// pick (greedy/lazy priority order). groups (may be NULL) receives up to
// max_groups entries, [0] is the whole match; unset groups get
// start == end == (usize)-1. Matches may be empty: a caller looping over all
// matches must step `from` past an empty match by one code point itself.
bool regex_search(const Regex *re, Str text, usize from, RegexMatch *groups, u32 max_groups);

#endif
