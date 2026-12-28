// Wye's own Python tools: inspections, refactorings, postfix templates and live templates.
#include "test.h"

#include "base/arena.h"
#include "language/python_inspect.h"
#include "language/python_postfix.h"
#include "language/python_refactor.h"
#include "workspace/user_snippets.h"

#include <string.h>

static Str apply(Arena *a, Str text, const Replacement *r, u32 n) {
    Str out = S("");
    u32 at = 0;
    for (u32 i = 0; i < n; i++) {
        out = str_concat(a, out, str_sub(text, at, r[i].start));
        out = str_concat(a, out, r[i].text);
        at = r[i].end;
    }
    return str_concat(a, out, str_sub(text, at, text.len));
}

// --- inspections ----------------------------------------------------------------------

static u32 count_kind(const PyFinding *f, u32 n, PyInspection kind) {
    u32 c = 0;
    for (u32 i = 0; i < n; i++) c += f[i].kind == kind;
    return c;
}

static const PyFinding *first_of(const PyFinding *f, u32 n, PyInspection kind) {
    for (u32 i = 0; i < n; i++)
        if (f[i].kind == kind) return &f[i];
    return NULL;
}

static u32 inspect(Arena *a, const char *src, PyInspection kind, PyFinding **out) {
    return py_inspect(a, str_from_cstr(src), 1u << kind, out);
}

// The text once fix `fix` of the first finding of `kind` is made; "" when there is none.
static Str fixed(Arena *a, const char *src, PyInspection kind, u32 fix) {
    PyFinding *f;
    u32 n = inspect(a, src, kind, &f);
    const PyFinding *one = first_of(f, n, kind);
    if (!one || fix >= one->fix_count) return S("");
    return apply(a, str_from_cstr(src), one->fixes[fix].edits, one->fixes[fix].count);
}

TEST(pyinspect_unused_imports_and_their_removal) {
    Arena *a = arena_new(0);
    PyFinding *f;
    const char *src = "import os\nimport sys, json\nfrom a import b, c as d\nprint(sys.argv, d)\n";
    u32 n = inspect(a, src, PY_INSPECT_UNUSED_IMPORT, &f);
    CHECK_EQ(n, 3);
    CHECK_STR(f[0].message, S("Unused import 'os'"));
    CHECK_STR(f[1].message, S("Unused import 'json'"));
    CHECK_STR(f[2].message, S("Unused import 'b'"));
    CHECK_EQ(f[0].severity, 2); // a warning
    CHECK_STR(fixed(a, src, PY_INSPECT_UNUSED_IMPORT, 0),
              S("import sys, json\nfrom a import b, c as d\nprint(sys.argv, d)\n"));
    CHECK_STR(fixed(a, "import sys, json\nsys\n", PY_INSPECT_UNUSED_IMPORT, 0),
              S("import sys\nsys\n"));
    CHECK_STR(fixed(a, "from a import b, c\nc\n", PY_INSPECT_UNUSED_IMPORT, 0),
              S("from a import c\nc\n"));
    // Used in a function, in a string annotation, through a dotted name, re-exported, noqa.
    CHECK_EQ(inspect(a, "import os\ndef f():\n    return os.sep\n", PY_INSPECT_UNUSED_IMPORT, &f),
             0);
    CHECK_EQ(inspect(a, "from t import T\ndef f(x: 'T'): pass\n", PY_INSPECT_UNUSED_IMPORT, &f), 0);
    CHECK_EQ(inspect(a, "import os.path\nos.path.join()\n", PY_INSPECT_UNUSED_IMPORT, &f), 0);
    CHECK_EQ(inspect(a, "import os  # noqa\n", PY_INSPECT_UNUSED_IMPORT, &f), 0);
    CHECK_EQ(inspect(a, "try:\n    import ujson\nexcept ImportError:\n    pass\n",
                     PY_INSPECT_UNUSED_IMPORT, &f),
             0);
    CHECK_EQ(inspect(a, "import os\nglobals()\n", PY_INSPECT_UNUSED_IMPORT, &f), 0);
    CHECK_EQ(inspect(a, "from __future__ import annotations\n", PY_INSPECT_UNUSED_IMPORT, &f), 0);
    CHECK_EQ(inspect(a, "import os\n__all__ = ['os']\n", PY_INSPECT_UNUSED_IMPORT, &f), 0);
    // A string that holds the name inside a longer word does not use it.
    CHECK_EQ(inspect(a, "import os\nx = 'osx'\n", PY_INSPECT_UNUSED_IMPORT, &f), 1);
    CHECK_EQ(inspect(a, "import os\nx = 'xos os'\n", PY_INSPECT_UNUSED_IMPORT, &f), 0);
    arena_free(a);
}

TEST(pyinspect_unused_variables_and_their_fixes) {
    Arena *a = arena_new(0);
    PyFinding *f;
    const char *src = "def f():\n    x = 1\n    y = g()\n    return 0\n";
    u32 n = inspect(a, src, PY_INSPECT_UNUSED_VARIABLE, &f);
    CHECK_EQ(n, 2);
    CHECK_STR(f[0].message, S("Local variable 'x' is assigned but never used"));
    CHECK_EQ(f[0].severity, 2);
    CHECK_EQ(f[0].fix_count, 2);
    CHECK_STR(apply(a, str_from_cstr(src), f[0].fixes[0].edits, f[0].fixes[0].count),
              S("def f():\n    y = g()\n    return 0\n"));
    // A call keeps running.
    CHECK_STR(apply(a, str_from_cstr(src), f[1].fixes[0].edits, f[1].fixes[0].count),
              S("def f():\n    x = 1\n    g()\n    return 0\n"));
    CHECK_STR(apply(a, str_from_cstr(src), f[1].fixes[1].edits, f[1].fixes[1].count),
              S("def f():\n    x = 1\n    _ = g()\n    return 0\n"));
    // A call inside the value keeps it too.
    CHECK_STR(fixed(a, "def f():\n    x = 1 + g()\n    return 0\n", PY_INSPECT_UNUSED_VARIABLE, 0),
              S("def f():\n    1 + g()\n    return 0\n"));
    // The only statement becomes pass.
    CHECK_STR(fixed(a, "def f():\n    x = 1\n", PY_INSPECT_UNUSED_VARIABLE, 0),
              S("def f():\n    pass\n"));
    // Tuples are renamed only.
    n = inspect(a, "def f():\n    a, b = g()\n    return a\n", PY_INSPECT_UNUSED_VARIABLE, &f);
    CHECK_EQ(n, 1);
    CHECK_EQ(f[0].fix_count, 1);
    // Read by a closure, global, underscore, module level, locals(), augmented.
    CHECK_EQ(
        inspect(a, "def f():\n    x = 1\n    return lambda: x\n", PY_INSPECT_UNUSED_VARIABLE, &f),
        0);
    CHECK_EQ(inspect(a, "def f():\n    global x\n    x = 1\n", PY_INSPECT_UNUSED_VARIABLE, &f), 0);
    CHECK_EQ(inspect(a, "def f():\n    _x = 1\n", PY_INSPECT_UNUSED_VARIABLE, &f), 0);
    CHECK_EQ(inspect(a, "x = 1\n", PY_INSPECT_UNUSED_VARIABLE, &f), 0);
    CHECK_EQ(
        inspect(a, "def f():\n    x = 1\n    return locals()\n", PY_INSPECT_UNUSED_VARIABLE, &f),
        0);
    CHECK_EQ(inspect(a, "def f():\n    x = 0\n    for i in r:\n        x += i\n    return x\n",
                     PY_INSPECT_UNUSED_VARIABLE, &f),
             0);
    CHECK_EQ(inspect(a, "def f():\n    x = 1\n    def g():\n        nonlocal x\n        return x\n",
                     PY_INSPECT_UNUSED_VARIABLE, &f),
             0);
    arena_free(a);
}

