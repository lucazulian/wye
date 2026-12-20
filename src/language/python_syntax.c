#include "language/python_internal.h"

#include <stdlib.h>
#include <string.h>

const TSLanguage *tree_sitter_python(void);

#define PY_MAX_DEPTH 400 // deeper nesting is left unseen (PyNames.partial)

bool py_parse(PyTree *t, Str text) {
    *t = (PyTree){.text = text};
    if (text.len > PY_TEXT_MAX) return false;
    t->parser = ts_parser_new();
    ts_parser_set_language(t->parser, tree_sitter_python());
    t->tree = ts_parser_parse_string(t->parser, NULL, text.len ? text.ptr : "", (u32)text.len);
    if (!t->tree) {
        ts_parser_delete(t->parser);
        t->parser = NULL;
        return false;
    }
    t->root = ts_tree_root_node(t->tree);
    return true;
}

void py_tree_free(PyTree *t) {
    if (t->tree) ts_tree_delete(t->tree);
    if (t->parser) ts_parser_delete(t->parser);
    *t = (PyTree){0};
}

bool py_has_error(const PyTree *t) {
    return ts_node_has_error(t->root);
}

u32 py_start(TSNode n) {
    return ts_node_start_byte(n);
}

u32 py_end(TSNode n) {
    return ts_node_end_byte(n);
}

Str py_text(const PyTree *t, TSNode n) {
    return str_sub(t->text, py_start(n), py_end(n));
}

bool py_is(TSNode n, const char *type) {
    return !ts_node_is_null(n) && !strcmp(ts_node_type(n), type);
}

TSNode py_field(TSNode n, const char *field) {
    return ts_node_child_by_field_name(n, field, (u32)strlen(field));
}

TSNode py_node_at(const PyTree *t, u32 start, u32 end) {
    return ts_node_named_descendant_for_byte_range(t->root, start, end);
}

bool py_is_statement(TSNode n) {
    // This grammar puts expressions and assignments in blocks as they are, with no node
    // around them: a statement is whatever a block or the module holds.
    if (ts_node_is_null(n) || py_is(n, "comment")) return false;
    TSNode p = ts_node_parent(n);
    return py_is(p, "block") || py_is(p, "module");
}

u32 py_line_start(Str text, u32 offset) {
    u32 at = (u32)MIN(offset, text.len);
    while (at > 0 && text.ptr[at - 1] != '\n') at--;
    return at;
}

Str py_line_indent(Str text, u32 offset) {
    u32 start = py_line_start(text, offset), end = start;
    while (end < text.len && (text.ptr[end] == ' ' || text.ptr[end] == '\t')) end++;
    return str_sub(text, start, end);
}

Str py_indent_unit(Str text) {
    for (usize at = 0; at < text.len;) { // mutate: ignore (an empty last line changes nothing)
        usize end = at;
        while (end < text.len && text.ptr[end] != '\n') end++;
        usize lead = at;
        while (lead < end && (text.ptr[lead] == ' ' || text.ptr[lead] == '\t')) lead++;
        // An indented line with code on it, not a continuation of a bracket on the line above:
        // close enough for a guess.
        if (lead > at && lead < end && text.ptr[lead] != '#')
            return text.ptr[at] == '\t' ? S("\t") : str_sub(text, at, MIN(lead, at + 8));
        at = end + 1;
    }
    return S("    ");
}

static bool is_ident_byte(u8 c, bool first) {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80 ||
           (!first && c >= '0' && c <= '9');
}

bool py_is_keyword(Str s) {
    static const char *const words[] = {
        "False", "None",     "True",  "and",    "as",   "assert", "async",  "await",    "break",
        "class", "continue", "def",   "del",    "elif", "else",   "except", "finally",  "for",
        "from",  "global",   "if",    "import", "in",   "is",     "lambda", "nonlocal", "not",
        "or",    "pass",     "raise", "return", "try",  "while",  "with",   "yield"};
    for (usize i = 0; i < ARRAY_LEN(words); i++)
        if (str_eq(s, str_from_cstr(words[i]))) return true;
    return false;
}

