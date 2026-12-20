#include "language/python_inspect.h"

#include "language/python_internal.h"

#include "base/map.h"

#include <stdlib.h>
#include <string.h>

typedef Array(PyFinding) Findings;

typedef struct Inspect {
    Arena *arena;
    PyTree t;
    PyNames names;
    Findings out;
    u32 enabled;
    Map read; // used_key of each (scope, name) some read resolves to
} Inspect;

// Two names may share a key: a name then looks read, and is not reported, which is safe. Any
// other mix of the two only changes which ones share.
static u64 used_key(u32 scope, Str name) {
    return str_hash(name) ^ ((u64)scope * 0x9E3779B97F4A7C15ull); // mutate: ignore (see above)
}

static void collect_reads(Inspect *in) {
    for (usize i = 0; i < in->names.names.len; i++) {
        const PyName *m = &in->names.names.items[i];
        if (m->use != PY_READ) continue;
        u32 scope = py_resolve(&in->names, m->scope, m->name);
        if (scope != UINT32_MAX) map_put(&in->read, used_key(scope, m->name), 1);
    }
}

static bool is_read(const Inspect *in, u32 scope, Str name) {
    u64 v;
    return map_get(&in->read, used_key(scope, name), &v);
}

const char *py_inspection_name(PyInspection kind) {
    static const char *const names[PY_INSPECTION_COUNT] = {
        [PY_INSPECT_UNUSED_IMPORT] = "unused-import",
        [PY_INSPECT_UNUSED_VARIABLE] = "unused-variable",
        [PY_INSPECT_UNREACHABLE] = "unreachable-code",
        [PY_INSPECT_REDECLARED] = "redeclared",
        [PY_INSPECT_MUTABLE_DEFAULT] = "mutable-default",
        [PY_INSPECT_NONE_COMPARISON] = "none-comparison",
        [PY_INSPECT_SHADOWED_BUILTIN] = "shadowed-builtin",
        [PY_INSPECT_UNDEFINED_NAME] = "undefined-name"};
    return (u32)kind < PY_INSPECTION_COUNT ? names[kind] : "";
}

static PyFinding *report(Inspect *in, PyInspection kind, u32 start, u32 end, u8 severity,
                         Str message) {
    if (in->out.len >= PY_FINDINGS_MAX) return NULL;
    PyFinding f = {
        .kind = kind, .start = start, .end = end, .severity = severity, .message = message};
    array_push(&in->out, f);
    return &array_last(&in->out);
}

static void add_fix(Inspect *in, PyFinding *f, Str title, const Replacement *edits, u32 count) {
    // No finding is given more than PY_FIXES_MAX: `>` there would do the same.
    if (!f || f->fix_count >= PY_FIXES_MAX || !count) return; // mutate: ignore (see above)
    Replacement *copy = arena_alloc_n(in->arena, Replacement, count);
    memcpy(copy, edits, count * sizeof *copy);
    f->fixes[f->fix_count++] = (PyFix){title, copy, count};
}

static bool is_blank(char c) {
    return c == ' ' || c == '\t';
}

// [start, end) widened to whole lines, with the line break after them, when nothing else is on
// those lines but spaces and a comment after. False when code shares the lines.
static bool whole_lines(Str text, u32 start, u32 end, u32 *from, u32 *to) {
    u32 a = py_line_start(text, start);
    for (u32 i = a; i < start; i++)
        if (!is_blank(text.ptr[i])) return false;
    u32 z = end;
    while (z < text.len && is_blank(text.ptr[z])) z++;
    if (z < text.len && text.ptr[z] == '#')
        while (z < text.len && text.ptr[z] != '\n') z++;
    if (z < text.len && text.ptr[z] != '\n') return false;
    *from = a;
    *to = z < text.len ? z + 1 : z;
    return true;
}

static u32 statement_count(TSNode block) {
    u32 n = 0, count = ts_node_named_child_count(block);
    for (u32 i = 0; i < count; i++) n += !py_is(ts_node_named_child(block, i), "comment");
    return n;
}

