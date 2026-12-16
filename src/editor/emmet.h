// editor/emmet: Emmet abbreviations, expanded into snippet text.
//
// "ul>li.item$*3>a" becomes the markup it stands for, written in the syntax of
// language/snippet.h, so the editor inserts it with snippet_parse and the person moves through
// its tab stops. Pure functions on strings: the caller finds the abbreviation before the cursor
// with emmet_abbreviation_before, decides whether to expand it (on an explicit action or Tab),
// and replaces it with what emmet_expand gives.
//
// HTML and JSX: element names, #id, .class, [attr="v" attr2 attr3=v], {text}, > child,
// + sibling, ^ climb up, *N, $ numbering ($$ padded, $@- reversed, $@3 from 3), () groups,
// implicit tags (li in ul, td in tr...), void elements, a table of aliases (! a img link:css
// input:email ul+...). CSS: a table of property abbreviations with values and units
// ("m10-20", "w100p", "df", "pos:a", "c#f00", "fz14!"), several joined with '+'.
#ifndef WYE_EMMET_H
#define WYE_EMMET_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

typedef enum EmmetSyntax { EMMET_HTML, EMMET_JSX, EMMET_CSS } EmmetSyntax;

// The abbreviation that ends at the end of `before` (the text of the line before the cursor):
// the longest suffix that could be an abbreviation. It stops at whitespace outside [] and {},
// at a character no abbreviation has, after the '>' that ends a tag ("<p>div" gives "div"),
// and is empty right after '<' (a tag being typed). Empty when there is none.
Str emmet_abbreviation_before(Str before, EmmetSyntax syntax);

// Expands `abbrev` into snippet text: $1, ${1:text} and $0 as language/snippet.h reads them,
// with '$', '}' and '\' of literal text escaped. Nested elements are on their own lines,
// indented with one '\t' per level (snippet_parse turns leading tabs into the indent unit);
// a few inline elements or text stay on their parent's line. Empty attributes and empty
// elements get tab stops in the order they appear, and the text ends with $0. False when
// `abbrev` is not a valid abbreviation, when the result would be over 64 KB, or when it
// multiplies into more than 1000 nodes; `out` is then left alone.
bool emmet_expand(Arena *arena, Str abbrev, EmmetSyntax syntax, Str *out);

#endif