bool py_is_identifier(Str s) {
    if (!s.len || s.len > 200) return false;
    for (usize i = 0; i < s.len; i++)
        if (!is_ident_byte((u8)s.ptr[i], i == 0)) return false;
    return !py_is_keyword(s);
}

bool py_is_builtin(Str s) {
    static const char *const names[] = {"ArithmeticError",
                                        "AssertionError",
                                        "AttributeError",
                                        "BaseException",
                                        "BaseExceptionGroup",
                                        "BlockingIOError",
                                        "BrokenPipeError",
                                        "BufferError",
                                        "BytesWarning",
                                        "ChildProcessError",
                                        "ConnectionAbortedError",
                                        "ConnectionError",
                                        "ConnectionRefusedError",
                                        "ConnectionResetError",
                                        "DeprecationWarning",
                                        "EOFError",
                                        "Ellipsis",
                                        "EncodingWarning",
                                        "EnvironmentError",
                                        "Exception",
                                        "ExceptionGroup",
                                        "FileExistsError",
                                        "FileNotFoundError",
                                        "FloatingPointError",
                                        "FutureWarning",
                                        "GeneratorExit",
                                        "IOError",
                                        "ImportError",
                                        "ImportWarning",
                                        "IndentationError",
                                        "IndexError",
                                        "InterruptedError",
                                        "IsADirectoryError",
                                        "KeyError",
                                        "KeyboardInterrupt",
                                        "LookupError",
                                        "MemoryError",
                                        "ModuleNotFoundError",
                                        "NameError",
                                        "NotADirectoryError",
                                        "NotImplemented",
                                        "NotImplementedError",
                                        "OSError",
                                        "OverflowError",
                                        "PendingDeprecationWarning",
                                        "PermissionError",
                                        "ProcessLookupError",
                                        "PythonFinalizationError",
                                        "RecursionError",
                                        "ReferenceError",
                                        "ResourceWarning",
                                        "RuntimeError",
                                        "RuntimeWarning",
                                        "StopAsyncIteration",
                                        "StopIteration",
                                        "SyntaxError",
                                        "SyntaxWarning",
                                        "SystemError",
                                        "SystemExit",
                                        "TabError",
                                        "TimeoutError",
                                        "TypeError",
                                        "UnboundLocalError",
                                        "UnicodeDecodeError",
                                        "UnicodeEncodeError",
                                        "UnicodeError",
                                        "UnicodeTranslateError",
                                        "UnicodeWarning",
                                        "UserWarning",
                                        "ValueError",
                                        "Warning",
                                        "WindowsError",
                                        "ZeroDivisionError",
                                        "__build_class__",
                                        "__builtins__",
                                        "__debug__",
                                        "__doc__",
                                        "__file__",
                                        "__import__",
                                        "__loader__",
                                        "__name__",
                                        "__package__",
                                        "__spec__",
                                        "__path__",
                                        "__annotations__",
                                        "__cached__",
                                        "__dict__",
                                        "__module__",
                                        "__qualname__",
                                        "__class__",
                                        "abs",
                                        "aiter",
                                        "all",
                                        "anext",
                                        "any",
                                        "ascii",
                                        "bin",
                                        "bool",
                                        "breakpoint",
                                        "bytearray",
                                        "bytes",
                                        "callable",
                                        "chr",
                                        "classmethod",
                                        "compile",
                                        "complex",
                                        "copyright",
                                        "credits",
                                        "delattr",
                                        "dict",
                                        "dir",
                                        "divmod",
                                        "enumerate",
                                        "eval",
                                        "exec",
                                        "exit",
                                        "filter",
                                        "float",
                                        "format",
                                        "frozenset",
                                        "getattr",
                                        "globals",
                                        "hasattr",
                                        "hash",
                                        "help",
                                        "hex",
                                        "id",
                                        "input",
                                        "int",
                                        "isinstance",
                                        "issubclass",
                                        "iter",
                                        "len",
                                        "license",
                                        "list",
                                        "locals",
                                        "map",
                                        "max",
                                        "memoryview",
                                        "min",
                                        "next",
                                        "object",
                                        "oct",
                                        "open",
                                        "ord",
                                        "pow",
                                        "print",
                                        "property",
                                        "quit",
                                        "range",
                                        "repr",
                                        "reversed",
                                        "round",
                                        "set",
                                        "setattr",
                                        "slice",
                                        "sorted",
                                        "staticmethod",
                                        "str",
                                        "sum",
                                        "super",
                                        "tuple",
                                        "type",
                                        "vars",
                                        "zip"};
    for (usize i = 0; i < ARRAY_LEN(names); i++)
        if (str_eq(s, str_from_cstr(names[i]))) return true;
    return false;
}

