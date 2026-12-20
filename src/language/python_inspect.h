// language/python_inspect: Wye's own inspections of Python code, read from the syntax tree with
// no language server: unused imports and local variables, unreachable code, a definition
// redeclared before it was used, mutable default arguments, `== None`, built-in names shadowed
// and names that are never defined. Each finding may come with fixes: edits of the same text.
//
//   PyFinding *found;
//   u32 n = py_inspect(arena, text, PY_INSPECT_ALL, &found);
//
// Inspections are conservative: where the tree cannot tell (a star import, globals(), exec, a
// syntax error for undefined names), they say nothing rather than something false.
#ifndef WYE_PYTHON_INSPECT_H
#define WYE_PYTHON_INSPECT_H

#include "base/arena.h"
#include "base/str.h"
#include "text/buffer.h"

typedef enum PyInspection {
    PY_INSPECT_UNUSED_IMPORT,
    PY_INSPECT_UNUSED_VARIABLE,
    PY_INSPECT_UNREACHABLE,
    PY_INSPECT_REDECLARED,
    PY_INSPECT_MUTABLE_DEFAULT,
    PY_INSPECT_NONE_COMPARISON,
    PY_INSPECT_SHADOWED_BUILTIN,
    PY_INSPECT_UNDEFINED_NAME,
    PY_INSPECTION_COUNT
} PyInspection;

#define PY_INSPECT_ALL ((1u << PY_INSPECTION_COUNT) - 1)
#define PY_FINDINGS_MAX 2000
#define PY_FIXES_MAX 2

// "unused-import"...: the name written in a finding's message.
const char *py_inspection_name(PyInspection kind);

typedef struct PyFix {
    Str title;
    Replacement *edits; // sorted, not overlapping, against the inspected text
    u32 count;
} PyFix;

typedef struct PyFinding {
    PyInspection kind;
    u32 start, end;
    u8 severity; // 1 error, 2 warning, as LSP's
    Str message;
    PyFix fixes[PY_FIXES_MAX];
    u32 fix_count;
} PyFinding;

// The findings of the inspections whose bit (1 << kind) is in `enabled`, sorted by start, in
// arena. An `__init__.py` re-exports what it imports: leave PY_INSPECT_UNUSED_IMPORT out there.
u32 py_inspect(Arena *arena, Str text, u32 enabled, PyFinding **out);

#endif