TEST(pyinspect_unreachable_code_and_redeclarations) {
    Arena *a = arena_new(0);
    PyFinding *f;
    const char *src = "def f(x):\n    return x\n    print(x)\n    x += 1\n";
    u32 n = inspect(a, src, PY_INSPECT_UNREACHABLE, &f);
    CHECK_EQ(n, 1);
    CHECK_STR(str_sub(str_from_cstr(src), f[0].start, f[0].end), S("print(x)\n    x += 1"));
    CHECK_STR(fixed(a, src, PY_INSPECT_UNREACHABLE, 0), S("def f(x):\n    return x\n"));
    CHECK_EQ(inspect(a, "for i in r:\n    if i:\n        continue\n        i\n    raise E\n",
                     PY_INSPECT_UNREACHABLE, &f),
             1);
    CHECK_EQ(inspect(a, "def f(x):\n    if x:\n        return 1\n    return 2\n",
                     PY_INSPECT_UNREACHABLE, &f),
             0);
    CHECK_EQ(
        inspect(a, "def f():\n    return 1\n    # only a comment\n", PY_INSPECT_UNREACHABLE, &f),
        0);

    src = "def f():\n    pass\n\ndef f():\n    return 1\n";
    n = inspect(a, src, PY_INSPECT_REDECLARED, &f);
    CHECK_EQ(n, 1);
    CHECK_STR(f[0].message, S("Redeclared 'f' defined above without usage"));
    CHECK_STR(fixed(a, src, PY_INSPECT_REDECLARED, 0), S("\ndef f():\n    return 1\n"));
    CHECK_EQ(inspect(a, "def f(): pass\nf()\ndef f(): pass\n", PY_INSPECT_REDECLARED, &f), 0);
    CHECK_EQ(inspect(a,
                     "class A:\n    @property\n    def x(self): pass\n    @x.setter\n    def "
                     "x(self, v): pass\n",
                     PY_INSPECT_REDECLARED, &f),
             0);
    CHECK_EQ(inspect(a, "class A: pass\nclass A: pass\n", PY_INSPECT_REDECLARED, &f), 1);
    arena_free(a);
}

TEST(pyinspect_mutable_defaults_and_none_comparisons) {
    Arena *a = arena_new(0);
    PyFinding *f;
    const char *src = "def f(a, b=[], *, c: dict = {}):\n    \"\"\"Doc.\"\"\"\n    return b\n";
    u32 n = inspect(a, src, PY_INSPECT_MUTABLE_DEFAULT, &f);
    CHECK_EQ(n, 2);
    CHECK_STR(fixed(a, src, PY_INSPECT_MUTABLE_DEFAULT, 0),
              S("def f(a, b=None, *, c: dict = {}):\n    \"\"\"Doc.\"\"\"\n    if b is None:\n"
                "        b = []\n    return b\n"));
    // The test goes before the first statement, not the last.
    CHECK_STR(fixed(a, "def f(b=[]):\n    x = 1\n    return b\n", PY_INSPECT_MUTABLE_DEFAULT, 0),
              S("def f(b=None):\n    if b is None:\n        b = []\n    x = 1\n    return b\n"));
    CHECK_EQ(inspect(a, "def f(a=list(), b=set(), c=(), d=None, e=0):\n    pass\n",
                     PY_INSPECT_MUTABLE_DEFAULT, &f),
             2);
    // The body on the def's line: reported, not fixed.
    n = inspect(a, "def f(a=[]): return a\n", PY_INSPECT_MUTABLE_DEFAULT, &f);
    CHECK_EQ(n, 1);
    CHECK_EQ(f[0].fix_count, 0);

    CHECK_STR(fixed(a, "if x == None:\n    pass\n", PY_INSPECT_NONE_COMPARISON, 0),
              S("if x is None:\n    pass\n"));
    CHECK_STR(fixed(a, "y = None != x\n", PY_INSPECT_NONE_COMPARISON, 0), S("y = None is not x\n"));
    CHECK_EQ(inspect(a, "x is None\nx == 0\na == b == None\n", PY_INSPECT_NONE_COMPARISON, &f), 0);
    arena_free(a);
}

