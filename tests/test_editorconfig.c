// EditorConfig: globs (modelled on editorconfig-core-test's glob cases), sections applied in
// order, values, defaults, and files gathered from the folders above a file.
#include "test.h"

#include "base/arena.h"
#include "platform/os.h"
#include "platform/process.h"
#include "workspace/editorconfig.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool glob(const char *pattern, const char *path) {
    return editorconfig_glob(str_from_cstr(pattern), str_from_cstr(path));
}

TEST(editorconfig_glob_star) {
    CHECK(glob("a*e.c", "ace.c"));
    CHECK(glob("a*e.c", "abcde.c"));
    CHECK(glob("a*e.c", "ae.c"));
    CHECK(!glob("a*e.c", "a/e.c"));
    CHECK(!glob("a*e.c", "ace.cc"));
    CHECK(glob("*", "x"));
    CHECK(glob("*", "dir/x"));
    CHECK(glob("*.py", "src/deep/a.py"));
    CHECK(!glob("*.py", "a.pyc"));
    CHECK(glob("Makefile", "sub/Makefile"));
    CHECK(!glob("Makefile", "sub/Makefile.am"));
    CHECK(!glob("Makefile", "aMakefile"));
}

TEST(editorconfig_glob_question_mark) {
    CHECK(glob("a?c.c", "abc.c"));
    CHECK(!glob("a?c.c", "ac.c"));
    CHECK(!glob("a?c.c", "abbc.c"));
    CHECK(!glob("a?c.c", "a/c.c"));
}

TEST(editorconfig_glob_brackets) {
    CHECK(glob("[ab].a", "a.a"));
    CHECK(glob("[ab].a", "b.a"));
    CHECK(!glob("[ab].a", "c.a"));
    CHECK(glob("[!ab].b", "c.b"));
    CHECK(!glob("[!ab].b", "a.b"));
    CHECK(glob("[d-g].c", "d.c"));
    CHECK(glob("[d-g].c", "g.c"));
    CHECK(!glob("[d-g].c", "h.c"));
    CHECK(!glob("[d-g].c", "c.c"));
    CHECK(glob("[!d-g].d", "h.d"));
    CHECK(!glob("[!d-g].d", "e.d"));
    // '-' last, ']' first, and escapes are members.
    CHECK(glob("[ab-].e", "-.e"));
    CHECK(!glob("[ab-].e", "c.e"));
    CHECK(glob("[]ab].f", "].f"));
    CHECK(glob("[a\\]].g", "].g"));
    CHECK(glob("[a\\-c].h", "-.h"));
    CHECK(!glob("[a\\-c].h", "b.h"));
    // Never '/', even negated; with a '/' inside or unclosed, '[' is literal.
    CHECK(!glob("a[!b]c", "a/c"));
    CHECK(glob("ab/[a/b]", "ab/[a/b]"));
    CHECK(!glob("ab/[a/b]", "ab/a"));
    CHECK(glob("[ab", "[ab"));
    CHECK(!glob("[ab", "a"));
}

TEST(editorconfig_glob_braces) {
    CHECK(glob("*.{py,js,html}", "a.py"));
    CHECK(glob("*.{py,js,html}", "a.js"));
    CHECK(glob("*.{py,js,html}", "a.html"));
    CHECK(!glob("*.{py,js,html}", "a.c"));
    CHECK(!glob("*.{py,js,html}", "a.{py,js,html}"));
    // Without a comma, or unclosed, braces are literal.
    CHECK(glob("{single}.b", "{single}.b"));
    CHECK(!glob("{single}.b", "single.b"));
    CHECK(glob("{}.c", "{}.c"));
    CHECK(glob("{.f", "{.f"));
    CHECK(glob("a}.f", "a}.f"));
    // Nested, empty alternatives, escapes.
    CHECK(glob("{word,{also},this}.g", "word.g"));
    CHECK(glob("{word,{also},this}.g", "{also}.g"));
    CHECK(glob("{word,{also},this}.g", "this.g"));
    CHECK(!glob("{word,{also},this}.g", "also.g"));
    CHECK(glob("{a,{b,c}}.h", "c.h"));
    CHECK(glob("{,a}.i", ".i"));
    CHECK(glob("{,a}.i", "a.i"));
    CHECK(!glob("{,a}.i", "b.i"));
    CHECK(glob("{a\\,b,c}.j", "a,b.j"));
    CHECK(!glob("{a\\,b,c}.j", "a.j"));
    CHECK(glob("{\\},b}.k", "}.k"));
    CHECK(glob("{a,*}.l", "anything.l"));
    CHECK(!glob("x/{a,*}.l", "x/y/z.l"));
    CHECK(glob("{src/*.c,lib/**}", "lib/a/b"));
    CHECK(glob("{src/*.c,lib/**}", "src/x.c"));
    CHECK(!glob("{src/*.c,lib/**}", "src/a/x.c"));
}

