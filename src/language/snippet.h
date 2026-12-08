// language/snippet: the snippet syntax of completion items, parsed into plain
// text and tab stops: "for (${1:i} = 0; $1 < $2; $1++) {\n\t$0\n}"
#ifndef WYE_SNIPPET_H
#define WYE_SNIPPET_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"

typedef struct SnippetStop {
    u32 number;     // 1, 2, ... in visiting order; 0 is where the cursor ends
    u32 start, end; // placeholder text, in the expanded text
} SnippetStop;

typedef struct Snippet {
    Str text;
    SnippetStop *stops; // in visiting order; stops with one number are edited together
    u32 count;
} Snippet;

// Lines after the first start with `indent`, and each leading tab becomes
// `indent_unit`. Variables expand to their default, or to nothing. Anything
// that is not valid snippet syntax is kept as text.
Snippet snippet_parse(Arena *arena, Str source, Str indent, Str indent_unit);

#endif