TEST(pyinspect_shadowed_builtins_and_undefined_names) {
    Arena *a = arena_new(0);
    PyFinding *f;
    const char *src = "def f(list):\n    return [x for x in list]\n";
    u32 n = inspect(a, src, PY_INSPECT_SHADOWED_BUILTIN, &f);
    CHECK_EQ(n, 1);
    CHECK_STR(f[0].message, S("Shadows built-in name 'list'"));
    CHECK_STR(fixed(a, src, PY_INSPECT_SHADOWED_BUILTIN, 0),
              S("def f(list_):\n    return [x for x in list_]\n"));
    // At the top of a module, reported but not renamed; class attributes are not shadows.
    n = inspect(a, "id = 3\nclass A:\n    type = 1\n    def id(self): pass\n",
                PY_INSPECT_SHADOWED_BUILTIN, &f);
    CHECK_EQ(n, 1);
    CHECK_EQ(f[0].fix_count, 0);
    CHECK_EQ(inspect(a, "def f():\n    str_ = 1\n    str = 2\n    return str\n",
                     PY_INSPECT_SHADOWED_BUILTIN, &f),
             1);
    CHECK_EQ(f[0].fix_count, 0); // str_ is taken

    n = inspect(a, "def f():\n    return undefined_thing + len([])\n", PY_INSPECT_UNDEFINED_NAME,
                &f);
    CHECK_EQ(n, 1);
    CHECK_STR(f[0].message, S("Unresolved reference 'undefined_thing'"));
    CHECK_EQ(f[0].severity, 1);
    // Bound later, in a class, by a comprehension, a walrus, an except, a match, a global.
    const char *fine[] = {
        "def f():\n    return later\nlater = 1\n",
        "class A:\n    x = 1\n    y = x\n",
        "y = [i for i in range(3) if i]\n",
        "if (n := 10) > 5:\n    print(n)\n",
        "try:\n    pass\nexcept Exception as e:\n    print(e)\n",
        "p = 1\nmatch p:\n    case Point(x=px):\n        print(px)\nclass Point: pass\n",
        "def f():\n    global g\n    g = 1\ndef h():\n    return g\n",
        "def f(*args, **kw):\n    return args, kw\n",
        "import a.b\na.b.c\n",
        "with open('p') as fh:\n    fh\n",
        "print(__file__, __name__)\n",
        "try:\n    unicode\nexcept NameError:\n    unicode = str\n",
        "lambda q: q\n",
        "d = {}\nfor k, v in d.items(): print(k, v)\n",
        "type Alias = list[int]\nAlias\n",
        "def f[T](x: T) -> T:\n    return x\n",
    };
    for (usize i = 0; i < ARRAY_LEN(fine); i++) {
        n = inspect(a, fine[i], PY_INSPECT_UNDEFINED_NAME, &f);
        if (n) test_fail(__FILE__, __LINE__, "%s: %.*s", fine[i], STR_ARG(f[0].message));
    }
    // What cannot be known turns the inspection off.
    CHECK_EQ(inspect(a, "from x import *\nfoo\n", PY_INSPECT_UNDEFINED_NAME, &f), 0);
    CHECK_EQ(inspect(a, "exec('foo = 1')\nfoo\n", PY_INSPECT_UNDEFINED_NAME, &f), 0);
    CHECK_EQ(inspect(a, "def f(:\nfoo\n", PY_INSPECT_UNDEFINED_NAME, &f), 0);
    // A method does not see its class's names.
    CHECK_EQ(inspect(a, "class A:\n    x = 1\n    def m(self):\n        return x\n",
                     PY_INSPECT_UNDEFINED_NAME, &f),
             0);
    // A class in a match pattern is read: unknown, it is reported; imported, the import is used.
    CHECK_EQ(inspect(a, "p = 1\nmatch p:\n    case Nope():\n        pass\n",
                     PY_INSPECT_UNDEFINED_NAME, &f),
             1);
    CHECK_EQ(inspect(a, "from m import Point\nmatch 1:\n    case Point():\n        pass\n",
                     PY_INSPECT_UNUSED_IMPORT, &f),
             0);
    CHECK_EQ(inspect(a,
                     "import enum\nmatch 1:\n    case enum.Color.RED | P(x=px) as s:\n"
                     "        print(px, s)\nclass P: pass\n",
                     PY_INSPECT_UNUSED_IMPORT, &f),
             0);
    CHECK_EQ(inspect(a,
                     "match 1:\n    case P(x=px, y=[a, *rest]) if a:\n        print(px, rest)\n"
                     "class P: pass\n",
                     PY_INSPECT_UNDEFINED_NAME, &f),
             0);
    // Only a try that catches NameError, Exception or everything guards a read.
    CHECK_EQ(inspect(a, "try:\n    nope\nexcept ImportError:\n    pass\n",
                     PY_INSPECT_UNDEFINED_NAME, &f),
             1);
    CHECK_EQ(inspect(a, "try:\n    nope\nexcept:\n    pass\n", PY_INSPECT_UNDEFINED_NAME, &f), 0);
    // Python 2's names are known; others are not.
    CHECK_EQ(inspect(a, "xrange(3)\ncoerce(1, 2)\nnope\n", PY_INSPECT_UNDEFINED_NAME, &f), 1);
    // A print statement anywhere says Python 2.
    CHECK_EQ(inspect(a, "x = 1\ndef f():\n    print 'a'\nnope\n", PY_INSPECT_UNDEFINED_NAME, &f),
             0);
    arena_free(a);
}

TEST(pyinspect_shadowing_binds_of_every_kind) {
    Arena *a = arena_new(0);
    PyFinding *f;
    const char *src = "def f(id):\n    for list in x: pass\n    with g() as dict: pass\n"
                      "    (set := 1)\n    import json as hash\n    class type: pass\n"
                      "    def map(): pass\n    try: pass\n    except E as str: pass\n"
                      "    tuple = 1\n";
    CHECK_EQ(inspect(a, src, PY_INSPECT_SHADOWED_BUILTIN, &f), 9);
    // Once per scope: again in the same scope is the same shadow, in another a new one.
    CHECK_EQ(
        inspect(a, "list = 1\nlist = 2\ndef f():\n    list = 3\n", PY_INSPECT_SHADOWED_BUILTIN, &f),
        2);
    // The renames are made in the order of the text, whatever order Python reads them in.
    CHECK_STR(fixed(a, "def f(list):\n    list = list + [1]\n    return list\n",
                    PY_INSPECT_SHADOWED_BUILTIN, 0),
              S("def f(list_):\n    list_ = list_ + [1]\n    return list_\n"));
    arena_free(a);
}

TEST(pyinspect_all_together_sorted_and_switchable) {
    Arena *a = arena_new(0);
    PyFinding *f;
    const char *src = "import os\ndef f(x=[]):\n    y = 1\n    return x == None\n";
    u32 n = py_inspect(a, str_from_cstr(src), PY_INSPECT_ALL, &f);
    CHECK_EQ(n, 4);
    for (u32 i = 1; i < n; i++) CHECK(f[i - 1].start <= f[i].start);
    CHECK_EQ(count_kind(f, n, PY_INSPECT_UNUSED_IMPORT), 1);
    CHECK_EQ(
        py_inspect(a, str_from_cstr(src), PY_INSPECT_ALL & ~(1u << PY_INSPECT_UNUSED_IMPORT), &f),
        3);
    CHECK_EQ(py_inspect(a, str_from_cstr(src), 0, &f), 0);
    CHECK_STR(str_from_cstr(py_inspection_name(PY_INSPECT_MUTABLE_DEFAULT)), S("mutable-default"));
    CHECK_STR(str_from_cstr(py_inspection_name(PY_INSPECTION_COUNT)), S(""));
    CHECK_EQ(py_inspect(a, S(""), PY_INSPECT_ALL, &f), 0);
    arena_free(a);
}

// --- Extract Method --------------------------------------------------------------------

// The selection is marked with « and ».
static bool extract(Arena *a, const char *marked, const char *name, Str *out, Str *error) {
    Str m = str_from_cstr(marked);
    usize s = str_find(m, S("«")), e = str_find(m, S("»"));
    Str text = str_concat(a, str_sub(m, 0, s), str_sub(m, s + 2, e));
    text = str_concat(a, text, str_sub(m, e + 2, m.len));
    Replacement *r;
    u32 n;
    bool ok = py_extract_method(a, text, (u32)s, (u32)e - 2, str_from_cstr(name), &r, &n, error);
    *out = ok ? apply(a, text, r, n) : S("");
    return ok;
}