TEST(editorconfig_glob_numeric_range) {
    CHECK(glob("{3..120}", "3"));
    CHECK(glob("{3..120}", "15"));
    CHECK(glob("{3..120}", "120"));
    CHECK(!glob("{3..120}", "2"));
    CHECK(!glob("{3..120}", "121"));
    CHECK(!glob("{3..120}", "a"));
    CHECK(!glob("{3..120}", "1200"));
    CHECK(glob("file{-3..3}.txt", "file-3.txt"));
    CHECK(glob("file{-3..3}.txt", "file0.txt"));
    CHECK(!glob("file{-3..3}.txt", "file-4.txt"));
    CHECK(!glob("file{-3..3}.txt", "file4.txt"));
    // Bounds given in either order.
    CHECK(glob("{10..1}", "5"));
    // A number of the path may be followed by more digits of the pattern.
    CHECK(glob("{1..3}4", "34"));
    // Not a range: literal.
    CHECK(glob("{1..x}", "{1..x}"));
    CHECK(!glob("{1..x}", "1"));
}

TEST(editorconfig_glob_double_star) {
    CHECK(glob("a**z.c", "a/z.c"));
    CHECK(glob("a**z.c", "amnz.c"));
    CHECK(glob("a**z.c", "am/nz.c"));
    CHECK(glob("a**z.c", "a/b/c/z.c"));
    CHECK(glob("a/**/z.c", "a/z.c"));
    CHECK(glob("a/**/z.c", "a/b/z.c"));
    CHECK(glob("a/**/z.c", "a/b/c/z.c"));
    CHECK(!glob("a/**/z.c", "b/z.c"));
    CHECK(!glob("a/**/z.c", "a/bz.c"));
    CHECK(glob("**/z.c", "z.c"));
    CHECK(glob("**/z.c", "x/z.c"));
    CHECK(glob("**", "a/b/c"));
    CHECK(glob("***", "a/b"));
}

TEST(editorconfig_glob_slash_anchoring) {
    // With a '/', anchored at the folder of the file; a leading '/' changes nothing.
    CHECK(glob("src/*.c", "src/a.c"));
    CHECK(!glob("src/*.c", "lib/src/a.c"));
    CHECK(!glob("src/*.c", "src/x/a.c"));
    CHECK(glob("/src/*.c", "src/a.c"));
    CHECK(!glob("/src/*.c", "x/src/a.c"));
    CHECK(glob("/top.c", "top.c"));
    CHECK(!glob("/top.c", "sub/top.c"));
    // Without one, the name in any folder.
    CHECK(glob("top.c", "sub/top.c"));
    CHECK(glob("top.c", "top.c"));
    // A path given with a leading slash is the same path.
    CHECK(glob("src/*.c", "/src/a.c"));
}

TEST(editorconfig_glob_escapes) {
    CHECK(glob("\\*.c", "*.c"));
    CHECK(!glob("\\*.c", "a.c"));
    CHECK(glob("a\\?", "a?"));
    CHECK(!glob("a\\?", "ab"));
    CHECK(glob("\\[ab]", "[ab]"));
    CHECK(glob("\\{a,b}", "{a,b}"));
    CHECK(!glob("\\{a,b}", "a"));
    CHECK(glob("a\\", "a\\"));
    CHECK(glob("a\\\\b", "a\\b"));
}

TEST(editorconfig_glob_limits) {
    // Too long a pattern never matches, nor do braces nested too deep.
    Arena *a = arena_new(0);
    char *big = arena_push(a, EDITORCONFIG_MAX_SECTION + 1, 1);
    memset(big, 'a', EDITORCONFIG_MAX_SECTION + 1);
    CHECK(!editorconfig_glob((Str){big, EDITORCONFIG_MAX_SECTION + 1},
                             (Str){big, EDITORCONFIG_MAX_SECTION + 1}));
    CHECK(editorconfig_glob((Str){big, EDITORCONFIG_MAX_SECTION},
                            (Str){big, EDITORCONFIG_MAX_SECTION}));
    Str deep = S("");
    for (int i = 0; i < 70; i++) deep = str_fmt(a, "{a,%.*s}", STR_ARG(deep));
    CHECK(!editorconfig_glob(deep, S("a")));
    Str ok = S("b");
    for (int i = 0; i < 60; i++) ok = str_fmt(a, "{a,%.*s}", STR_ARG(ok));
    CHECK(editorconfig_glob(ok, S("b")));
    CHECK(!editorconfig_glob(ok, S("c")));
    arena_free(a);
}

