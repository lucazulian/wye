// Shared by the Python modules (python_refactor.c, python_inspect.c, python_postfix.c): the
// tree of a text, and the names it binds and reads, scope by scope, as Python resolves them.
#ifndef WYE_PYTHON_INTERNAL_H
#define WYE_PYTHON_INTERNAL_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"

#include <tree_sitter/api.h>

#define PY_TEXT_MAX (4u << 20) // larger texts are not analysed

typedef struct PyTree {
    Str text;
    TSParser *parser;
    TSTree *tree;
    TSNode root;
} PyTree;

// False for a text over PY_TEXT_MAX; the tree may hold ERROR nodes (py_has_error).
bool py_parse(PyTree *t, Str text);
void py_tree_free(PyTree *t);
bool py_has_error(const PyTree *t);

Str py_text(const PyTree *t, TSNode n);
bool py_is(TSNode n, const char *type);
TSNode py_field(TSNode n, const char *field);
u32 py_start(TSNode n);
u32 py_end(TSNode n);
// The smallest named node that holds [start, end).
TSNode py_node_at(const PyTree *t, u32 start, u32 end);
// A statement: what a block or the module holds directly (comments aside).
bool py_is_statement(TSNode n);
// The spaces and tabs a line starts with, for the line that holds offset.
Str py_line_indent(Str text, u32 offset);
u32 py_line_start(Str text, u32 offset);
// The unit one level of indentation is in this text: the first indented line's, else 4 spaces.
Str py_indent_unit(Str text);
bool py_is_identifier(Str s);
bool py_is_keyword(Str s);
bool py_is_builtin(Str s);

typedef enum PyScopeKind {
    PY_MODULE,
    PY_FUNCTION,
    PY_CLASS,
    PY_LAMBDA,
    PY_COMPREHENSION,
} PyScopeKind;

typedef struct PyScope {
    PyScopeKind kind;
    u32 parent; // UINT32_MAX for the module
    TSNode node;
} PyScope;

typedef enum PyUse {
    PY_READ,
    PY_BIND,
    PY_GLOBAL,   // `global name`
    PY_NONLOCAL, // `nonlocal name`
} PyUse;

typedef enum PyBind {
    PYB_NONE, // a read or a declaration
    PYB_ASSIGN,
    PYB_AUGMENT,   // `x += 1`, also a read
    PYB_ANNOTATED, // `x: int` with no value
    PYB_PARAM,
    PYB_IMPORT,
    PYB_DEF,
    PYB_CLASS,
    PYB_FOR,
    PYB_WITH,
    PYB_EXCEPT,
    PYB_WALRUS,
    PYB_PATTERN, // a capture of `case`, or anything a pattern names
    PYB_DELETE,  // `del x`, also a read
    PYB_TYPE,    // `type X = ...`, `def f[T]`
} PyBind;

typedef struct PyName {
    Str name;
    u32 start, end;
    u32 scope;
    u8 use, bind;
    TSNode node; // the identifier
} PyName;

typedef struct PyNames {
    Array(PyScope) scopes; // [0] is the module
    Array(PyName) names;   // in the order Python evaluates them, near enough
    bool star_import;      // `from x import *`
    bool dynamic;          // globals(), locals(), vars(), exec, eval, __import__, __builtins__
    bool partial;          // nested too deep: some names were not seen
    Array(u32) binds;      // names that bind or declare, sorted by scope then name
} PyNames;

void py_names(const PyTree *t, PyNames *out);
void py_names_free(PyNames *n);
// Whether a scope binds the name itself (any binding, or a declaration).
bool py_scope_binds(const PyNames *n, u32 scope, Str name);
// The scope a read of name in `scope` resolves to, as Python's rules say: the scope itself,
// then the functions around it (classes are skipped), then the module; `global` goes to the
// module and `nonlocal` outwards. UINT32_MAX: a builtin or nothing.
u32 py_resolve(const PyNames *n, u32 scope, Str name);
// Whether `inner` is `outer` or inside it.
bool py_scope_within(const PyNames *n, u32 inner, u32 outer);
// The innermost scope whose node holds the offset.
u32 py_scope_at(const PyNames *n, u32 offset);

#endif