#define CHECK_EXTRACT(marked, name, want)                                                          \
    do {                                                                                           \
        Str got_, err_;                                                                            \
        bool ok_ = extract(a, marked, name, &got_, &err_);                                         \
        if (!ok_) test_fail(__FILE__, __LINE__, "refused: %.*s", STR_ARG(err_));                   \
        CHECK_STR(got_, S(want));                                                                  \
    } while (0)

#define CHECK_REFUSED(marked, why)                                                                 \
    do {                                                                                           \
        Str got_, err_;                                                                            \
        CHECK(!extract(a, marked, "g", &got_, &err_));                                             \
        if (str_find(err_, S(why)) >= err_.len)                                                    \
            test_fail(__FILE__, __LINE__, "reason: %.*s", STR_ARG(err_));                          \
    } while (0)

TEST(pyrefactor_extract_statements_with_parameters_and_results) {
    Arena *a = arena_new(0);
    CHECK_EXTRACT("def f(a, b):\n    c = a + 1\n    «d = c * b\n    e = d - a»\n    return e\n",
                  "g",
                  "def f(a, b):\n    c = a + 1\n    e = g(c, b, a)\n    return e\n\n\n"
                  "def g(c, b, a):\n    d = c * b\n    e = d - a\n    return e\n");
    // Two results, none read after: nothing returned.
    CHECK_EXTRACT("def f():\n    «x = 1\n    y = 2»\n    return x + y\n", "g",
                  "def f():\n    x, y = g()\n    return x + y\n\n\ndef g():\n    x = 1\n    y = "
                  "2\n    return x, y\n");
    CHECK_EXTRACT("def f():\n    «print(1)»\n", "g",
                  "def f():\n    g()\n\n\ndef g():\n    print(1)\n");
    // A variable carried around a loop is both passed and returned.
    CHECK_EXTRACT("def f(xs):\n    total = 0\n    for x in xs:\n        «total = total + x»\n    "
                  "return total\n",
                  "add",
                  "def f(xs):\n    total = 0\n    for x in xs:\n        total = add(total, x)\n    "
                  "return total\n\n\n"
                  "def add(total, x):\n    total = total + x\n    return total\n");
    // Nested blocks are moved with their indentation.
    CHECK_EXTRACT("def f(x):\n    «if x:\n        x = 2\n    else:\n        x = 3»\n    return x\n",
                  "g",
                  "def f(x):\n    x = g(x)\n    return x\n\n\ndef g(x):\n    if x:\n        x = "
                  "2\n    else:\n        x = 3\n    return x\n");
    arena_free(a);
}

TEST(pyrefactor_extract_expressions_methods_and_module_code) {
    Arena *a = arena_new(0);
    CHECK_EXTRACT("def f(a, b):\n    return «a * b + 1»\n", "g",
                  "def f(a, b):\n    return g(a, b)\n\n\ndef g(a, b):\n    return a * b + 1\n");
    CHECK_EXTRACT("class A:\n    def m(self, n):\n        «self.n = n * 2»\n", "set_n",
                  "class A:\n    def m(self, n):\n        self.set_n(n)\n\n    def set_n(self, "
                  "n):\n        self.n = n * 2\n");
    CHECK_EXTRACT("class A:\n    @staticmethod\n    def m(n):\n        return «n + 1»\n", "inc",
                  "class A:\n    @staticmethod\n    def m(n):\n        return A.inc(n)\n\n    "
                  "@staticmethod\n    def inc(n):\n        return n + 1\n");
    CHECK_EXTRACT("class A:\n    @classmethod\n    def m(cls):\n        return «cls()»\n", "make",
                  "class A:\n    @classmethod\n    def m(cls):\n        return cls.make()\n\n    "
                  "@classmethod\n    def make(cls):\n        return cls()\n");
    CHECK_EXTRACT("async def f(c):\n    «r = await c.get()»\n    return r\n", "fetch",
                  "async def f(c):\n    r = await fetch(c)\n    return r\n\n\nasync def "
                  "fetch(c):\n    r = await c.get()\n    return r\n");
    CHECK_EXTRACT("x = 1\n«y = x + 1»\nprint(y)\n", "g",
                  "x = 1\ndef g(x):\n    y = x + 1\n    return y\n\n\ny = g(x)\nprint(y)\n");
    // A global declared in the function goes with the code.
    CHECK_EXTRACT("count = 0\ndef f():\n    global count\n    «count = count + 1»\n", "g",
                  "count = 0\ndef f():\n    global count\n    g()\n\n\ndef g():\n    global "
                  "count\n    count = count + 1\n");
    // Code moved into a function goes in a level, but not the inside of a string over lines.
    CHECK_EXTRACT("«x = \"\"\"a\nb\"\"\"»\nprint(x)\n", "g",
                  "def g():\n    x = \"\"\"a\nb\"\"\"\n    return x\n\n\nx = g()\nprint(x)\n");
    // A comprehension's own names are not parameters; a nested function's reads are.
    CHECK_EXTRACT(
        "def f(xs, k):\n    return «[x * k for x in xs]»\n", "g",
        "def f(xs, k):\n    return g(xs, k)\n\n\ndef g(xs, k):\n    return [x * k for x in xs]\n");
    arena_free(a);
}

TEST(pyrefactor_extract_refuses_what_a_call_cannot_do) {
    Arena *a = arena_new(0);
    CHECK_REFUSED("def f(x):\n    «if x:\n        return 1»\n    return 2\n", "return");
    CHECK_REFUSED("def f(x):\n    «yield x»\n", "yields");
    CHECK_REFUSED("def f(xs):\n    for x in xs:\n        «break»\n", "breaks out of");
    CHECK_REFUSED("def f(xs):\n    for x in xs:\n        «continue»\n", "continues");
    CHECK_REFUSED("def f():\n    «global y\n    y = 1»\n", "global");
    CHECK_REFUSED(
        "def f():\n    x = 1\n    def g():\n        nonlocal x\n        «x = 2»\n    return g\n",
        "nonlocal");
    CHECK_REFUSED("def f(x):\n    return x «+ 1»\n", "whole");
    CHECK_REFUSED("def f():\n    «x» = 1\n", "whole");
    CHECK_REFUSED("class A:\n    «x = 1»\n", "class body");
    CHECK_REFUSED("f = lambda x: «x + 1»\n", "lambda");
    CHECK_REFUSED("def f(:\n    «x = 1»\n", "syntax error");
    CHECK_REFUSED("def f():\n    «»\n", "select");
    CHECK_REFUSED("def f(n):\n    return «(m := n)»\n", ":=");
    // A loop broken inside the selection is fine.
    Str got, err;
    CHECK(extract(a, "def f(xs):\n    «for x in xs:\n        break»\n", "g", &got, &err));
    // Names: invalid, taken.
    CHECK(!extract(a, "def f():\n    «print(1)»\n", "class", &got, &err));
    CHECK(!extract(a, "def f():\n    «print(1)»\n", "f", &got, &err));
    CHECK(str_find(err, S("already defined")) < err.len);
    // With no name, only whether it can.
    CHECK(extract(a, "def f():\n    «print(1)»\n", "", &got, &err));
    arena_free(a);
}