// --- names ------------------------------------------------------------------------

typedef struct Walk {
    const PyTree *t;
    PyNames *out;
    u32 depth;
} Walk;

static void visit(Walk *w, TSNode n, u32 scope);

static u32 new_scope(Walk *w, PyScopeKind kind, u32 parent, TSNode node) {
    array_push(&w->out->scopes, ((PyScope){kind, parent, node}));
    return (u32)w->out->scopes.len - 1;
}

static void add(Walk *w, TSNode id, u32 scope, PyUse use, PyBind bind) {
    PyName nm = {py_text(w->t, id), py_start(id), py_end(id), scope, (u8)use, (u8)bind, id};
    array_push(&w->out->names, nm);
}

static void visit_children(Walk *w, TSNode n, u32 scope) {
    u32 count = ts_node_named_child_count(n);
    for (u32 i = 0; i < count; i++) visit(w, ts_node_named_child(n, i), scope);
}

// What an assignment, a `for` or a `with ... as` binds: names, and the parts of attributes
// and subscripts that are read.
static void bind_targets(Walk *w, TSNode n, u32 scope, PyBind bind) {
    if (ts_node_is_null(n)) return;
    if (py_is(n, "identifier")) {
        add(w, n, scope, PY_BIND, bind);
    } else if (py_is(n, "pattern_list") || py_is(n, "tuple_pattern") || py_is(n, "list_pattern") ||
               py_is(n, "expression_list") || py_is(n, "tuple") || py_is(n, "list") ||
               py_is(n, "parenthesized_expression") || py_is(n, "list_splat_pattern") ||
               py_is(n, "list_splat") || py_is(n, "as_pattern_target") || py_is(n, "pattern")) {
        if (++w->depth > PY_MAX_DEPTH) {
            w->out->partial = true;
        } else {
            u32 count = ts_node_named_child_count(n);
            for (u32 i = 0; i < count; i++) bind_targets(w, ts_node_named_child(n, i), scope, bind);
        }
        w->depth--;
    } else {
        visit(w, n, scope); // x.y = ..., x[i] = ...: x and i are read
    }
}

// The scope a walrus binds in: the function or module around any comprehensions.
static u32 walrus_scope(Walk *w, u32 scope) {
    while (w->out->scopes.items[scope].kind == PY_COMPREHENSION)
        scope = w->out->scopes.items[scope].parent;
    return scope;
}