TEST(editorconfig_glob_is_fast_on_hostile_patterns) {
    // Many stars against a path that almost matches: a backtracking matcher takes forever.
    Arena *a = arena_new(0);
    Str stars = S("");
    for (int i = 0; i < 200; i++) stars = str_concat(a, stars, S("*a**"));
    stars = str_concat(a, stars, S("b"));
    char *path = arena_push(a, 2000, 1);
    memset(path, 'a', 2000);
    u64 t0 = os_now_ns();
    CHECK(!editorconfig_glob(stars, (Str){path, 2000}));
    Str alts = S("");
    for (int i = 0; i < 100; i++) alts = str_concat(a, alts, S("{a,aa,*}"));
    alts = str_concat(a, alts, S("b"));
    CHECK(!editorconfig_glob(alts, (Str){path, 1000}));
    CHECK(os_now_ns() - t0 < 20ull * 1000 * 1000 * 1000);
    arena_free(a);
}

static bool same(const EditorConfig *x, const EditorConfig *y) {
    return x->indent_style == y->indent_style && x->indent_size == y->indent_size &&
           x->indent_size_is_tab == y->indent_size_is_tab && x->tab_width == y->tab_width &&
           x->end_of_line == y->end_of_line && x->charset == y->charset &&
           x->trim_trailing_whitespace == y->trim_trailing_whitespace &&
           x->insert_final_newline == y->insert_final_newline &&
           x->max_line_length == y->max_line_length;
}

static EditorConfig apply(const char *text, const char *path, bool *root) {
    EditorConfig ec;
    editorconfig_init(&ec);
    bool r = editorconfig_apply(&ec, str_from_cstr(text), str_from_cstr(path));
    if (root) *root = r;
    return ec;
}

TEST(editorconfig_init_is_unset) {
    EditorConfig ec;
    memset(&ec, 0x5a, sizeof ec);
    editorconfig_init(&ec);
    CHECK_EQ(ec.indent_style, -1);
    CHECK_EQ(ec.indent_size, 0);
    CHECK(!ec.indent_size_is_tab);
    CHECK_EQ(ec.tab_width, 0);
    CHECK_EQ(ec.end_of_line, EC_EOL_UNSET);
    CHECK_EQ(ec.charset, EC_CHARSET_UNSET);
    CHECK_EQ(ec.trim_trailing_whitespace, -1);
    CHECK_EQ(ec.insert_final_newline, -1);
    CHECK_EQ(ec.max_line_length, 0);
}

TEST(editorconfig_apply_every_key) {
    bool root = true;
    EditorConfig ec = apply("[*]\n"
                            "indent_style = space\n"
                            "indent_size = 2\n"
                            "tab_width = 8\n"
                            "end_of_line = crlf\n"
                            "charset = utf-8-bom\n"
                            "trim_trailing_whitespace = true\n"
                            "insert_final_newline = false\n"
                            "max_line_length = 100\n",
                            "a.c", &root);
    CHECK(!root);
    CHECK_EQ(ec.indent_style, 0);
    CHECK_EQ(ec.indent_size, 2);
    CHECK_EQ(ec.tab_width, 8);
    CHECK_EQ(ec.end_of_line, EC_EOL_CRLF);
    CHECK_EQ(ec.charset, EC_CHARSET_UTF8_BOM);
    CHECK_EQ(ec.trim_trailing_whitespace, 1);
    CHECK_EQ(ec.insert_final_newline, 0);
    CHECK_EQ(ec.max_line_length, 100);
}