// --- Change Signature ----------------------------------------------------------------------

static Str change_text(Arena *a, const PyChanges *c, const PyFileText *files, u32 file) {
    for (u32 i = 0; i < c->count; i++)
        if (c->files[i].file == file)
            return apply(a, files[file].text, c->files[i].edits, c->files[i].count);
    return files[file].text;
}

TEST(pyrefactor_signature_reads_parameters) {
    Arena *a = arena_new(0);
    PySignature sig;
    Str err;
    Str src = S("class A:\n    def m(self, a: int, b=2, *rest, **kw):\n        pass\n");
    CHECK(py_signature_at(a, src, 40, &sig, &err));
    CHECK_STR(sig.name, S("m"));
    CHECK_STR(sig.class_name, S("A"));
    CHECK_STR(sig.self_name, S("self"));
    CHECK_EQ(sig.count, 4);
    CHECK_STR(sig.params[0].annotation, S("int"));
    CHECK_STR(sig.params[1].default_value, S("2"));
    CHECK_EQ(sig.params[2].kind, PY_PARAM_ARGS);
    CHECK_EQ(sig.params[3].kind, PY_PARAM_KWARGS);
    CHECK(!py_signature_at(a, S("def f(a, *, b): pass\n"), 3, &sig, &err));
    CHECK(!py_signature_at(a, S("x = 1\n"), 2, &sig, &err));
    CHECK(py_signature_at(a, S("@staticmethod\ndef f(a): pass\n"), 20, &sig, &err));
    CHECK_EQ(sig.count, 1);
    arena_free(a);
}

TEST(pyrefactor_change_signature_updates_calls_across_files) {
    Arena *a = arena_new(0);
    PyFileText files[] = {
        {S("pkg/__init__.py"), S("")},
        {S("pkg/util.py"), S("def area(w, h, unit='m'):\n    return w * h\n\nx = area(2, 3)\n")},
        {S("main.py"), S("from pkg.util import area as a2\nimport pkg.util\nfrom pkg import util\n"
                         "a2(1, h=2)\npkg.util.area(w=1, h=2, unit='cm')\nutil.area(*xs)\n"
                         "obj.area(1, 2)\n")},
    };
    // area(h, w, scale=1): swapped, `unit` removed, a new one with a default.
    PyNewParam np[] = {
        {S("h"), {0}, {0}, 1, {0}}, {S("w"), {0}, {0}, 0, {0}}, {S("scale"), {0}, S("1"), -1, {0}}};
    PyChanges c;
    Str err;
    CHECK(py_change_signature(a, files, 3, 1, 4, np, 3, &c, &err));
    CHECK_STR(change_text(a, &c, files, 1),
              S("def area(h, w, scale=1):\n    return w * h\n\nx = area(3, 2)\n"));
    CHECK_STR(change_text(a, &c, files, 2),
              S("from pkg.util import area as a2\nimport pkg.util\nfrom pkg import util\n"
                "a2(h=2, w=1)\npkg.util.area(h=2, w=1)\nutil.area(*xs)\nobj.area(1, 2)\n"));
    CHECK_EQ(c.problem_count, 1);
    CHECK(str_find(c.problems[0], S("main.py:6")) == 0);
    arena_free(a);
}

TEST(pyrefactor_change_signature_renames_adds_and_refuses) {
    Arena *a = arena_new(0);
    PyFileText files[] = {
        {S("m.py"), S("def f(a, b):\n    return a + b\n\nf(1, 2)\nf(f(1, 2), b=3)\n")}};
    PyNewParam np[] = {{S("x"), {0}, {0}, 0, {0}},
                       {S("b"), {0}, {0}, 1, {0}},
                       {S("c"), S("int"), {0}, -1, S("0")}};
    PyChanges c;
    Str err;
    CHECK(py_change_signature(a, files, 1, 0, 0, np, 3, &c, &err));
    CHECK_STR(change_text(a, &c, files, 0),
              S("def f(x, b, c: int):\n    return x + b\n\nf(1, 2, 0)\nf(f(1, 2, 0), b=3, c=0)\n"));
    // Removing a parameter still in use.
    PyNewParam keep_a[] = {{S("a"), {0}, {0}, 0, {0}}};
    CHECK(!py_change_signature(a, files, 1, 0, 0, keep_a, 1, &c, &err));
    CHECK(str_find(err, S("b is still used")) < err.len);
    // A new parameter with nothing to give it.
    PyNewParam bare[] = {
        {S("a"), {0}, {0}, 0, {0}}, {S("b"), {0}, {0}, 1, {0}}, {S("z"), {0}, {0}, -1, {0}}};
    CHECK(!py_change_signature(a, files, 1, 0, 0, bare, 3, &c, &err));
    // No default after a default.
    PyNewParam order[] = {{S("a"), {0}, S("1"), 0, {0}}, {S("b"), {0}, {0}, 1, {0}}};
    CHECK(!py_change_signature(a, files, 1, 0, 0, order, 2, &c, &err));
    // Duplicates, bad names, a name the body has.
    PyNewParam dup[] = {{S("a"), {0}, {0}, 0, {0}}, {S("a"), {0}, {0}, 1, {0}}};
    CHECK(!py_change_signature(a, files, 1, 0, 0, dup, 2, &c, &err));
    PyNewParam twice[] = {
        {S("a"), {0}, {0}, 0, {0}}, {S("b"), {0}, {0}, 1, {0}}, {S("c"), {0}, {0}, 1, {0}}};
    CHECK(!py_change_signature(a, files, 1, 0, 0, twice, 3, &c, &err));
    CHECK(str_find(err, S("listed twice")) < err.len);
    // `n += 1` reads and assigns n at one place: renamed once.
    PyFileText aug[] = {{S("m.py"), S("def f(n):\n    n += 1\n    return n\n")}};
    PyNewParam renamed[] = {{S("m"), {0}, {0}, 0, {0}}};
    CHECK(py_change_signature(a, aug, 1, 0, 0, renamed, 1, &c, &err));
    CHECK_STR(change_text(a, &c, aug, 0), S("def f(m):\n    m += 1\n    return m\n"));
    PyNewParam bad[] = {{S("1x"), {0}, {0}, 0, {0}}, {S("b"), {0}, {0}, 1, {0}}};
    CHECK(!py_change_signature(a, files, 1, 0, 0, bad, 2, &c, &err));
    // Letters of any script are allowed (U+0100 is C4 80 in UTF-8).
    PyNewParam wide[] = {{S("x\xc4\x80"), {0}, {0}, 0, {0}}, {S("b"), {0}, {0}, 1, {0}}};
    CHECK(py_change_signature(a, files, 1, 0, 0, wide, 2, &c, &err));
    PyFileText local[] = {{S("m.py"), S("def f(a):\n    t = 1\n    return a + t\n")}};
    PyNewParam taken[] = {{S("t"), {0}, {0}, 0, {0}}};
    CHECK(!py_change_signature(a, local, 1, 0, 0, taken, 1, &c, &err));
    arena_free(a);
}

