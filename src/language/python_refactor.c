#include "language/python_refactor.h"

#include "base/map.h"
#include "language/python_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef Array(Replacement) Edits;
typedef Array(Str) Strs;
typedef Array(TSNode) Nodes;

static bool fail(Str *error, Arena *arena, const char *fmt, ...) WYE_PRINTF(3, 4);
static bool fail(Str *error, Arena *arena, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    *error = str_dup(arena, str_from_cstr(buf));
    return false;
}

static void put(ByteBuf *b, Str s) {
    array_append(b, (const u8 *)s.ptr, s.len);
}

static Str take(Arena *arena, ByteBuf *b) {
    Str s = str_dup(arena, (Str){(const char *)b->items, b->len});
    array_free(b);
    return s;
}

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static u32 line_end(Str text, u32 offset) {
    u32 at = (u32)MIN(offset, text.len);
    while (at < text.len && text.ptr[at] != '\n') at++;
    return at;
}

static u32 line_number(Str text, u32 offset) {
    u32 row = 1;
    for (u32 i = 0; i < offset && i < text.len; i++) row += text.ptr[i] == '\n';
    return row;
}

static int edit_cmp(const void *a, const void *b) {
    const Replacement *x = a, *y = b;
    if (x->start != y->start) return x->start < y->start ? -1 : 1;
    return (x->end > y->end) - (x->end < y->end);
}

// Sorted, and false when two overlap (two insertions at one place are kept in order).
static bool sort_edits(Edits *e) {
    for (usize i = 1; i < e->len; i++)
        for (usize k = i; k > 0 && edit_cmp(&e->items[k - 1], &e->items[k]) > 0; k--) {
            Replacement tmp = e->items[k];
            e->items[k] = e->items[k - 1];
            e->items[k - 1] = tmp;
        }
    for (usize i = 1; i < e->len; i++)
        if (e->items[i].start < e->items[i - 1].end) return false;
    return true;
}

static Replacement *edits_copy(Arena *arena, const Edits *e) {
    Replacement *out = arena_alloc_n(arena, Replacement, MAX(e->len, 1));
    if (e->len) memcpy(out, e->items, e->len * sizeof *out);
    return out;
}

// Whether the offset is inside a string literal, past its first byte: a line there keeps its
// indentation when code is moved.
static bool inside_string(const PyTree *t, u32 offset) {
    for (TSNode n = ts_node_descendant_for_byte_range(t->root, offset, offset); !ts_node_is_null(n);
         n = ts_node_parent(n))
        if (py_is(n, "string") && py_start(n) < offset && offset < py_end(n)) return true;
    return false;
}

// The lines of text[start, end) moved to `indent`: the first line was at `from` (after its own
// indentation), the others lose `from` where they have it. Lines inside strings stay as they are.
static void reindent(ByteBuf *b, const PyTree *t, u32 start, u32 end, Str from, Str indent) {
    Str text = t->text;
    bool first = true;
    for (u32 at = start; at < end;) {
        u32 eol = MIN(line_end(text, at), end);
        Str line = str_sub(text, at, eol);
        if (!first) put(b, S("\n"));
        if (!first && inside_string(t, at)) {
            put(b, line);
        } else if (str_trim(line).len) {
            Str rest = line;
            if (!first && str_starts_with(line, from))
                rest = str_sub(line, from.len, line.len);
            else if (!first)
                while (rest.len && (rest.ptr[0] == ' ' || rest.ptr[0] == '\t'))
                    rest = str_sub(rest, 1, rest.len);
            put(b, indent);
            put(b, rest);
        }
        first = false;
        at = eol + 1;
    }
}

// --- Extract Method -----------------------------------------------------------------

typedef struct Extract {
    Arena *arena;
    PyTree t;
    PyNames n;
    u32 s, e;
    bool expression;
    TSNode expr;      // the expression extracted
    TSNode container; // statements: the block or module they are in
    u32 scope;        // the function or module the selection is in
    TSNode top;       // its definition (with decorators), or the module's statement around it
    TSNode loop;      // a loop of the function around the selection, or null
    bool method, staticm, classm, async;
    Str self_name, class_name;
    u32 class_scope;
} Extract;

static bool find_statements(Extract *x) {
    TSNode c = py_node_at(&x->t, x->s, x->e);
    while (!ts_node_is_null(c) && !py_is(c, "block") && !py_is(c, "module")) c = ts_node_parent(c);
    if (ts_node_is_null(c)) return false;
    bool first = false, last = false;
    u32 count = ts_node_named_child_count(c);
    for (u32 i = 0; i < count; i++) {
        TSNode k = ts_node_named_child(c, i);
        u32 a = py_start(k), z = py_end(k);
        if (z <= x->s || a >= x->e) continue;
        if (a < x->s || z > x->e) return false; // cut through
        if (py_is(k, "comment")) continue;
        first |= a == x->s;
        last |= z == x->e;
    }
    if (!first || !last) return false;
    x->container = c;
    return true;
}

static bool is_expression_kind(TSNode n) {
    static const char *const kinds[] = {"identifier",
                                        "attribute",
                                        "call",
                                        "subscript",
                                        "binary_operator",
                                        "boolean_operator",
                                        "comparison_operator",
                                        "not_operator",
                                        "unary_operator",
                                        "conditional_expression",
                                        "string",
                                        "concatenated_string",
                                        "integer",
                                        "float",
                                        "true",
                                        "false",
                                        "none",
                                        "list",
                                        "tuple",
                                        "dictionary",
                                        "set",
                                        "list_comprehension",
                                        "dictionary_comprehension",
                                        "set_comprehension",
                                        "generator_expression",
                                        "parenthesized_expression",
                                        "lambda",
                                        "await",
                                        "ellipsis"};
    for (usize i = 0; i < ARRAY_LEN(kinds); i++)
        if (py_is(n, kinds[i])) return true;
    return false;
}

static bool find_expression(Extract *x, Str *error) {
    TSNode n = py_node_at(&x->t, x->s, x->e);
    if (py_start(n) != x->s || py_end(n) != x->e)
        return fail(error, x->arena, "select whole statements, or one whole expression");
    for (TSNode p = ts_node_parent(n);
         !ts_node_is_null(p) && py_start(p) == x->s && py_end(p) == x->e && is_expression_kind(p);
         p = ts_node_parent(p))
        n = p;
    TSNode parent = ts_node_parent(n);
    bool target = false;
    for (usize i = 0; i < x->n.names.len; i++) {
        const PyName *m = &x->n.names.items[i];
        target |= m->use != PY_READ && m->start == x->s && m->end == x->e;
    }
    if (!is_expression_kind(n) || target ||
        (py_is(parent, "attribute") && ts_node_eq(py_field(parent, "attribute"), n)) ||
        (py_is(parent, "keyword_argument") && ts_node_eq(py_field(parent, "name"), n)))
        return fail(error, x->arena, "select whole statements, or one whole expression");
    x->expression = true;
    x->expr = n;
    return true;
}

static bool decorated_with(TSNode top, const PyTree *t, Str name) {
    if (!py_is(top, "decorated_definition")) return false;
    u32 count = ts_node_named_child_count(top);
    for (u32 i = 0; i < count; i++) {
        TSNode d = ts_node_named_child(top, i);
        if (!py_is(d, "decorator")) continue;
        Str s = str_trim(str_sub(py_text(t, d), 1, py_text(t, d).len));
        if (str_eq(s, name)) return true;
    }
    return false;
}

// The function or module the selection is in, and where the new function goes.
static bool find_scope(Extract *x, Str *error) {
    u32 f = py_scope_at(&x->n, x->s);
    while (f && py_start(x->n.scopes.items[f].node) >= x->s &&
           py_end(x->n.scopes.items[f].node) <= x->e)
        f = x->n.scopes.items[f].parent;
    PyScopeKind kind = x->n.scopes.items[f].kind;
    if (kind == PY_CLASS)
        return fail(error, x->arena,
                    "Extract Method works on code in a function or at the top of a module, not in "
                    "a class body");
    if (kind == PY_LAMBDA || kind == PY_COMPREHENSION)
        return fail(error, x->arena, "cannot extract from inside a lambda or a comprehension");
    x->scope = f;
    if (kind == PY_MODULE) {
        TSNode top = x->expression ? x->expr : py_node_at(&x->t, x->s, x->s);
        while (!ts_node_is_null(ts_node_parent(top)) && !py_is(ts_node_parent(top), "module"))
            top = ts_node_parent(top);
        x->top = top;
        return true;
    }
    TSNode fn = x->n.scopes.items[f].node;
    x->async = py_is(ts_node_child(fn, 0), "async");
    x->top = py_is(ts_node_parent(fn), "decorated_definition") ? ts_node_parent(fn) : fn;
    TSNode block = ts_node_parent(x->top), cls = ts_node_parent(block);
    if (py_is(block, "block") && py_is(cls, "class_definition")) {
        x->method = true;
        x->class_name = py_text(&x->t, py_field(cls, "name"));
        x->staticm = decorated_with(x->top, &x->t, S("staticmethod"));
        x->classm = decorated_with(x->top, &x->t, S("classmethod"));
        TSNode first = ts_node_named_child(py_field(fn, "parameters"), 0);
        if (py_is(first, "typed_parameter")) first = ts_node_named_child(first, 0);
        if (py_is(first, "default_parameter") || py_is(first, "typed_default_parameter"))
            first = py_field(first, "name");
        if (!x->staticm && py_is(first, "identifier")) x->self_name = py_text(&x->t, first);
        for (usize i = 0; i < x->n.scopes.len; i++)
            if (ts_node_eq(x->n.scopes.items[i].node, cls)) x->class_scope = (u32)i;
    }
    TSNode from = x->expression ? x->expr : py_node_at(&x->t, x->s, x->s);
    for (TSNode p = ts_node_parent(from); !ts_node_is_null(p) && !ts_node_eq(p, fn);
         p = ts_node_parent(p))
        if ((py_is(p, "for_statement") || py_is(p, "while_statement")) && py_start(p) < x->s) {
            x->loop = p;
            break;
        }
    return true;
}