// The edit that takes a statement out: its lines, or `pass` when it is all its block has.
static bool remove_statement(Inspect *in, TSNode stmt, Replacement *r) {
    TSNode block = ts_node_parent(stmt);
    if (py_is(block, "block") && statement_count(block) == 1) {
        *r = (Replacement){py_start(stmt), py_end(stmt), S("pass")};
        return true;
    }
    u32 from, to;
    if (!whole_lines(in->t.text, py_start(stmt), py_end(stmt), &from, &to)) return false;
    *r = (Replacement){from, to, S("")};
    return true;
}

// --- unused imports -----------------------------------------------------------------

static bool name_in_strings(const PyTree *t, TSNode n, Str name) {
    if (py_is(n, "string_content")) {
        Str s = py_text(t, n);
        for (usize at = 0; at + name.len <= s.len;) {
            usize hit = str_find(str_sub(s, at, s.len), name);
            if (hit >= s.len - at) break;
            usize i = at + hit, e = i + name.len;
            bool left = i == 0 || !py_is_identifier(str_sub(s, i - 1, i));
            bool right = !py_is_identifier(str_sub(s, e, e + 1)); // empty at the end
            if (left && right) return true;
            at = i + 1;
        }
        return false;
    }
    u32 count = ts_node_child_count(n);
    for (u32 i = 0; i < count; i++)
        if (name_in_strings(t, ts_node_child(n, i), name)) return true;
    return false;
}

// The import's name node: `a.b` for `import a.b`, the whole `x as y`.
static TSNode import_part(TSNode id) {
    TSNode p = ts_node_parent(id);
    return py_is(p, "dotted_name") || py_is(p, "aliased_import") ? p : id;
}

static void unused_imports(Inspect *in) {
    if (in->names.dynamic || in->names.partial) return;
    for (usize i = 0; i < in->names.names.len; i++) {
        const PyName *m = &in->names.names.items[i];
        if (m->bind != PYB_IMPORT || m->scope != 0) continue;
        TSNode part = import_part(m->node);
        TSNode stmt = ts_node_parent(part);
        // Imports in a try or an if are there on purpose more often than not.
        if (!py_is(ts_node_parent(stmt), "module")) continue;
        Str line =
            str_sub(in->t.text, py_line_start(in->t.text, py_start(stmt)), py_end(stmt) + 200);
        usize eol = str_find_char(line, '\n');
        if (str_find(str_sub(line, 0, eol), S("noqa")) < eol) continue;
        if (is_read(in, 0, m->name) || name_in_strings(&in->t, in->t.root, m->name)) continue;
        Str shown = py_text(&in->t, part);
        PyFinding *f = report(in, PY_INSPECT_UNUSED_IMPORT, py_start(part), py_end(part), 2,
                              str_fmt(in->arena, "Unused import '%.*s'", STR_ARG(shown)));
        // The names of the statement, the module's aside.
        TSNode module = py_field(stmt, "module_name");
        TSNode list[64];
        u32 n = 0, me = 0, count = ts_node_named_child_count(stmt);
        for (u32 k = 0; k < count && n < ARRAY_LEN(list); k++) {
            TSNode c = ts_node_named_child(stmt, k);
            if (ts_node_eq(c, module) || py_is(c, "comment")) continue;
            if (ts_node_eq(c, part)) me = n;
            list[n++] = c;
        }
        Replacement r;
        if (n == 1) {
            if (remove_statement(in, stmt, &r)) add_fix(in, f, S("Remove unused import"), &r, 1);
        } else if (n > 1) {
            r = me + 1 < n ? (Replacement){py_start(list[me]), py_start(list[me + 1]), S("")}
                           : (Replacement){py_end(list[me - 1]), py_end(list[me]), S("")};
            add_fix(in, f, S("Remove unused import"), &r, 1);
        }
    }
}

// --- unused local variables ----------------------------------------------------------

static bool has_side_effects(TSNode n) {
    if (py_is(n, "call") || py_is(n, "await") || py_is(n, "yield") || py_is(n, "named_expression"))
        return true;
    u32 count = ts_node_named_child_count(n);
    for (u32 i = 0; i < count; i++)
        if (has_side_effects(ts_node_named_child(n, i))) return true;
    return false;
}