// Parameters bind in the function's scope; defaults and annotations are read where the
// function is defined.
static void visit_parameters(Walk *w, TSNode params, u32 outer, u32 inner) {
    if (ts_node_is_null(params)) return;
    u32 count = ts_node_named_child_count(params);
    for (u32 i = 0; i < count; i++) {
        TSNode p = ts_node_named_child(params, i);
        if (py_is(p, "identifier")) {
            add(w, p, inner, PY_BIND, PYB_PARAM);
        } else if (py_is(p, "default_parameter") || py_is(p, "typed_default_parameter")) {
            visit(w, py_field(p, "type"), outer);
            visit(w, py_field(p, "value"), outer);
            bind_targets(w, py_field(p, "name"), inner, PYB_PARAM);
        } else if (py_is(p, "typed_parameter")) {
            visit(w, py_field(p, "type"), outer);
            u32 k = ts_node_named_child_count(p);
            for (u32 j = 0; j < k; j++) {
                TSNode c = ts_node_named_child(p, j);
                if (!py_is(c, "type")) bind_targets(w, c, inner, PYB_PARAM);
            }
        } else if (py_is(p, "list_splat_pattern") || py_is(p, "dictionary_splat_pattern")) {
            bind_targets(w, ts_node_named_child(p, 0), inner, PYB_PARAM);
        } else if (py_is(p, "tuple_pattern")) {
            bind_targets(w, p, inner, PYB_PARAM);
        }
    }
}

static void visit_type_parameters(Walk *w, TSNode n, u32 scope) {
    if (ts_node_is_null(n)) return;
    u32 count = ts_node_named_child_count(n);
    for (u32 i = 0; i < count; i++) {
        TSNode c = ts_node_named_child(n, i);
        TSNode id = py_is(c, "identifier") ? c : ts_node_named_child(c, 0);
        if (py_is(id, "identifier")) add(w, id, scope, PY_BIND, PYB_TYPE);
        for (u32 j = 1; py_is(c, "type") && j < ts_node_named_child_count(c); j++)
            visit(w, ts_node_named_child(c, j), scope);
    }
}

static void visit_function(Walk *w, TSNode n, u32 scope) {
    TSNode name = py_field(n, "name");
    if (py_is(name, "identifier")) add(w, name, scope, PY_BIND, PYB_DEF);
    u32 inner = new_scope(w, PY_FUNCTION, scope, n);
    // `def f[T](x: T) -> T`: the annotations see the type parameters.
    TSNode types = py_field(n, "type_parameters");
    visit_type_parameters(w, types, inner);
    u32 annotations = ts_node_is_null(types) ? scope : inner;
    visit_parameters(w, py_field(n, "parameters"), annotations, inner);
    visit(w, py_field(n, "return_type"), annotations);
    visit(w, py_field(n, "body"), inner);
}

static void visit_class(Walk *w, TSNode n, u32 scope) {
    TSNode name = py_field(n, "name");
    if (py_is(name, "identifier")) add(w, name, scope, PY_BIND, PYB_CLASS);
    visit(w, py_field(n, "superclasses"), scope);
    u32 inner = new_scope(w, PY_CLASS, scope, n);
    visit_type_parameters(w, py_field(n, "type_parameters"), inner);
    visit(w, py_field(n, "body"), inner);
}

// [body for x in xs if c]: the first iterable is read outside, the rest inside.
static void visit_comprehension(Walk *w, TSNode n, u32 scope) {
    u32 inner = new_scope(w, PY_COMPREHENSION, scope, n);
    u32 count = ts_node_named_child_count(n);
    bool first = true;
    for (u32 i = 0; i < count; i++) {
        TSNode c = ts_node_named_child(n, i);
        if (py_is(c, "for_in_clause")) {
            visit(w, py_field(c, "right"), first ? scope : inner);
            bind_targets(w, py_field(c, "left"), inner, PYB_FOR);
            first = false;
        }
    }
    for (u32 i = 0; i < count; i++) {
        TSNode c = ts_node_named_child(n, i);
        if (!py_is(c, "for_in_clause") && !py_is(c, "comment")) visit(w, c, inner);
    }
}

static void visit_import(Walk *w, TSNode n, u32 scope, bool from) {
    u32 count = ts_node_named_child_count(n);
    TSNode module = py_field(n, "module_name");
    for (u32 i = 0; i < count; i++) {
        TSNode c = ts_node_named_child(n, i);
        if (from && ts_node_eq(c, module)) continue;
        if (py_is(c, "wildcard_import")) {
            w->out->star_import = true;
        } else if (py_is(c, "aliased_import")) {
            TSNode alias = py_field(c, "alias");
            if (py_is(alias, "identifier")) add(w, alias, scope, PY_BIND, PYB_IMPORT);
        } else if (py_is(c, "dotted_name")) {
            TSNode first = ts_node_named_child(c, 0); // `import a.b` binds a
            if (py_is(first, "identifier")) add(w, first, scope, PY_BIND, PYB_IMPORT);
        }
    }
}

