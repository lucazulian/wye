#include "language/python_postfix.h"

#include "language/python_internal.h"

#include <string.h>

typedef struct PostfixTemplate {
    const char *key;
    const char *writes; // shown in the list, and in the documentation
    const char *body;   // %E is the expression
    bool statement;     // only for an expression that is a whole statement
} PostfixTemplate;

static const PostfixTemplate k_templates[] = {
    {"if", "if EXPR:", "if %E:\n\t$0", true},
    {"ifn", "if EXPR is None:", "if %E is None:\n\t$0", true},
    {"ifnn", "if EXPR is not None:", "if %E is not None:\n\t$0", true},
    {"not", "not EXPR", "not %E$0", false},
    {"while", "while EXPR:", "while %E:\n\t$0", true},
    {"for", "for item in EXPR:", "for ${1:item} in %E:\n\t$0", true},
    {"enum", "for i, item in enumerate(EXPR):", "for ${1:i}, ${2:item} in enumerate(%E):\n\t$0",
     true},
    {"return", "return EXPR", "return %E$0", true},
    {"assert", "assert EXPR", "assert %E$0", true},
    {"main", "if __name__ == \"__main__\": EXPR", "if __name__ == \"__main__\":\n\t%E$0", true},
    {"print", "print(EXPR)", "print(%E)$0", false},
    {"len", "len(EXPR)", "len(%E)$0", false},
    {"par", "(EXPR)", "(%E)$0", false},
    {"isnone", "EXPR is None", "%E is None$0", false},
    {"notnone", "EXPR is not None", "%E is not None$0", false},
    {"str", "str(EXPR)", "str(%E)$0", false},
    {"list", "list(EXPR)", "list(%E)$0", false},
    {"set", "set(EXPR)", "set(%E)$0", false},
    {"tuple", "tuple(EXPR)", "tuple(%E)$0", false},
};

// The keys are lowercase words; no key has a "z", so `<= 'z'` and `< 'z'` agree.
static bool is_key_letter(u8 c) {
    return c >= 'a' && c <= 'z'; // mutate: ignore (see above)
}

static bool is_postfix_expression(TSNode n) {
    static const char *const kinds[] = {"identifier",
                                        "attribute",
                                        "call",
                                        "subscript",
                                        "binary_operator",
                                        "boolean_operator",
                                        "comparison_operator",
                                        "not_operator",
                                        "unary_operator",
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
                                        "await",
                                        "conditional_expression"};
    for (usize i = 0; i < ARRAY_LEN(kinds); i++)
        if (py_is(n, kinds[i])) return true;
    return false;
}

// `not a or b` would read as `(not a) or b`: such expressions go in parentheses first.
static bool needs_parentheses(TSNode n) {
    return py_is(n, "boolean_operator") || py_is(n, "conditional_expression") ||
           py_is(n, "not_operator");
}

static Str escaped(Arena *arena, Str s) {
    ByteBuf b = {0};
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (c == '$' || c == '}' || c == '\\') array_push(&b, '\\');
        array_push(&b, (u8)c);
    }
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