TEST(pyrefactor_change_signature_of_methods) {
    Arena *a = arena_new(0);
    PyFileText files[] = {
        {S("shapes.py"),
         S("class Box:\n    def grow(self, by, times=1):\n        return self.grow(by)\n\n"
           "Box.grow(b, 2, times=3)\n")},
        {S("use.py"), S("from shapes import Box\nBox().grow(1)\nBox.grow(b, 1)\n")},
    };
    PyNewParam np[] = {{S("times"), {0}, S("1"), 1, {0}}, {S("by"), {0}, S("0"), 0, {0}}};
    PyChanges c;
    Str err;
    CHECK(py_change_signature(a, files, 2, 0, 20, np, 2, &c, &err));
    CHECK_STR(
        change_text(a, &c, files, 0),
        S("class Box:\n    def grow(self, times=1, by=0):\n        return self.grow(by=by)\n\n"
          "Box.grow(b, times=3, by=2)\n"));
    CHECK_STR(change_text(a, &c, files, 1),
              S("from shapes import Box\nBox().grow(1)\nBox.grow(b, by=1)\n"));
    CHECK_EQ(c.problem_count, 1); // Box().grow: the object is not known
    arena_free(a);
}

// --- Move ---------------------------------------------------------------------------------

static Str created_text(const PyChanges *c) {
    for (u32 i = 0; i < c->count; i++)
        if (c->files[i].file == UINT32_MAX) return c->files[i].edits[0].text;
    return S("");
}

TEST(pyrefactor_move_to_a_new_module) {
    Arena *a = arena_new(0);
    PyFileText files[] = {
        {S("app/__init__.py"), S("")},
        {S("app/core.py"), S("import os\nfrom .base import Base\n\nLIMIT = 3\n\n\n"
                             "def helper(p):\n    return os.path.join(p, str(LIMIT))\n\n\n"
                             "def other():\n    return helper('x')\n")},
        {S("main.py"),
         S("from app.core import helper, other\nimport app.core\nhelper(1)\napp.core.helper(2)\n")},
        {S("app/rel.py"), S("from .core import helper\n")},
    };
    PyChanges c;
    Str err;
    Str name;
    CHECK(py_movable_at(a, files[1].text, 60, &name, &err));
    CHECK_STR(name, S("helper"));
    CHECK(py_move(a, files, 4, 1, 60, S("app/paths.py"), &c, &err));
    CHECK_STR(created_text(&c), S("import os\nfrom app.core import LIMIT\n\n\ndef helper(p):\n    "
                                  "return os.path.join(p, str(LIMIT))\n"));
    CHECK_STR(change_text(a, &c, files, 1),
              S("import os\nfrom .base import Base\nfrom app.paths import helper\n\nLIMIT = 3\n\n\n"
                "def other():\n    return helper('x')\n"));
    CHECK_STR(change_text(a, &c, files, 2),
              S("from app.core import other\nfrom app.paths import helper\nimport app.core\n"
                "import app.paths\nhelper(1)\napp.paths.helper(2)\n"));
    CHECK_STR(change_text(a, &c, files, 3), S("from app.paths import helper\n"));
    CHECK_EQ(c.problem_count, 1); // the two modules import each other
    arena_free(a);
}

TEST(pyrefactor_move_takes_the_from_imports_it_needs) {
    Arena *a = arena_new(0);
    PyFileText files[] = {
        {S("core.py"),
         S("from os.path import join\n\n\ndef helper(p):\n    return join(p, 'x')\n")},
    };
    PyChanges c;
    Str err;
    CHECK(py_move(a, files, 1, 0, 30, S(" ./paths.py"), &c, &err)); // as typed
    CHECK_STR(created_text(&c),
              S("from os.path import join\n\n\ndef helper(p):\n    return join(p, 'x')\n"));
    for (u32 i = 0; i < c.count; i++)
        if (c.files[i].file == UINT32_MAX) CHECK_STR(c.files[i].path, S("paths.py"));
    arena_free(a);
}

TEST(pyrefactor_move_to_an_existing_module_and_refusals) {
    Arena *a = arena_new(0);
    PyFileText files[] = {
        {S("a.py"),
         S("import json\n\n\nclass Thing:\n    def dump(self):\n        return json.dumps(1)\n")},
        {S("b.py"), S("\"\"\"Doc.\"\"\"\nimport sys\nfrom a import Thing\n\nThing()\n")},
    };
    PyChanges c;
    Str err;
    CHECK(py_move(a, files, 2, 0, 20, S("b.py"), &c, &err));
    CHECK_STR(change_text(a, &c, files, 0), S("import json\n\n\n"));
    CHECK_STR(change_text(a, &c, files, 1),
              S("\"\"\"Doc.\"\"\"\nimport sys\nimport json\n\nThing()\n\n\nclass Thing:\n    def "
                "dump(self):\n"
                "        return json.dumps(1)\n"));
    CHECK(!py_move(a, files, 2, 0, 2, S("b.py"), &c, &err));       // not in a definition
    CHECK(!py_move(a, files, 2, 0, 20, S("a.py"), &c, &err));      // the same module
    CHECK(!py_move(a, files, 2, 0, 20, S("b.txt"), &c, &err));     // not Python
    CHECK(!py_move(a, files, 2, 0, 20, S("../x.py"), &c, &err));   // outside
    CHECK(!py_move(a, files, 2, 0, 20, S("my-mod.py"), &c, &err)); // not importable
    PyFileText clash[] = {{S("a.py"), S("def f(): pass\n")}, {S("b.py"), S("def f(): pass\n")}};
    CHECK(!py_move(a, clash, 2, 0, 5, S("b.py"), &c, &err));
    CHECK(str_find(err, S("already defines")) < err.len);
    arena_free(a);
}

