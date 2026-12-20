// language/python_postfix: completion in Python that the syntax tree gives, with no language
// server.
//
// Postfix templates: an expression followed by `.key` becomes a template around it, as
// `items.for` becomes `for item in items:`. The expression is the one that ends just before the
// dot; when several do (`a + b.len`: `b` or `a + b`), each is offered.
//
// Where the cursor is, for live templates: a statement, an expression, a class body, the top of
// the module, a comment or a string.
#ifndef WYE_PYTHON_POSTFIX_H
#define WYE_PYTHON_POSTFIX_H

#include "base/arena.h"
#include "base/str.h"

#define PY_POSTFIX_MAX 64

typedef struct PyPostfix {
    Str key;         // "for"
    Str description; // "for item in items"
    u32 start;       // where the expression begins; the template replaces [start, cursor)
    Str expression;  // its text
    Str body;        // snippet syntax (language/snippet.h)
} PyPostfix;

// The templates the text before `cursor` asks for: an expression, a dot, and the start of a key
// (or none). Keys that do not begin with what was typed after the dot are left out.
u32 py_postfix(Arena *arena, Str text, u32 cursor, PyPostfix **out);

typedef enum PyContext {
    PY_CONTEXT_STATEMENT = 1,  // where a statement starts
    PY_CONTEXT_EXPRESSION = 2, // where an expression can go (a statement can start with one)
    PY_CONTEXT_CLASS = 4,      // a statement directly in a class body
    PY_CONTEXT_TOPLEVEL = 8,   // a statement at the top of the module
    PY_CONTEXT_COMMENT = 16,
    PY_CONTEXT_STRING = 32,
} PyContext;

// The contexts (PyContext bits) of the place an abbreviation starting at `offset` is typed.
u32 py_template_context(Str text, u32 offset);

#endif
