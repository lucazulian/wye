// language/python_refactor: Wye's own refactorings of Python code, made from the syntax tree with
// no language server.
//
//   Extract Method   statements or an expression become a new function or method, called
//                    where they were (py_extract_method).
//   Change Signature the parameters of a function are added, removed, renamed, reordered or
//                    given defaults, and every call in the project follows (py_change_signature).
//   Move             a function or class at the top of a module goes to another module, and the
//                    imports that named it follow (py_move).
//
// Each one returns edits of the texts it was given, which the caller makes as one change. The
// project's files come as PyFileText, with paths relative to the project's folder, which is
// what module names are made of ("pkg/mod.py" is "pkg.mod" when pkg has an __init__.py).
// What cannot be updated safely is never guessed: the refactoring refuses, with the reason in
// *error, or lists the place in `problems` and leaves it as it is.
#ifndef WYE_PYTHON_REFACTOR_H
#define WYE_PYTHON_REFACTOR_H

#include "base/arena.h"
#include "base/str.h"
#include "text/buffer.h"

#define PY_PROJECT_FILES_MAX 20000

typedef struct PyFileText {
    Str path; // relative to the project's folder, with '/'
    Str text;
} PyFileText;

typedef struct PyFileChange {
    u32 file;           // index in the files given; UINT32_MAX for a file the change creates
    Str path;           // the file's path, as given or as created
    Replacement *edits; // sorted, not overlapping; a created file has one, its whole text
    u32 count;
} PyFileChange;

typedef struct PyChanges {
    PyFileChange *files;
    u32 count;
    Str *problems; // "pkg/a.py:12: why this place was left as it is"
    u32 problem_count;
} PyChanges;

// The module a file is: its path from the topmost folder of packages above it, with dots, and
// without ".py" or "/__init__.py".
Str py_module_name(Arena *arena, const PyFileText *files, u32 count, Str path);

// Extracts [start, end) of text: whole statements, or one expression. With an empty name it
// only checks that it can (true) or says why not. Edits are of `text`.
bool py_extract_method(Arena *arena, Str text, u32 start, u32 end, Str name, Replacement **edits,
                       u32 *count, Str *error);

typedef enum PyParamKind {
    PY_PARAM_PLAIN,  // `a`, `a: int`, `a=1`
    PY_PARAM_ARGS,   // `*args`
    PY_PARAM_KWARGS, // `**kwargs`
} PyParamKind;

typedef struct PyParam {
    Str name, annotation, default_value; // empty when there is none
    PyParamKind kind;
} PyParam;

typedef struct PySignature {
    Str name;
    Str class_name; // of a method; empty for a function
    Str self_name;  // a method's first parameter (`self`, `cls`); not in params
    bool staticmethod, classmethod;
    PyParam *params;
    u32 count;
} PySignature;

// The function the offset is in, and its parameters. False, with the reason, where there is
// none or its parameters use `*` or `/` alone.
bool py_signature_at(Arena *arena, Str text, u32 offset, PySignature *out, Str *error);

// A parameter of the new signature.
typedef struct PyNewParam {
    Str name;
    Str annotation;
    Str default_value; // written in the signature; empty for none
    i32 from;          // index in PySignature.params of the parameter it was; -1 for a new one
    Str call_value;    // a new parameter: what each call passes; empty when the default does
} PyNewParam;

// Gives the function at `offset` of files[file] the parameters `params`, and updates its calls
// in every file. Refused when a parameter removed is still used in the body, a new one has
// neither a default nor a value for the calls, or the order is not valid Python.
bool py_change_signature(Arena *arena, const PyFileText *files, u32 count, u32 file, u32 offset,
                         const PyNewParam *params, u32 param_count, PyChanges *out, Str *error);

// The function or class at the top of a module that the offset is in, by name.
bool py_movable_at(Arena *arena, Str text, u32 offset, Str *name, Str *error);

// Moves the function or class at `offset` of files[file] to `dest` (a path relative to the
// project, ending in ".py", in the files or new).
bool py_move(Arena *arena, const PyFileText *files, u32 count, u32 file, u32 offset, Str dest,
             PyChanges *out, Str *error);

#endif