// A pattern binds its names, except the classes and the dotted values it compares with, which
// it reads (`case Point(x=px)` reads Point and binds px; `case Color.RED` reads Color), and
// the keywords of a class pattern, which are attributes.
static void visit_pattern(Walk *w, TSNode n, u32 scope) {
    u32 count = ts_node_named_child_count(n);
    if (++w->depth > PY_MAX_DEPTH) {
        w->out->partial = true;
    } else if (py_is(n, "identifier")) {
        add(w, n, scope, PY_BIND, PYB_PATTERN);
    } else if (py_is(n, "dotted_name") &&
               (count > 1 || py_is(ts_node_parent(n), "class_pattern"))) {
        visit(w, ts_node_named_child(n, 0), scope);
    } else {
        bool keyword = py_is(n, "keyword_pattern");
        for (u32 i = keyword ? 1 : 0; i < count; i++)
            visit_pattern(w, ts_node_named_child(n, i), scope);
    }
    w->depth--;
}

static bool is_dynamic_name(Str s) {
    static const char *const names[] = {"globals", "locals",     "vars",        "exec",
                                        "eval",    "__import__", "__builtins__"};
    for (usize i = 0; i < ARRAY_LEN(names); i++)
        if (str_eq(s, str_from_cstr(names[i]))) return true;
    return false;
}

