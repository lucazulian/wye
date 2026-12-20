// editor/html_tags: closing a tag as it is typed, and finding a tag's pair to rename both.
//
// For HTML, XML, files that hold HTML (Vue, Svelte) and JSX/TSX. Pure functions on the text of
// the document: the editor asks html_close_tag after a '>' is typed and inserts what it returns
// after the cursor, and asks html_tag_pair to edit the two names of an element together.
// `jsx` allows fragments (<>) and attribute values in {braces}, and knows code that looks like
// a tag ("a < b > c", "useState<string>(", "=>"); `xml` has no void elements.
#ifndef WYE_HTML_TAGS_H
#define WYE_HTML_TAGS_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

// After '>' was typed, `before` is the text of the document up to and including that '>'.
// Returns the closing tag to insert after the cursor ("</div>", "</>" for a JSX fragment),
// allocated in `arena`, or an empty Str when none: a void element in HTML, a self-closing
// "/>", a closing tag, a comment, a doctype, a processing instruction, the '>' of an arrow or
// a comparison in JSX code or of a TypeScript generic, a '>' inside a quoted attribute value or
// a JSX {expression}, or text. Only the last 8 KB of `before` are looked at.
Str html_close_tag(Arena *arena, Str before, bool jsx, bool xml);

// The pair of the tag whose name contains (or ends at) `offset`, for renaming both together:
// the byte ranges of the two names, [name_start, name_end) at `offset` and
// [other_start, other_end) of its pair. Tags are read from the start of `text` (at most 1 MB
// around `offset`), skipping comments, CDATA, quoted attribute values, JSX {expressions} and,
// in HTML, the contents of <script> and <style>; the pair is found by counting the tags of the
// same name (case-insensitive in HTML). False when the tag has no pair (self-closing, void in
// HTML, unmatched) or `offset` is not in a tag's name. In JSX, the empty names of a fragment
// <></> pair too, at the offset just after '<' or "</".
bool html_tag_pair(Str text, u32 offset, bool jsx, bool xml, u32 *name_start, u32 *name_end,
                   u32 *other_start, u32 *other_end);

// An element: from the '<' of its opening tag to just after the '>' of its closing tag.
typedef struct HtmlElement {
    u32 open_start, open_end;   // the opening tag
    u32 close_start, close_end; // the closing tag
} HtmlElement;

// The innermost element whose tags pair (as html_tag_pair pairs them) that holds [start, end)
// and is larger than it: [start, end) within [open_start, close_end) and not equal to it.
// Looked for within 512 KB on either side; false when there is none.
bool html_enclosing_element(Str text, u32 start, u32 end, bool jsx, bool xml, HtmlElement *out);

// Whether c can be part of a tag name: letters (any non-ASCII too), digits, '-', '_', ':', '.'.
bool html_tag_name_char(u32 c);

#endif
