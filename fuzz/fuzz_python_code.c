// Wye's own Python tools on arbitrary text: inspections, Extract Method, Change Signature, Move,
// postfix templates and template contexts. The first two bytes place the cursor and the end of a
// selection; the text is split at the first \x01 into two modules.
//  - nothing crashes, and every edit returned is sorted, inside its text and not overlapping;
//  - a fix's edits apply to the text it was found in;
//  - a postfix template starts before the cursor and names the text it replaces.
#include "base/arena.h"
#include "language/python_inspect.h"
#include "language/python_postfix.h"
#include "language/python_refactor.h"

static void check_edits(const Replacement *r, u32 n, Str text) {
    for (u32 i = 0; i < n; i++) {
        ASSERT(r[i].start <= r[i].end && r[i].end <= text.len);
        ASSERT(i == 0 || r[i - 1].end <= r[i].start);
    }
}

static void check_changes(const PyChanges *c, const PyFileText *files, u32 count) {
    for (u32 i = 0; i < c->count; i++) {
        const PyFileChange *f = &c->files[i];
        if (f->file == UINT32_MAX) {
            ASSERT(f->count == 1 && f->edits[0].start == 0 && f->edits[0].end == 0);
            continue;
        }
        ASSERT(f->file < count);
        check_edits(f->edits, f->count, files[f->file].text);
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size < 2) return 0;
    Arena *a = arena_new(0);
    Str in = str_dup(a, (Str){(const char *)data + 2, size - 2});
    usize cut = str_find_char(in, '\x01');
    if (cut == STR_NPOS) cut = in.len;
    Str text = str_sub(in, 0, cut), other = str_sub(in, MIN(cut + 1, in.len), in.len);
    u32 cursor = text.len ? data[0] % (text.len + 1) : 0;
    u32 end = text.len ? data[1] % (text.len + 1) : 0;
    u32 s = MIN(cursor, end), e = MAX(cursor, end);

    PyFinding *found;
    u32 n = py_inspect(a, text, PY_INSPECT_ALL, &found);
    for (u32 i = 0; i < n; i++) {
        ASSERT(found[i].start <= found[i].end && found[i].end <= text.len);
        ASSERT(i == 0 || found[i - 1].start <= found[i].start);
        ASSERT(found[i].fix_count <= PY_FIXES_MAX);
        for (u32 k = 0; k < found[i].fix_count; k++)
            check_edits(found[i].fixes[k].edits, found[i].fixes[k].count, text);
    }

    Replacement *r;
    u32 count;
    Str error;
    if (py_extract_method(a, text, s, e, S("extracted"), &r, &count, &error))
        check_edits(r, count, text);
    else
        ASSERT(error.len);

    PyPostfix *pf;
    n = py_postfix(a, text, cursor, &pf);
    ASSERT(n <= PY_POSTFIX_MAX);
    for (u32 i = 0; i < n; i++) {
        ASSERT(pf[i].start < cursor);
        ASSERT(str_eq(str_sub(text, pf[i].start, pf[i].start + pf[i].expression.len),
                      pf[i].expression));
    }
    (void)py_template_context(text, cursor);

    PyFileText files[] = {{S("pkg/__init__.py"), S("")}, {S("pkg/a.py"), text}, {S("b.py"), other}};
    PySignature sig;
    if (py_signature_at(a, text, cursor, &sig, &error)) {
        // Every parameter kept, in reverse, the plain ones renamed, one added.
        PyNewParam np[64];
        u32 k = 0;
        for (u32 i = sig.count; i-- > 0 && k < 63;)
            np[k++] = (PyNewParam){sig.params[i].kind == PY_PARAM_PLAIN && i % 2
                                       ? str_fmt(a, "%.*s_", STR_ARG(sig.params[i].name))
                                       : sig.params[i].name,
                                   sig.params[i].annotation,
                                   sig.params[i].default_value,
                                   (i32)i,
                                   {0}};
        np[k++] = (PyNewParam){S("added"), {0}, S("None"), -1, {0}};
        PyChanges c;
        if (py_change_signature(a, files, 3, 1, cursor, np, k, &c, &error))
            check_changes(&c, files, 3);
    }
    Str name;
    if (py_movable_at(a, text, cursor, &name, &error)) {
        PyChanges c;
        if (py_move(a, files, 3, 1, cursor, data[0] & 1 ? S("b.py") : S("pkg/new.py"), &c, &error))
            check_changes(&c, files, 3);
    }
    arena_free(a);
    return 0;
}