static Str fill(Arena *arena, const char *body, Str expression) {
    ByteBuf b = {0};
    for (const char *c = body; *c; c++) {
        // Bodies hold no "E" but in "%E": `||` there would be the same.
        if (c[0] == '%' && c[1] == 'E') { // mutate: ignore (see above)
            array_append(&b, (const u8 *)expression.ptr, expression.len);
            c++;
        } else {
            array_push(&b, (u8)*c);
        }
    }
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

// The expression is all its statement holds, and the statement starts its line.
static bool whole_statement(const PyTree *t, TSNode n) {
    if (!py_is_statement(n)) return false;
    Str before = str_sub(t->text, py_line_start(t->text, py_start(n)), py_start(n));
    return !str_trim(before).len;
}

u32 py_postfix(Arena *arena, Str text, u32 cursor, PyPostfix **out) {
    *out = NULL;
    if (cursor > text.len || text.len > PY_TEXT_MAX) return 0;
    u32 key_start = cursor;
    while (key_start > 0 && is_key_letter((u8)text.ptr[key_start - 1])) key_start--;
    if (key_start == 0 || text.ptr[key_start - 1] != '.' || cursor - key_start > 16) return 0;
    u32 dot = key_start - 1;
    Str typed = str_sub(text, key_start, cursor);
    // Nothing ends before the text; without this, dot - 1 below would wrap around.
    if (dot == 0) return 0; // mutate: ignore (the tree finds no expression there either)
    // The text as it was before ".key": the expression is whole there.
    ArenaMark scratch = scratch_begin(arena);
    Str without = str_concat(scratch.arena, str_sub(text, 0, dot), str_sub(text, cursor, text.len));
    PyTree t;
    if (!py_parse(&t, without)) {
        scratch_end(scratch);
        return 0;
    }
    TSNode found[8];
    u32 nfound = 0;
    TSNode n = ts_node_named_descendant_for_byte_range(t.root, dot - 1, dot);
    for (; !ts_node_is_null(n) && py_end(n) == dot && nfound < ARRAY_LEN(found);
         n = ts_node_parent(n)) {
        if (py_is(n, "block") || py_is(n, "module")) break;
        // A number's dot is its own: "1." is a float being typed.
        if (py_is(n, "integer")) break;
        bool fresh = !nfound || py_start(found[nfound - 1]) != py_start(n);
        // `a.b`'s b, `f(k=v)`'s k: names, not expressions of their own.
        TSNode parent = ts_node_parent(n);
        // (An attribute's object never ends where the attribute does.)
        if (py_is(parent, "attribute") ||
            (py_is(parent, "keyword_argument") && ts_node_eq(py_field(parent, "name"), n)))
            fresh = false;
        if (fresh && is_postfix_expression(n) && !ts_node_has_error(n)) found[nfound++] = n;
        if (py_is_statement(n)) break;
    }
    PyPostfix *list = arena_alloc_n(arena, PyPostfix, PY_POSTFIX_MAX);
    u32 count = 0;
    for (u32 i = 0; i < nfound; i++) {
        Str expr = py_text(&t, found[i]);
        bool stmt = whole_statement(&t, found[i]);
        for (usize k = 0; k < ARRAY_LEN(k_templates) && count < PY_POSTFIX_MAX; k++) {
            const PostfixTemplate *tp = &k_templates[k];
            Str key = str_from_cstr(tp->key);
            if (tp->statement && !stmt) continue;
            if (!str_starts_with(key, typed)) continue;
            Str shown = expr;
            if (!strcmp(tp->key, "not") && needs_parentheses(found[i]))
                shown = str_fmt(scratch.arena, "(%.*s)", STR_ARG(expr));
            Str one_line = shown;
            usize eol = str_find_char(one_line, '\n');
            if (eol < one_line.len)
                one_line = str_fmt(scratch.arena, "%.*s...", (int)eol, one_line.ptr);
            if (one_line.len > 40) one_line = str_fmt(scratch.arena, "%.*s...", 37, one_line.ptr);
            Str writes = str_from_cstr(tp->writes);
            usize at = str_find(writes, S("EXPR"));
            list[count++] = (PyPostfix){
                .key = key,
                .description =
                    str_fmt(arena, "%.*s%.*s%.*s", (int)at, writes.ptr, STR_ARG(one_line),
                            STR_ARG(str_sub(writes, at + 4, writes.len))),
                .start = py_start(found[i]),
                .expression = str_dup(arena, expr),
                .body = fill(arena, tp->body, escaped(scratch.arena, shown)),
            };
        }
    }
    py_tree_free(&t); // mutate: ignore (a leak: no test runs leak detection on macOS)
    scratch_end(scratch);
    *out = list;
    return count;
}

u32 py_template_context(Str text, u32 offset) {
    if (offset > text.len) return 0;
    PyTree t;
    if (!py_parse(&t, text)) return PY_CONTEXT_EXPRESSION;
    u32 ctx = 0;
    for (TSNode n = ts_node_descendant_for_byte_range(t.root, offset, offset); !ts_node_is_null(n);
         n = ts_node_parent(n)) {
        if (py_is(n, "comment") && py_start(n) < offset) ctx = PY_CONTEXT_COMMENT;
        if (py_is(n, "string") && py_start(n) < offset && offset < py_end(n))
            ctx = PY_CONTEXT_STRING;
        if (ctx) break;
    }
    if (!ctx) {
        // A comment that the tree ended before the cursor: "# ma" at the end of the text.
        u32 line = py_line_start(text, offset);
        Str before = str_sub(text, line, offset);
        for (usize i = 0; i < before.len && !ctx; i++)
            if (before.ptr[i] == '#') {
                TSNode c =
                    ts_node_descendant_for_byte_range(t.root, line + (u32)i, line + (u32)i + 1);
                if (py_is(c, "comment")) ctx = PY_CONTEXT_COMMENT;
            }
    }
    if (!ctx) {
        ctx = PY_CONTEXT_EXPRESSION;
        Str before = str_sub(text, py_line_start(text, offset), offset);
        if (!str_trim(before).len) {
            ctx |= PY_CONTEXT_STATEMENT;
            TSNode n = ts_node_descendant_for_byte_range(t.root, offset, offset);
            while (!ts_node_is_null(n) && !py_is(n, "block") && !py_is(n, "module"))
                n = ts_node_parent(n);
            bool top = py_is(n, "module") || ts_node_is_null(n);
            if (top && !before.len)
                ctx |= PY_CONTEXT_TOPLEVEL;
            else if (!top && py_is(ts_node_parent(n), "class_definition"))
                ctx |= PY_CONTEXT_CLASS;
        }
    }
    py_tree_free(&t);
    return ctx;
}
