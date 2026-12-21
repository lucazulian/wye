// office/html_text: a web page made into text for a model to read, for @-mentions and /fetch of an
// address. Headless.
//
// Headings become `#` lines, list items `- `, links `[text](href)`, `pre` blocks fenced code,
// paragraphs and line breaks blank lines and line breaks; script, style, head, nav, svg and
// template elements, comments and every other tag are dropped; character references (named
// ones of the common set, decimal and hexadecimal) are decoded; runs of white space outside pre
// are made one space. The input is hostile: any bytes give valid UTF-8 text, in time linear
// in the input, and at most HTML_TEXT_MAX bytes of it.
#ifndef WYE_OFFICE_HTML_TEXT_H
#define WYE_OFFICE_HTML_TEXT_H

#include "base/arena.h"
#include "base/str.h"

#define HTML_TEXT_MAX KB(256)

// The text of a page. `title` (may be NULL) gets the page's <title>, trimmed; empty for none.
Str html_to_text(Arena *arena, Str html, Str *title);
// Whether a body is HTML rather than text, from its Content-Type (may be empty) and its start.
bool html_is_html(Str content_type, Str body);

#endif
