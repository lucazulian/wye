// editor/transform: text transforms that need no editor, so they can be tested on strings.
//
// The editor applies them to its selections (editor_change_case, editor_order_lines); they are
// plain functions from a Str to a new Str in an arena.
#ifndef WYE_TRANSFORM_H
#define WYE_TRANSFORM_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

typedef enum TextCase {
    CASE_UPPER,
    CASE_LOWER,
    CASE_TITLE, // the first letter of every word capital, the others small
    CASE_SNAKE, // snake_case
    CASE_CAMEL, // camelCase
    CASE_KEBAB, // kebab-case
    CASE_SWAP,  // small letters capital, capitals small
} TextCase;

// For snake, camel and kebab case, words are found in each run of letters, digits, "_", "-"
// and the blanks between them: at those separators, where a small letter or a digit is
// followed by a capital ("fooBar"), and before the last capital of a run of capitals
// followed by a small letter ("HTTPServer"). Leading and trailing "_" or "-" of a run stay.
Str text_change_case(Arena *arena, Str s, TextCase c);

typedef enum LineOrder {
    LINES_SORT,        // by bytes, stable
    LINES_SORT_NOCASE, // ignoring case, ties by bytes
    LINES_REVERSE,
    LINES_UNIQUE, // the first of equal lines stays, in place
} LineOrder;

// s is lines separated by "\n", without a final one.
Str text_order_lines(Arena *arena, Str s, LineOrder order);

typedef struct WrapOptions {
    u32 width;     // columns a line may fill, prefix included; at least 1
    u32 tab_width; // columns of a tab, 1..16
    Str comment;   // the language's line comment ("//", "#"), or empty
    bool stars;    // block comments are "/* */": a line may go on one with " * "
} WrapOptions;

// Fills paragraphs: s is lines separated by "\n" (a "\r" before each kept), without a final
// one. A paragraph is a run of lines that have text after their prefix; the prefix of a line is
// its indentation, then any of the comment marker (repeated: "///", "##"), "*" when stars, and
// ">", each with the blanks after it, then a list item's marker ("-", "*", "+", "1." or "1)" and
// a blank). The words of a paragraph are laid out again on lines of at most `width` columns
// (a longer word gets a line of its own): the first line keeps the first line's prefix, the
// others take the second line's, or for a paragraph of one line the first one's with the list
// marker turned into blanks. Lines that have only a prefix are left as they are.
Str text_wrap_paragraphs(Arena *arena, Str s, WrapOptions options);

#endif