TEST(pyrefactor_module_names) {
    Arena *a = arena_new(0);
    PyFileText files[] = {{S("src/pkg/__init__.py"), {0}},
                          {S("src/pkg/sub/__init__.py"), {0}},
                          {S("src/pkg/sub/m.py"), {0}},
                          {S("tool.py"), {0}}};
    CHECK_STR(py_module_name(a, files, 4, S("src/pkg/sub/m.py")), S("pkg.sub.m"));
    CHECK_STR(py_module_name(a, files, 4, S("src/pkg/__init__.py")), S("pkg"));
    CHECK_STR(py_module_name(a, files, 4, S("tool.py")), S("tool"));
    CHECK_STR(py_module_name(a, files, 4, S("scripts/run.py")), S("run"));
    arena_free(a);
}

// --- postfix templates and contexts ---------------------------------------------------------

static const PyPostfix *postfix(Arena *a, const char *text, const char *key, u32 nth, u32 *count) {
    PyPostfix *p;
    Str t = str_from_cstr(text);
    u32 n = py_postfix(a, t, (u32)t.len, &p);
    *count = n;
    for (u32 i = 0; i < n; i++)
        if (str_eq(p[i].key, str_from_cstr(key)) && nth-- == 0) return &p[i];
    return NULL;
}

TEST(postfix_python_templates_around_the_expression) {
    Arena *a = arena_new(0);
    u32 n;
    const PyPostfix *p = postfix(a, "def f(items):\n    items.for", "for", 0, &n);
    CHECK(p != NULL);
    if (p) {
        CHECK_STR(p->expression, S("items"));
        CHECK_STR(p->body, S("for ${1:item} in items:\n\t$0"));
        CHECK_STR(p->description, S("for item in items:"));
        CHECK_EQ(p->start, 18);
    }
    CHECK(postfix(a, "x = items.for", "for", 0, &n) == NULL); // not a statement
    p = postfix(a, "x = a.b(c).len", "len", 0, &n);
    CHECK(p && str_eq(p->expression, S("a.b(c)")));
    // a + b.not: `b`, or the whole sum in parentheses.
    p = postfix(a, "y = a or b.not", "not", 0, &n);
    CHECK(p && str_eq(p->body, S("not b$0")));
    p = postfix(a, "y = a or b.not", "not", 1, &n);
    CHECK(p && str_eq(p->body, S("not (a or b)$0")));
    // Only keys that begin with what was typed; none after a number or a space.
    CHECK(postfix(a, "x.as", "assert", 0, &n) != NULL); // a key's first letter
    postfix(a, "x.isn", "isnone", 0, &n);
    CHECK_EQ(n, 1);
    postfix(a, "x = 1.", "par", 0, &n);
    CHECK_EQ(n, 0);
    postfix(a, "x = a .par", "par", 0, &n);
    CHECK_EQ(n, 0);
    postfix(a, "par", "par", 0, &n);
    CHECK_EQ(n, 0);
    // Snippet syntax in the expression is escaped.
    p = postfix(a, "'$x}'.print", "print", 0, &n);
    CHECK(p && str_eq(p->body, S("print('\\$x\\}')$0")));
    // An attribute's name is not an expression of its own.
    postfix(a, "y = g(x).h.par", "par", 0, &n);
    CHECK_EQ(n, 1);
    arena_free(a);
}

TEST(postfix_template_contexts) {
    Str src = S("import os\nclass A:\n    pr\n    def m(self):\n        x = it\n        # co\n"
                "        s = 'st'\nma\n");
    u32 at = (u32)str_find(src, S("pr"));
    CHECK_EQ(py_template_context(src, at),
             PY_CONTEXT_STATEMENT | PY_CONTEXT_EXPRESSION | PY_CONTEXT_CLASS);
    CHECK_EQ(py_template_context(src, (u32)str_find(src, S("it"))), PY_CONTEXT_EXPRESSION);
    CHECK_EQ(py_template_context(src, (u32)str_find(src, S("co"))), PY_CONTEXT_COMMENT);
    CHECK_EQ(py_template_context(src, (u32)str_find(src, S("st'"))), PY_CONTEXT_STRING);
    CHECK_EQ(py_template_context(src, (u32)str_find(src, S("ma\n"))),
             PY_CONTEXT_STATEMENT | PY_CONTEXT_EXPRESSION | PY_CONTEXT_TOPLEVEL);
    CHECK_EQ(py_template_context(src, (u32)str_find(src, S("x ="))),
             PY_CONTEXT_STATEMENT | PY_CONTEXT_EXPRESSION);
    CHECK_EQ(py_template_context(src, 9999), 0);
    // Before a comment's "#" is not in it; a comment that ends the text is.
    CHECK(!(py_template_context(src, (u32)str_find(src, S("# co"))) & PY_CONTEXT_COMMENT));
    CHECK_EQ(py_template_context(S("x = 1\n# ma"), 10), PY_CONTEXT_COMMENT);
    CHECK_EQ(py_template_context(S("x = 1\n#"), 7), PY_CONTEXT_COMMENT);
    CHECK_EQ(py_template_context(S("s = '#'"), 7), PY_CONTEXT_EXPRESSION);
    // Indented at the top of a module: a statement, not one of the module's own.
    CHECK_EQ(py_template_context(S("if x:\n    y\n"), 10),
             PY_CONTEXT_STATEMENT | PY_CONTEXT_EXPRESSION);
}

static u32 postfix_at(Arena *a, const char *text, const char *mark, PyPostfix **out) {
    Str t = str_from_cstr(text);
    return py_postfix(a, t, (u32)(str_find(t, str_from_cstr(mark)) + strlen(mark)), out);
}

TEST(postfix_python_expressions_inside_other_code) {
    Arena *a = arena_new(0);
    PyPostfix *p;
    // Only the expression that ends at the dot, not the list around it.
    u32 n = postfix_at(a, "y = [a.par, b]", ".par", &p);
    CHECK_EQ(n, 1);
    if (n) CHECK_STR(p[0].expression, S("a"));
    // A keyword argument's value is an expression; its name is not.
    n = postfix_at(a, "f(k=v.par)", ".par", &p);
    CHECK_EQ(n, 1);
    if (n) CHECK_STR(p[0].expression, S("v"));
    CHECK_EQ(postfix_at(a, "f(k.par=1)", ".par", &p), 0);
    // A text that starts with the key has nothing before its dot, even when memory does.
    Str inner = str_sub(S("x.if"), 2, 4);
    CHECK_EQ(py_postfix(a, inner, 2, &p), 0);
    CHECK_EQ(postfix_at(a, ".if", ".if", &p), 0);
    // A long expression is cut short in the list, at 37 characters and "...".
    n = postfix_at(a, "print_this_value(abcdefghij, klmnopqrstu).len", ".len", &p);
    CHECK_EQ(n, 1);
    if (n) CHECK_STR(p[0].description, S("len(print_this_value(abcdefghij, klmnopqr...)"));
    n = postfix_at(a, "print_this_value(abcdefghij, klmnopqrst).len", ".len", &p); // 40: whole
    CHECK_EQ(n, 1);
    if (n) CHECK_STR(p[0].description, S("len(print_this_value(abcdefghij, klmnopqrst))"));
    arena_free(a);
}