static void unused_variables(Inspect *in) {
    if (in->names.dynamic || in->names.partial) return;
    for (usize i = 0; i < in->names.names.len; i++) {
        const PyName *m = &in->names.names.items[i];
        if (m->bind != PYB_ASSIGN || in->names.scopes.items[m->scope].kind != PY_FUNCTION) continue;
        if (m->name.ptr[0] == '_' || py_resolve(&in->names, m->scope, m->name) != m->scope)
            continue;
        if (is_read(in, m->scope, m->name)) continue;
        PyFinding *f = report(in, PY_INSPECT_UNUSED_VARIABLE, m->start, m->end, 2,
                              str_fmt(in->arena, "Local variable '%.*s' is assigned but never used",
                                      STR_ARG(m->name)));
        TSNode assign = ts_node_parent(m->node);
        if (py_is(assign, "assignment") && ts_node_eq(py_field(assign, "left"), m->node)) {
            TSNode right = py_field(assign, "right");
            Replacement r;
            if (!ts_node_is_null(right) && has_side_effects(right)) {
                r = (Replacement){m->start, py_start(right), S("")};
                add_fix(in, f, S("Remove the assignment, keep the value"), &r, 1);
            } else if (py_is_statement(assign) && remove_statement(in, assign, &r)) {
                add_fix(in, f, S("Remove the assignment"), &r, 1);
            }
        }
        Replacement rename = {m->start, m->end, S("_")};
        add_fix(in, f, S("Rename to _"), &rename, 1);
    }
}

// --- unreachable code, redeclarations --------------------------------------------------

static bool ends_flow(TSNode n) {
    return py_is(n, "return_statement") || py_is(n, "raise_statement") ||
           py_is(n, "continue_statement") || py_is(n, "break_statement");
}

static void unreachable_in(Inspect *in, TSNode block) {
    u32 count = ts_node_named_child_count(block);
    for (u32 i = 0; i < count; i++) {
        if (!ends_flow(ts_node_named_child(block, i))) continue;
        TSNode first = {0}, last = {0};
        for (u32 k = i + 1; k < count; k++) {
            TSNode c = ts_node_named_child(block, k);
            if (py_is(c, "comment")) continue;
            if (ts_node_is_null(first)) first = c;
            last = c;
        }
        if (ts_node_is_null(first)) return;
        PyFinding *f = report(in, PY_INSPECT_UNREACHABLE, py_start(first), py_end(last), 2,
                              S("This code is unreachable"));
        u32 from, to;
        if (whole_lines(in->t.text, py_start(first), py_end(last), &from, &to)) {
            Replacement r = {from, to, S("")};
            add_fix(in, f, S("Remove unreachable code"), &r, 1);
        }
        return;
    }
}

static bool read_between(const Inspect *in, Str name, u32 from, u32 to) {
    // The first name of a file is never after a definition: starting at 1 would be the same.
    for (usize i = 0; i < in->names.names.len; i++) { // mutate: ignore (see above)
        const PyName *m = &in->names.names.items[i];
        if (m->use == PY_READ && m->start >= from && m->start < to && str_eq(m->name, name))
            return true;
    }
    return false;
}

static void redeclared_in(Inspect *in, TSNode block) {
    u32 count = ts_node_named_child_count(block);
    for (u32 i = 0; i < count; i++) {
        TSNode later = ts_node_named_child(block, i);
        if (!py_is(later, "function_definition") && !py_is(later, "class_definition")) continue;
        Str name = py_text(&in->t, py_field(later, "name"));
        for (u32 k = i; k-- > 0;) {
            TSNode earlier = ts_node_named_child(block, k);
            bool def = py_is(earlier, "function_definition") || py_is(earlier, "class_definition");
            if (!def || !str_eq(py_text(&in->t, py_field(earlier, "name")), name)) continue;
            if (read_between(in, name, py_end(earlier), py_start(later))) break;
            TSNode id = py_field(later, "name");
            PyFinding *f = report(
                in, PY_INSPECT_REDECLARED, py_start(id), py_end(id), 2,
                str_fmt(in->arena, "Redeclared '%.*s' defined above without usage", STR_ARG(name)));
            u32 from, to;
            if (whole_lines(in->t.text, py_start(earlier), py_end(earlier), &from, &to)) {
                Replacement r = {from, to, S("")};
                add_fix(in, f, S("Remove the earlier definition"), &r, 1);
            }
            break;
        }
    }
}