// What the selection does that a function call cannot: return, yield, break out of a loop
// around it, declare names global or nonlocal. `await` makes the new function async.
static bool check_flow(Extract *x, TSNode n, u32 loops, Str *error) {
    if (py_start(n) >= x->e || py_end(n) <= x->s) return true;
    if (py_is(n, "function_definition") || py_is(n, "class_definition") || py_is(n, "lambda"))
        return true;
    if (py_is(n, "return_statement"))
        return fail(error, x->arena,
                    "the selection returns from the function: Extract Method cannot move a return");
    if (py_is(n, "yield"))
        return fail(
            error, x->arena,
            "the selection yields: a generator cannot be split into two functions this way");
    if ((py_is(n, "break_statement") || py_is(n, "continue_statement")) && !loops)
        return fail(error, x->arena, "the selection %s a loop around it",
                    py_is(n, "break_statement") ? "breaks out of" : "continues");
    if (py_is(n, "global_statement") || py_is(n, "nonlocal_statement"))
        return fail(error, x->arena, "the selection declares global or nonlocal names");
    if (py_is(n, "await") || py_is(n, "async")) x->async = true;
    bool loop = py_is(n, "for_statement") || py_is(n, "while_statement");
    u32 count = ts_node_child_count(n);
    for (u32 i = 0; i < count; i++) {
        TSNode c = ts_node_child(n, i);
        // The else of a loop is not inside it.
        bool inside = loop && (ts_node_eq(c, py_field(n, "body")));
        if (!check_flow(x, c, loops + inside, error)) return false;
    }
    return true;
}

typedef struct Var {
    Str name;
    u32 first_read, first_bind, first_sure_bind; // order in PyNames, UINT32_MAX for none
} Var;
typedef Array(Var) Vars;