TEST(editorconfig_apply_values) {
    CHECK_EQ(apply("[*]\nindent_style=tab", "a", NULL).indent_style, 1);
    CHECK_EQ(apply("[*]\nend_of_line=lf", "a", NULL).end_of_line, EC_EOL_LF);
    CHECK_EQ(apply("[*]\nend_of_line=cr", "a", NULL).end_of_line, EC_EOL_CR);
    CHECK_EQ(apply("[*]\ncharset=utf-8", "a", NULL).charset, EC_CHARSET_UTF8);
    CHECK_EQ(apply("[*]\ncharset=latin1", "a", NULL).charset, EC_CHARSET_LATIN1);
    CHECK_EQ(apply("[*]\ncharset=utf-16be", "a", NULL).charset, EC_CHARSET_UTF16BE);
    CHECK_EQ(apply("[*]\ncharset=utf-16le", "a", NULL).charset, EC_CHARSET_UTF16LE);
    CHECK_EQ(apply("[*]\ntrim_trailing_whitespace=false", "a", NULL).trim_trailing_whitespace, 0);
    CHECK_EQ(apply("[*]\ninsert_final_newline=true", "a", NULL).insert_final_newline, 1);
    EditorConfig tab = apply("[*]\nindent_size=tab", "a", NULL);
    CHECK(tab.indent_size_is_tab);
    CHECK_EQ(tab.indent_size, 0);
    EditorConfig back = apply("[*]\nindent_size=tab\nindent_size=4", "a", NULL);
    CHECK(!back.indent_size_is_tab);
    CHECK_EQ(back.indent_size, 4);
    CHECK_EQ(apply("[*]\nmax_line_length=80\nmax_line_length=off", "a", NULL).max_line_length, 0);
    CHECK_EQ(apply("[*]\nindent_size=100000", "a", NULL).indent_size, 100000);
}

TEST(editorconfig_apply_ignores_invalid_values) {
    EditorConfig ec = apply("[*]\n"
                            "indent_style = tab\nindent_style = sideways\n"
                            "indent_size = 3\nindent_size = 0\nindent_size = -2\n"
                            "indent_size = 4x\nindent_size = 100001\nindent_size =\n"
                            "tab_width = 5\ntab_width = many\n"
                            "end_of_line = lf\nend_of_line = lfcr\n"
                            "charset = latin1\ncharset = ebcdic\n"
                            "trim_trailing_whitespace = true\ntrim_trailing_whitespace = yes\n"
                            "insert_final_newline = false\ninsert_final_newline = 1\n"
                            "max_line_length = 90\nmax_line_length = wide\n",
                            "a", NULL);
    CHECK_EQ(ec.indent_style, 1);
    CHECK_EQ(ec.indent_size, 3);
    CHECK_EQ(ec.tab_width, 5);
    CHECK_EQ(ec.end_of_line, EC_EOL_LF);
    CHECK_EQ(ec.charset, EC_CHARSET_LATIN1);
    CHECK_EQ(ec.trim_trailing_whitespace, 1);
    CHECK_EQ(ec.insert_final_newline, 0);
    CHECK_EQ(ec.max_line_length, 90);
}

TEST(editorconfig_apply_unset) {
    EditorConfig ec = apply("[*]\n"
                            "indent_style = tab\nindent_size = tab\ntab_width = 4\n"
                            "end_of_line = lf\ncharset = utf-8\n"
                            "trim_trailing_whitespace = true\ninsert_final_newline = true\n"
                            "max_line_length = 80\n"
                            "[*.c]\n"
                            "indent_style = unset\nindent_size = unset\ntab_width = unset\n"
                            "end_of_line = unset\ncharset = unset\n"
                            "trim_trailing_whitespace = unset\ninsert_final_newline = UNSET\n"
                            "max_line_length = unset\n",
                            "a.c", NULL);
    EditorConfig none;
    editorconfig_init(&none);
    CHECK(same(&ec, &none));
}

TEST(editorconfig_apply_sections_in_order) {
    const char *text = "[*]\nindent_size = 2\nend_of_line = lf\n"
                       "[*.py]\nindent_size = 4\n"
                       "[test_*.py]\nindent_size = 8\n"
                       "[*.c]\nindent_size = 3\n";
    CHECK_EQ(apply(text, "a.py", NULL).indent_size, 4);
    CHECK_EQ(apply(text, "test_a.py", NULL).indent_size, 8);
    CHECK_EQ(apply(text, "a.c", NULL).indent_size, 3);
    CHECK_EQ(apply(text, "a.txt", NULL).indent_size, 2);
    CHECK_EQ(apply(text, "a.py", NULL).end_of_line, EC_EOL_LF);
    // Later sections win even when less specific.
    CHECK_EQ(apply("[*.py]\nindent_size=4\n[*]\nindent_size=2\n", "a.py", NULL).indent_size, 2);
    // Keys a section does not set keep what came before.
    EditorConfig on;
    editorconfig_init(&on);
    on.indent_size = 6;
    on.charset = EC_CHARSET_LATIN1;
    editorconfig_apply(&on, S("[*]\nindent_size=2\n[*.md]\ncharset=utf-8\n"), S("a.c"));
    CHECK_EQ(on.indent_size, 2);
    CHECK_EQ(on.charset, EC_CHARSET_LATIN1);
}