static void blocks(Inspect *in, TSNode n, u32 depth) {
    if (depth > 200) return; // mutate: ignore (a guard against deep trees; 200 or 201 alike)
    if (py_is(n, "block") || py_is(n, "module")) {
        if (in->enabled & (1u << PY_INSPECT_UNREACHABLE)) unreachable_in(in, n);
        if (in->enabled & (1u << PY_INSPECT_REDECLARED)) redeclared_in(in, n);
    }
    u32 count = ts_node_named_child_count(n);
    for (u32 i = 0; i < count; i++) blocks(in, ts_node_named_child(n, i), depth + 1);
}

// --- defaults and comparisons ----------------------------------------------------------

static bool is_mutable(const PyTree *t, TSNode v) {
    if (py_is(v, "list") || py_is(v, "dictionary") || py_is(v, "set") ||
        py_is(v, "list_comprehension") || py_is(v, "dictionary_comprehension") ||
        py_is(v, "set_comprehension"))
        return true;
    if (!py_is(v, "call")) return false;
    Str fn = py_text(t, py_field(v, "function"));
    return str_eq(fn, S("list")) || str_eq(fn, S("dict")) || str_eq(fn, S("set")) ||
           str_eq(fn, S("bytearray"));
}

static void mutable_default(Inspect *in, TSNode fn) {
    TSNode params = py_field(fn, "parameters"), body = py_field(fn, "body");
    u32 count = ts_node_named_child_count(params);
    // (A child past the last is a null node, which is no parameter: `<=` would be the same.)
    for (u32 i = 0; i < count; i++) { // mutate: ignore (see above)
        TSNode p = ts_node_named_child(params, i);
        if (!py_is(p, "default_parameter") && !py_is(p, "typed_default_parameter")) continue;
        TSNode value = py_field(p, "value");
        if (!is_mutable(&in->t, value)) continue;
        Str name = py_text(&in->t, py_field(p, "name"));
        PyFinding *f = report(in, PY_INSPECT_MUTABLE_DEFAULT, py_start(value), py_end(value), 2,
                              S("Default argument value is mutable"));
        // The assignment goes first in the body, after the docstring, on lines of its own.
        u32 first = 0, nstmt = ts_node_named_child_count(body);
        TSNode at = {0};
        for (u32 k = 0; k < nstmt; k++) {
            TSNode c = ts_node_named_child(body, k);
            if (py_is(c, "comment")) continue;
            bool doc = !first && py_is(c, "string");
            first++;
            if (doc) continue;
            at = c;
            break;
        }
        if (ts_node_is_null(at) || !name.len) continue;
        u32 line = py_line_start(in->t.text, py_start(at));
        Str indent = py_line_indent(in->t.text, py_start(at));
        if (line + indent.len != py_start(at) || line <= py_start(fn))
            continue; // body on the def's line
        Str unit = py_indent_unit(in->t.text);
        Str value_text = py_text(&in->t, value);
        Replacement r[2] = {{py_start(value), py_end(value), S("None")},
                            {line, line,
                             str_fmt(in->arena, "%.*sif %.*s is None:\n%.*s%.*s%.*s = %.*s\n",
                                     STR_ARG(indent), STR_ARG(name), STR_ARG(indent), STR_ARG(unit),
                                     STR_ARG(name), STR_ARG(value_text))}};
        add_fix(in, f, S("Replace with None"), r, 2);
    }
}

static void none_comparison(Inspect *in, TSNode n) {
    if (ts_node_named_child_count(n) != 2) return;
    TSNode a = ts_node_named_child(n, 0), b = ts_node_named_child(n, 1);
    if (!py_is(a, "none") && !py_is(b, "none")) return;
    u32 count = ts_node_child_count(n);
    for (u32 i = 0; i < count; i++) {
        TSNode op = ts_node_child(n, i);
        if (ts_node_is_named(op)) continue;
        bool eq = py_is(op, "=="), ne = py_is(op, "!=");
        if (!eq && !ne) return;
        PyFinding *f = report(in, PY_INSPECT_NONE_COMPARISON, py_start(n), py_end(n), 2,
                              S("Comparison with None performed with equality operators"));
        Replacement r = {py_start(op), py_end(op), eq ? S("is") : S("is not")};
        add_fix(in, f, eq ? S("Replace with 'is'") : S("Replace with 'is not'"), &r, 1);
        return;
    }
}