static Var *var_of(Vars *vars, Str name) {
    for (usize i = 0; i < vars->len; i++)
        if (str_eq(vars->items[i].name, name)) return &vars->items[i];
    Var v = {name, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    array_push(vars, v);
    return &array_last(vars);
}

// A binding made whatever happens: a plain statement of the selection, not one in an if, a
// loop or a try inside it.
static bool sure_bind(const Extract *x, const PyName *m) {
    if (m->bind != PYB_ASSIGN && m->bind != PYB_AUGMENT && m->bind != PYB_IMPORT &&
        m->bind != PYB_DEF && m->bind != PYB_CLASS)
        return false;
    TSNode n = m->node;
    while (!ts_node_is_null(n) && !py_is_statement(n)) n = ts_node_parent(n);
    return !ts_node_is_null(n) && ts_node_eq(ts_node_parent(n), x->container);
}

static bool inside(u32 at, u32 s, u32 e) {
    return at >= s && at < e;
}

typedef struct Flow {
    Strs inputs, outputs, globals;
} Flow;

static bool analyse(Extract *x, Flow *flow, Str *error) {
    Vars vars = {0};
    PyNames *n = &x->n;
    for (usize i = 0; i < n->names.len; i++) {
        const PyName *m = &n->names.items[i];
        if (!inside(m->start, x->s, x->e)) continue;
        if (m->scope == x->scope) {
            Var *v = var_of(&vars, m->name);
            if (m->use == PY_READ) {
                if (v->first_read == UINT32_MAX) v->first_read = (u32)i;
            } else if (m->use == PY_BIND && m->bind != PYB_DELETE) {
                if (v->first_bind == UINT32_MAX) v->first_bind = (u32)i;
                if (v->first_sure_bind == UINT32_MAX && sure_bind(x, m))
                    v->first_sure_bind = (u32)i;
            }
        } else if (m->use == PY_READ && py_scope_within(n, m->scope, x->scope) &&
                   py_resolve(n, m->scope, m->name) == x->scope) {
            Var *v = var_of(&vars, m->name); // read by a lambda, a comprehension... inside
            if (v->first_read == UINT32_MAX) v->first_read = (u32)i;
        }
    }
    bool ok = true;
    for (usize k = 0; k < vars.len && ok; k++) {
        Var *v = &vars.items[k];
        u32 where = py_resolve(n, x->scope, v->name);
        bool local = where == x->scope;
        if (v->first_bind != UINT32_MAX && !local) {
            if (x->scope && where == 0) {
                array_push(&flow->globals, v->name);
            } else {
                ok = fail(error, x->arena, "the selection assigns %.*s, which is nonlocal here",
                          STR_ARG(v->name));
                break;
            }
        }
        if (!local) continue;
        bool outside_bind = false;
        for (usize i = 0; i < n->names.len && !outside_bind; i++) {
            const PyName *m = &n->names.items[i];
            outside_bind = m->use == PY_BIND && m->scope == x->scope && str_eq(m->name, v->name) &&
                           !inside(m->start, x->s, x->e);
        }
        if (v->first_read != UINT32_MAX && outside_bind &&
            (v->first_sure_bind == UINT32_MAX || v->first_read < v->first_sure_bind))
            array_push(&flow->inputs, v->name);
        if (v->first_bind == UINT32_MAX) continue;
        bool used_after = false;
        for (usize i = 0; i < n->names.len && !used_after; i++) {
            const PyName *m = &n->names.items[i];
            if (m->use != PY_READ || !str_eq(m->name, v->name) || inside(m->start, x->s, x->e))
                continue;
            if (!py_scope_within(n, m->scope, x->scope) ||
                py_resolve(n, m->scope, m->name) != x->scope)
                continue;
            bool after = m->start >= x->e;
            bool again =
                !ts_node_is_null(x->loop) && m->start >= py_start(x->loop) && m->start < x->s;
            used_after = after || again || x->scope == 0;
        }
        if (used_after) array_push(&flow->outputs, v->name);
    }
    // In the order they are first met.
    for (usize a = 1; a < flow->inputs.len; a++)
        for (usize b = a; b > 0; b--) {
            Var *p = var_of(&vars, flow->inputs.items[b - 1]),
                *q = var_of(&vars, flow->inputs.items[b]);
            if (p->first_read < q->first_read) break;
            Str tmp = flow->inputs.items[b];
            flow->inputs.items[b] = flow->inputs.items[b - 1];
            flow->inputs.items[b - 1] = tmp;
        }
    array_free(&vars);
    return ok;
}

static void join(ByteBuf *b, const Strs *list, Str first) {
    bool any = false;
    if (first.len) {
        put(b, first);
        any = true;
    }
    for (usize i = 0; i < list->len; i++) {
        if (any) put(b, S(", "));
        put(b, list->items[i]);
        any = true;
    }
}

static bool extract_run(Extract *x, u32 start, u32 end, Str name, Edits *out, Str *error) {
    Str text = x->t.text;
    start = (u32)MIN(start, text.len);
    end = (u32)MIN(MAX(end, start), text.len);
    while (start < end && is_space(text.ptr[start])) start++;
    while (end > start && is_space(text.ptr[end - 1])) end--;
    x->s = start;
    x->e = end;
    if (start >= end)
        return fail(error, x->arena, "select the statements or the expression to extract");
    if (py_has_error(&x->t))
        return fail(error, x->arena, "the file has a syntax error; fix it first");
    py_names(&x->t, &x->n);
    if (x->n.partial) return fail(error, x->arena, "the code is nested too deeply to analyse");
    if (!find_statements(x) && !find_expression(x, error)) return false;
    if (!find_scope(x, error)) return false;
    if (x->expression) {
        if (!check_flow(x, x->expr, 0, error)) return false;
        for (usize i = 0; i < x->n.names.len; i++) {
            const PyName *m = &x->n.names.items[i];
            if (m->bind == PYB_WALRUS && inside(m->start, x->s, x->e))
                return fail(error, x->arena,
                            "the expression assigns %.*s with :=", STR_ARG(m->name));
        }
    } else {
        u32 count = ts_node_named_child_count(x->container);
        for (u32 i = 0; i < count; i++)
            if (!check_flow(x, ts_node_named_child(x->container, i), 0, error)) return false;
    }
    Flow flow = {0};
    bool ok = analyse(x, &flow, error);
    // A method's own first parameter is not passed: the new method has it.
    for (usize i = 0; ok && x->self_name.len && i < flow.inputs.len; i++)
        if (str_eq(flow.inputs.items[i], x->self_name)) {
            array_remove(&flow.inputs, i);
            i--;
        }
    if (ok && name.len) {
        u32 target = x->method ? x->class_scope : x->scope ? x->n.scopes.items[x->scope].parent : 0;
        while (target && x->n.scopes.items[target].kind == PY_COMPREHENSION)
            target = x->n.scopes.items[target].parent;
        if (!py_is_identifier(name))
            ok = fail(error, x->arena, "%.*s is not a name Python allows", STR_ARG(name));
        else if (py_scope_binds(&x->n, target, name))
            ok = fail(error, x->arena, "%.*s is already defined there", STR_ARG(name));
    }
    if (!ok || !name.len) {
        array_free(&flow.inputs);
        array_free(&flow.outputs);
        array_free(&flow.globals);
        return ok;
    }

    Str unit = py_indent_unit(text);
    Str def_indent = py_line_indent(text, py_start(x->top));
    Str body_indent = str_concat(x->arena, def_indent, unit);
    ByteBuf def = {0};
    bool bound = x->method && !x->staticm;
    if (x->staticm || x->classm) {
        put(&def, def_indent);
        put(&def, x->staticm ? S("@staticmethod\n") : S("@classmethod\n"));
    }
    put(&def, def_indent);
    put(&def, x->async ? S("async def ") : S("def "));
    put(&def, name);
    put(&def, S("("));
    join(&def, &flow.inputs, bound ? x->self_name : S(""));
    put(&def, S("):\n"));
    if (flow.globals.len) {
        put(&def, body_indent);
        put(&def, S("global "));
        join(&def, &flow.globals, S(""));
        put(&def, S("\n"));
    }
    if (x->expression) {
        put(&def, body_indent);
        put(&def, S("return "));
        put(&def, str_sub(text, x->s, x->e));
    } else {
        Str from = py_line_indent(text, x->s);
        if (py_line_start(text, x->s) + from.len != x->s) from = str_concat(x->arena, from, unit);
        reindent(&def, &x->t, x->s, x->e, from, body_indent);
        if (flow.outputs.len) {
            put(&def, S("\n"));
            put(&def, body_indent);
            put(&def, S("return "));
            join(&def, &flow.outputs, S(""));
        }
    }
    Str def_text = take(x->arena, &def);

    ByteBuf call = {0};
    if (flow.outputs.len) {
        join(&call, &flow.outputs, S(""));
        put(&call, S(" = "));
    }
    if (x->async) put(&call, S("await "));
    if (bound) {
        put(&call, x->self_name);
        put(&call, S("."));
    } else if (x->staticm) {
        put(&call, x->class_name);
        put(&call, S("."));
    }
    put(&call, name);
    put(&call, S("("));
    join(&call, &flow.inputs, S(""));
    put(&call, S(")"));
    Str call_text = take(x->arena, &call);

    if (x->scope) {
        array_push(out, ((Replacement){x->s, x->e, call_text}));
        u32 at = line_end(text, py_end(x->top));
        Str gap = def_indent.len ? S("\n\n") : S("\n\n\n");
        array_push(out, ((Replacement){at, at, str_concat(x->arena, gap, def_text)}));
    } else {
        u32 at = py_line_start(text, py_start(x->top));
        Str before = str_concat(x->arena, def_text, S("\n\n\n"));
        if (at == x->s)
            array_push(out, ((Replacement){x->s, x->e, str_concat(x->arena, before, call_text)}));
        else {
            array_push(out, ((Replacement){at, at, before}));
            array_push(out, ((Replacement){x->s, x->e, call_text}));
        }
    }
    array_free(&flow.inputs);
    array_free(&flow.outputs);
    array_free(&flow.globals);
    return true;
}

bool py_extract_method(Arena *arena, Str text, u32 start, u32 end, Str name, Replacement **edits,
                       u32 *count, Str *error) {
    *edits = NULL;
    *count = 0;
    *error = (Str){0};
    Extract x = {.arena = arena};
    if (!py_parse(&x.t, text)) return fail(error, arena, "the file is too large");
    Edits out = {0};
    bool ok = extract_run(&x, start, end, str_trim(name), &out, error);
    if (ok && out.len) {
        ok = sort_edits(&out);
        *edits = edits_copy(arena, &out);
        *count = (u32)out.len;
    }
    array_free(&out);
    py_names_free(&x.n);
    py_tree_free(&x.t);
    return ok;
}

// --- modules --------------------------------------------------------------------------

typedef struct Project {
    Arena *arena;
    const PyFileText *files;
    u32 count;
    StrMap paths; // path -> index + 1
} Project;

static bool has_path(const Project *p, Str path) {
    u64 v;
    if (p->paths.cap) return strmap_get(&p->paths, path, &v);
    for (u32 i = 0; i < p->count; i++)
        if (str_eq(p->files[i].path, path)) return true;
    return false;
}

static Str module_of(const Project *p, Str path) {
    Str rel = path;
    if (str_ends_with(rel, S(".py"))) rel = str_sub(rel, 0, rel.len - 3);
    ByteBuf b = {0};
    Str dir = rel;
    usize slash = dir.len;
    while (slash > 0 && dir.ptr[slash - 1] != '/') slash--;
    Str leaf = str_sub(rel, slash, rel.len);
    dir = str_sub(rel, 0, slash ? slash - 1 : 0);
    bool init = str_eq(leaf, S("__init__"));
    // From the file's folder up, as long as each folder is a package.
    Str parts[64];
    u32 n = 0;
    while (dir.len && n < ARRAY_LEN(parts)) {
        Str init_path = str_fmt(p->arena, "%.*s/__init__.py", STR_ARG(dir));
        if (!has_path(p, init_path)) break;
        usize cut = dir.len;
        while (cut > 0 && dir.ptr[cut - 1] != '/') cut--;
        parts[n++] = str_sub(dir, cut, dir.len);
        dir = str_sub(dir, 0, cut ? cut - 1 : 0);
    }
    for (u32 i = n; i-- > 0;) {
        put(&b, parts[i]);
        if (i || !init) put(&b, S("."));
    }
    if (!init) put(&b, leaf);
    if (!b.len) put(&b, leaf); // an __init__.py outside any package
    return take(p->arena, &b);
}

Str py_module_name(Arena *arena, const PyFileText *files, u32 count, Str path) {
    Project p = {arena, files, count, {0}};
    return module_of(&p, path);
}

static bool is_init(Str path) {
    return str_eq(path, S("__init__.py")) || str_ends_with(path, S("/__init__.py"));
}

// The module a `from X import` of a file names, made absolute; empty when its dots go above
// the top package.
static Str imported_module(const Project *p, Str file_path, const PyTree *t, TSNode module) {
    Str text = py_text(t, module);
    ByteBuf b = {0};
    for (usize i = 0; i < text.len; i++)
        if (!is_space(text.ptr[i]) && text.ptr[i] != '\\') array_push(&b, (u8)text.ptr[i]);
    Str clean = take(p->arena, &b);
    if (!py_is(module, "relative_import")) return clean;
    usize dots = 0;
    while (dots < clean.len && clean.ptr[dots] == '.') dots++;
    Str rest = str_sub(clean, dots, clean.len);
    Str base = module_of(p, file_path);
    if (!is_init(file_path)) dots++; // a module's package is its parent
    for (usize i = 1; i < dots; i++) {
        usize cut = base.len;
        while (cut > 0 && base.ptr[cut - 1] != '.') cut--;
        if (!cut) {
            if (i + 1 < dots || !base.len) return (Str){0};
            base = (Str){0};
            break;
        }
        base = str_sub(base, 0, cut - 1);
    }
    if (!base.len) return rest;
    return rest.len ? str_fmt(p->arena, "%.*s.%.*s", STR_ARG(base), STR_ARG(rest)) : base;
}

static Str where(const Project *p, u32 file, u32 offset) {
    return str_fmt(p->arena, "%.*s:%u", STR_ARG(p->files[file].path),
                   line_number(p->files[file].text, offset));
}

// Where new imports go: after the docstring and the imports a module starts with.
static u32 import_point(const PyTree *t) {
    u32 at = 0, count = ts_node_named_child_count(t->root);
    bool doc_possible = true;
    for (u32 i = 0; i < count; i++) {
        TSNode c = ts_node_named_child(t->root, i);
        if (py_is(c, "comment")) continue;
        bool doc = doc_possible && py_is(c, "string");
        doc_possible = false;
        if (!doc && !py_is(c, "import_statement") && !py_is(c, "import_from_statement") &&
            !py_is(c, "future_import_statement"))
            break;
        at = line_end(t->text, py_end(c));
        at = at < t->text.len ? at + 1 : at;
    }
    return at;
}

static Str import_lines(Arena *arena, const Strs *lines) {
    ByteBuf b = {0};
    for (usize i = 0; i < lines->len; i++) {
        put(&b, lines->items[i]);
        put(&b, S("\n"));
    }
    return take(arena, &b);
}

static void project_init(Project *p, Arena *arena, const PyFileText *files, u32 count) {
    *p = (Project){arena, files, count, {0}};
    for (u32 i = 0; i < count; i++) strmap_put(&p->paths, files[i].path, i + 1);
}

typedef struct FileEdits {
    Edits edits;
} FileEdits;

static bool finish(const Project *p, FileEdits *per, Str created_path, Str created_text,
                   Strs *problems, PyChanges *out, Str *error) {
    u32 files = created_path.len ? 1 : 0; // mutate: ignore (a capacity: one more is harmless)
    for (u32 i = 0; i < p->count; i++) files += per[i].edits.len > 0;
    out->files = arena_alloc_n(p->arena, PyFileChange, MAX(files, 1));
    out->count = 0;
    for (u32 i = 0; i < p->count; i++) {
        if (!per[i].edits.len) continue;
        if (!sort_edits(&per[i].edits))
            return fail(error, p->arena, "the changes to %.*s overlap; nothing was changed",
                        STR_ARG(p->files[i].path));
        out->files[out->count++] = (PyFileChange){
            i, p->files[i].path, edits_copy(p->arena, &per[i].edits), (u32)per[i].edits.len};
    }
    if (created_path.len) {
        Replacement *r = arena_alloc(p->arena, Replacement);
        *r = (Replacement){0, 0, created_text};
        out->files[out->count++] = (PyFileChange){UINT32_MAX, created_path, r, 1};
    }
    out->problems = arena_alloc_n(p->arena, Str, MAX(problems->len, 1));
    if (problems->len) memcpy(out->problems, problems->items, problems->len * sizeof(Str));
    out->problem_count = (u32)problems->len;
    return true;
}

// --- Change Signature -----------------------------------------------------------------

static TSNode function_at(const PyTree *t, u32 offset) {
    for (TSNode n = ts_node_descendant_for_byte_range(t->root, offset, offset); !ts_node_is_null(n);
         n = ts_node_parent(n))
        if (py_is(n, "function_definition")) return n;
    return (TSNode){0};
}

static bool read_param(Arena *arena, const PyTree *t, TSNode p, PyParam *out, Str *error) {
    *out = (PyParam){0};
    if (py_is(p, "identifier")) {
        out->name = py_text(t, p);
    } else if (py_is(p, "typed_parameter")) {
        TSNode id = ts_node_named_child(p, 0);
        out->annotation = py_text(t, py_field(p, "type"));
        if (py_is(id, "list_splat_pattern") || py_is(id, "dictionary_splat_pattern")) {
            out->kind = py_is(id, "list_splat_pattern") ? PY_PARAM_ARGS : PY_PARAM_KWARGS;
            id = ts_node_named_child(id, 0);
        }
        out->name = py_text(t, id);
    } else if (py_is(p, "default_parameter") || py_is(p, "typed_default_parameter")) {
        out->name = py_text(t, py_field(p, "name"));
        out->default_value = py_text(t, py_field(p, "value"));
        TSNode type = py_field(p, "type");
        if (!ts_node_is_null(type)) out->annotation = py_text(t, type);
    } else if (py_is(p, "list_splat_pattern") || py_is(p, "dictionary_splat_pattern")) {
        out->kind = py_is(p, "list_splat_pattern") ? PY_PARAM_ARGS : PY_PARAM_KWARGS;
        out->name = py_text(t, ts_node_named_child(p, 0));
    } else if (py_is(p, "comment")) {
        return false;
    } else {
        return fail(error, arena,
                    "Change Signature does not handle parameters after a lone * or before a /");
    }
    out->name = str_dup(arena, out->name);
    out->annotation = str_dup(arena, out->annotation);
    // Copies, so that the signature outlives the text; no test frees the text first.
    out->default_value = str_dup(arena, out->default_value); // mutate: ignore (see above)
    return true;
}

typedef struct SigInfo {
    TSNode fn, top, params;
    PySignature sig;
    TSNode cls;
} SigInfo;

static bool signature_of(Arena *arena, const PyTree *t, u32 offset, SigInfo *si, Str *error) {
    *si = (SigInfo){0};
    si->fn = function_at(t, offset);
    if (ts_node_is_null(si->fn)) return fail(error, arena, "put the cursor in a function");
    si->top =
        py_is(ts_node_parent(si->fn), "decorated_definition") ? ts_node_parent(si->fn) : si->fn;
    si->params = py_field(si->fn, "parameters");
    PySignature *sig = &si->sig;
    sig->name = str_dup(arena, py_text(t, py_field(si->fn, "name")));
    TSNode block = ts_node_parent(si->top), cls = ts_node_parent(block);
    bool method = py_is(block, "block") && py_is(cls, "class_definition");
    if (method) {
        si->cls = cls;
        sig->class_name = str_dup(arena, py_text(t, py_field(cls, "name")));
        sig->staticmethod = decorated_with(si->top, t, S("staticmethod"));
        sig->classmethod = decorated_with(si->top, t, S("classmethod"));
    }
    u32 count = ts_node_named_child_count(si->params);
    sig->params = arena_alloc_n(arena, PyParam, MAX(count, 1));
    for (u32 i = 0; i < count; i++) {
        PyParam p;
        Str why = {0};
        if (!read_param(arena, t, ts_node_named_child(si->params, i), &p, &why)) {
            if (why.len) {
                *error = why;
                return false;
            }
            continue;
        }
        if (method && !sig->staticmethod && !sig->self_name.len && !sig->count &&
            p.kind == PY_PARAM_PLAIN) {
            sig->self_name = p.name;
            continue;
        }
        sig->params[sig->count++] = p;
    }
    return true;
}

bool py_signature_at(Arena *arena, Str text, u32 offset, PySignature *out, Str *error) {
    *out = (PySignature){0};
    *error = (Str){0};
    PyTree t;
    if (!py_parse(&t, text)) return fail(error, arena, "the file is too large");
    SigInfo si;
    bool ok = signature_of(arena, &t, offset, &si, error);
    if (ok) *out = si.sig;
    py_tree_free(&t);
    return ok;
}

static Str param_text(Arena *arena, const PyNewParam *p, PyParamKind kind) {
    Str stars = kind == PY_PARAM_ARGS ? S("*") : kind == PY_PARAM_KWARGS ? S("**") : S("");
    Str ann = p->annotation.len ? str_fmt(arena, ": %.*s", STR_ARG(p->annotation)) : S("");
    Str def = !p->default_value.len ? S("")
              : p->annotation.len   ? str_fmt(arena, " = %.*s", STR_ARG(p->default_value))
                                    : str_fmt(arena, "=%.*s", STR_ARG(p->default_value));
    return str_fmt(arena, "%.*s%.*s%.*s%.*s", STR_ARG(stars), STR_ARG(p->name), STR_ARG(ann),
                   STR_ARG(def));
}

static bool check_params(Arena *arena, const PySignature *sig, const PyNewParam *np, u32 n,
                         Str *error) {
    bool defaults = false, star = false;
    for (u32 i = 0; i < n; i++) {
        const PyNewParam *p = &np[i];
        if (!py_is_identifier(p->name))
            return fail(error, arena, "'%.*s' is not a name Python allows", STR_ARG(p->name));
        for (u32 k = 0; k < i; k++)
            if (str_eq(np[k].name, p->name))
                return fail(error, arena, "two parameters are named %.*s", STR_ARG(p->name));
        if (sig->self_name.len && str_eq(p->name, sig->self_name))
            return fail(error, arena, "%.*s is the method's first parameter", STR_ARG(p->name));
        if (p->from >= (i32)sig->count)
            return fail(error, arena, "a parameter comes from one the function does not have");
        for (u32 k = 0; k < i && p->from >= 0; k++)
            if (np[k].from == p->from) return fail(error, arena, "a parameter is listed twice");
        PyParamKind kind = p->from >= 0 ? sig->params[p->from].kind : PY_PARAM_PLAIN;
        if (p->from < 0 && !p->default_value.len && !p->call_value.len)
            return fail(error, arena,
                        "the new parameter %.*s needs a default value or a value for the calls",
                        STR_ARG(p->name));
        if (kind != PY_PARAM_PLAIN) {
            if (p->default_value.len)
                return fail(error, arena, "*%.*s cannot have a default", STR_ARG(p->name));
            star = true;
            if (kind == PY_PARAM_KWARGS && i + 1 != n)
                return fail(error, arena, "**%.*s must stay last", STR_ARG(p->name));
            continue;
        }
        if (star)
            return fail(error, arena,
                        "%.*s would come after *args or **kwargs: keep those at the end",
                        STR_ARG(p->name));
        if (p->default_value.len)
            defaults = true;
        else if (defaults)
            return fail(error, arena,
                        "%.*s has no default but comes after one that has: give it one or move it",
                        STR_ARG(p->name));
    }
    return true;
}

typedef struct Target {
    Str module, name, class_name, self_name;
    bool method, staticm, classm;
    u32 file;
    const PySignature *sig;
    const PyNewParam *np;
    u32 np_count;
} Target;

// The text of [start, end) with the edits of the pool inside it made, and those taken out.
static Str compose(Arena *arena, Str text, u32 start, u32 end, Edits *pool) {
    ByteBuf b = {0};
    u32 at = start;
    bool again = true;
    while (again) {
        again = false;
        usize best = pool->len;
        for (usize i = 0; i < pool->len; i++) {
            Replacement r = pool->items[i];
            if (r.start >= at && r.end <= end && r.start < end + (r.start == r.end) &&
                (best == pool->len || r.start < pool->items[best].start))
                best = i;
        }
        if (best < pool->len) {
            Replacement r = pool->items[best];
            put(&b, str_sub(text, at, r.start));
            put(&b, r.text);
            at = r.end;
            array_remove(pool, best);
            again = true;
        }
    }
    put(&b, str_sub(text, at, end));
    return take(arena, &b);
}

typedef struct Arg {
    TSNode node;
    Str keyword; // empty for a positional argument
    TSNode value;
} Arg;

// The call's arguments, mapped onto the new parameters. False with the reason when the call
// cannot be updated.
static bool rewrite_call(const Project *p, const Target *tg, const PyTree *t, TSNode args,
                         bool unbound, Edits *pool, Str *new_text, Str *why) {
    Arena *arena = p->arena;
    Arg list[256];
    u32 n = 0;
    if (py_is(args, "generator_expression")) {
        list[n++] = (Arg){args, {0}, args};
    } else {
        u32 count = ts_node_named_child_count(args);
        for (u32 i = 0; i < count; i++) {
            TSNode c = ts_node_named_child(args, i);
            if (py_is(c, "comment")) continue;
            if (py_is(c, "list_splat") || py_is(c, "dictionary_splat") ||
                py_is(c, "parenthesized_list_splat")) {
                *why = S("it passes *args or **kwargs");
                return false;
            }
            if (n == ARRAY_LEN(list)) {
                *why = S("it has too many arguments");
                return false;
            }
            if (py_is(c, "keyword_argument"))
                list[n++] = (Arg){c, py_text(t, py_field(c, "name")), py_field(c, "value")};
            else
                list[n++] = (Arg){c, {0}, c};
        }
    }
    const PySignature *sig = tg->sig;
    // The value each old parameter gets, and whether it came by position.
    i32 given[256];
    bool positional[256];
    for (u32 i = 0; i < ARRAY_LEN(given); i++) given[i] = -1, positional[i] = false;
    Array(u32) extra_keywords = {0};
    u32 pos = 0, first = 0;
    bool has_kwargs = false;
    u32 plain = 0;
    for (u32 i = 0; i < sig->count; i++) {
        if (sig->params[i].kind == PY_PARAM_PLAIN) plain++;
        if (sig->params[i].kind == PY_PARAM_KWARGS) has_kwargs = true;
    }
    if (unbound) {
        if (!n || list[0].keyword.len) {
            *why = S("the instance it is called on is not the first argument");
            return false;
        }
        first = 1;
    }
    bool ok = true;
    for (u32 i = first; i < n && ok; i++) {
        if (!list[i].keyword.len) {
            if (pos >= plain) {
                *why = S("it passes more positional arguments than the parameters take");
                ok = false;
            } else {
                given[pos] = (i32)i;
                positional[pos++] = true;
            }
            continue;
        }
        bool found = false;
        for (u32 k = 0; k < sig->count && k < ARRAY_LEN(given); k++)
            if (sig->params[k].kind == PY_PARAM_PLAIN &&
                str_eq(sig->params[k].name, list[i].keyword)) {
                given[k] = (i32)i;
                found = true;
            }
        if (!found && has_kwargs)
            array_push(&extra_keywords, i);
        else if (!found) {
            *why = str_fmt(arena, "it passes %.*s, which the function does not take",
                           STR_ARG(list[i].keyword));
            ok = false;
        }
    }
    if (!ok) {
        array_free(&extra_keywords);
        return false;
    }
    Strs out = {0};
    if (unbound)
        array_push(&out,
                   compose(arena, t->text, py_start(list[0].value), py_end(list[0].value), pool));
    bool keywords = false;
    for (u32 i = 0; i < tg->np_count; i++) {
        const PyNewParam *np = &tg->np[i];
        PyParamKind kind = np->from >= 0 ? sig->params[np->from].kind : PY_PARAM_PLAIN;
        if (kind != PY_PARAM_PLAIN) continue;
        Str value = {0};
        bool by_position = false;
        if (np->from >= 0 && given[np->from] >= 0) {
            Arg a = list[given[np->from]];
            value = compose(arena, t->text, py_start(a.value), py_end(a.value), pool);
            by_position = positional[np->from];
        } else if (np->from < 0 && np->call_value.len) {
            value = np->call_value;
            by_position = true;
        }
        if (!value.len) {
            keywords = true; // left to its default: what follows must say its name
            continue;
        }
        if (!by_position) keywords = true;
        array_push(&out, keywords ? str_fmt(arena, "%.*s=%.*s", STR_ARG(np->name), STR_ARG(value))
                                  : value);
    }
    for (usize i = 0; i < extra_keywords.len; i++) {
        Arg a = list[extra_keywords.items[i]];
        array_push(&out, compose(arena, t->text, py_start(a.node), py_end(a.node), pool));
    }
    ByteBuf b = {0};
    put(&b, S("("));
    join(&b, &out, S(""));
    put(&b, S(")"));
    *new_text = take(arena, &b);
    array_free(&out);
    array_free(&extra_keywords);
    return true;
}

// What a name of a file stands for, as far as the target is concerned.
typedef enum Alias { ALIAS_FUNCTION, ALIAS_CLASS, ALIAS_MODULE } AliasKind;
typedef struct AliasEntry {
    Str name; // a name, or a dotted path for `import pkg.mod`
    AliasKind kind;
} AliasEntry;
typedef Array(AliasEntry) Aliases;

static void collect_aliases(const Project *p, u32 file, const PyTree *t, Str module, Str name,
                            Aliases *out) {
    u32 count = ts_node_named_child_count(t->root);
    for (u32 i = 0; i < count; i++) {
        TSNode st = ts_node_named_child(t->root, i);
        bool from = py_is(st, "import_from_statement");
        if (!from && !py_is(st, "import_statement")) continue;
        TSNode mod = py_field(st, "module_name");
        Str base = from ? imported_module(p, p->files[file].path, t, mod) : S("");
        u32 k = ts_node_named_child_count(st);
        for (u32 j = 0; j < k; j++) {
            TSNode c = ts_node_named_child(st, j);
            if (from && ts_node_eq(c, mod)) continue;
            TSNode dotted = py_is(c, "aliased_import") ? py_field(c, "name") : c;
            TSNode alias = py_is(c, "aliased_import") ? py_field(c, "alias") : c;
            if (!py_is(dotted, "dotted_name")) continue;
            Str what = py_text(t, dotted);
            Str local = py_text(t, alias);
            if (from) {
                Str full = str_fmt(p->arena, "%.*s.%.*s", STR_ARG(base), STR_ARG(what));
                if (str_eq(base, module) && str_eq(what, name))
                    array_push(out, ((AliasEntry){local, ALIAS_FUNCTION}));
                else if (str_eq(full, module))
                    array_push(out, ((AliasEntry){local, ALIAS_MODULE}));
            } else if (str_eq(what, module)) {
                array_push(out, ((AliasEntry){local, ALIAS_MODULE}));
            }
        }
    }
}

static bool alias_is(const Aliases *a, Str text, AliasKind kind) {
    for (usize i = 0; i < a->len; i++)
        if (a->items[i].kind == kind && str_eq(a->items[i].name, text)) return true;
    return false;
}

static Str enclosing_class(const PyTree *t, TSNode n) {
    for (TSNode p = ts_node_parent(n); !ts_node_is_null(p); p = ts_node_parent(p))
        if (py_is(p, "class_definition")) return py_text(t, py_field(p, "name"));
    return (Str){0};
}

typedef struct CallSite {
    TSNode call;
    bool unbound;
} CallSite;

static void find_calls(TSNode n, Nodes *calls, u32 depth) {
    if (depth > 400) return;
    if (py_is(n, "call")) array_push(calls, n);
    u32 count = ts_node_named_child_count(n);
    for (u32 i = 0; i < count; i++) find_calls(ts_node_named_child(n, i), calls, depth + 1);
}

static int call_cmp(const void *a, const void *b) {
    u32 x = py_start(((const CallSite *)a)->call), y = py_start(((const CallSite *)b)->call);
    return (x < y) - (x > y); // later first: inner calls before the calls around them
}

static void update_calls(const Project *p, const Target *tg, u32 file, Edits *pool,
                         Strs *problems) {
    Str text = p->files[file].text;
    if (str_find(text, tg->name) >= text.len) return;
    PyTree t;
    if (!py_parse(&t, text)) return;
    PyNames names;
    py_names(&t, &names);
    Aliases aliases = {0};
    if (file == tg->file) {
        array_push(&aliases, ((AliasEntry){tg->method ? tg->class_name : tg->name,
                                           tg->method ? ALIAS_CLASS : ALIAS_FUNCTION}));
    }
    collect_aliases(p, file, &t, tg->module, tg->method ? tg->class_name : tg->name, &aliases);
    if (tg->method)
        for (usize i = 0; i < aliases.len; i++)
            if (aliases.items[i].kind == ALIAS_FUNCTION) aliases.items[i].kind = ALIAS_CLASS;
    Nodes calls = {0};
    find_calls(t.root, &calls, 0);
    Array(CallSite) sites = {0};
    for (usize i = 0; i < calls.len; i++) {
        TSNode call = calls.items[i], fn = py_field(call, "function");
        bool module_level_name = false;
        if (py_is(fn, "identifier")) {
            Str id = py_text(&t, fn);
            u32 scope = py_scope_at(&names, py_start(fn));
            module_level_name = py_resolve(&names, scope, id) == 0;
            if (!tg->method && module_level_name && alias_is(&aliases, id, ALIAS_FUNCTION))
                array_push(&sites, ((CallSite){call, false}));
            continue;
        }
        if (!py_is(fn, "attribute") || !str_eq(py_text(&t, py_field(fn, "attribute")), tg->name))
            continue;
        TSNode obj = py_field(fn, "object");
        Str ot = py_text(&t, obj);
        if (!tg->method) {
            if (alias_is(&aliases, ot, ALIAS_MODULE)) array_push(&sites, ((CallSite){call, false}));
            continue;
        }
        // obj.method(...): through the class, through self in the class, or unknown.
        Str cls_text = ot;
        bool via_module = false;
        usize dot = ot.len;
        while (dot > 0 && ot.ptr[dot - 1] != '.') dot--;
        if (dot && alias_is(&aliases, str_sub(ot, 0, dot - 1), ALIAS_MODULE) &&
            str_eq(str_sub(ot, dot, ot.len), tg->class_name)) {
            via_module = true;
            cls_text = tg->class_name;
        }
        bool via_class = via_module || alias_is(&aliases, cls_text, ALIAS_CLASS);
        bool via_self =
            file == tg->file && py_is(obj, "identifier") &&
            (str_eq(ot, S("self")) || str_eq(ot, S("cls")) || str_eq(ot, tg->self_name)) &&
            str_eq(enclosing_class(&t, call), tg->class_name);
        if (via_class)
            array_push(&sites, ((CallSite){call, !tg->staticm && !tg->classm}));
        else if (via_self)
            array_push(&sites, ((CallSite){call, false}));
        else
            array_push(problems,
                       str_fmt(p->arena, "%.*s: %.*s.%.*s(...) may call this method; not changed",
                               STR_ARG(where(p, file, py_start(call))), STR_ARG(ot),
                               STR_ARG(tg->name)));
    }
    if (sites.len > 1) qsort(sites.items, sites.len, sizeof *sites.items, call_cmp);
    for (usize i = 0; i < sites.len; i++) {
        TSNode args = py_field(sites.items[i].call, "arguments");
        Str new_text, why = {0};
        if (rewrite_call(p, tg, &t, args, sites.items[i].unbound, pool, &new_text, &why))
            array_push(pool, ((Replacement){py_start(args), py_end(args), new_text}));
        else
            array_push(problems, str_fmt(p->arena, "%.*s: this call is not changed: %.*s",
                                         STR_ARG(where(p, file, py_start(sites.items[i].call))),
                                         STR_ARG(why)));
    }
    array_free(&sites);
    array_free(&calls);
    array_free(&aliases);
    py_names_free(&names);
    py_tree_free(&t);
}

bool py_change_signature(Arena *arena, const PyFileText *files, u32 count, u32 file, u32 offset,
                         const PyNewParam *params, u32 param_count, PyChanges *out, Str *error) {
    *out = (PyChanges){0};
    *error = (Str){0};
    if (file >= count) return fail(error, arena, "no such file");
    Project p;
    project_init(&p, arena, files, count);
    PyTree t;
    bool ok = py_parse(&t, files[file].text);
    if (!ok) {
        strmap_free(&p.paths);
        return fail(error, arena, "the file is too large");
    }
    SigInfo si;
    PyNames names = {0};
    FileEdits *per = calloc(count, sizeof *per);
    Strs problems = {0};
    ASSERT(per);
    ok = !py_has_error(&t) || fail(error, arena, "the file has a syntax error; fix it first");
    ok = ok && signature_of(arena, &t, offset, &si, error) &&
         check_params(arena, &si.sig, params, param_count, error);
    u32 scope = 0; // mutate: ignore (always set below: the function has a scope)
    if (ok) {
        py_names(&t, &names);
        for (usize i = 0; i < names.scopes.len; i++)
            if (ts_node_eq(names.scopes.items[i].node, si.fn)) scope = (u32)i;
    }
    // A parameter taken away that the body still reads.
    for (u32 i = 0; ok && i < si.sig.count; i++) {
        bool kept = false;
        for (u32 k = 0; k < param_count; k++) kept |= params[k].from == (i32)i;
        if (kept) continue;
        Str old = si.sig.params[i].name;
        for (usize k = 0; k < names.names.len && ok; k++) {
            const PyName *m = &names.names.items[k];
            if (m->use == PY_READ && str_eq(m->name, old) &&
                py_scope_within(&names, m->scope, scope) &&
                py_resolve(&names, m->scope, old) == scope)
                ok = fail(error, arena, "%.*s is still used in the body of %.*s", STR_ARG(old),
                          STR_ARG(si.sig.name));
        }
    }
    // Renamed parameters: every use in the body, unless the new name is taken there.
    Edits *pool = ok ? &per[file].edits : NULL;
    for (u32 i = 0; ok && i < param_count; i++) {
        if (params[i].from < 0) continue;
        Str old = si.sig.params[params[i].from].name, to = params[i].name;
        if (str_eq(old, to)) continue;
        bool taken = py_scope_binds(&names, scope, to);
        for (u32 k = 0; k < si.sig.count; k++) taken &= !str_eq(si.sig.params[k].name, to);
        if (taken || py_resolve(&names, scope, to) != UINT32_MAX) {
            bool param = false;
            for (u32 k = 0; k < si.sig.count; k++) param |= str_eq(si.sig.params[k].name, to);
            if (!param) {
                ok = fail(error, arena, "%.*s is already a name in %.*s", STR_ARG(to),
                          STR_ARG(si.sig.name));
                break;
            }
        }
        for (usize k = 0; k < names.names.len; k++) {
            const PyName *m = &names.names.items[k];
            if (!str_eq(m->name, old) || !py_scope_within(&names, m->scope, scope)) continue;
            bool mine =
                m->use == PY_READ ? py_resolve(&names, m->scope, old) == scope : m->scope == scope;
            bool in_params = m->start >= py_start(si.params) && m->end <= py_end(si.params);
            bool again = false;
            for (usize e = 0; e < pool->len; e++) again |= pool->items[e].start == m->start;
            if (mine && !in_params && !again)
                array_push(pool, ((Replacement){m->start, m->end, to}));
        }
    }
    if (ok) {
        Strs list = {0};
        for (u32 i = 0; i < param_count; i++) {
            PyParamKind kind =
                params[i].from >= 0 ? si.sig.params[params[i].from].kind : PY_PARAM_PLAIN;
            array_push(&list, param_text(arena, &params[i], kind));
        }
        ByteBuf b = {0};
        put(&b, S("("));
        join(&b, &list, si.sig.self_name);
        put(&b, S(")"));
        array_push(pool, ((Replacement){py_start(si.params), py_end(si.params), take(arena, &b)}));
        array_free(&list);
        Target tg = {module_of(&p, files[file].path),
                     si.sig.name,
                     si.sig.class_name,
                     si.sig.self_name,
                     si.sig.class_name.len > 0,
                     si.sig.staticmethod,
                     si.sig.classmethod,
                     file,
                     &si.sig,
                     params,
                     param_count};
        for (u32 f = 0; f < count; f++) update_calls(&p, &tg, f, &per[f].edits, &problems);
        ok = finish(&p, per, S(""), S(""), &problems, out, error);
    }
    for (u32 i = 0; i < count; i++) array_free(&per[i].edits);
    free(per);
    array_free(&problems);
    py_names_free(&names);
    py_tree_free(&t);
    strmap_free(&p.paths);
    return ok;
}

// --- Move -------------------------------------------------------------------------------

static TSNode movable(const PyTree *t, u32 offset) {
    u32 count = ts_node_named_child_count(t->root);
    for (u32 i = 0; i < count; i++) {
        TSNode c = ts_node_named_child(t->root, i);
        if (offset < py_start(c) || offset > py_end(c)) continue;
        TSNode def = py_is(c, "decorated_definition") ? py_field(c, "definition") : c;
        if (py_is(def, "function_definition") || py_is(def, "class_definition")) return c;
    }
    return (TSNode){0};
}

static Str movable_name(const PyTree *t, TSNode top) {
    TSNode def = py_is(top, "decorated_definition") ? py_field(top, "definition") : top;
    return py_text(t, py_field(def, "name"));
}

bool py_movable_at(Arena *arena, Str text, u32 offset, Str *name, Str *error) {
    *name = (Str){0};
    *error = (Str){0};
    PyTree t;
    if (!py_parse(&t, text)) return fail(error, arena, "the file is too large");
    TSNode top = movable(&t, offset);
    bool ok = !ts_node_is_null(top) ||
              fail(error, arena, "put the cursor in a function or class at the top of a module");
    if (ok) *name = str_dup(arena, movable_name(&t, top));
    py_tree_free(&t);
    return ok;
}

// The names a module binds at its top, as far as `from X import name` asks.
static bool module_binds(const PyTree *t, Str name) {
    PyNames n;
    py_names(t, &n);
    bool yes = py_scope_binds(&n, 0, name);
    py_names_free(&n);
    return yes;
}

// The import, written again from another module, that binds `name` in the source.
static Str import_again(const Project *p, Str src_path, const PyTree *t, TSNode id) {
    TSNode part = ts_node_parent(id);
    if (py_is(part, "dotted_name") && py_is(ts_node_parent(part), "aliased_import"))
        part = ts_node_parent(part);
    TSNode st = ts_node_parent(part);
    if (py_is(st, "import_statement"))
        return str_fmt(p->arena, "import %.*s", STR_ARG(py_text(t, part)));
    if (!py_is(st, "import_from_statement")) return (Str){0};
    Str module = imported_module(p, src_path, t, py_field(st, "module_name"));
    if (!module.len) return (Str){0};
    return str_fmt(p->arena, "from %.*s import %.*s", STR_ARG(module), STR_ARG(py_text(t, part)));
}

// Takes `part` out of the import statement `st`, and puts `again` (another import, or nothing)
// in its place: instead of the statement when it was its only name, on a line after it if not.
static void remove_import_part(Arena *arena, const PyTree *t, TSNode st, TSNode part, Edits *e,
                               Str again) {
    TSNode module = py_field(st, "module_name");
    TSNode list[256];
    u32 n = 0, me = 0, count = ts_node_named_child_count(st);
    for (u32 k = 0; k < count && n < ARRAY_LEN(list); k++) {
        TSNode c = ts_node_named_child(st, k);
        if (ts_node_eq(c, module) || py_is(c, "comment")) continue;
        if (ts_node_eq(c, part)) me = n;
        list[n++] = c;
    }
    Str indent = py_line_indent(t->text, py_start(st));
    if (n <= 1) {
        u32 a = py_line_start(t->text, py_start(st)), z = line_end(t->text, py_end(st));
        bool alone =
            a + indent.len == py_start(st) && !str_trim(str_sub(t->text, py_end(st), z)).len;
        if (again.len)
            array_push(e, ((Replacement){py_start(st), py_end(st), again}));
        else if (alone)
            array_push(e, ((Replacement){a, z < t->text.len ? z + 1 : z, S("")}));
        else
            array_push(e, ((Replacement){py_start(st), py_end(st), S("pass")}));
        return;
    }
    Replacement r = me + 1 < n ? (Replacement){py_start(list[me]), py_start(list[me + 1]), S("")}
                               : (Replacement){py_end(list[me - 1]), py_end(list[me]), S("")};
    array_push(e, r);
    if (again.len) {
        u32 z = line_end(t->text, py_end(st));
        array_push(e, ((Replacement){
                          z, z, str_fmt(arena, "\n%.*s%.*s", STR_ARG(indent), STR_ARG(again))}));
    }
}

static bool attr_chain_is(const PyTree *t, TSNode obj, Str dotted) {
    return str_eq(py_text(t, obj), dotted);
}

static void find_attributes(TSNode n, Nodes *out, u32 depth) {
    if (depth > 400) return;
    if (py_is(n, "attribute")) array_push(out, n);
    u32 count = ts_node_named_child_count(n);
    for (u32 i = 0; i < count; i++) find_attributes(ts_node_named_child(n, i), out, depth + 1);
}

typedef struct Move {
    Project p;
    u32 src, dest; // dest: UINT32_MAX for a new file
    Str dest_path, src_module, dest_module, name;
    FileEdits *per;
    Strs problems;
} Move;

// Imports of the moved name, and uses through the source module, in another file.
static void move_imports(Move *mv, u32 file) {
    const Project *p = &mv->p;
    Str text = p->files[file].text;
    if (str_find(text, mv->name) >= text.len) return;
    PyTree t;
    if (!py_parse(&t, text)) return;
    Edits *e = &mv->per[file].edits;
    bool is_dest = file == mv->dest;
    bool need_module_import = false;
    Strs module_aliases = {0};
    u32 count = ts_node_named_child_count(t.root);
    for (u32 i = 0; i < count; i++) {
        TSNode st = ts_node_named_child(t.root, i);
        bool from = py_is(st, "import_from_statement");
        if (!from && !py_is(st, "import_statement")) continue;
        TSNode mod = py_field(st, "module_name");
        Str base = from ? imported_module(p, p->files[file].path, &t, mod) : S("");
        u32 k = ts_node_named_child_count(st);
        for (u32 j = 0; j < k; j++) {
            TSNode c = ts_node_named_child(st, j);
            if (from && ts_node_eq(c, mod)) continue;
            if (py_is(c, "wildcard_import") && str_eq(base, mv->src_module)) {
                array_push(
                    &mv->problems,
                    str_fmt(p->arena,
                            "%.*s: imports * from %.*s; import %.*s from %.*s there if it uses it",
                            STR_ARG(where(p, file, py_start(st))), STR_ARG(mv->src_module),
                            STR_ARG(mv->name), STR_ARG(mv->dest_module)));
                continue;
            }
            TSNode dotted = py_is(c, "aliased_import") ? py_field(c, "name") : c;
            TSNode alias = py_is(c, "aliased_import") ? py_field(c, "alias") : c;
            if (!py_is(dotted, "dotted_name")) continue;
            Str what = py_text(&t, dotted), local = py_text(&t, alias);
            Str full = from ? str_fmt(p->arena, "%.*s.%.*s", STR_ARG(base), STR_ARG(what)) : what;
            if (from && str_eq(base, mv->src_module) && str_eq(what, mv->name)) {
                if (is_dest && !str_eq(local, mv->name)) {
                    array_push(&mv->problems,
                               str_fmt(p->arena, "%.*s: imports %.*s as %.*s; that name is gone",
                                       STR_ARG(where(p, file, py_start(st))), STR_ARG(mv->name),
                                       STR_ARG(local)));
                }
                Str again = is_dest ? S("")
                                    : str_fmt(p->arena, "from %.*s import %.*s",
                                              STR_ARG(mv->dest_module), STR_ARG(py_text(&t, c)));
                remove_import_part(p->arena, &t, st, c, e, again);
            } else if (str_eq(full, mv->src_module)) {
                array_push(&module_aliases, local); // `import pkg.src`, `from pkg import src`
            }
        }
    }
    // pkg.src.name, src.name: through the destination now.
    Nodes attrs = {0};
    find_attributes(t.root, &attrs, 0);
    for (usize i = 0; i < attrs.len; i++) {
        TSNode a = attrs.items[i];
        if (!str_eq(py_text(&t, py_field(a, "attribute")), mv->name)) continue;
        for (usize k = 0; k < module_aliases.len; k++) {
            if (!attr_chain_is(&t, py_field(a, "object"), module_aliases.items[k])) continue;
            Str to = is_dest ? mv->name
                             : str_fmt(p->arena, "%.*s.%.*s", STR_ARG(mv->dest_module),
                                       STR_ARG(mv->name));
            array_push(e, ((Replacement){py_start(a), py_end(a), to}));
            need_module_import |= !is_dest;
            break;
        }
    }
    if (need_module_import) {
        Str line = str_fmt(p->arena, "import %.*s", STR_ARG(mv->dest_module));
        if (str_find(text, line) >= text.len) {
            u32 at = import_point(&t);
            array_push(e, ((Replacement){at, at, str_concat(p->arena, line, S("\n"))}));
        }
    }
    array_free(&attrs);
    array_free(&module_aliases);
    py_tree_free(&t);
}

static bool move_run(Move *mv, u32 offset, PyChanges *out, Str *error) {
    Project *p = &mv->p;
    Arena *arena = p->arena;
    const PyFileText *src = &p->files[mv->src];
    PyTree t;
    if (!py_parse(&t, src->text)) return fail(error, arena, "the file is too large");
    bool ok = !py_has_error(&t) || fail(error, arena, "the file has a syntax error; fix it first");
    TSNode top = ok ? movable(&t, offset) : (TSNode){0};
    if (ok && ts_node_is_null(top))
        ok = fail(error, arena, "put the cursor in a function or class at the top of a module");
    PyTree dt = {0};
    if (ok && mv->dest != UINT32_MAX) {
        ok = py_parse(&dt, p->files[mv->dest].text) ||
             fail(error, arena, "the destination is too large");
        ok = ok && (!py_has_error(&dt) || fail(error, arena, "the destination has a syntax error"));
    }
    if (!ok) {
        py_tree_free(&t);
        py_tree_free(&dt);
        return false;
    }
    mv->name = str_dup(arena, movable_name(&t, top));
    if (mv->dest != UINT32_MAX && module_binds(&dt, mv->name)) {
        bool imported_from_src = false;
        u32 count = ts_node_named_child_count(dt.root);
        for (u32 i = 0; i < count; i++) {
            TSNode st = ts_node_named_child(dt.root, i);
            if (py_is(st, "import_from_statement") &&
                str_eq(imported_module(p, mv->dest_path, &dt, py_field(st, "module_name")),
                       mv->src_module))
                imported_from_src = true;
        }
        if (!imported_from_src) {
            py_tree_free(&t);
            py_tree_free(&dt);
            return fail(error, arena, "%.*s already defines %.*s", STR_ARG(mv->dest_path),
                        STR_ARG(mv->name));
        }
    }
    PyNames names;
    py_names(&t, &names);
    u32 a = py_start(top), z = py_end(top);
    // The names the moved code reads from its module, and how the destination gets them.
    Strs imports = {0}, from_src = {0};
    for (usize i = 0; i < names.names.len; i++) {
        const PyName *m = &names.names.items[i];
        if (m->use != PY_READ || m->start < a || m->start >= z || str_eq(m->name, mv->name))
            continue;
        if (py_resolve(&names, m->scope, m->name) != 0) continue;
        if (mv->dest != UINT32_MAX && module_binds(&dt, m->name)) continue;
        bool seen = false;
        for (usize k = 0; k < from_src.len; k++) seen |= str_eq(from_src.items[k], m->name);
        const PyName *bind = NULL;
        for (usize k = 0; k < names.names.len; k++) {
            const PyName *b = &names.names.items[k];
            if (b->use == PY_BIND && b->scope == 0 && str_eq(b->name, m->name)) {
                bind = b;
                if (b->bind == PYB_IMPORT) break;
            }
        }
        if (!bind || seen) continue;
        if (bind->bind == PYB_IMPORT) {
            Str line = import_again(p, src->path, &t, bind->node);
            bool dup = false;
            for (usize k = 0; k < imports.len; k++) dup |= str_eq(imports.items[k], line);
            if (line.len && !dup) array_push(&imports, line);
            if (!line.len)
                array_push(&mv->problems,
                           str_fmt(p->arena,
                                   "%.*s: the import of %.*s could not be written again in %.*s",
                                   STR_ARG(where(p, mv->src, bind->start)), STR_ARG(m->name),
                                   STR_ARG(mv->dest_path)));
        } else {
            array_push(&from_src, m->name);
        }
    }
    if (from_src.len) {
        ByteBuf b = {0};
        put(&b, S("from "));
        put(&b, mv->src_module);
        put(&b, S(" import "));
        join(&b, &from_src, S(""));
        array_push(&imports, take(arena, &b));
    }
    Str moved = str_sub(src->text, py_line_start(src->text, a), z);
    // The source loses it, and imports it back where it still uses it.
    Edits *se = &mv->per[mv->src].edits;
    u32 from = py_line_start(src->text, a), to = line_end(src->text, z);
    to = to < src->text.len ? to + 1 : to;
    while (to < src->text.len && !str_trim(str_sub(src->text, to, line_end(src->text, to))).len &&
           line_end(src->text, to) < src->text.len)
        to = line_end(src->text, to) + 1;
    array_push(se, ((Replacement){from, to, S("")}));
    bool still_used = false;
    for (usize i = 0; i < names.names.len; i++) {
        const PyName *m = &names.names.items[i];
        still_used |= m->use == PY_READ && (m->start < a || m->start >= z) &&
                      str_eq(m->name, mv->name) && py_resolve(&names, m->scope, m->name) == 0;
    }
    if (still_used) {
        u32 at = import_point(&t);
        if (at > from) at = from;
        array_push(se, ((Replacement){at, at,
                                      str_fmt(arena, "from %.*s import %.*s\n",
                                              STR_ARG(mv->dest_module), STR_ARG(mv->name))}));
        if (from_src.len)
            array_push(&mv->problems,
                       str_fmt(arena,
                               "%.*s and %.*s now import each other; check that both still load",
                               STR_ARG(src->path), STR_ARG(mv->dest_path)));
    }
    // The destination gets the code, after its imports and the ones the code needs.
    Str created = {0};
    if (mv->dest == UINT32_MAX) {
        ByteBuf b = {0};
        if (imports.len) {
            put(&b, import_lines(arena, &imports));
            put(&b, S("\n\n"));
        }
        put(&b, moved);
        put(&b, S("\n"));
        created = take(arena, &b);
    } else {
        Edits *de = &mv->per[mv->dest].edits;
        Str dtext = p->files[mv->dest].text;
        if (imports.len) {
            u32 at = import_point(&dt);
            Str lines = import_lines(arena, &imports);
            if (at == 0 && dtext.len) lines = str_concat(arena, lines, S("\n"));
            array_push(de, ((Replacement){at, at, lines}));
        }
        Str tail = dtext.len && dtext.ptr[dtext.len - 1] != '\n' ? S("\n\n\n") : S("\n\n");
        if (!str_trim(dtext).len) tail = S("");
        array_push(de,
                   ((Replacement){(u32)dtext.len, (u32)dtext.len,
                                  str_fmt(arena, "%.*s%.*s\n", STR_ARG(tail), STR_ARG(moved))}));
    }
    for (u32 f = 0; f < p->count; f++)
        if (f != mv->src) move_imports(mv, f);
    array_free(&imports);
    array_free(&from_src);
    py_names_free(&names);
    py_tree_free(&t);
    py_tree_free(&dt);
    return finish(p, mv->per, mv->dest == UINT32_MAX ? mv->dest_path : S(""), created,
                  &mv->problems, out, error);
}

bool py_move(Arena *arena, const PyFileText *files, u32 count, u32 file, u32 offset, Str dest,
             PyChanges *out, Str *error) {
    *out = (PyChanges){0};
    *error = (Str){0};
    if (file >= count) return fail(error, arena, "no such file");
    dest = str_trim(dest);
    while (str_starts_with(dest, S("./"))) dest = str_sub(dest, 2, dest.len);
    if (!str_ends_with(dest, S(".py")) || dest.len <= 3 || dest.ptr[0] == '/' ||
        str_find(dest, S("..")) < dest.len)
        return fail(error, arena, "the destination must be a .py file inside the project");
    if (str_eq(dest, files[file].path)) return fail(error, arena, "that is the same module");
    Move mv = {0};
    project_init(&mv.p, arena, files, count);
    mv.src = file;
    mv.dest = UINT32_MAX;
    for (u32 i = 0; i < count; i++)
        if (str_eq(files[i].path, dest)) mv.dest = i;
    mv.dest_path = dest;
    mv.src_module = module_of(&mv.p, files[file].path);
    mv.dest_module = module_of(&mv.p, dest);
    // Each part of the module's name must be one Python can import.
    for (usize at = 0, s = 0; at <= mv.dest_module.len; at++)
        if (at == mv.dest_module.len || mv.dest_module.ptr[at] == '.') {
            if (!py_is_identifier(str_sub(mv.dest_module, s, at))) {
                strmap_free(&mv.p.paths);
                return fail(error, arena, "%.*s is not a module name Python can import",
                            STR_ARG(mv.dest_module));
            }
            s = at + 1;
        }
    mv.per = calloc(count, sizeof *mv.per);
    ASSERT(mv.per);
    bool ok = move_run(&mv, offset, out, error);
    for (u32 i = 0; i < count; i++) array_free(&mv.per[i].edits);
    free(mv.per);
    array_free(&mv.problems);
    strmap_free(&mv.p.paths);
    return ok;
}
