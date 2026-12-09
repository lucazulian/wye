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

#endif