static void visit(Walk *w, TSNode n, u32 scope) {
    if (ts_node_is_null(n)) return;
    if (++w->depth > PY_MAX_DEPTH) {
        w->out->partial = true;
        w->depth--;
        return;
    }
    const char *type = ts_node_type(n);
    if (!strcmp(type, "identifier")) {
        add(w, n, scope, PY_READ, PYB_NONE);
        if (is_dynamic_name(py_text(w->t, n))) w->out->dynamic = true;
    } else if (!strcmp(type, "attribute")) {
        visit(w, py_field(n, "object"), scope);
    } else if (!strcmp(type, "keyword_argument")) {
        visit(w, py_field(n, "value"), scope);
    } else if (!strcmp(type, "assignment")) {
        visit(w, py_field(n, "right"), scope);
        visit(w, py_field(n, "type"), scope);
        bool value = !ts_node_is_null(py_field(n, "right"));
        bind_targets(w, py_field(n, "left"), scope, value ? PYB_ASSIGN : PYB_ANNOTATED);
    } else if (!strcmp(type, "augmented_assignment")) {
        TSNode left = py_field(n, "left");
        if (py_is(left, "identifier")) add(w, left, scope, PY_READ, PYB_NONE);
        visit(w, py_field(n, "right"), scope);
        if (py_is(left, "identifier"))
            add(w, left, scope, PY_BIND, PYB_AUGMENT);
        else
            visit(w, left, scope);
    } else if (!strcmp(type, "named_expression")) {
        visit(w, py_field(n, "value"), scope);
        TSNode name = py_field(n, "name");
        if (py_is(name, "identifier")) add(w, name, walrus_scope(w, scope), PY_BIND, PYB_WALRUS);
    } else if (!strcmp(type, "for_statement")) {
        visit(w, py_field(n, "right"), scope);
        bind_targets(w, py_field(n, "left"), scope, PYB_FOR);
        visit(w, py_field(n, "body"), scope);
        visit(w, py_field(n, "alternative"), scope);
    } else if (!strcmp(type, "as_pattern")) {
        TSNode parent = ts_node_parent(n);
        PyBind bind = py_is(parent, "with_item") ? PYB_WITH
                      : py_is(parent, "except_clause") || py_is(parent, "except_group_clause")
                          ? PYB_EXCEPT
                          : PYB_PATTERN;
        u32 count = ts_node_named_child_count(n);
        for (u32 i = 0; i < count; i++) {
            TSNode c = ts_node_named_child(n, i);
            if (py_is(c, "as_pattern_target"))
                bind_targets(w, c, scope, bind);
            else if (bind == PYB_PATTERN)
                visit_pattern(w, c, scope);
            else
                visit(w, c, scope);
        }
    } else if (!strcmp(type, "case_pattern")) {
        visit_pattern(w, n, scope);
    } else if (!strcmp(type, "function_definition")) {
        visit_function(w, n, scope);
    } else if (!strcmp(type, "class_definition")) {
        visit_class(w, n, scope);
    } else if (!strcmp(type, "lambda")) {
        u32 inner = new_scope(w, PY_LAMBDA, scope, n);
        visit_parameters(w, py_field(n, "parameters"), scope, inner);
        visit(w, py_field(n, "body"), inner);
    } else if (!strcmp(type, "list_comprehension") || !strcmp(type, "set_comprehension") ||
               !strcmp(type, "dictionary_comprehension") || !strcmp(type, "generator_expression")) {
        visit_comprehension(w, n, scope);
    } else if (!strcmp(type, "import_statement")) {
        visit_import(w, n, scope, false);
    } else if (!strcmp(type, "import_from_statement")) {
        visit_import(w, n, scope, true);
    } else if (!strcmp(type, "future_import_statement")) {
        // binds nothing a program reads
    } else if (!strcmp(type, "global_statement") || !strcmp(type, "nonlocal_statement")) {
        PyUse use = type[0] == 'g' ? PY_GLOBAL : PY_NONLOCAL;
        u32 count = ts_node_named_child_count(n);
        for (u32 i = 0; i < count; i++) {
            TSNode c = ts_node_named_child(n, i);
            if (py_is(c, "identifier")) add(w, c, scope, use, PYB_NONE);
        }
    } else if (!strcmp(type, "delete_statement")) {
        TSNode target = ts_node_named_child(n, 0);
        bool list = py_is(target, "expression_list");
        u32 count = list ? ts_node_named_child_count(target) : 1;
        for (u32 i = 0; i < count; i++) {
            TSNode c = list ? ts_node_named_child(target, i) : target;
            if (py_is(c, "identifier")) {
                add(w, c, scope, PY_READ, PYB_NONE);
                add(w, c, scope, PY_BIND, PYB_DELETE);
            } else {
                visit(w, c, scope);
            }
        }
    } else if (!strcmp(type, "type_alias_statement")) {
        TSNode left = ts_node_named_child(n, 0);
        TSNode id = py_is(left, "type") ? ts_node_named_child(left, 0) : left;
        if (py_is(id, "identifier")) add(w, id, scope, PY_BIND, PYB_TYPE);
        for (u32 i = 1; i < ts_node_named_child_count(n); i++)
            visit(w, ts_node_named_child(n, i), scope);
    } else if (!strcmp(type, "exec_statement")) {
        w->out->dynamic = true;
        visit_children(w, n, scope);
    } else if (!strcmp(type, "dotted_name") || !strcmp(type, "comment") ||
               !strcmp(type, "string_content") || !strcmp(type, "escape_sequence")) {
        // not names that are read: decorators' dotted names are attributes, below
        if (!strcmp(type, "dotted_name")) visit(w, ts_node_named_child(n, 0), scope);
    } else {
        visit_children(w, n, scope);
    }
    w->depth--;
}

// Only while py_names sorts, for the comparison to see the names.
static _Thread_local const PyNames *g_sort_names;