static void expressions(Inspect *in, TSNode n, u32 depth) {
    if (depth > 400) return;
    if (py_is(n, "function_definition") && (in->enabled & (1u << PY_INSPECT_MUTABLE_DEFAULT)))
        mutable_default(in, n);
    if (py_is(n, "comparison_operator") && (in->enabled & (1u << PY_INSPECT_NONE_COMPARISON)))
        none_comparison(in, n);
    u32 count = ts_node_named_child_count(n);
    for (u32 i = 0; i < count; i++) expressions(in, ts_node_named_child(n, i), depth + 1);
}

// --- names ----------------------------------------------------------------------------

static bool binds_shadow(PyBind b) {
    return b == PYB_ASSIGN || b == PYB_PARAM || b == PYB_DEF || b == PYB_CLASS || b == PYB_FOR ||
           b == PYB_WITH || b == PYB_IMPORT || b == PYB_WALRUS || b == PYB_EXCEPT;
}

static bool first_bind_in_scope(const Inspect *in, usize index) {
    const PyName *m = &in->names.names.items[index];
    for (usize i = 0; i < index; i++) {
        const PyName *o = &in->names.names.items[i];
        if (o->use == PY_BIND && o->scope == m->scope && str_eq(o->name, m->name)) return false;
    }
    return true;
}

static void shadowed_builtins(Inspect *in) {
    if (in->names.partial) return;
    for (usize i = 0; i < in->names.names.len; i++) {
        const PyName *m = &in->names.names.items[i];
        if (m->use != PY_BIND || !binds_shadow(m->bind) || !py_is_builtin(m->name)) continue;
        if (str_starts_with(m->name, S("__"))) continue;
        PyScopeKind kind = in->names.scopes.items[m->scope].kind;
        if (kind == PY_CLASS || !first_bind_in_scope(in, i)) continue;
        PyFinding *f = report(in, PY_INSPECT_SHADOWED_BUILTIN, m->start, m->end, 2,
                              str_fmt(in->arena, "Shadows built-in name '%.*s'", STR_ARG(m->name)));
        // In a function, every use of the name there is known: rename them all.
        if (kind != PY_FUNCTION && kind != PY_LAMBDA) continue;
        if (in->names.dynamic) continue;
        Str to = str_fmt(in->arena, "%.*s_", STR_ARG(m->name));
        bool taken = false;
        for (usize k = 0; k < in->names.names.len; k++)
            taken |= str_eq(in->names.names.items[k].name, to);
        if (taken) continue;
        Array(Replacement) edits = {0};
        for (usize k = 0; k < in->names.names.len; k++) {
            const PyName *o = &in->names.names.items[k];
            if (!str_eq(o->name, m->name)) continue;
            bool mine = o->use == PY_READ ? py_resolve(&in->names, o->scope, o->name) == m->scope
                                          : o->scope == m->scope;
            bool again = edits.len && array_last(&edits).start == o->start;
            if (mine && !again) array_push(&edits, ((Replacement){o->start, o->end, to}));
        }
        // Names come in the order they are evaluated, edits must be in the order of the text.
        // (An insertion sort: starting at 0 does nothing more.)
        for (usize a = 1; a < edits.len; a++) // mutate: ignore (see above)
            for (usize b = a; b > 0 && edits.items[b - 1].start > edits.items[b].start; b--) {
                Replacement tmp = edits.items[b];
                edits.items[b] = edits.items[b - 1];
                edits.items[b - 1] = tmp;
            }
        usize w = 0;
        for (usize a = 0; a < edits.len; a++)
            if (!w || edits.items[w - 1].start != edits.items[a].start)
                edits.items[w++] = edits.items[a];
        add_fix(in, f, str_fmt(in->arena, "Rename to %.*s", STR_ARG(to)), edits.items, (u32)w);
        array_free(&edits);
    }
}

// A read inside the body of a try whose handlers catch NameError, or everything: the usual
// way to ask whether a name exists.
static bool guarded_by_try(const PyTree *t, TSNode n) {
    for (TSNode p = ts_node_parent(n); !ts_node_is_null(p); p = ts_node_parent(p)) {
        TSNode parent = ts_node_parent(p);
        if (!py_is(parent, "try_statement") || !ts_node_eq(py_field(parent, "body"), p)) continue;
        u32 count = ts_node_named_child_count(parent);
        // (The first child is the body: starting at 1 would be the same.)
        for (u32 i = 0; i < count; i++) { // mutate: ignore (see above)
            TSNode c = ts_node_named_child(parent, i);
            if (!py_is(c, "except_clause")) continue;
            TSNode what = ts_node_named_child(c, 0);
            if (py_is(what, "block")) return true; // a bare except
            Str s = py_text(t, what);
            if (str_find(s, S("NameError")) < s.len || str_find(s, S("Exception")) < s.len)
                return true;
        }
    }
    return false;
}