TEST(editorconfig_apply_case_and_spacing) {
    EditorConfig ec = apply("  [*.C]  \r\n  INDENT_STYLE   =   Space  \r\n"
                            "Indent_Size=4\r\nCharset = UTF-8\r\nEnd_Of_Line = CRLF\r\n",
                            "a.C", NULL);
    CHECK_EQ(ec.indent_style, 0);
    CHECK_EQ(ec.indent_size, 4);
    CHECK_EQ(ec.charset, EC_CHARSET_UTF8);
    CHECK_EQ(ec.end_of_line, EC_EOL_CRLF);
    // Section names are case-sensitive.
    CHECK_EQ(apply("[*.C]\nindent_size=4\n", "a.c", NULL).indent_size, 0);
}

TEST(editorconfig_apply_comments_and_malformed_lines) {
    EditorConfig ec = apply("\xEF\xBB\xBF# a comment\n"
                            "; another\n"
                            "[*]\n"
                            "# indent_size = 9\n"
                            "  ; indent_size = 9\n"
                            "this line has no equals sign\n"
                            "= 7\n"
                            "unknown_key = 5\n"
                            "indent_size = 2 ; not a comment, so the value is invalid\n"
                            "tab_width = 3\n"
                            "[\n"
                            "indent_size = 11\n"
                            "[]\n"
                            "indent_size = 12\n",
                            "a.c", NULL);
    CHECK_EQ(ec.indent_size, 0);
    CHECK_EQ(ec.tab_width, 3);
    // Before any section, keys other than root do nothing.
    CHECK_EQ(apply("indent_size = 2\n[x]\n", "a.c", NULL).indent_size, 0);
}

TEST(editorconfig_apply_spec_limits) {
    Arena *a = arena_new(0);
    // A value just over the limit is skipped, one at it is read: leading zeros make long
    // numbers.
    char *zeros = arena_push(a, EDITORCONFIG_MAX_VALUE + 1, 1);
    memset(zeros, '0', EDITORCONFIG_MAX_VALUE + 1);
    zeros[EDITORCONFIG_MAX_VALUE] = '5';
    Str too_big = {zeros, EDITORCONFIG_MAX_VALUE + 1};
    Str at_limit = {zeros + 1, EDITORCONFIG_MAX_VALUE};
    Str text = str_fmt(a, "[*]\nindent_size = %.*s\ntab_width = %.*s\n", STR_ARG(too_big),
                       STR_ARG(at_limit));
    EditorConfig ec;
    editorconfig_init(&ec);
    editorconfig_apply(&ec, text, S("a"));
    CHECK_EQ(ec.indent_size, 0);
    CHECK_EQ(ec.tab_width, 5);
    // A section name over the limit matches nothing.
    char *sec = arena_push(a, EDITORCONFIG_MAX_SECTION + 1, 1);
    memset(sec, '*', EDITORCONFIG_MAX_SECTION + 1);
    Str long_section = str_fmt(a, "[%.*s]\nindent_size = 2\n", EDITORCONFIG_MAX_SECTION + 1, sec);
    editorconfig_init(&ec);
    editorconfig_apply(&ec, long_section, S("a"));
    CHECK_EQ(ec.indent_size, 0);
    // One at the limit is read.
    Str at_section = str_fmt(a, "[%.*s]\nindent_size = 2\n", EDITORCONFIG_MAX_SECTION, sec);
    editorconfig_apply(&ec, at_section, S("a"));
    CHECK_EQ(ec.indent_size, 2);
    arena_free(a);
}

TEST(editorconfig_apply_root) {
    bool root = false;
    apply("root = true\n[*]\nindent_size = 2\n", "a", &root);
    CHECK(root);
    apply("ROOT = TRUE\n", "a", &root);
    CHECK(root);
    apply("root = false\n", "a", &root);
    CHECK(!root);
    apply("root = yes\n", "a", &root);
    CHECK(!root);
    // Only in the preamble.
    apply("[*]\nroot = true\n", "a", &root);
    CHECK(!root);
    apply("root = true\nroot = false\n", "a", &root);
    CHECK(!root);
}

static EditorConfig defaults(EditorConfig ec) {
    editorconfig_defaults(&ec);
    return ec;
}