TEST(templates_python_builtin_and_contexts) {
    UserSnippets set = {0};
    CHECK(user_snippets_parse(
        &set,
        S("{\"a\": {\"prefix\": \"aa\", \"body\": \"A\", \"context\": [\"class\", \"comment\"]},"
          "\"b\": {\"prefix\": \"bb\", \"body\": \"B\", \"context\": \"anywhere\"},"
          "\"c\": {\"prefix\": \"cc\", \"body\": \"C\", \"context\": \"Surround\"}}"),
        S(""), NULL));
    CHECK_EQ(set.items.items[0].context, SNIPPET_CONTEXT_CLASS | SNIPPET_CONTEXT_COMMENT);
    CHECK_EQ(set.items.items[1].context, 0);
    CHECK(user_snippet_in_context(&set.items.items[0], SNIPPET_CONTEXT_COMMENT));
    CHECK(!user_snippet_in_context(&set.items.items[0], SNIPPET_CONTEXT_STATEMENT));
    CHECK(user_snippet_in_context(&set.items.items[1], 0));
    CHECK(!user_snippet_in_context(&set.items.items[2], SNIPPET_CONTEXT_STATEMENT));
    usize mine = set.items.len;
    user_snippets_add_builtin(&set);
    CHECK_EQ(set.items.len, mine + 20);
    CHECK(!set.items.items[0].builtin);
    for (usize i = mine; i < set.items.len; i++) {
        const UserSnippet *s = &set.items.items[i];
        CHECK(s->builtin);
        CHECK(user_snippet_applies(s, S("python")) && !user_snippet_applies(s, S("c")));
        CHECK(s->context != 0);
    }
    const UserSnippet *main_ = &set.items.items[mine];
    CHECK_STR(main_->prefixes[0], S("main"));
    CHECK_STR(main_->body, S("if __name__ == \"__main__\":\n\t${0:main()}"));
    CHECK_EQ(main_->context, SNIPPET_CONTEXT_TOPLEVEL);
    const UserSnippet *last = &set.items.items[set.items.len - 1];
    CHECK_STR(last->prefixes[0], S("with"));
    CHECK_EQ(last->context, SNIPPET_CONTEXT_SURROUND);
    CHECK(str_find(last->body, S("$TM_SELECTED_TEXT")) < last->body.len);
    user_snippets_free(&set);
}

TEST(pyinspect_names_bound_and_read_in_less_common_ways) {
    Arena *a = arena_new(0);
    PyFinding *f;
    // The type a function returns is a use of its name.
    CHECK_EQ(inspect(a, "from t import T\ndef f() -> T: pass\n", PY_INSPECT_UNUSED_IMPORT, &f), 0);
    CHECK_EQ(inspect(a, "from t import T\ndef f(): pass\n", PY_INSPECT_UNUSED_IMPORT, &f), 1);
    // Targets in brackets and behind a star are bound like plain ones.
    CHECK_EQ(inspect(a, "def f():\n    (a, b) = g()\n    [c, d] = g()\n    return 0\n",
                     PY_INSPECT_UNUSED_VARIABLE, &f),
             4);
    CHECK_EQ(inspect(a, "def f():\n    (a, b) = g()\n    [c, d] = g()\n    return a + b + c + d\n",
                     PY_INSPECT_UNUSED_VARIABLE, &f),
             0);
    CHECK_EQ(inspect(a, "def f():\n    x = 1\n    *a, b = g()\n    return 0\n",
                     PY_INSPECT_UNUSED_VARIABLE, &f),
             3);
    // What a loop or a `with` binds is not reported.
    CHECK_EQ(inspect(a,
                     "def f():\n    for a, b in g():\n        pass\n"
                     "    with h() as (c, d):\n        pass\n",
                     PY_INSPECT_UNUSED_VARIABLE, &f),
             0);
    // del reads the names it deletes.
    CHECK_EQ(inspect(a, "def f():\n    x = 1\n    del x\n", PY_INSPECT_UNUSED_VARIABLE, &f), 0);
    CHECK_EQ(inspect(a, "def f():\n    x = 1\n    y = 2\n    del x, y\n",
                     PY_INSPECT_UNUSED_VARIABLE, &f),
             0);
    // Code that reads names no one can see: nothing is said to be unused.
    CHECK_EQ(
        inspect(a, "def f():\n    x = 1\n    exec 'print x'\n", PY_INSPECT_UNUSED_VARIABLE, &f), 0);
    CHECK_EQ(
        inspect(a, "def f():\n    x = 1\n    exec('print(x)')\n", PY_INSPECT_UNUSED_VARIABLE, &f),
        0);
    CHECK_EQ(
        inspect(a, "def f():\n    x = 1\n    return locals()\n", PY_INSPECT_UNUSED_VARIABLE, &f),
        0);
    arena_free(a);
}

// A fix that adds a block indents it as the file does: by the first indented line of code.
TEST(pyinspect_fixes_indent_as_the_file_does) {
    Arena *a = arena_new(0);
    CHECK_STR(fixed(a, "def f(b=[]):\n  return b\n", PY_INSPECT_MUTABLE_DEFAULT, 0),
              S("def f(b=None):\n  if b is None:\n    b = []\n  return b\n"));
    CHECK_STR(fixed(a, "def f(b=[]):\n\treturn b\n", PY_INSPECT_MUTABLE_DEFAULT, 0),
              S("def f(b=None):\n\tif b is None:\n\t\tb = []\n\treturn b\n"));
    CHECK_STR(
        fixed(a, "class C:\n  def f(self, b=[]):\n    return b\n", PY_INSPECT_MUTABLE_DEFAULT, 0),
        S("class C:\n  def f(self, b=None):\n    if b is None:\n      b = []\n"
          "    return b\n"));
    // A comment and a line of blanks do not say how the file indents.
    CHECK_STR(fixed(a, "if x:\n        # note\n   \n\ndef f(b=[]):\n  return b\n",
                    PY_INSPECT_MUTABLE_DEFAULT, 0),
              S("if x:\n        # note\n   \n\ndef f(b=None):\n  if b is None:\n    b = []\n"
                "  return b\n"));
    // No more than eight columns a level.
    CHECK_STR(fixed(a, "def f(b=[]):\n            return b\n", PY_INSPECT_MUTABLE_DEFAULT, 0),
              S("def f(b=None):\n            if b is None:\n                    b = []\n"
                "            return b\n"));
    arena_free(a);
}