// Names Python 2 had, which code that runs on both still reads behind a version check.
static bool python2_builtin(Str s) {
    static const char *const names[] = {"unicode", "xrange", "basestring", "long",     "raw_input",
                                        "file",    "reduce", "unichr",     "execfile", "cmp",
                                        "buffer",  "reload", "intern",     "apply",    "coerce"};
    for (usize i = 0; i < ARRAY_LEN(names); i++)
        if (str_eq(s, str_from_cstr(names[i]))) return true;
    return false;
}

static bool any_kind(TSNode n, const char *type, u32 depth) {
    if (py_is(n, type)) return true;
    if (depth > 400) return false; // mutate: ignore (a guard against deep trees)
    u32 count = ts_node_named_child_count(n);
    for (u32 i = 0; i < count; i++)
        if (any_kind(ts_node_named_child(n, i), type, depth + 1)) return true;
    return false;
}

// Bound in a class of the chain: a method cannot see it, but whether the read is in the class
// body proper is not worth the risk.
static bool bound_in_a_class(const PyNames *n, u32 scope, Str name) {
    for (u32 s = scope; s != UINT32_MAX; s = n->scopes.items[s].parent)
        if (n->scopes.items[s].kind == PY_CLASS && py_scope_binds(n, s, name)) return true;
    return false;
}

static void undefined_names(Inspect *in) {
    PyNames *n = &in->names;
    if (n->star_import || n->dynamic || n->partial || py_has_error(&in->t)) return;
    if (any_kind(in->t.root, "print_statement", 0)) return; // Python 2
    for (usize i = 0; i < n->names.len; i++) {
        const PyName *m = &n->names.items[i];
        if (m->use != PY_READ || py_is_builtin(m->name) || python2_builtin(m->name)) continue;
        if (py_resolve(n, m->scope, m->name) != UINT32_MAX) continue;
        if (bound_in_a_class(n, m->scope, m->name) || guarded_by_try(&in->t, m->node)) continue;
        report(in, PY_INSPECT_UNDEFINED_NAME, m->start, m->end, 1,
               str_fmt(in->arena, "Unresolved reference '%.*s'", STR_ARG(m->name)));
    }
}

static int finding_cmp(const void *a, const void *b) {
    const PyFinding *x = a, *y = b;
    if (x->start != y->start) return x->start < y->start ? -1 : 1;
    return (x->kind > y->kind) - (x->kind < y->kind);
}

u32 py_inspect(Arena *arena, Str text, u32 enabled, PyFinding **out) {
    *out = NULL;
    Inspect in = {.arena = arena, .enabled = enabled};
    if (!enabled || !py_parse(&in.t, text)) return 0;
    py_names(&in.t, &in.names);
    collect_reads(&in);
    if (enabled & (1u << PY_INSPECT_UNUSED_IMPORT)) unused_imports(&in);
    if (enabled & (1u << PY_INSPECT_UNUSED_VARIABLE)) unused_variables(&in);
    blocks(&in, in.t.root, 0);      // mutate: ignore (the depth only guards: 0 or 1 alike)
    expressions(&in, in.t.root, 0); // mutate: ignore (likewise)
    if (enabled & (1u << PY_INSPECT_SHADOWED_BUILTIN)) shadowed_builtins(&in);
    if (enabled & (1u << PY_INSPECT_UNDEFINED_NAME)) undefined_names(&in);
    u32 count = (u32)in.out.len;
    if (count) {
        qsort(in.out.items, count, sizeof *in.out.items, finding_cmp);
        *out = arena_alloc_n(arena, PyFinding, count);
        memcpy(*out, in.out.items, count * sizeof **out);
    }
    array_free(&in.out);
    map_free(&in.read);
    py_names_free(&in.names);
    py_tree_free(&in.t);
    return count;
}