TEST(editorconfig_defaults_from_the_spec) {
    EditorConfig ec;
    editorconfig_init(&ec);
    EditorConfig none = defaults(ec);
    CHECK(same(&none, &ec));

    // A numeric indent_size gives the tab width.
    editorconfig_init(&ec);
    ec.indent_size = 4;
    CHECK_EQ(defaults(ec).tab_width, 4);
    ec.tab_width = 8;
    CHECK_EQ(defaults(ec).tab_width, 8);
    CHECK_EQ(defaults(ec).indent_size, 4);

    // indent_style = tab alone: indent_size = tab, which is the tab width when there is one.
    editorconfig_init(&ec);
    ec.indent_style = 1;
    EditorConfig t = defaults(ec);
    CHECK(t.indent_size_is_tab);
    CHECK_EQ(t.indent_size, 0);
    CHECK_EQ(t.tab_width, 0);
    ec.tab_width = 3;
    t = defaults(ec);
    CHECK(t.indent_size_is_tab);
    CHECK_EQ(t.indent_size, 3);
    CHECK_EQ(t.tab_width, 3);

    // indent_style = tab with a numeric indent_size keeps it.
    editorconfig_init(&ec);
    ec.indent_style = 1;
    ec.indent_size = 2;
    t = defaults(ec);
    CHECK(!t.indent_size_is_tab);
    CHECK_EQ(t.indent_size, 2);
    CHECK_EQ(t.tab_width, 2);

    // indent_size = tab with a tab_width.
    editorconfig_init(&ec);
    ec.indent_size_is_tab = true;
    ec.tab_width = 6;
    CHECK_EQ(defaults(ec).indent_size, 6);
    // Spaces do not make indent_size = tab.
    editorconfig_init(&ec);
    ec.indent_style = 0;
    CHECK(!defaults(ec).indent_size_is_tab);
}

typedef struct Folder {
    Arena *a;
    char dir[64];
} Folder;

static Folder folder_make(void) {
    Folder f = {.a = arena_new(0)};
    snprintf(f.dir, sizeof f.dir, "/tmp/wye-ec-XXXXXX");
    CHECK(test_temp_dir(f.dir) != NULL);
    return f;
}

static const char *in(Folder *f, const char *path) {
    return str_cstr(f->a, str_fmt(f->a, "%s/%s", f->dir, path));
}

static void put(Folder *f, const char *path, const char *text) {
    CHECK(os_write_file(in(f, path), str_from_cstr(text)));
}

static void folder_free(Folder *f) {
    char *argv[] = {"rm", "-rf", f->dir, NULL};
    char out[16], err[64];
    usize len;
    process_capture(argv, out, sizeof out, &len, err, sizeof err, 5000);
    arena_free(f->a);
}

TEST(editorconfig_resolve_nearer_files_win) {
    Folder f = folder_make();
    CHECK(os_make_dir(in(&f, "proj")));
    CHECK(os_make_dir(in(&f, "proj/src")));
    CHECK(os_make_dir(in(&f, "proj/src/deep")));
    // Above the root: never read.
    put(&f, ".editorconfig", "[*]\ncharset = latin1\nmax_line_length = 70\n");
    put(&f, "proj/.editorconfig",
        "root = true\n"
        "[*]\nindent_style = space\nindent_size = 4\n"
        "end_of_line = lf\ncharset = utf-8\n"
        "[src/*.c]\ninsert_final_newline = true\n"
        "[src/**.h]\ntrim_trailing_whitespace = true\n");
    put(&f, "proj/src/.editorconfig", "[*.c]\nindent_size = 2\n[deep/*]\nend_of_line = crlf\n");

    EditorConfig ec;
    CHECK(editorconfig_resolve(&ec, in(&f, "proj/src/a.c")));
    CHECK_EQ(ec.indent_style, 0);
    CHECK_EQ(ec.indent_size, 2);
    CHECK_EQ(ec.tab_width, 2);
    CHECK_EQ(ec.end_of_line, EC_EOL_LF);
    CHECK_EQ(ec.charset, EC_CHARSET_UTF8);
    CHECK_EQ(ec.insert_final_newline, 1);
    CHECK_EQ(ec.trim_trailing_whitespace, -1);
    CHECK_EQ(ec.max_line_length, 0);

    CHECK(editorconfig_resolve(&ec, in(&f, "proj/src/deep/b.c")));
    CHECK_EQ(ec.indent_size, 2);
    CHECK_EQ(ec.end_of_line, EC_EOL_CRLF);
    // "src/*.c" is anchored at proj and does not reach into deep/.
    CHECK_EQ(ec.insert_final_newline, -1);

    CHECK(editorconfig_resolve(&ec, in(&f, "proj/src/deep/x.h")));
    CHECK_EQ(ec.trim_trailing_whitespace, 1);
    CHECK_EQ(ec.indent_size, 4);
    CHECK_EQ(ec.tab_width, 4);

    CHECK(editorconfig_resolve(&ec, in(&f, "proj/README")));
    CHECK_EQ(ec.indent_size, 4);
    CHECK_EQ(ec.end_of_line, EC_EOL_LF);
    folder_free(&f);
}