static int bind_cmp(const void *a, const void *b) {
    const PyName *x = &g_sort_names->names.items[*(const u32 *)a];
    const PyName *y = &g_sort_names->names.items[*(const u32 *)b];
    if (x->scope != y->scope) return x->scope < y->scope ? -1 : 1;
    int c = str_cmp(x->name, y->name);
    if (c) return c;
    return *(const u32 *)a < *(const u32 *)b ? -1 : 1;
}

void py_names(const PyTree *t, PyNames *out) {
    *out = (PyNames){0};
    Walk w = {t, out, 0};
    new_scope(&w, PY_MODULE, UINT32_MAX, t->root);
    visit_children(&w, t->root, 0);
    // `global g` then `g = 1` in a function binds g in the module too.
    usize walked = out->names.len;
    for (usize i = 0; i < walked; i++) {
        PyName d = out->names.items[i];
        if (d.use != PY_GLOBAL) continue;
        for (usize k = 0; k < walked; k++) {
            PyName b = out->names.items[k];
            if (b.use == PY_BIND && b.scope == d.scope && str_eq(b.name, d.name)) {
                b.scope = 0;
                array_push(&out->names, b);
            }
        }
    }
    for (usize i = 0; i < out->names.len; i++)
        if (out->names.items[i].use != PY_READ) array_push(&out->binds, (u32)i);
    g_sort_names = out;
    if (out->binds.len > 1)
        qsort(out->binds.items, out->binds.len, sizeof *out->binds.items, bind_cmp);
    g_sort_names = NULL;
}

void py_names_free(PyNames *n) {
    array_free(&n->scopes);
    array_free(&n->names);
    array_free(&n->binds);
}

// The first entry of binds for (scope, name), or binds.len.
static usize find_bind(const PyNames *n, u32 scope, Str name) {
    usize lo = 0, hi = n->binds.len;
    while (lo < hi) {
        usize mid = lo + (hi - lo) / 2; // mutate: ignore (any middle finds the same entry)
        const PyName *m = &n->names.items[n->binds.items[mid]];
        int c = m->scope != scope ? (m->scope < scope ? -1 : 1) : str_cmp(m->name, name);
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < n->binds.len) {
        const PyName *m = &n->names.items[n->binds.items[lo]];
        if (m->scope == scope && str_eq(m->name, name)) return lo;
    }
    return n->binds.len;
}

bool py_scope_binds(const PyNames *n, u32 scope, Str name) {
    return find_bind(n, scope, name) < n->binds.len;
}

static bool scope_declares(const PyNames *n, u32 scope, Str name, PyUse use) {
    for (usize i = find_bind(n, scope, name); i < n->binds.len; i++) {
        const PyName *m = &n->names.items[n->binds.items[i]];
        if (m->scope != scope || !str_eq(m->name, name)) break;
        if (m->use == use) return true;
    }
    return false;
}

u32 py_resolve(const PyNames *n, u32 scope, Str name) {
    bool first = true;
    for (u32 s = scope; s != UINT32_MAX; s = n->scopes.items[s].parent) {
        const PyScope *sc = &n->scopes.items[s];
        // A class's names are seen in its own body only, not in the functions inside it.
        if (sc->kind == PY_CLASS && !first) continue;
        first = false;
        if (scope_declares(n, s, name, PY_GLOBAL))
            return py_scope_binds(n, 0, name) ? 0 : UINT32_MAX;
        if (scope_declares(n, s, name, PY_NONLOCAL)) continue;
        if (py_scope_binds(n, s, name)) return s;
    }
    return UINT32_MAX;
}

bool py_scope_within(const PyNames *n, u32 inner, u32 outer) {
    for (u32 s = inner; s != UINT32_MAX; s = n->scopes.items[s].parent)
        if (s == outer) return true;
    return false;
}

u32 py_scope_at(const PyNames *n, u32 offset) {
    u32 best = 0;
    for (usize i = 1; i < n->scopes.len; i++) {
        TSNode node = n->scopes.items[i].node;
        if (py_start(node) <= offset && offset < py_end(node) && py_scope_within(n, (u32)i, best))
            best = (u32)i;
    }
    return best;
}