TEST(editorconfig_resolve_without_root_reads_upwards) {
    Folder f = folder_make();
    CHECK(os_make_dir(in(&f, "a")));
    CHECK(os_make_dir(in(&f, "a/b")));
    put(&f, ".editorconfig", "[*]\nmax_line_length = 70\nindent_size = 8\n");
    put(&f, "a/b/.editorconfig", "[*]\nindent_size = 3\n");
    // A folder named .editorconfig is not a file.
    CHECK(os_make_dir(in(&f, "a/.editorconfig")));
    EditorConfig ec;
    CHECK(editorconfig_resolve(&ec, in(&f, "a/b/c.txt")));
    CHECK_EQ(ec.indent_size, 3);
    CHECK_EQ(ec.max_line_length, 70);
    CHECK_EQ(ec.tab_width, 3);
    folder_free(&f);
}

TEST(editorconfig_resolve_with_no_file) {
    Folder f = folder_make();
    put(&f, ".editorconfig", "root = true\n");
    EditorConfig ec;
    // A root file with no section is a file found, and nothing set.
    CHECK(editorconfig_resolve(&ec, in(&f, "x.c")));
    CHECK_EQ(ec.indent_size, 0);
    CHECK_EQ(ec.indent_style, -1);
    put(&f, ".editorconfig", "root = true\n[*.c]\nindent_style = tab\ntab_width = 5\n");
    CHECK(editorconfig_resolve(&ec, in(&f, "x.c")));
    CHECK(ec.indent_size_is_tab);
    CHECK_EQ(ec.indent_size, 5);
    // Not absolute: nothing.
    CHECK(!editorconfig_resolve(&ec, "x.c"));
    CHECK(!editorconfig_resolve(&ec, ""));
    CHECK_EQ(ec.indent_style, -1);
    folder_free(&f);
}

TEST(editorconfig_glob_edges) {
    // A match must cover the whole path: a later part of it matching is not enough.
    CHECK(!glob("a*/a", "a/a/a"));
    CHECK(glob("a*/a", "ab/a"));
    CHECK(!glob("a*e.c", "a"));
    // Negated sets with any byte, and '!' itself as a member when not first.
    CHECK(glob("[!a]", "\x01"));
    CHECK(glob("[!a]", "\xff"));
    CHECK(glob("[!ab].b", "!.b"));
    CHECK(glob("[a!]", "!"));
    CHECK(glob("[\xf0-\xff]", "\xff"));
    // Unclosed braces and empty bounds are literal.
    CHECK(glob("{a,b", "{a,b"));
    CHECK(!glob("{a,b", "a"));
    CHECK(glob("{..3}", "{..3}"));
    CHECK(!glob("{..3}", "1"));
    // "/**/" only when it is that; a star next to other characters stays in its folder.
    CHECK(!glob("a/*b/c", "a/c"));
    CHECK(glob("a/*b/c", "a/xb/c"));
    CHECK(!glob("a/**/z.c", "ab/z.c"));
}

TEST(editorconfig_glob_number_digits) {
    // Bounds of up to 18 digits, signed or not; more is not a range.
    CHECK(glob("{1..123456789012345678}", "5"));
    CHECK(glob("{-123456789012345678..0}", "-5"));
    CHECK(glob("{+1..+3}", "2"));
    CHECK(glob("{1..1234567890123456789}", "{1..1234567890123456789}"));
    CHECK(!glob("{1..1234567890123456789}", "5"));
    // A path's number of up to 18 digits, signs included.
    CHECK(glob("{0..999999999999999999}", "123456789012345678"));
    CHECK(glob("{0..999999999999999999}", "+12"));
    CHECK(!glob("{0..999999999999999999}", "0000000000000000001"));
    CHECK(!glob("{0..9}", "-"));
    CHECK(!glob("{0..9}x", "x"));
}

TEST(editorconfig_glob_long_inputs) {
    Arena *a = arena_new(0);
    char *path = arena_push(a, 65537, 1);
    memset(path, 'a', 65537);
    CHECK(editorconfig_glob(S("*"), (Str){path, 65536}));
    CHECK(!editorconfig_glob(S("*"), (Str){path, 65537}));
    // Many empty alternatives: the most states per byte of pattern.
    Str empties = str_fmt(a, "{%.*s}", 2000, path);
    for (usize i = 1; i + 1 < empties.len; i++) ((char *)empties.ptr)[i] = ',';
    CHECK(editorconfig_glob(empties, S("x/")));
    CHECK(!editorconfig_glob(empties, S("x")));
    // Braces nested 64 deep are read, 65 are not.
    Str ok = S("b");
    for (int i = 0; i < 64; i++) ok = str_fmt(a, "{a,%.*s}", STR_ARG(ok));
    CHECK(editorconfig_glob(ok, S("b")));
    Str deep = str_fmt(a, "{a,%.*s}", STR_ARG(ok));
    CHECK(!editorconfig_glob(deep, S("b")));
    arena_free(a);
}

TEST(editorconfig_apply_case_of_names) {
    CHECK_EQ(apply("[*]\nxndent_style = tab\n", "a", NULL).indent_style, -1);
    CHECK_EQ(apply("[*]\nINDENT_SIZE = 4\n", "a", NULL).indent_size, 4);
    CHECK_EQ(apply("[*]\nindent_style = TAB\n", "a", NULL).indent_style, 1);
    CHECK_EQ(apply("[*]\nMAX_LINE_LENGTH = 7\n", "a", NULL).max_line_length, 7);
    // Bytes just outside A..Z are not letters.
    CHECK_EQ(apply("[*]\nindent_style = t@b\n", "a", NULL).indent_style, -1);
    CHECK_EQ(apply("[*]\nindent_style = [ab\n", "a", NULL).indent_style, -1);
}

TEST(editorconfig_apply_indent_size_replaced) {
    EditorConfig tab = apply("[*]\nindent_size = 4\nindent_size = tab\n", "a", NULL);
    CHECK(tab.indent_size_is_tab);
    CHECK_EQ(tab.indent_size, 0);
    EditorConfig unset = apply("[*]\nindent_size = 4\nindent_size = unset\n", "a", NULL);
    CHECK(!unset.indent_size_is_tab);
    CHECK_EQ(unset.indent_size, 0);
}

TEST(editorconfig_apply_byte_order_mark) {
    CHECK_EQ(apply("\xEF\xBB\xBF[*]\nindent_size = 2\n", "a", NULL).indent_size, 2);
    bool root = false;
    apply("\xEF\xBB\xBFroot = true\n", "a", &root);
    CHECK(root);
    // Only at the start, and only whole.
    CHECK_EQ(apply("\xEF\xBB[*]\nindent_size = 2\n", "a", NULL).indent_size, 0);
}

TEST(editorconfig_resolve_finds_nothing) {
    // Unless this machine has a /.editorconfig, a folder that does not exist has none.
    if (os_file_info("/.editorconfig").exists) return;
    EditorConfig ec;
    ec.indent_style = 1;
    CHECK(!editorconfig_resolve(&ec, "/wye-no-such-folder-for-editorconfig/a.c"));
    CHECK_EQ(ec.indent_style, -1);
}

TEST(editorconfig_resolve_skips_large_files) {
    Folder f = folder_make();
    CHECK(os_make_dir(in(&f, "a")));
    usize size = 1u << 20;
    char *big = malloc(size + 1);
    memset(big, '\n', size + 1);
    memcpy(big, "[*]\nindent_size = 2\n", 21);
    CHECK(os_write_file(in(&f, ".editorconfig"), (Str){big, size}));
    memcpy(big, "[*]\nindent_size = 3\n", 21);
    CHECK(os_write_file(in(&f, "a/.editorconfig"), (Str){big, size + 1}));
    free(big);
    EditorConfig ec;
    CHECK(editorconfig_resolve(&ec, in(&f, "a/x.c")));
    CHECK_EQ(ec.indent_size, 2);
    folder_free(&f);
}

TEST(editorconfig_glob_set_ranges) {
    // A range followed by more members, plain or escaped.
    CHECK(glob("[a-cx]", "x"));
    CHECK(glob("[a-cx]", "b"));
    CHECK(!glob("[a-cx]", "-"));
    CHECK(glob("[a-\\cx]", "x"));
    CHECK(glob("[a-\\cx]", "b"));
    // NUL is a member like any byte, also as a range's end.
    CHECK(editorconfig_glob((Str){"[\0]", 3}, (Str){"\0", 1}));
    CHECK(editorconfig_glob((Str){"[\x01-\0x]", 6}, S("x")));
    // A '/' as a range's end makes the bracket literal.
    CHECK(glob("[a-/]", "[a-/]"));
    CHECK(!glob("[a-/]", "a"));
}

TEST(editorconfig_apply_root_only_in_the_preamble) {
    bool root = true;
    apply("[nomatch]\nroot = true\n", "a", &root);
    CHECK(!root);
}
