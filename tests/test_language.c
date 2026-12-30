#include "test.h"

#include "base/json.h"

#include "base/pool.h"
#include "base/rng.h"
#include "language/language.h"
#include "platform/os.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static LanguageRegistry *g_reg;

static const LanguageRegistry *reg(void) {
    if (!g_reg) g_reg = registry_new(true);
    return g_reg;
}

// Style of the first occurrence of `needle` in the buffer.
static int style_of(Syntax *syn, Buffer *b, const char *needle) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(b), scratch.arena);
    usize at = str_find(text, str_from_cstr(needle));
    int style = -1;
    if (at != STR_NPOS) {
        u8 *styles = arena_push(scratch.arena, text.len + 1, 1);
        syntax_highlight(syn, 0, (u32)text.len, styles);
        style = styles[at];
    }
    scratch_end(scratch);
    return style;
}

TEST(language_registry) {
    const LanguageRegistry *r = reg();
    CHECK_STR(language_name(registry_for_path(r, S("src/text/buffer.c"))), S("c"));
    CHECK_STR(language_name(registry_for_path(r, S("a/b.tar/x.h"))), S("c"));
    // Tables written to be included, such as src/base/case_fold_table.inc.
    CHECK_STR(language_name(registry_for_path(r, S("src/base/case_fold_table.inc"))), S("c"));
    CHECK_STR(language_name(registry_for_path(r, S("tools/gen.py"))), S("python"));
    CHECK_STR(language_name(registry_for_path(r, S("README.md"))), S("markdown"));
    CHECK_STR(language_name(registry_for_path(r, S("/x/Makefile"))), S("makefile"));
    CHECK(registry_for_path(r, S("notes.txt")) == NULL);
    CHECK(registry_for_path(r, S("no_extension")) == NULL);
    // Case aside, when nothing matches as written.
    CHECK_STR(language_name(registry_for_path(r, S("README.MD"))), S("markdown"));
    CHECK_STR(language_name(registry_for_path(r, S("Main.PY"))), S("python"));
    CHECK_STR(language_name(registry_for_path(r, S("/x/MAKEFILE"))), S("makefile"));
    CHECK_STR(language_name(registry_for_path(r, S("/x/makefile.am"))), S("makefile"));
    CHECK_STR(language_name(registry_for_path(r, S("x.Cpp"))), S("cpp"));
    CHECK_STR(language_name(registry_for_path(r, S("boot.S"))), S("asm"));
    CHECK(registry_for_path(r, S("NOTES.TXT")) == NULL);
    const Language *make = registry_find(r, S("makefile"));
    CHECK(language_has_grammar(make) && language_settings(make).use_tabs == 1);
    CHECK(language_has_grammar(registry_find(r, S("c"))));
    // Per-language settings override, also for a language Wye has never heard of.
    LanguageRegistry *own = registry_new(true);
    CHECK(registry_set_option(own, S("c"), S("tab_width"), 8));
    CHECK(registry_set_option(own, S("zig"), S("indent_width"), 2));
    CHECK(!registry_set_option(own, S("c"), S("nonsense"), 1));
    CHECK_EQ(language_settings(registry_find(own, S("c"))).tab_width, 8);
    CHECK_EQ(language_settings(registry_for_path(own, S("main.zig"))).indent_width, 2);
    registry_free(own);
}

static const char *k_c_source = "#include <stdio.h>\n"
                                "#define LIMIT 10\n"
                                "\n"
                                "// adds two numbers\n"
                                "static int add(int a, int b) {\n"
                                "    return a + b;\n"
                                "}\n"
                                "\n"
                                "struct Point {\n"
                                "    int x;\n"
                                "    int y;\n"
                                "};\n"
                                "\n"
                                "int main(void) {\n"
                                "    const char *msg = \"sum\\n\";\n"
                                "    if (add(1, 2) > LIMIT) {\n"
                                "        printf(msg, 42);\n"
                                "    }\n"
                                "    return 0;\n"
                                "}\n";

TEST(syntax_highlights_c) {
    Buffer *b = buf_new(1, str_from_cstr(k_c_source));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("c")), NULL);
    CHECK(!syntax_is_stale(syn));
    CHECK_EQ(style_of(syn, b, "static"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "return"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "// adds"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "\"sum"), SYN_string);
    CHECK_EQ(style_of(syn, b, "42"), SYN_number);
    CHECK_EQ(style_of(syn, b, "add(int"), SYN_function);
    CHECK_EQ(style_of(syn, b, "printf"), SYN_function);
    CHECK_EQ(style_of(syn, b, "int a"), SYN_type);
    CHECK_EQ(style_of(syn, b, "Point"), SYN_type);
    // (#match? @constant "^[A-Z][A-Z\\d_]*$"): a later pattern over @variable.
    CHECK_EQ(style_of(syn, b, "LIMIT) {"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "msg ="), SYN_variable);
    // A sub-range gives the same answer as the whole.
    u8 part[8];
    syntax_highlight(syn, 57, 63, part); // "static"
    for (int i = 0; i < 6; i++) CHECK_EQ(part[i], SYN_keyword);
    syntax_free(syn);
    buf_free(b);
}

// The items around a place in the text, for breadcrumbs and sticky lines.
TEST(syntax_outline_enclosing) {
    Arena *a = arena_new(0);
    const char *src = "class Shape:\n"
                      "    def area(self):\n"
                      "        return 0\n"
                      "\n"
                      "    def name(self):\n"
                      "        return 'shape'\n"
                      "\n"
                      "def main():\n"
                      "    pass\n";
    Buffer *b = buf_new(1, str_from_cstr(src));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("python")), NULL);
    syntax_parse_now(syn);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    CHECK_EQ(outline.len, 4);
    u32 path[8];
    u32 at = (u32)str_find(str_from_cstr(src), S("'shape'"));
    u32 n = outline_enclosing(outline.items, outline.len, at, path, 8);
    CHECK(n == 2 && str_eq(outline.items[path[0]].name, S("Shape")) &&
          str_eq(outline.items[path[1]].name, S("name")));
    CHECK(outline.items[path[1]].end > at && outline.items[path[1]].depth == 1);
    at = (u32)str_find(str_from_cstr(src), S("pass"));
    n = outline_enclosing(outline.items, outline.len, at, path, 8);
    CHECK(n == 1 && str_eq(outline.items[path[0]].name, S("main")));
    CHECK_EQ(outline_enclosing(outline.items, outline.len, 0, path, 1), 1); // capped at max
    CHECK_EQ(outline_enclosing(outline.items, outline.len, (u32)strlen(src), path, 8), 0);
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
}

TEST(syntax_folds_indents_outline_selection) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, str_from_cstr(k_c_source));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("c")), NULL);
    u32 end;
    CHECK(syntax_fold_at(syn, 4, &end) && end == 5);   // add(): the "}" line stays
    CHECK(syntax_fold_at(syn, 8, &end) && end == 10);  // struct
    CHECK(syntax_fold_at(syn, 13, &end) && end == 18); // main
    CHECK(syntax_fold_at(syn, 15, &end) && end == 16); // the if block
    CHECK(!syntax_fold_at(syn, 5, &end));              // a plain statement
    CHECK(!syntax_fold_at(syn, 2, &end));              // a blank line

    u32 row;
    const Rope *rope = buf_text(b);
    // Inside main's braces: one level deeper than the line of main.
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 14), &row) && row == 13);
    // Inside the if block: deeper than the if.
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 16), &row) && row == 15);
    // At top level there is nothing to be inside of.
    CHECK(!syntax_indent_parent(syn, rope_line_start(rope, 7), &row));

    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    CHECK_EQ(outline.len, 3);
    if (outline.len == 3) {
        CHECK_STR(outline.items[0].name, S("add"));
        CHECK_EQ(outline.items[0].row, 4);
        CHECK_STR(outline.items[1].name, S("Point"));
        CHECK_STR(outline.items[2].name, S("main"));
        CHECK_EQ(outline.items[2].depth, 0);
    }
    array_free(&outline);

    // Growing a selection: 1 -> the argument list -> the call -> ...
    u32 at = (u32)str_find(str_from_cstr(k_c_source), S("1, 2"));
    u32 s = at, e = at, steps = 0;
    Str expect[] = {S("1"), S("(1, 2)"), S("add(1, 2)"), S("add(1, 2) > LIMIT")};
    for (usize i = 0; i < ARRAY_LEN(expect); i++) {
        CHECK(syntax_enclosing(syn, s, e, &s, &e));
        char buf[64];
        u32 n = rope_read(rope, s, MIN(e, s + 63), buf);
        CHECK_STR(((Str){buf, n}), expect[i]);
        steps++;
    }
    while (syntax_enclosing(syn, s, e, &s, &e)) steps++;
    CHECK(s == 0 && e == rope_len(rope) && steps < 20); // ends at the whole file
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
}

TEST(syntax_python_json) {
    Buffer *b = buf_new(1, S("import os\n\nclass Foo:\n    def bar(self, x):\n        "
                             "return \"hi\"  # note\n\nMAX = 3\n"));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("python")), NULL);
    CHECK_EQ(style_of(syn, b, "import"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "def"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "bar"), SYN_function);
    CHECK_EQ(style_of(syn, b, "\"hi\""), SYN_string);
    CHECK_EQ(style_of(syn, b, "# note"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "MAX"), SYN_constant);
    u32 end, row;
    CHECK(syntax_fold_at(syn, 2, &end) && end == 4);        // the class, to its last line
    CHECK(syntax_indent_parent(syn, 44, &row) && row == 3); // inside def bar
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    CHECK_EQ(outline.len, 2);
    if (outline.len == 2) CHECK(outline.items[0].depth == 0 && outline.items[1].depth == 1);
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);

    b = buf_new(1, S("{ \"name\": \"wye\", \"n\": [1, true, null] }"));
    syn = syntax_new(b, reg(), registry_for_path(reg(), S("x.json")), NULL);
    CHECK_EQ(style_of(syn, b, "\"name\""), SYN_property);
    CHECK_EQ(style_of(syn, b, "\"wye\""), SYN_string);
    CHECK_EQ(style_of(syn, b, "1"), SYN_number);
    CHECK_EQ(style_of(syn, b, "true"), SYN_constant);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
}

// The targets a ▶ runs: not special targets, pattern rules or recipe lines;
// and the commands of a recipe are shell.
TEST(syntax_makefile_runnables) {
    Buffer *b = buf_new(1, S(".PHONY: all clean\nall: app lib\n\n%.o: %.c\n\tcc -c $<\n\n"
                             "clean:\n\trm -f app\n"));
    Syntax *syn = syntax_new(b, reg(), registry_for_path(reg(), S("dir/Makefile")), NULL);
    Arena *a = arena_new(0);
    Runnables runs = {0};
    syntax_runnables(syn, a, &runs);
    CHECK_EQ(runs.len, 2);
    if (runs.len == 2) {
        CHECK_STR(runs.items[0].name, S("all")); // the first target of its row
        CHECK_EQ(runs.items[0].row, 1);
        CHECK_STR(runs.items[1].name, S("clean"));
        CHECK_EQ(runs.items[1].row, 6);
        CHECK_STR(runs.items[1].command, S("make -f {file} {name}"));
    }
    CHECK(syntax_layer_count(syn) >= 1); // bash in the recipes
    array_free(&runs);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
}

// The runnables of a file as "row name parent results debug?" lines.
static Str runnables_of(const char *path, Str source, Arena *a) {
    Buffer *b = buf_new(1, source);
    Syntax *syn = syntax_new(b, reg(), registry_for_path(reg(), str_from_cstr(path)), NULL);
    syntax_parse_now(syn);
    Runnables runs = {0};
    syntax_runnables(syn, a, &runs);
    Str out = S("");
    for (usize i = 0; i < runs.len; i++) {
        Runnable *r = &runs.items[i];
        out = str_fmt(a, "%.*s%u %.*s %.*s %.*s%s\n", STR_ARG(out), r->row, STR_ARG(r->name),
                      STR_ARG(r->parent.len ? r->parent : S("-")),
                      STR_ARG(r->results.len ? r->results : S("-")), r->debug.len ? " debug" : "");
    }
    array_free(&runs);
    syntax_free(syn);
    buf_free(b);
    return out;
}

TEST(syntax_python_cells) {
    Arena *a = arena_new(0);
    Str source = S("import os\n"
                   "# %% Load\n"
                   "def f():\n"
                   "    # %% not at the margin\n"
                   "    return \"\"\"\n"
                   "# %% in a string\n"
                   "\"\"\"\n"
                   "#%% [markdown]\n"
                   "# prose\n"
                   "# %%\n"
                   "x = 1  # %% not a comment of its own line\n");
    Buffer *b = buf_new(1, source);
    Syntax *syn = syntax_new(b, reg(), registry_for_path(reg(), S("a.py")), NULL);
    syntax_parse_now(syn);
    CodeCells cells = {0};
    syntax_cells(syn, a, &cells);
    Str got = S("");
    for (usize i = 0; i < cells.len; i++)
        got = str_fmt(a, "%.*s%u:%.*s%s ", STR_ARG(got), cells.items[i].row,
                      STR_ARG(cells.items[i].title), cells.items[i].markdown ? "(md)" : "");
    CHECK_STR(got, S("0: 1:Load 7:(md) 9: "));
    array_free(&cells);
    // The outline lists the cells by their titles, with what they define inside them.
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    got = S("");
    for (usize i = 0; i < outline.len; i++)
        got = str_fmt(a, "%.*s%u/%u:%.*s ", STR_ARG(got), outline.items[i].row,
                      outline.items[i].depth, STR_ARG(outline.items[i].name));
    CHECK_STR(got, S("1/0:%% Load 2/1:f 7/0:%% 3 9/0:%% 4 "));
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);

    // A language without cells.scm has none, and a Python file without markers neither.
    b = buf_new(1, S("# %% a\nx\n"));
    syn = syntax_new(b, reg(), registry_for_path(reg(), S("a.rs")), NULL);
    syntax_parse_now(syn);
    syntax_cells(syn, a, &cells);
    CHECK_EQ(cells.len, 0);
    syntax_free(syn);
    buf_free(b);
    b = buf_new(1, S("# a\nx = 1\n"));
    syn = syntax_new(b, reg(), registry_for_path(reg(), S("a.py")), NULL);
    syntax_parse_now(syn);
    syntax_cells(syn, a, &cells);
    CHECK_EQ(cells.len, 0);
    array_free(&cells);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
}

TEST(syntax_test_runnables) {
    Arena *a = arena_new(0);
    CHECK_STR(runnables_of("t/test_math.py",
                           S("import pytest\n\ndef test_add():\n    assert 1\n\n"
                             "@pytest.mark.slow\ndef test_slow():\n    pass\n\n"
                             "def helper():\n    pass\n\n"
                             "class TestCalc:\n    def test_sub(self):\n        pass\n\n"
                             "    def setup_method(self):\n        pass\n\n"
                             "class Other:\n    def test_not(self):\n        pass\n\n"
                             "if __name__ == \"__main__\":\n    main()\n"),
                           a),
              S("2 test_add - junit debug\n"
                "5 test_slow - junit debug\n"
                "12 TestCalc - junit debug\n"
                "13 test_sub TestCalc junit debug\n"
                "23 __name__ - - debug\n"));
    CHECK_STR(runnables_of("src/lib.rs",
                           S("fn helper() {}\n\n#[cfg(test)]\nmod tests {\n    #[test]\n"
                             "    fn adds() {}\n\n    #[test]\n    #[should_panic]\n"
                             "    fn panics() {}\n\n    #[tokio::test]\n    async fn later() {}\n\n"
                             "    fn not_a_test() {}\n}\n\nfn main() {}\n"),
                           a),
              S("3 tests - libtest\n"
                "5 adds - libtest\n"
                "9 panics - libtest\n"
                "12 later - libtest\n"
                "17 main - -\n"));
    CHECK_STR(runnables_of("math_test.go",
                           S("package math\n\nfunc TestAdd(t *testing.T) {}\n\n"
                             "func Testify() {}\n\nfunc BenchmarkAdd(b *testing.B) {}\n\n"
                             "func main() {}\n"),
                           a),
              S("2 TestAdd - gotest\n6 BenchmarkAdd - -\n8 main - -\n"));
    // Jest and Vitest: test, it and describe with a string name, also with .only or .each;
    // a call of another name, or with a computed name, is not a test.
    Str js = S("import { add } from './math';\n"
               "describe('math', () => {\n"
               "  it(\"adds 1.5\", () => {});\n"
               "  test.only('subtracts', () => {});\n"
               "  test(`template ${x}`, () => {});\n"
               "  check('not a test', () => {});\n"
               "});\n"
               "test.each([1])('each %i', (n) => {});\n"
               "test(name, () => {});\n");
    Str want = S("1 math - jest\n2 adds 1.5 - jest\n3 subtracts - jest\n");
    CHECK_STR(runnables_of("src/math.test.js", js, a), want);
    CHECK_STR(runnables_of("src/math.test.ts", js, a), want);
    CHECK_STR(runnables_of("src/math.test.tsx", js, a), want);
    arena_free(a);
}

TEST(syntax_cmake) {
    Buffer *b = buf_new(1, S("# build\nproject(demo C)\nfunction(helper name)\n  if(WIN32)\n"
                             "    message(STATUS \"hi\")\n  endif()\nendfunction()\n"
                             "add_executable(app main.c)\n"));
    Syntax *syn = syntax_new(b, reg(), registry_for_path(reg(), S("x/CMakeLists.txt")), NULL);
    CHECK_EQ(style_of(syn, b, "# build"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "message"), SYN_function);
    CHECK_EQ(style_of(syn, b, "\"hi\""), SYN_string);
    CHECK_EQ(style_of(syn, b, "if"), SYN_keyword);
    u32 end;
    CHECK(syntax_fold_at(syn, 2, &end) && end == 6); // the function, to endfunction()
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    CHECK_EQ(outline.len, 3); // project, the function, the executable
    if (outline.len == 3) CHECK_STR(outline.items[1].name, S("helper"));
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
    CHECK(registry_for_path(reg(), S("cmake/embed.cmake")) != NULL);
}

static bool has_comments(const Language *lang) {
    LanguageSettings s = language_settings(lang);
    return s.line_comment[0] || s.block_comment[0][0];
}

TEST(language_comment_markers) {
    LanguageSettings c = language_settings(registry_find(reg(), S("c")));
    CHECK_STR(str_from_cstr(c.line_comment), S("//"));
    CHECK_STR(str_from_cstr(c.block_comment[0]), S("/*"));
    CHECK_STR(str_from_cstr(c.block_comment[1]), S("*/"));
    LanguageSettings py = language_settings(registry_find(reg(), S("python")));
    CHECK_STR(str_from_cstr(py.line_comment), S("#"));
    LanguageSettings ml = language_settings(registry_find(reg(), S("ocaml")));
    CHECK(!ml.line_comment[0] && !strcmp(ml.block_comment[0], "(*"));
    CHECK(!has_comments(registry_find(reg(), S("json"))));
    // The indentation settings of the table are still there.
    CHECK_EQ(language_settings(registry_find(reg(), S("python"))).use_tabs, 0);
    // From JSON: language.json and extensions; bad markers are ignored.
    Arena *a = arena_new(0);
    LanguageSettings s = {.use_tabs = -1};
    language_read_comments(&s, json_parse(a,
                                          S("{\"line_comment\": \";;\", "
                                            "\"block_comment\": [\"#|\", \"|#\"]}"),
                                          NULL));
    CHECK(!strcmp(s.line_comment, ";;") && !strcmp(s.block_comment[1], "|#"));
    language_read_comments(&s, json_parse(a,
                                          S("{\"line_comment\": \"a\\nb\", "
                                            "\"block_comment\": [\"only one\"]}"),
                                          NULL));
    CHECK(!strcmp(s.line_comment, ";;") && !strcmp(s.block_comment[0], "#|"));
    arena_free(a);
    // Inside a Markdown code block the language is the block's.
    Buffer *b = buf_new(1, S("# Title\n\ntext\n\n```python\nx = 1\n```\n"));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("markdown")), NULL);
    syntax_parse_now(syn);
    CHECK_STR(language_name(syntax_language_at(syn, 30, has_comments)), S("python"));
    // In a paragraph the inline layer has no comments: the document's language.
    CHECK_STR(language_name(syntax_language_at(syn, 10, has_comments)), S("markdown"));
    syntax_free(syn);
    buf_free(b);
    // HTML: its own block comment, and the languages of <script> and <style> inside.
    LanguageSettings html = language_settings(registry_find(reg(), S("html")));
    CHECK(!html.line_comment[0] && !strcmp(html.block_comment[0], "<!--"));
    Str page =
        S("<p>a</p>\n<script>\nlet x = 1;\n</script>\n<style>\np { color: red; }\n</style>\n");
    b = buf_new(1, page);
    syn = syntax_new(b, reg(), registry_find(reg(), S("html")), NULL);
    syntax_parse_now(syn);
    u32 in_script = (u32)str_find(page, S("let")), in_style = (u32)str_find(page, S("color"));
    CHECK_STR(language_name(syntax_language_at(syn, in_script, has_comments)), S("javascript"));
    CHECK_STR(language_name(syntax_language_at(syn, in_style, has_comments)), S("css"));
    CHECK_STR(language_name(syntax_language_at(syn, 1, has_comments)), S("html"));
    syntax_free(syn);
    buf_free(b);
}

TEST(syntax_awk) {
    Buffer *b = buf_new(1, S("# totals\nBEGIN { FS = \",\" }\n/^#/ { next }\n"
                             "$3 > 10 {\n    sum += $3\n    n = length($1)\n}\n"
                             "function avg(total, count) {\n    return total / count\n}\n"
                             "END { printf \"%d\\n\", avg(sum, NR) }\n"));
    Syntax *syn = syntax_new(b, reg(), registry_for_path(reg(), S("tools/sum.awk")), NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, "# totals"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "BEGIN"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "FS"), SYN_constant); // a built-in variable
    CHECK_EQ(style_of(syn, b, "\",\""), SYN_string);
    CHECK_EQ(style_of(syn, b, "/^#/"), SYN_string); // a regular expression
    CHECK_EQ(style_of(syn, b, "next"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "length"), SYN_function);
    CHECK_EQ(style_of(syn, b, "avg"), SYN_function);
    CHECK_EQ(style_of(syn, b, "sum"), SYN_variable);
    CHECK_EQ(style_of(syn, b, "10"), SYN_number);
    u32 end;
    CHECK(syntax_fold_at(syn, 3, &end) && end == 5); // the rule $3 > 10; its brace stays shown
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    CHECK_EQ(outline.len, 5); // BEGIN, /^#/, $3 > 10, avg, END
    if (outline.len == 5) CHECK_STR(outline.items[3].name, S("avg"));
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
    CHECK(registry_for_path(reg(), S("x.gawk")) != NULL);
}

// Tree-sitter's own query language, the .scm files under queries/.
TEST(syntax_query) {
    Buffer *b = buf_new(1, S("; Functions.\n"
                             "(function_definition\n"
                             "  declarator: (identifier) @function\n"
                             "  !type) @item\n"
                             "\n"
                             "[\n  \"if\"\n  \"else\"\n] @keyword\n"
                             "\n"
                             "((identifier) @constant\n"
                             " (#match? @constant \"^[A-Z_]+$\"))\n"
                             "(expression/binary_expression (_)+ @operand)\n"));
    Syntax *syn =
        syntax_new(b, reg(), registry_for_path(reg(), S("queries/c/highlights.scm")), NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, "; Functions"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "function_definition"), SYN_type);
    CHECK_EQ(style_of(syn, b, "declarator"), SYN_property);
    CHECK_EQ(style_of(syn, b, "@function"), SYN_label);
    CHECK_EQ(style_of(syn, b, "type)"), SYN_property); // a negated field
    CHECK_EQ(style_of(syn, b, "\"if\""), SYN_string);
    CHECK_EQ(style_of(syn, b, "#match?"), SYN_function);
    CHECK_EQ(style_of(syn, b, "\"^[A-Z_]+$\""), SYN_string);
    CHECK_EQ(style_of(syn, b, "expression/"), SYN_type); // a supertype
    CHECK_EQ(style_of(syn, b, "_)"), SYN_keyword);       // the wildcard
    CHECK_EQ(style_of(syn, b, "+ @operand"), SYN_operator);
    u32 end;
    CHECK(syntax_fold_at(syn, 1, &end) && end == 3); // the first pattern
    CHECK(syntax_fold_at(syn, 5, &end) && end == 8); // the list
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    CHECK_EQ(outline.len, 4); // one item per pattern
    if (outline.len == 4) {
        CHECK_STR(outline.items[0].name, S("function_definition"));
        CHECK_STR(outline.items[1].name, S("@keyword"));
        CHECK_STR(outline.items[2].name, S("identifier"));
        CHECK_STR(outline.items[3].name, S("binary_expression"));
    }
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
    const Language *lang = registry_for_path(reg(), S("x.scm"));
    CHECK(lang != NULL);
    if (lang) CHECK_STR(language_name(lang), S("query"));
}

// Racket: the reader's shapes, with definitions told by the first symbol of a list.
TEST(syntax_racket) {
    Buffer *b = buf_new(1, S("#lang racket/base\n"
                             ";; Shapes.\n"
                             "(require racket/list)\n"
                             "\n"
                             "(struct point (x y))\n"
                             "\n"
                             "(define (area w h)\n"
                             "  (* w h)) ; product\n"
                             "\n"
                             "(define-syntax swap! #f)\n"
                             "(define pi 3.14)\n"
                             "#| block |#\n"
                             "(module+ test\n"
                             "  (define k 'sym)\n"
                             "  (λ (v) (displayln \"hi\\n\" #:out v)))\n"
                             "(let loop ([i 0]) (for/list ([j (in-range i)]) (loop j)))\n"));
    const Language *lang = registry_for_path(reg(), S("shapes.rkt"));
    CHECK(lang != NULL);
    if (lang) CHECK_STR(language_name(lang), S("racket"));
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, "#lang"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "racket/base"), SYN_type);
    CHECK_EQ(style_of(syn, b, ";; Shapes"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "require"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "struct"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "point"), SYN_type);
    CHECK_EQ(style_of(syn, b, "define (area"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "area w"), SYN_function);
    CHECK_EQ(style_of(syn, b, "* w"), SYN_function); // called
    CHECK_EQ(style_of(syn, b, "w h)\n  ("), SYN_variable);
    CHECK_EQ(style_of(syn, b, "; product"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "swap!"), SYN_function);
    CHECK_EQ(style_of(syn, b, "#f"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "pi 3"), SYN_variable);
    CHECK_EQ(style_of(syn, b, "3.14"), SYN_number);
    CHECK_EQ(style_of(syn, b, "#| block"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "module+"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "test\n"), SYN_type);
    CHECK_EQ(style_of(syn, b, "'sym"), SYN_operator);
    CHECK_EQ(style_of(syn, b, "sym)"), SYN_constant); // quoted
    CHECK_EQ(style_of(syn, b, "λ"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "\"hi"), SYN_string);
    CHECK_EQ(style_of(syn, b, "\\n"), SYN_escape);
    CHECK_EQ(style_of(syn, b, "#:out"), SYN_constant);
    // What let and for bind is a name, not a call.
    CHECK_EQ(style_of(syn, b, "i 0"), SYN_variable);
    CHECK_EQ(style_of(syn, b, "j (in"), SYN_variable);
    CHECK_EQ(style_of(syn, b, "in-range"), SYN_function);
    CHECK_EQ(style_of(syn, b, "loop j"), SYN_function);
    u32 end;
    CHECK(syntax_fold_at(syn, 6, &end) && end == 7);   // the function
    CHECK(syntax_fold_at(syn, 12, &end) && end == 14); // the module
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    static const char *names[] = {"point", "area", "swap!", "pi", "test", "k"};
    CHECK_EQ(outline.len, ARRAY_LEN(names));
    for (usize i = 0; i < MIN(outline.len, ARRAY_LEN(names)); i++)
        CHECK_STR(outline.items[i].name, str_from_cstr(names[i]));
    if (outline.len == ARRAY_LEN(names)) CHECK_EQ(outline.items[5].depth, 1); // inside test
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
    LanguageSettings set = language_settings(lang);
    CHECK_STR(str_from_cstr(set.line_comment), S(";"));
    CHECK_STR(str_from_cstr(set.block_comment[0]), S("#|"));
}

// Assembly: GNU as for x86-64 and AArch64, Intel syntax, labels, directives, constants.
TEST(syntax_asm) {
    Buffer *b = buf_new(1, S("# Exit with a code.\n"
                             "    .globl _start\n"
                             "    .section .text\n"
                             "_start:\n"
                             "    mov $60, %rax       # exit\n"
                             "    movq 8(%rsp), %rdi\n"
                             "    syscall\n"
                             "/* A block\n"
                             "   comment. */\n"
                             ".Lloop:\n"
                             "    ldr x0, [sp, #16]\n"
                             "    add x1, x1, #0x1f   // aarch64\n"
                             "    mov EAX, dword ptr [ebx + 4]\n"
                             "msg:\n"
                             "    .asciz \"hi\"\n"
                             "    .float 1.5\n"
                             "const SIZE 4 * 8\n"
                             "label done\n"));
    const Language *lang = registry_for_path(reg(), S("arch/x86/start.S"));
    CHECK(lang != NULL);
    if (lang) CHECK_STR(language_name(lang), S("asm"));
    CHECK(registry_for_path(reg(), S("boot.s")) == lang);
    CHECK(registry_for_path(reg(), S("hello.asm")) == lang);
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, "# Exit"), SYN_comment);
    CHECK_EQ(style_of(syn, b, ".globl"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "_start\n"), SYN_variable); // a symbol, not a register
    CHECK_EQ(style_of(syn, b, "_start:"), SYN_label);
    CHECK_EQ(style_of(syn, b, "mov $"), SYN_function);
    CHECK_EQ(style_of(syn, b, "$60"), SYN_number);
    CHECK_EQ(style_of(syn, b, "%rax"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "# exit"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "8(%rsp)"), SYN_number);
    CHECK_EQ(style_of(syn, b, "(%rsp)"), SYN_punctuation);
    CHECK_EQ(style_of(syn, b, "syscall"), SYN_function);
    CHECK_EQ(style_of(syn, b, "comment. */"), SYN_comment);
    CHECK_EQ(style_of(syn, b, ".Lloop"), SYN_label);
    CHECK_EQ(style_of(syn, b, "x0,"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "sp,"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "#16"), SYN_number);
    CHECK_EQ(style_of(syn, b, "#0x1f"), SYN_number);
    CHECK_EQ(style_of(syn, b, "// aarch64"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "EAX"), SYN_constant); // upper case too
    CHECK_EQ(style_of(syn, b, "dword"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "ptr"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "ebx"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "+ 4"), SYN_operator);
    CHECK_EQ(style_of(syn, b, "msg:"), SYN_label);
    CHECK_EQ(style_of(syn, b, "\"hi\""), SYN_string);
    CHECK_EQ(style_of(syn, b, "1.5"), SYN_number);
    CHECK_EQ(style_of(syn, b, "const"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "SIZE"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "* 8"), SYN_operator);
    CHECK_EQ(style_of(syn, b, "label done"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "done"), SYN_label);
    u32 end;
    CHECK(syntax_fold_at(syn, 7, &end) && end == 8); // the block comment
    CHECK(!syntax_fold_at(syn, 3, &end));            // a label opens nothing
    const Rope *rope = buf_text(b);
    u32 row;
    CHECK(!syntax_indent_parent(syn, rope_line_end(rope, 4), &row));
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    static const char *names[] = {"_start", ".Lloop", "msg", "SIZE", "done"};
    CHECK_EQ(outline.len, ARRAY_LEN(names));
    for (usize i = 0; i < MIN(outline.len, ARRAY_LEN(names)); i++)
        CHECK_STR(outline.items[i].name, str_from_cstr(names[i]));
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
    LanguageSettings set = language_settings(lang);
    CHECK_STR(str_from_cstr(set.line_comment), S("#"));
    CHECK_STR(str_from_cstr(set.block_comment[0]), S("/*"));
    CHECK_STR(str_from_cstr(set.block_comment[1]), S("*/"));
}

// Common Lisp: definitions, lambda lists, loop, format directives, packages.
TEST(syntax_commonlisp) {
    Buffer *b = buf_new(1, S(";;; A file.\n"
                             "(defpackage :demo (:use :cl))\n"
                             "(in-package :demo)\n"
                             "#| block |#\n"
                             "(defun add (a &optional (b 1))\n"
                             "  \"Adds.\"\n"
                             "  (let ((s (+ a b)))\n"
                             "    (format t \"~a~%\" s)))\n"
                             "(defmacro twice (x) `(progn ,x ,x))\n"
                             "(defvar *count* 0)\n"
                             "(defparameter +max+ 10)\n"
                             "(defclass point () ((x :initarg :x)))\n"
                             "(defmethod area ((p point)) (loop for i from 1 to 3 collect i))\n"
                             "(defstruct pair a b)\n"
                             "(cl:list 'a #\\b nil t 1.5 #'car)\n"));
    const Language *lang = registry_for_path(reg(), S("src/demo.lisp"));
    CHECK(lang != NULL);
    if (lang) CHECK_STR(language_name(lang), S("commonlisp"));
    CHECK(registry_for_path(reg(), S("demo.asd")) == lang);
    CHECK(registry_for_path(reg(), S(".sbclrc")) == lang);
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, ";;; A"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "defpackage"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, ":demo"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "in-package"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "#| block"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "defun"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "add ("), SYN_function);
    CHECK_EQ(style_of(syn, b, "&optional"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "1))"), SYN_number);
    CHECK_EQ(style_of(syn, b, "\"Adds"), SYN_string);
    CHECK_EQ(style_of(syn, b, "let"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "+ a"), SYN_function);
    CHECK_EQ(style_of(syn, b, "format"), SYN_function);
    CHECK_EQ(style_of(syn, b, "t \""), SYN_constant);
    CHECK_EQ(style_of(syn, b, "~a"), SYN_escape);
    CHECK_EQ(style_of(syn, b, "defmacro"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "twice"), SYN_function);
    CHECK_EQ(style_of(syn, b, "progn"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "defvar"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "*count*"), SYN_variable);
    CHECK_EQ(style_of(syn, b, "point ()"), SYN_type);
    CHECK_EQ(style_of(syn, b, "loop"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "for i"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "from"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "collect"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "list '"), SYN_function);
    CHECK_EQ(style_of(syn, b, "#\\b"), SYN_string);
    CHECK_EQ(style_of(syn, b, "nil"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "1.5"), SYN_number);
    CHECK_EQ(style_of(syn, b, "car)"), SYN_function);
    CHECK_EQ(style_of(syn, b, "("), SYN_punctuation);
    u32 end;
    CHECK(syntax_fold_at(syn, 4, &end) && end == 7); // the defun
    const Rope *rope = buf_text(b);
    u32 row;
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 4), &row) && row == 4);
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    static const char *names[] = {":demo", "add",   "twice", "*count*",
                                  "+max+", "point", "area",  "pair"};
    CHECK_EQ(outline.len, ARRAY_LEN(names));
    for (usize i = 0; i < MIN(outline.len, ARRAY_LEN(names)); i++)
        CHECK_STR(outline.items[i].name, str_from_cstr(names[i]));
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
    LanguageSettings set = language_settings(lang);
    CHECK_STR(str_from_cstr(set.line_comment), S(";"));
    CHECK_STR(str_from_cstr(set.block_comment[0]), S("#|"));
    CHECK_STR(str_from_cstr(set.block_comment[1]), S("|#"));
    CHECK_EQ(set.indent_width, 2);
}

// Emacs Lisp: upstream's colors, with Wye's folds, indentation and outline.
TEST(syntax_elisp) {
    Buffer *b = buf_new(1, S(";;; init.el --- Setup  -*- lexical-binding: t -*-\n"
                             "(defun my-add (a &optional b)\n"
                             "  \"Add.\"\n"
                             "  (interactive)\n"
                             "  (let ((s (+ a b)))\n"
                             "    (message \"%d\" s)))\n"
                             "(defmacro my-twice (x) `(progn ,x ,x))\n"
                             "(defvar my-count 0 \"Count.\")\n"
                             "(defcustom my-opt nil \"Opt.\" :type 'boolean)\n"
                             "(setq a ?a)\n"
                             "(use-package magit :ensure t)\n"
                             "(provide 'init)\n"));
    const Language *lang = registry_for_path(reg(), S(".emacs.d/init.el"));
    CHECK(lang != NULL);
    if (lang) CHECK_STR(language_name(lang), S("elisp"));
    CHECK(registry_for_path(reg(), S(".emacs")) == lang);
    CHECK(registry_for_path(reg(), S("Cask")) == lang);
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, ";;; init"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "defun"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "my-add"), SYN_function);
    CHECK_EQ(style_of(syn, b, "&optional"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "\"Add"), SYN_string);
    CHECK_EQ(style_of(syn, b, "interactive"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "let"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "defvar"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "0 \""), SYN_number);
    CHECK_EQ(style_of(syn, b, "nil"), SYN_constant);
    CHECK_EQ(style_of(syn, b, ":type"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "?a"), SYN_number);
    CHECK_EQ(style_of(syn, b, "t)"), SYN_constant);
    u32 end;
    CHECK(syntax_fold_at(syn, 1, &end) && end == 5); // the defun
    const Rope *rope = buf_text(b);
    u32 row;
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 1), &row) && row == 1);
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    static const char *names[] = {"my-add", "my-twice", "my-count", "my-opt"};
    CHECK_EQ(outline.len, ARRAY_LEN(names));
    for (usize i = 0; i < MIN(outline.len, ARRAY_LEN(names)); i++)
        CHECK_STR(outline.items[i].name, str_from_cstr(names[i]));
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
    LanguageSettings set = language_settings(lang);
    CHECK_STR(str_from_cstr(set.line_comment), S(";"));
    CHECK_EQ(set.indent_width, 2);
}

// The Lisp family's other dialects, read by Scheme's grammar: Scheme itself, then Fennel, whose
// tables in braces Scheme does not read.
TEST(syntax_lisp) {
    Buffer *b = buf_new(1, S(";; Scheme.\n"
                             "(define-library (demo) (export add))\n"
                             "#| block |#\n"
                             "(define (add a b)\n"
                             "  \"Adds.\"\n"
                             "  (let ((s (+ a b)))\n"
                             "    (display s)))\n"
                             "(define count 0)\n"
                             "(define-syntax swap! (syntax-rules () ((_ a b) (set! a b))))\n"
                             "#;(ignored)\n"
                             "(list 'a `(b ,c) #\\x #t 1.5 \"s\\n\" #(1 2) [x y] :key)\n"));
    const Language *lang = registry_for_path(reg(), S("lib/demo.sld"));
    CHECK(lang != NULL);
    if (lang) CHECK_STR(language_name(lang), S("lisp"));
    static const char *paths[] = {"a.ss", "a.sls", "a.sps", "a.fnl",
                                  "a.hy", "a.lfe", "a.arc", "a.sexp"};
    for (usize i = 0; i < ARRAY_LEN(paths); i++)
        CHECK(registry_for_path(reg(), str_from_cstr(paths[i])) == lang);
    CHECK_STR(language_name(registry_for_path(reg(), S("highlights.scm"))), S("query"));
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, ";; Scheme"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "define-library"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "export"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "#| block"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "define (add"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "add a"), SYN_function);
    CHECK_EQ(style_of(syn, b, "\"Adds"), SYN_string);
    CHECK_EQ(style_of(syn, b, "let"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "+ a"), SYN_function);
    CHECK_EQ(style_of(syn, b, "display"), SYN_function);
    CHECK_EQ(style_of(syn, b, "count"), SYN_variable);
    CHECK_EQ(style_of(syn, b, "0)"), SYN_number);
    CHECK_EQ(style_of(syn, b, "swap!"), SYN_function);
    CHECK_EQ(style_of(syn, b, "syntax-rules"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "set!"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "#;("), SYN_comment);
    CHECK_EQ(style_of(syn, b, "ignored"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "list '"), SYN_function);
    CHECK_EQ(style_of(syn, b, "'a"), SYN_operator);
    CHECK_EQ(style_of(syn, b, ",c"), SYN_operator);
    CHECK_EQ(style_of(syn, b, "#\\x"), SYN_string);
    CHECK_EQ(style_of(syn, b, "#t"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "1.5"), SYN_number);
    CHECK_EQ(style_of(syn, b, "\\n"), SYN_escape);
    CHECK_EQ(style_of(syn, b, "[x"), SYN_punctuation);
    CHECK_EQ(style_of(syn, b, ":key"), SYN_constant);
    u32 end;
    CHECK(syntax_fold_at(syn, 3, &end) && end == 6); // the define
    const Rope *rope = buf_text(b);
    u32 row;
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 3), &row) && row == 3);
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    static const char *names[] = {"demo", "add", "count", "swap!"};
    CHECK_EQ(outline.len, ARRAY_LEN(names));
    for (usize i = 0; i < MIN(outline.len, ARRAY_LEN(names)); i++)
        CHECK_STR(outline.items[i].name, str_from_cstr(names[i]));
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    LanguageSettings set = language_settings(lang);
    CHECK_STR(str_from_cstr(set.line_comment), S(";"));
    CHECK_STR(str_from_cstr(set.block_comment[0]), S("#|"));
    CHECK_EQ(set.indent_width, 2);

    b = buf_new(1, S("(fn greet [name] (print (.. \"hi \" name)))\n"
                     "(local t {:a 1})\n"
                     "(lambda f [x] x)\n"));
    syn = syntax_new(b, reg(), lang, NULL);
    CHECK_EQ(style_of(syn, b, "fn"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "greet"), SYN_function);
    CHECK_EQ(style_of(syn, b, "print"), SYN_function);
    CHECK_EQ(style_of(syn, b, "local"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "lambda"), SYN_keyword); // after the braces, colors go on
    outline = (Outline){0};
    syntax_outline(syn, a, &outline);
    CHECK(outline.len >= 1);
    if (outline.len) CHECK_STR(outline.items[0].name, S("greet"));
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
}

// PHP inside HTML: the code's colors and outline, the HTML around it, SQL in a heredoc.
TEST(syntax_php) {
    Buffer *b = buf_new(1, S("<!DOCTYPE html>\n"
                             "<title><?= $title ?></title>\n"
                             "<?php\n"
                             "namespace App\\Models;\n"
                             "\n"
                             "use Foo\\Bar;\n"
                             "\n"
                             "/** A user. */\n"
                             "final class User extends Model implements JsonSerializable\n"
                             "{\n"
                             "    const TABLE = 'users';\n"
                             "    private ?string $name = null;\n"
                             "\n"
                             "    public function __construct(string $name)\n"
                             "    {\n"
                             "        $this->name = $name;\n"
                             "    }\n"
                             "\n"
                             "    public static function find(int $id): ?self\n"
                             "    {\n"
                             "        $sql = <<<SQL\n"
                             "            SELECT * FROM users WHERE id = 1\n"
                             "            SQL;\n"
                             "        return new static();\n"
                             "    }\n"
                             "}\n"
                             "\n"
                             "enum Suit: string\n"
                             "{\n"
                             "    case Hearts = 'H';\n"
                             "}\n"
                             "\n"
                             "function helper(array $xs): int\n"
                             "{\n"
                             "    return count($xs) + 0x1F; // a comment\n"
                             "}\n"
                             "?>\n"
                             "<p>Bye</p>\n"));
    const Language *lang = registry_for_path(reg(), S("public/index.php"));
    CHECK(lang != NULL);
    if (lang) CHECK_STR(language_name(lang), S("php"));
    CHECK(registry_for_path(reg(), S("views/list.phtml")) == lang);
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, "<title>"), SYN_punctuation);
    CHECK_EQ(style_of(syn, b, "title>"), SYN_tag);
    CHECK_EQ(style_of(syn, b, "title ?>"), SYN_variable);
    CHECK_EQ(style_of(syn, b, "namespace"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "/** A user"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "final"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "class"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "User"), SYN_type);
    CHECK_EQ(style_of(syn, b, "extends"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "Model"), SYN_type);
    CHECK_EQ(style_of(syn, b, "TABLE"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "'users'"), SYN_string);
    CHECK_EQ(style_of(syn, b, "private"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "string $name"), SYN_type);
    CHECK_EQ(style_of(syn, b, "null"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "function __"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "__construct"), SYN_type);
    CHECK_EQ(style_of(syn, b, "this->"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "Suit"), SYN_type);
    CHECK_EQ(style_of(syn, b, "find"), SYN_function);
    CHECK_EQ(style_of(syn, b, "SELECT"), SYN_keyword); // SQL, injected
    CHECK_EQ(style_of(syn, b, "return new"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "enum"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "Hearts"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "helper"), SYN_function);
    CHECK_EQ(style_of(syn, b, "count"), SYN_function);
    CHECK_EQ(style_of(syn, b, "0x1F"), SYN_number);
    CHECK_EQ(style_of(syn, b, "// a comment"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "p>Bye"), SYN_tag);
    u32 end;
    CHECK(syntax_fold_at(syn, 9, &end) && end == 24);  // the class body
    CHECK(syntax_fold_at(syn, 14, &end) && end == 15); // a method body
    CHECK(syntax_fold_at(syn, 20, &end) && end == 22); // the heredoc
    const Rope *rope = buf_text(b);
    u32 row;
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 14), &row) && row == 14);
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    static const char *names[] = {"App\\Models", "User", "TABLE",  "$name", "__construct",
                                  "find",        "Suit", "Hearts", "helper"};
    CHECK_EQ(outline.len, ARRAY_LEN(names));
    for (usize i = 0; i < MIN(outline.len, ARRAY_LEN(names)); i++)
        CHECK_STR(outline.items[i].name, str_from_cstr(names[i]));
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
    LanguageSettings set = language_settings(lang);
    CHECK_STR(str_from_cstr(set.line_comment), S("//"));
    CHECK_STR(str_from_cstr(set.block_comment[0]), S("/*"));
    CHECK_EQ(set.indent_width, 4);
}

// The languages read from one sample file each, in tests/data/languages: the file's language
// by its path, a parse without errors, a few colors, the outline and the comment markers.
typedef struct LanguageCase {
    const char *file, *path, *language;
    struct {
        const char *needle;
        int style;
    } styles[8];
    const char *outline; // the names, separated by commas; NULL: not checked
    const char *line_comment;
} LanguageCase;

static const LanguageCase k_language_cases[] = {
    {"App.m",
     "Sources/App.m",
     "objc",
     {{"@interface", SYN_keyword},
      {"NSObject", SYN_type},
      {"// A greeter", SYN_comment},
      {"\"Hello", SYN_string},
      {"for (", SYN_keyword},
      {"0;", SYN_number}},
     "Greeter,greet,Greeter,greet,main",
     "//"},
    {"Lib.fs",
     "src/Lib.fs",
     "fsharp",
     {{"module", SYN_keyword},
      {"/// A shape", SYN_comment},
      {"Circle of", SYN_type},
      {"match", SYN_keyword},
      {"3.14", SYN_number},
      {"\"Hello", SYN_string}},
     "Demo.Lib,Shape,Point,area,answer,greet",
     "//"},
    {"Lib.fsi",
     "src/Lib.fsi",
     "fsharp_signature",
     {{"module", SYN_keyword},
      {"/// A shape", SYN_comment},
      {"Circle of", SYN_type},
      {"radius", SYN_variable},
      {"Width", SYN_function},
      {"area", SYN_function},
      {"answer", SYN_constant},
      {"42", SYN_number}},
     "Demo.Lib,Shape,Point,Canvas,Width,area,answer,greet",
     "//"},
    // An MSBuild project is XML.
    {"App.csproj",
     "src/App/App.csproj",
     "xml",
     {{"<!-- The", SYN_comment},
      {"Project Sdk", SYN_tag},
      {"Sdk=", SYN_attribute},
      {"\"Serilog\"", SYN_string}},
     NULL,
     ""},
    {"main.jl",
     "src/main.jl",
     "julia",
     {{"module", SYN_keyword},
      {"# A point", SYN_comment},
      {"struct", SYN_keyword},
      {"function", SYN_keyword},
      {"return", SYN_keyword},
      {"#= block", SYN_comment}},
     "Demo,Point{T},Shape,norm,twice",
     "#"},
    {"app.nim",
     "src/app.nim",
     "nim",
     {{"## A module", SYN_comment},
      {"import", SYN_keyword},
      {"proc", SYN_keyword},
      {"#[ block", SYN_comment},
      {"2\n", SYN_number}},
     "Point,Color,add,double,twice",
     "#"},
    {"Main.elm",
     "src/Main.elm",
     "elm",
     {{"module", SYN_keyword},
      {"-- A view", SYN_comment},
      {"case", SYN_keyword},
      {"1 }", SYN_number}},
     "Main,Model,Msg,send,update,view",
     "--"},
    {"api.proto",
     "proto/api.proto",
     "proto",
     {{"syntax", SYN_keyword},
      {"\"google", SYN_string},
      {"// A user", SYN_comment},
      {"message", SYN_keyword},
      {"string name", SYN_type},
      {"1;\n  repeated", SYN_number}},
     "User,Role,Users,Get",
     "//"},
    {"main.adb",
     "src/main.adb",
     "ada",
     {{"with", SYN_keyword},
      {"--  A greeting", SYN_comment},
      {"procedure", SYN_keyword},
      {"\"Hello", SYN_string},
      {"3 loop", SYN_number}},
     "Greet,Color,Hello,Double",
     "--"},
    {"setup.cfg",
     "setup.cfg",
     "ini",
     {{"; Settings", SYN_comment},
      {"metadata", SYN_type},
      {"name =", SYN_property},
      {"demo", SYN_string}},
     "metadata,options",
     ";"},
    {"default.po",
     "priv/gettext/it/LC_MESSAGES/default.po",
     "po",
     {{"# Translations", SYN_comment},
      {"msgid", SYN_keyword},
      {"\"Benvenuto", SYN_string},
      {"\\n", SYN_escape},
      {"lib/app/page.ex", SYN_string},
      {"elixir-format", SYN_label},
      {"0] \"Un", SYN_number}},
     NULL,
     "#"},
    {"env.local",
     "app/.env.local",
     "dotenv",
     {{"# Database", SYN_comment}, {"\"postgres", SYN_string}, {"export", SYN_keyword}},
     NULL,
     "#"},
    {"fix.patch",
     "fix.patch",
     "diff",
     {{"return 1", SYN_deleted}, {"return 0", SYN_inserted}, {"More text", SYN_inserted}},
     "b/src/main.c,@@ -1,3 +1,3 @@,b/README.md,@@ -10,2 +10,3 @@ Intro",
     ""},
    {"COMMIT_EDITMSG",
     "repo/.git/COMMIT_EDITMSG",
     "gitcommit",
     {{"# Please", SYN_comment},
      {"feat", SYN_keyword},
      {"Signed-off-by", SYN_label},
      {"int a = 1", SYN_deleted},
      {"int a = 2", SYN_inserted}},
     NULL,
     "#"},
    {"data.csv",
     "data.csv",
     "csv",
     {{"36", SYN_number}, {"9.5", SYN_number}, {"true", SYN_constant}, {"Ada", SYN_string}},
     NULL,
     ""},
    {"data.tsv", "data.tsv", "tsv", {{"36", SYN_number}, {"Ada", SYN_string}}, NULL, ""},
    {"Main.java",
     "src/demo/Main.java",
     "java",
     {{"package", SYN_keyword},
      {"/** A greeter", SYN_comment},
      {"class", SYN_keyword},
      {"MAX", SYN_constant},
      {"String name", SYN_type},
      {"\"Hello", SYN_string},
      {"println", SYN_function},
      {"3;", SYN_number}},
     "Main,MAX,name,Main,greet,Color,RED,GREEN,Point,Shape,area",
     "//"},
    {"Main.kt",
     "src/Main.kt",
     "kotlin",
     {{"object", SYN_keyword},
      {"/** A point", SYN_comment},
      {"class", SYN_keyword},
      {"fun norm", SYN_keyword},
      {"42", SYN_number},
      {"\"yes\"", SYN_string}},
     "Point,Registry,items,Name,norm,answer,main",
     "//"},
    {"Program.cs",
     "src/Program.cs",
     "csharp",
     {{"using", SYN_keyword},
      {"/// <summary>", SYN_comment},
      {"class", SYN_keyword},
      {"Greeter\n", SYN_type},
      {"WriteLine", SYN_function},
      {"3;", SYN_number}},
     "Demo,Greeter,Name,Greeter,Greet,Color,Red,Green,Point,IShape,Area",
     "//"},
    {"main.swift",
     "Sources/main.swift",
     "swift",
     {{"import", SYN_keyword},
      {"/// A shape", SYN_comment},
      {"protocol", SYN_keyword},
      {"struct", SYN_keyword},
      {"func area", SYN_keyword},
      {"\"Hello", SYN_string}},
     "Shape,area,Circle,radius,label,init,area,Color,red,green,Box,items,Name,greet",
     "//"},
    {"family.pro",
     "src/family.pro",
     "prolog",
     {{"% Family", SYN_comment},
      {"parent(tom", SYN_function},
      {"tom", SYN_constant},
      {"X, Z", SYN_variable},
      {"/* A block", SYN_comment},
      {"!", SYN_keyword}},
     "parent,parent,grandparent,count,greet",
     "%"},
    {"app.pl",
     "bin/app.pl",
     "perl",
     {{"# Counts", SYN_comment},
      {"use strict", SYN_keyword},
      {"Counter;", SYN_type},
      {"new {", SYN_function},
      {"$class", SYN_variable},
      {"\"counter\"", SYN_string},
      {"@ARGV", SYN_constant},
      {"=head1", SYN_comment}},
     "Counter,new,add,report,main",
     "#"},
    {"Blink.ino",
     "Blink/Blink.ino",
     "arduino",
     {{"// Blinks", SYN_comment},
      {"Serial.begin", SYN_constant},
      {"OUTPUT", SYN_constant},
      {"HIGH", SYN_constant},
      {"A0", SYN_constant},
      {"pinMode", SYN_function},
      {"9600", SYN_number},
      {"void loop", SYN_type}},
     "setup,loop",
     "//"},
    {"bracket.scad",
     "models/bracket.scad",
     "openscad",
     {{"// A wall", SYN_comment},
      {"include", SYN_keyword},
      {"module", SYN_keyword},
      {"plate(w", SYN_function},
      {"cube", SYN_function},
      {"$fn", SYN_constant},
      {"32", SYN_number},
      {"\"half\"", SYN_string}},
     "width,holes,plate,half",
     "//"},
    {"blink.pio",
     "src/blink.pio",
     "pio",
     {{"; Blinks", SYN_comment},
      {"pull", SYN_function},
      {"31", SYN_number},
      {"lp1:", SYN_variable},
      {"static inline", SYN_keyword}, // C, in the c-sdk block
      {"uint sm", SYN_type},
      {"def blink_init", SYN_keyword}}, // Python, in the python block
     "blink,DELAY,lp1,lp2,c-sdk,python",
     ";"},
    {"tri.stl",
     "models/tri.stl",
     "stl",
     {{"solid", SYN_keyword},
      {"tri", SYN_type},
      {"normal", SYN_keyword},
      {"loop", SYN_keyword},
      {"vertex 1.5", SYN_keyword},
      {"1.5", SYN_number},
      {"1.000000e+00", SYN_number},
      {"-2.5E-1", SYN_number}},
     "tri,second part",
     ""},
    {"part.step",
     "models/part.step",
     "step",
     {{"ISO-10303-21", SYN_keyword},
      {"/* A plate", SYN_comment},
      {"FILE_NAME", SYN_type},
      {"#3=", SYN_label},
      {"#2));", SYN_variable},
      {"'it''s flat'", SYN_string},
      {"1.E-05", SYN_number},
      {".T.", SYN_constant}},
     "HEADER,FILE_DESCRIPTION,FILE_NAME,FILE_SCHEMA,DATA,Plate",
     ""},
    {"Shapes.scala",
     "src/Shapes.scala",
     "scala",
     {{"sealed", SYN_keyword},
      {"/** A shape", SYN_comment},
      {"def area", SYN_keyword},
      {"match", SYN_keyword},
      {"try Registry", SYN_keyword},
      {"42", SYN_number},
      {"\"something else\"", SYN_string}},
     "Shape,area,Circle,area,Registry,items,register,Color,Name,describe,run",
     "//"},
    {"shop.graphql",
     "src/shop.graphql",
     "graphql",
     {{"# The schema", SYN_comment},
      {"type Product", SYN_keyword},
      {"Product implements", SYN_type},
      {"\"\"\"A product", SYN_comment},
      {"10", SYN_number},
      {"query Cheap", SYN_keyword}},
     "schema,Product,id,name,price,Node,id,Currency,ProductFilter,Query,products,Cheap,Basics",
     "#"},
    {"job.hcl",
     "deploy/job.hcl",
     "hcl",
     {{"# A job", SYN_comment},
      {"job \"web\"", SYN_type},
      {"datacenters", SYN_property},
      {"\"dc1\"", SYN_string},
      {"2", SYN_number},
      {"true", SYN_constant},
      {"null", SYN_constant},
      {"DEBUG", SYN_property}},
     "web,app,server,config",
     "#"},
    {"main.tf",
     "infra/main.tf",
     "terraform",
     {{"# Web", SYN_comment},
      {"resource", SYN_keyword},
      {"aws_instance\"", SYN_type},
      {"var.region", SYN_constant},
      {"count ", SYN_keyword},
      {"upper", SYN_function},
      {"lifecycle", SYN_keyword},
      {"\"t3.micro\"", SYN_string}},
     "terraform,region,locals,web,lifecycle,ids",
     "#"},
    {"prod.tfvars",
     "infra/prod.tfvars",
     "terraform",
     {{"region", SYN_property}, {"\"eu-west-1\"", SYN_string}, {"team", SYN_property}},
     "region,tags",
     "#"},
};

// Blocks, objects and lists of HCL fold and indent what they hold, in Terraform's files too.
TEST(syntax_hcl_folds_and_indents) {
    const char *paths[] = {"job.hcl", "main.tf"};
    for (usize i = 0; i < ARRAY_LEN(paths); i++) {
        Buffer *b = buf_new(1, S("job \"web\" {\n"
                                 "  env = {\n"
                                 "    DEBUG = true\n"
                                 "  }\n"
                                 "  ports = [\n"
                                 "    \"http\",\n"
                                 "  ]\n"
                                 "}\n"));
        const Language *lang = registry_for_path(reg(), str_from_cstr(paths[i]));
        CHECK(lang != NULL);
        if (!lang) {
            buf_free(b);
            continue;
        }
        Syntax *syn = syntax_new(b, reg(), lang, NULL);
        u32 end = 0;
        CHECK(syntax_fold_at(syn, 0, &end) && end == 6); // the block
        CHECK(syntax_fold_at(syn, 1, &end) && end == 2); // the object
        CHECK(syntax_fold_at(syn, 4, &end) && end == 5); // the list
        const Rope *rope = buf_text(b);
        u32 row = 0;
        CHECK(syntax_indent_parent(syn, rope_line_end(rope, 0), &row) && row == 0);
        CHECK(syntax_indent_parent(syn, rope_line_end(rope, 1), &row) && row == 1);
        CHECK(syntax_indent_parent(syn, rope_line_end(rope, 4), &row) && row == 4);
        syntax_free(syn);
        buf_free(b);
    }
}

// Scala 3 bodies without braces fold as those with them.
TEST(syntax_scala_folds_and_indents) {
    Buffer *b = buf_new(1, S("object A {\n"
                             "  def f(x: Int): Int =\n"
                             "    x match\n"
                             "      case 1 => 2\n"
                             "      case _ => 3\n"
                             "}\n"
                             "trait B:\n"
                             "  def g: Int\n"
                             "  def h: Int\n"));
    const Language *lang = registry_find(reg(), S("scala"));
    CHECK(lang != NULL);
    if (!lang) {
        buf_free(b);
        return;
    }
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    u32 end = 0;
    CHECK(syntax_fold_at(syn, 0, &end) && end == 4); // the object's body
    CHECK(syntax_fold_at(syn, 2, &end) && end == 4); // the cases
    CHECK(syntax_fold_at(syn, 6, &end) && end == 8); // the trait's body, by indentation
    const Rope *rope = buf_text(b);
    u32 row = 0;
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 0), &row) && row == 0);
    syntax_free(syn);
    buf_free(b);
}

// A subroutine, a list and a loop in it and a here-document fold in Perl, and a block indents.
TEST(syntax_perl_folds_and_indents) {
    Buffer *b = buf_new(1, S("sub total {\n"
                             "    my @n = (\n"
                             "        1,\n"
                             "    );\n"
                             "    for my $x (@n) {\n"
                             "        print $x;\n"
                             "    }\n"
                             "}\n"
                             "print <<\"END\";\n"
                             "one\n"
                             "two\n"
                             "END\n"));
    const Language *lang = registry_for_path(reg(), S("total.pl"));
    CHECK(lang != NULL);
    if (!lang) {
        buf_free(b);
        return;
    }
    CHECK_STR(language_name(lang), S("perl"));
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    u32 end = 0;
    CHECK(syntax_fold_at(syn, 0, &end) && end == 6);  // the subroutine
    CHECK(syntax_fold_at(syn, 1, &end) && end == 2);  // the list
    CHECK(syntax_fold_at(syn, 4, &end) && end == 5);  // the loop
    CHECK(syntax_fold_at(syn, 9, &end) && end == 11); // the here-document, with its last line
    CHECK(!syntax_fold_at(syn, 5, &end));
    const Rope *rope = buf_text(b);
    u32 row = 0;
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 0), &row) && row == 0);
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 4), &row) && row == 4);
    syntax_free(syn);
    buf_free(b);
}

// The variables Perl sets by itself are told from a program's own, a regular expression and
// a here-document are strings, and a built-in function is a function.
TEST(syntax_perl_colors) {
    Buffer *b = buf_new(1, S("my %seen;\n"
                             "for (@ARGV) {\n"
                             "    next if $seen{$_}++ or !/^\\d+$/;\n"
                             "    push @list, $ENV{HOME};\n"
                             "}\n"
                             "print <<\"END\";\n"
                             "body\n"
                             "END\n"
                             "sub area :lvalue { return $w * $h }\n"));
    const Language *lang = registry_find(reg(), S("perl"));
    CHECK(lang != NULL);
    if (!lang) {
        buf_free(b);
        return;
    }
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    CHECK_EQ(style_of(syn, b, "%seen"), SYN_variable);
    CHECK_EQ(style_of(syn, b, "@ARGV"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "$_}"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "$ENV"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "@list"), SYN_variable);
    CHECK_EQ(style_of(syn, b, "$w"), SYN_variable);
    CHECK_EQ(style_of(syn, b, "^\\d"), SYN_string);
    CHECK_EQ(style_of(syn, b, "body"), SYN_string);
    CHECK_EQ(style_of(syn, b, "push"), SYN_function);
    CHECK_EQ(style_of(syn, b, "area"), SYN_function);
    CHECK_EQ(style_of(syn, b, "lvalue"), SYN_attribute);
    CHECK_EQ(style_of(syn, b, "next"), SYN_keyword);
    syntax_free(syn);
    buf_free(b);
}

// The two sections of a STEP file fold, and its block comment is the one Toggle Comment uses.
TEST(syntax_step_folds_and_comments) {
    Buffer *b = buf_new(1, S("ISO-10303-21;\n"
                             "HEADER;\n"
                             "FILE_SCHEMA(('CONFIG_CONTROL_DESIGN'));\n"
                             "ENDSEC;\n"
                             "DATA;\n"
                             "#1=CARTESIAN_POINT('',(0.,0.,0.));\n"
                             "#2=VERTEX_POINT('',#1);\n"
                             "ENDSEC;\n"
                             "END-ISO-10303-21;\n"));
    const Language *lang = registry_for_path(reg(), S("part.stp"));
    CHECK(lang != NULL);
    if (!lang) {
        buf_free(b);
        return;
    }
    CHECK_STR(language_name(lang), S("step"));
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    u32 end = 0;
    CHECK(syntax_fold_at(syn, 1, &end) && end == 3); // the header, with its ENDSEC
    CHECK(syntax_fold_at(syn, 4, &end) && end == 7); // the data
    CHECK(!syntax_fold_at(syn, 0, &end));
    CHECK(!syntax_fold_at(syn, 5, &end));
    LanguageSettings set = language_settings(lang);
    CHECK_STR(str_from_cstr(set.line_comment), S(""));
    CHECK_STR(str_from_cstr(set.block_comment[0]), S("/*"));
    CHECK_STR(str_from_cstr(set.block_comment[1]), S("*/"));
    syntax_free(syn);
    buf_free(b);
}

// What the grammar, made for IFC, does not read of STEP: an instance of several types at once.
// The lines after it keep their colors, and a product after it is still in the outline.
TEST(syntax_step_recovers_after_a_complex_instance) {
    Buffer *b = buf_new(1, S("ISO-10303-21;\n"
                             "DATA;\n"
                             "#1=CARTESIAN_POINT('before',(0.,0.,0.));\n"
                             "#2=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));\n"
                             "#3=PRODUCT('after','','',(#1));\n"
                             "#4=DIRECTION('a /* b',(1.,0.,0.));\n"
                             "ENDSEC;\n"
                             "END-ISO-10303-21;\n"));
    const Language *lang = registry_find(reg(), S("step"));
    CHECK(lang != NULL);
    if (!lang) {
        buf_free(b);
        return;
    }
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    CHECK_EQ(style_of(syn, b, "'before'"), SYN_string);
    CHECK_EQ(style_of(syn, b, "SI_UNIT"), SYN_type);
    CHECK_EQ(style_of(syn, b, ".METRE."), SYN_constant);
    CHECK_EQ(style_of(syn, b, "#3="), SYN_label);
    CHECK_EQ(style_of(syn, b, "PRODUCT"), SYN_type);
    CHECK_EQ(style_of(syn, b, "'after'"), SYN_string);
    CHECK_EQ(style_of(syn, b, "'a /* b'"), SYN_string);
    CHECK_EQ(style_of(syn, b, "DIRECTION"), SYN_type);
    CHECK_EQ(style_of(syn, b, "1.,0.,0.)"), SYN_number);
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    Str got = {0};
    for (usize i = 0; i < outline.len; i++)
        got = str_fmt(a, "%.*s%s%.*s", STR_ARG(got), i ? "," : "", STR_ARG(outline.items[i].name));
    CHECK_STR(got, S("DATA,after"));
    array_free(&outline);
    arena_free(a);
    syntax_free(syn);
    buf_free(b);
}

// A module's body, a list and a call's arguments fold and indent in OpenSCAD.
TEST(syntax_openscad_folds_and_indents) {
    Buffer *b = buf_new(1, S("module m() {\n"
                             "    cube([\n"
                             "        1,\n"
                             "        2,\n"
                             "    ]);\n"
                             "}\n"));
    const Language *lang = registry_find(reg(), S("openscad"));
    CHECK(lang != NULL);
    if (!lang) {
        buf_free(b);
        return;
    }
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    u32 end = 0;
    CHECK(syntax_fold_at(syn, 0, &end) && end == 4); // the body
    CHECK(syntax_fold_at(syn, 1, &end) && end == 3); // the list
    const Rope *rope = buf_text(b);
    u32 row = 0;
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 0), &row) && row == 0);
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 1), &row) && row == 1);
    syntax_free(syn);
    buf_free(b);
}

TEST(syntax_sample_files) {
    for (usize c = 0; c < ARRAY_LEN(k_language_cases); c++) {
        const LanguageCase *lc = &k_language_cases[c];
        char file[1024];
        snprintf(file, sizeof file, "%s/languages/%s", WYE_TEST_DATA_DIR, lc->file);
        Arena *a = arena_new(0);
        Str text;
        bool read = os_read_file(a, file, &text);
        CHECK(read);
        const Language *lang = registry_for_path(reg(), str_from_cstr(lc->path));
        CHECK(lang != NULL);
        if (!read || !lang) {
            fprintf(stderr, "    case %s\n", lc->file);
            arena_free(a);
            continue;
        }
        CHECK_STR(language_name(lang), str_from_cstr(lc->language));
        Buffer *b = buf_new(1, text);
        Syntax *syn = syntax_new(b, reg(), lang, NULL);
        char *sexp = syntax_sexp(syn);
        CHECK(sexp && !strstr(sexp, "ERROR") && !strstr(sexp, "MISSING"));
        if (sexp && (strstr(sexp, "ERROR") || strstr(sexp, "MISSING")))
            fprintf(stderr, "    case %s: %s\n", lc->file, sexp);
        free(sexp);
        for (usize i = 0; i < ARRAY_LEN(lc->styles) && lc->styles[i].needle; i++) {
            int got = style_of(syn, b, lc->styles[i].needle);
            CHECK_EQ(got, lc->styles[i].style);
            if (got != lc->styles[i].style)
                fprintf(stderr, "    case %s, \"%s\"\n", lc->file, lc->styles[i].needle);
        }
        if (lc->outline) {
            Outline outline = {0};
            syntax_outline(syn, a, &outline);
            Str got = {0};
            for (usize i = 0; i < outline.len; i++)
                got = str_fmt(a, "%.*s%s%.*s", STR_ARG(got), i ? "," : "",
                              STR_ARG(outline.items[i].name));
            CHECK_STR(got, str_from_cstr(lc->outline));
            array_free(&outline);
        }
        LanguageSettings set = language_settings(lang);
        CHECK_STR(str_from_cstr(set.line_comment), str_from_cstr(lc->line_comment));
        syntax_free(syn);
        buf_free(b);
        arena_free(a);
    }
}

// F# signature files fold their types, members and comments.
TEST(syntax_fsharp_signature_folds) {
    Buffer *b = buf_new(1, S("module Demo.Lib\n"
                             "\n"
                             "(* block\n"
                             "   comment *)\n"
                             "type Shape =\n"
                             "    | Circle of float\n"
                             "    | Square of float\n"
                             "\n"
                             "val area:\n"
                             "    shape: Shape ->\n"
                             "        float\n"));
    const Language *lang = registry_for_path(reg(), S("Lib.fsi"));
    CHECK(lang != NULL);
    if (!lang) {
        buf_free(b);
        return;
    }
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    u32 end = 0;
    CHECK(syntax_fold_at(syn, 2, &end) && end == 3);
    CHECK(syntax_fold_at(syn, 4, &end) && end == 6);
    CHECK(syntax_fold_at(syn, 8, &end) && end == 10);
    LanguageSettings set = language_settings(lang);
    CHECK_STR(str_from_cstr(set.block_comment[0]), S("(*"));
    CHECK_EQ(set.indent_width, 4);
    syntax_free(syn);
    buf_free(b);
}

// Nix: attribute sets, functions with formals, let, strings with interpolation and paths.
TEST(syntax_nix) {
    Buffer *b = buf_new(1, S("# A package.\n"
                             "{ lib, stdenv, enable ? true, ... }:\n"
                             "let\n"
                             "  name = \"wye-${version}\";\n"
                             "  version = \"0.9\";\n"
                             "  double = x: x * 2;\n"
                             "in\n"
                             "stdenv.mkDerivation {\n"
                             "  inherit name;\n"
                             "  src = ./.;\n"
                             "  meta.platforms = lib.platforms.unix;\n"
                             "  script = ''\n"
                             "    echo ''${HOME}\n"
                             "  '';\n"
                             "  n = builtins.length [ 1 2.5 null ];\n"
                             "  /* old */ d = if enable then import ./d.nix else double 3;\n"
                             "}\n"));
    const Language *lang = registry_for_path(reg(), S("pkgs/wye/default.nix"));
    CHECK(lang != NULL);
    if (lang) CHECK_STR(language_name(lang), S("nix"));
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, "# A package"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "lib, "), SYN_variable); // a formal
    CHECK_EQ(style_of(syn, b, "? true"), SYN_operator);
    CHECK_EQ(style_of(syn, b, "true"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "let"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "name ="), SYN_property);
    CHECK_EQ(style_of(syn, b, "\"wye-"), SYN_string);
    CHECK_EQ(style_of(syn, b, "${version}"), SYN_operator);
    CHECK_EQ(style_of(syn, b, "version}"), SYN_variable);
    CHECK_EQ(style_of(syn, b, "double ="), SYN_function); // bound to a function
    CHECK_EQ(style_of(syn, b, "* 2"), SYN_operator);
    CHECK_EQ(style_of(syn, b, "2;"), SYN_number);
    CHECK_EQ(style_of(syn, b, "in\n"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "mkDerivation"), SYN_function); // called
    CHECK_EQ(style_of(syn, b, "inherit"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "name;"), SYN_property);
    CHECK_EQ(style_of(syn, b, "./.;"), SYN_string);
    CHECK_EQ(style_of(syn, b, "platforms ="), SYN_property);
    CHECK_EQ(style_of(syn, b, "''\n"), SYN_string);
    CHECK_EQ(style_of(syn, b, "''$"), SYN_escape);
    CHECK_EQ(style_of(syn, b, "builtins"), SYN_type);
    CHECK_EQ(style_of(syn, b, "2.5"), SYN_number);
    CHECK_EQ(style_of(syn, b, "null"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "/* old"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "if"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "import"), SYN_function);
    CHECK_EQ(style_of(syn, b, "double 3"), SYN_function);
    u32 end;
    CHECK(syntax_fold_at(syn, 7, &end) && end == 15);  // the derivation's attribute set
    CHECK(syntax_fold_at(syn, 11, &end) && end == 13); // the string, with its closing line
    const Rope *rope = buf_text(b);
    u32 row;
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 3), &row) && row == 2); // in the let
    CHECK(syntax_indent_parent(syn, rope_line_end(rope, 8), &row) && row == 7); // in the set
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    static const char *names[] = {"name",           "version", "double", "src",
                                  "meta.platforms", "script",  "n",      "d"};
    CHECK_EQ(outline.len, ARRAY_LEN(names));
    for (usize i = 0; i < MIN(outline.len, ARRAY_LEN(names)); i++)
        CHECK_STR(outline.items[i].name, str_from_cstr(names[i]));
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
    LanguageSettings set = language_settings(lang);
    CHECK_STR(str_from_cstr(set.line_comment), S("#"));
    CHECK_STR(str_from_cstr(set.block_comment[0]), S("/*"));
    CHECK_EQ(set.indent_width, 2);
}

// A macro the file defines is colored as syntax where it is used, and only there; renaming
// its definition takes the color away from its uses.
TEST(syntax_racket_own_macros) {
    Buffer *b = buf_new(1, S("#lang racket\n"
                             "(define-syntax-rule (swap! a b)\n"
                             "  (let ([t a]) (set! a b) (set! b t)))\n"
                             "(define-syntax (unless2 stx) #'0)\n"
                             "(define (f x y)\n"
                             "  (swap! x y)\n"
                             "  (unless2 x)\n"
                             "  (other x))\n"));
    const Language *lang = registry_find(reg(), S("racket"));
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    syntax_parse_now(syn);
    CHECK_EQ(style_of(syn, b, "swap! x"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "unless2 x"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "other x"), SYN_function); // not a macro of the file
    CHECK_EQ(style_of(syn, b, "swap! a"), SYN_function); // the name being defined
    // Renamed where it is defined: its use is a plain call again.
    u32 at = (u32)str_find(rope_to_str(buf_text(b), scratch_begin(NULL).arena), S("swap! a"));
    buf_edit(b, at, at + 5, S("trade"));
    syntax_update(syn);
    syntax_parse_now(syn);
    CHECK_EQ(style_of(syn, b, "swap! x"), SYN_function);
    CHECK_EQ(style_of(syn, b, "trade a"), SYN_function);
    syntax_free(syn);
    buf_free(b);
    // In a Markdown code block the names are not collected: its macros are plain calls.
    b = buf_new(1, S("# Notes\n\n```racket\n(define-syntax-rule (m x) x)\n(m 1)\n```\n"));
    syn = syntax_new(b, reg(), registry_find(reg(), S("markdown")), NULL);
    syntax_parse_now(syn);
    CHECK_EQ(style_of(syn, b, "define-syntax-rule"), SYN_keyword); // Racket inside
    CHECK_EQ(style_of(syn, b, "m 1"), SYN_function);
    syntax_free(syn);
    buf_free(b);
    // A file that defines no macro: a call is a call.
    b = buf_new(1, S("#lang racket\n(plain 1)\n"));
    syn = syntax_new(b, reg(), lang, NULL);
    syntax_parse_now(syn);
    CHECK_EQ(style_of(syn, b, "plain"), SYN_function);
    syntax_free(syn);
    buf_free(b);
}

// XML: tags and attributes as in HTML, the declaration and an internal DTD subset.
TEST(syntax_xml) {
    Buffer *b = buf_new(1, S("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                             "<!DOCTYPE note [\n"
                             "  <!ENTITY who \"World\">\n"
                             "]>\n"
                             "<!-- A note. -->\n"
                             "<note id=\"n1\" lang=\"en\">\n"
                             "  <to>&who;</to>\n"
                             "  <body><![CDATA[a < b]]></body>\n"
                             "  <item name=\"first\"/>\n"
                             "</note>\n"));
    const Language *lang = registry_for_path(reg(), S("data/note.xml"));
    CHECK(lang != NULL);
    if (lang) CHECK_STR(language_name(lang), S("xml"));
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, "xml "), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "version"), SYN_attribute);
    CHECK_EQ(style_of(syn, b, "1.0"), SYN_number);
    CHECK_EQ(style_of(syn, b, "DOCTYPE"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "ENTITY"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "who \""), SYN_constant);
    CHECK_EQ(style_of(syn, b, "\"World\""), SYN_string);
    CHECK_EQ(style_of(syn, b, "<!-- A note"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "note id"), SYN_tag);
    CHECK_EQ(style_of(syn, b, "id="), SYN_attribute);
    CHECK_EQ(style_of(syn, b, "\"n1\""), SYN_string);
    CHECK_EQ(style_of(syn, b, "&who;"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "a < b"), SYN_literal);
    CHECK_EQ(style_of(syn, b, "item"), SYN_tag);
    CHECK_EQ(style_of(syn, b, "</note"), SYN_punctuation);
    u32 end;
    CHECK(syntax_fold_at(syn, 1, &end) && end == 3); // the DTD subset
    CHECK(syntax_fold_at(syn, 5, &end) && end == 9); // the root element
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    CHECK_EQ(outline.len, 2); // the elements with an id or a name
    if (outline.len == 2) {
        CHECK_STR(outline.items[0].name, S("n1")); // without the quotes
        CHECK_STR(outline.items[1].name, S("first"));
        CHECK_EQ(outline.items[1].depth, 1);
    }
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
    LanguageSettings set = language_settings(lang);
    CHECK_STR(str_from_cstr(set.block_comment[0]), S("<!--"));
    CHECK_STR(language_name(registry_for_path(reg(), S("icon.svg"))), S("xml"));
    CHECK_STR(language_name(registry_for_path(reg(), S("app/pom.xml"))), S("xml"));
}

// A DTD on its own: declarations colored as in XML's internal subset, an outline of what it
// declares, a conditional section that folds.
TEST(syntax_dtd) {
    Buffer *b = buf_new(1, S("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                             "<!-- Notes. -->\n"
                             "<!ENTITY % draft \"INCLUDE\">\n"
                             "<!ELEMENT note (to, body)>\n"
                             "<!ATTLIST note\n"
                             "  id ID #REQUIRED\n"
                             "  kind (memo|letter) \"memo\">\n"
                             "<![%draft;[\n"
                             "  <!ELEMENT to (#PCDATA)>\n"
                             "]]>\n"
                             "<!ENTITY copy \"&#169;\">\n"));
    const Language *lang = registry_for_path(reg(), S("schema/note.dtd"));
    CHECK(lang != NULL);
    if (lang) CHECK_STR(language_name(lang), S("dtd"));
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, "xml "), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "1.0"), SYN_number);
    CHECK_EQ(style_of(syn, b, "<!-- Notes"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "ENTITY % draft"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "draft \""), SYN_constant);
    CHECK_EQ(style_of(syn, b, "note (to"), SYN_tag);
    CHECK_EQ(style_of(syn, b, "to, body"), SYN_tag);
    CHECK_EQ(style_of(syn, b, "id ID"), SYN_attribute);
    CHECK_EQ(style_of(syn, b, "ID #"), SYN_type);
    CHECK_EQ(style_of(syn, b, "#REQUIRED"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "memo|"), SYN_string);
    CHECK_EQ(style_of(syn, b, "%draft;"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "#PCDATA"), SYN_constant);
    u32 end;
    CHECK(syntax_fold_at(syn, 4, &end) && end == 6); // the attribute list
    CHECK(syntax_fold_at(syn, 7, &end) && end == 9); // the conditional section
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    static const char *names[] = {"draft", "note", "note", "to", "copy"};
    CHECK_EQ(outline.len, ARRAY_LEN(names));
    for (usize i = 0; i < MIN(outline.len, ARRAY_LEN(names)); i++)
        CHECK_STR(outline.items[i].name, str_from_cstr(names[i]));
    array_free(&outline);
    syntax_free(syn);
    buf_free(b);
    arena_free(a);
    LanguageSettings set = language_settings(lang);
    CHECK_STR(str_from_cstr(set.block_comment[0]), S("<!--"));
    CHECK_STR(language_name(registry_for_path(reg(), S("chars.ent"))), S("dtd"));
}

// JSON Lines: a value per line, each parsed and colored as JSON, without errors.
TEST(syntax_jsonl) {
    const Language *lang = registry_for_path(reg(), S("logs/events.jsonl"));
    CHECK(lang != NULL);
    if (!lang) return;
    CHECK_STR(language_name(lang), S("jsonl"));
    Buffer *b = buf_new(1, S("{\"id\": 1, \"ok\": true}\n"
                             "{\"id\": 2, \"tags\": [\"a\", \"b\"],\n \"more\": {\"x\": null}}\n"
                             "[3, 4]\n"));
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, "\"id\": 2"), SYN_property);
    CHECK_EQ(style_of(syn, b, "true"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "\"a\""), SYN_string);
    CHECK_EQ(style_of(syn, b, "3, 4"), SYN_number);
    u32 end;
    CHECK(syntax_fold_at(syn, 1, &end) && end == 2); // a value over two lines
    syntax_free(syn);
    buf_free(b);
}

// A Livebook notebook is Markdown, with its Elixir cells colored as Elixir.
TEST(syntax_livemd) {
    const Language *lang = registry_for_path(reg(), S("notebooks/intro.livemd"));
    CHECK(lang != NULL);
    if (!lang) return;
    CHECK_STR(language_name(lang), S("markdown"));
    Buffer *b = buf_new(1, S("# Intro\n\n<!-- livebook:{\"autosave_interval_s\":30} -->\n\n"
                             "## Section\n\n```elixir\ndefmodule Hello do\n  def hi, do: :ok\nend\n"
                             "```\n"));
    Syntax *syn = syntax_new(b, reg(), lang, NULL);
    CHECK_EQ(style_of(syn, b, "Intro"), SYN_title);
    CHECK_EQ(style_of(syn, b, "defmodule"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, ":ok"), SYN_constant);
    syntax_free(syn);
    buf_free(b);
}

// Zig's colors hang on regular expressions over names (#match?, from the
// grammar's #lua-match?): names in capitals are constants, capitalised ones
// types, and the rest neither.
TEST(syntax_zig_name_patterns) {
    Buffer *b = buf_new(1, S("const std = @import(\"std\");\nconst MAX_LEN = 4;\n"
                             "fn f(p: Point) void {\n    const y = p;\n    _ = y;\n}\n"));
    Syntax *syn = syntax_new(b, reg(), registry_for_path(reg(), S("main.zig")), NULL);
    CHECK_EQ(style_of(syn, b, "MAX_LEN"), SYN_constant);
    CHECK_EQ(style_of(syn, b, "Point"), SYN_type);
    CHECK_EQ(style_of(syn, b, "std"), SYN_type); // a module, through @import: as a type
    CHECK(style_of(syn, b, "y") != SYN_type && style_of(syn, b, "y") != SYN_constant);
    CHECK(style_of(syn, b, "p:") != SYN_type && style_of(syn, b, "p:") != SYN_constant);
    syntax_free(syn);
    buf_free(b);
}

TEST(syntax_latex_colors_folds_and_outline) {
    Buffer *b = buf_new(1, S("\\documentclass{article}\n\\usepackage{amsmath}\n% a note\n"
                             "\\begin{document}\n\\section{Results}\\label{sec:res}\n"
                             "Some \\emph{stressed} words, see \\ref{sec:res}.\n"
                             "\\begin{equation}\n  x^2 + \\alpha\n\\end{equation}\n"
                             "\\subsection{Details}\nMore.\n\\end{document}\n"));
    Syntax *syn = syntax_new(b, reg(), registry_for_path(reg(), S("paper.tex")), NULL);
    CHECK_EQ(style_of(syn, b, "\\documentclass"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "amsmath"), SYN_string);
    CHECK_EQ(style_of(syn, b, "% a note"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "\\begin{document}"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "document}"), SYN_type);
    CHECK_EQ(style_of(syn, b, "Results"), SYN_title);
    CHECK_EQ(style_of(syn, b, "sec:res"), SYN_label);
    CHECK_EQ(style_of(syn, b, "stressed"), SYN_emphasis);
    CHECK_EQ(style_of(syn, b, "\\alpha"), SYN_function);
    CHECK_EQ(language_settings(registry_for_path(reg(), S("a.tex"))).line_comment[0], '%');
    ArenaMark scratch = scratch_begin(NULL);
    Outline o = {0};
    syntax_outline(syn, scratch.arena, &o);
    CHECK_EQ(o.len, 2);
    if (o.len == 2) {
        CHECK_STR(o.items[0].name, S("Results"));
        CHECK_STR(o.items[1].name, S("Details"));
    }
    // The equation folds from its \begin to its \end.
    u32 end_row = 0;
    CHECK(syntax_fold_at(syn, 6, &end_row));
    CHECK_EQ(end_row, 8);
    // The document can be built from its first line.
    Runnables runs = {0};
    syntax_runnables(syn, scratch.arena, &runs);
    CHECK_EQ(runs.len, 1);
    if (runs.len == 1) {
        CHECK_EQ(runs.items[0].row, 0);
        CHECK(str_starts_with(runs.items[0].command, S("latexmk -pdf")));
    }
    array_free(&runs);
    array_free(&o);
    // A new line is indented inside an environment, but not for being in the document.
    Str text = rope_to_str(buf_text(b), scratch.arena);
    u32 parent = 99;
    CHECK(syntax_indent_parent(syn, (u32)str_find(text, S("  x^2")), &parent));
    CHECK_EQ(parent, 6);
    CHECK(!syntax_indent_parent(syn, (u32)str_find(text, S("More.")), &parent));
    scratch_end(scratch);
    syntax_free(syn);
    buf_free(b);
}

// PostgreSQL: keywords in any case, a $$ body parsed as SQL, both kinds of comment.
TEST(syntax_sql_colors_folds_and_outline) {
    Buffer *b = buf_new(1, S("-- the shop\n"
                             "/* two\n   lines */\n"
                             "CREATE TABLE IF NOT EXISTS shop.orders (\n"
                             "    id bigserial PRIMARY KEY,\n"
                             "    customer bigint REFERENCES shop.customers (id),\n"
                             "    total numeric(10, 2) NOT NULL\n"
                             ");\n"
                             "create unique index orders_total_idx on shop.orders (total);\n"
                             "CREATE MATERIALIZED VIEW big AS\n"
                             "SELECT id FROM shop.orders WHERE total > 100;\n"
                             "CREATE FUNCTION add_points(a int, b int) RETURNS int AS $$\n"
                             "BEGIN\n"
                             "    RETURN a + b;\n"
                             "END;\n"
                             "$$ LANGUAGE plpgsql;\n"
                             "SELECT 'x', NULL, 2.5 FROM big WHERE id = $1;\n"));
    Syntax *syn = syntax_new(b, reg(), registry_for_path(reg(), S("db/schema.sql")), NULL);
    char *sexp = syntax_sexp(syn);
    CHECK(sexp && !strstr(sexp, "ERROR") && !strstr(sexp, "MISSING"));
    free(sexp);
    CHECK_EQ(style_of(syn, b, "-- the shop"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "/* two"), SYN_comment);
    CHECK_EQ(style_of(syn, b, "CREATE TABLE"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "create unique"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "unique"), SYN_keyword);       // @type.qualifier upstream
    CHECK_EQ(style_of(syn, b, "MATERIALIZED"), SYN_keyword); // @storageclass upstream
    CHECK_EQ(style_of(syn, b, "orders ("), SYN_type);        // a table
    CHECK_EQ(style_of(syn, b, "bigserial"), SYN_type);
    CHECK_EQ(style_of(syn, b, "10,"), SYN_number);
    CHECK_EQ(style_of(syn, b, "NULL\n"), SYN_keyword); // NOT NULL
    CHECK_EQ(style_of(syn, b, "NULL,"), SYN_constant); // a value
    CHECK_EQ(style_of(syn, b, "$$\n"), SYN_string);
    CHECK_EQ(style_of(syn, b, "RETURN a"), SYN_keyword); // inside the $$ body
    CHECK_EQ(style_of(syn, b, "'x'"), SYN_string);
    CHECK_EQ(style_of(syn, b, "2.5"), SYN_number);
    CHECK_EQ(style_of(syn, b, "$1"), SYN_variable);
    LanguageSettings s = language_settings(registry_for_path(reg(), S("a.psql")));
    CHECK(!strcmp(s.line_comment, "--") && !strcmp(s.block_comment[0], "/*") &&
          !strcmp(s.block_comment[1], "*/"));
    // The table folds to its first line and its closing parenthesis, the function to its first.
    u32 end_row = 0;
    CHECK(syntax_fold_at(syn, 3, &end_row) && end_row == 6);
    CHECK(syntax_fold_at(syn, 1, &end_row) && end_row == 2);
    CHECK(syntax_fold_at(syn, 11, &end_row) && end_row == 15);
    ArenaMark scratch = scratch_begin(NULL);
    Outline o = {0};
    syntax_outline(syn, scratch.arena, &o);
    CHECK_EQ(o.len, 4);
    if (o.len == 4) {
        CHECK_STR(o.items[0].name, S("shop.orders")); // not the REFERENCES or the index's table
        CHECK_STR(o.items[1].name, S("orders_total_idx"));
        CHECK_STR(o.items[2].name, S("big"));
        CHECK_STR(o.items[3].name, S("add_points"));
    }
    array_free(&o);
    // Columns are indented; a function's body keeps the indentation of the line above.
    Str text = rope_to_str(buf_text(b), scratch.arena);
    u32 parent = 99;
    CHECK(syntax_indent_parent(syn, (u32)str_find(text, S("    total")) + 4, &parent));
    CHECK_EQ(parent, 3);
    CHECK(!syntax_indent_parent(syn, (u32)str_find(text, S("    RETURN")) + 4, &parent));
    scratch_end(scratch);
    syntax_free(syn);
    buf_free(b);
}

TEST(syntax_markdown_injections) {
    Buffer *b = buf_new(1, S("# Title\n\nSome *emphasis* and `code`.\n\n```c\nint main(void) "
                             "{ return 0; }\n```\n\n```python\ndef f(): pass\n```\n\n```nope\n"
                             "int x;\n```\n"));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("markdown")), NULL);
    // Two code blocks in known languages, plus the inline content of the text.
    CHECK(syntax_layer_count(syn) >= 4);
    CHECK_EQ(style_of(syn, b, "Title"), SYN_title);
    CHECK_EQ(style_of(syn, b, "emphasis"), SYN_emphasis);
    CHECK_EQ(style_of(syn, b, "int main"), SYN_type); // highlighted as C
    CHECK_EQ(style_of(syn, b, "return"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "def"), SYN_keyword); // highlighted as Python
    CHECK_EQ(style_of(syn, b, "int x"), SYN_none);  // unknown language: left uncolored
    // Typing in the C block keeps it a C block.
    u32 at = (u32)str_find(rope_to_str(buf_text(b), scratch_begin(NULL).arena), S("return"));
    buf_edit(b, at, at, S("static int y; "));
    syntax_update(syn);
    CHECK_EQ(style_of(syn, b, "static"), SYN_keyword);
    // Selection grows from inside the block out to the document.
    u32 s = at + 2, e = at + 2, steps = 0;
    while (syntax_enclosing(syn, s, e, &s, &e) && steps < 40) steps++;
    CHECK(s == 0 && e == buf_len(b));
    Arena *a = arena_new(0);
    Outline outline = {0};
    syntax_outline(syn, a, &outline);
    CHECK_EQ(outline.len, 1);
    if (outline.len) CHECK_STR(outline.items[0].name, S("Title"));
    array_free(&outline);
    arena_free(a);
    syntax_free(syn);
    buf_free(b);
}

// True when the incrementally maintained tree is the tree a fresh parse gives.
static bool same_as_full_parse(Syntax *syn, Buffer *b, const Language *lang, bool *valid) {
    ArenaMark scratch = scratch_begin(NULL);
    char *incremental = syntax_sexp(syn);
    char *full = language_sexp(lang, rope_to_str(buf_text(b), scratch.arena));
    bool same = incremental && full && strcmp(incremental, full) == 0;
    if (valid) *valid = full && !strstr(full, "ERROR") && !strstr(full, "MISSING");
    free(incremental);
    free(full);
    scratch_end(scratch);
    return same;
}

// Inserts or removes whole lines that are valid C wherever a line can start
// in k_c_source, so the text stays free of syntax errors. (With errors in the
// text, tree-sitter's recovery may legitimately differ between an incremental
// and a fresh parse, so equality is only required of valid text.)
static const Operation *valid_c_edit(Buffer *who, Rng *rng) {
    static const char *lines[] = {"int q;\n", "// note\n", "\n", "char *name;\n",
                                  "/* block\n   comment */\n"};
    const Rope *rope = buf_text(who);
    u32 row = rng_below(rng, rope_line_count(rope));
    u32 start = rope_line_start(rope, row);
    if (rng_below(rng, 4) == 0) {
        // Remove a line this function may have added.
        char head[8] = {0};
        u32 end = MIN(rope_line_end(rope, row) + 1, rope_len(rope));
        rope_read(rope, start, MIN(end, start + 6), head);
        if (!strncmp(head, "int q;", 6) || !strncmp(head, "// not", 6) ||
            !strncmp(head, "char *", 6))
            return buf_edit(who, start, end, S(""));
        return NULL;
    }
    return buf_edit(who, start, start, str_from_cstr(lines[rng_below(rng, ARRAY_LEN(lines))]));
}

// After every edit the incrementally maintained tree must be the tree a fresh
// parse of the same text gives: local edits, remote edits and undo alike.
TEST(syntax_incremental_matches_full_parse) {
    Rng rng = rng_seed(55);
    const Language *c = registry_find(reg(), S("c"));
    for (int round = 0; round < 6; round++) {
        Buffer *b = buf_new(1, str_from_cstr(k_c_source));
        Buffer *peer = buf_new(2, str_from_cstr(k_c_source));
        Syntax *syn = syntax_new(b, reg(), c, NULL);
        for (int step = 0; step < 150; step++) {
            Buffer *who = rng_below(&rng, 4) == 0 ? peer : b;
            const Operation *op = valid_c_edit(who, &rng);
            if (op) buf_apply(who == b ? peer : b, op);
            if (rng_below(&rng, 10) == 0) {
                const Operation *undo = rng_below(&rng, 2) ? buf_undo(b) : buf_redo(b);
                if (undo) buf_apply(peer, undo);
            }
            // Several edits may pile up between parses, as while typing.
            if (rng_below(&rng, 3) == 0) continue;
            syntax_update(syn);
            bool valid;
            bool same = same_as_full_parse(syn, b, c, &valid);
            // A comment line removed from inside a block comment, say, can
            // leave errors behind; equality is only promised for valid text.
            if (valid && !same) {
                CHECK(!"incremental tree differs from a full parse");
                step = 1000;
            }
        }
        syntax_free(syn);
        buf_free(b);
        buf_free(peer);
    }
}

// Typing a statement one character at a time passes through many invalid
// states and must end in the right tree.
TEST(syntax_typing_character_by_character) {
    const Language *c = registry_find(reg(), S("c"));
    Buffer *b = buf_new(1, str_from_cstr(k_c_source));
    Syntax *syn = syntax_new(b, reg(), c, NULL);
    const char *typed =
        "    for (int i = 0; i < LIMIT; i++) {\n        printf(\"%d\\n\", i);\n    }\n";
    u32 at = rope_line_start(buf_text(b), 14);
    for (const char *p = typed; *p; p++) {
        buf_edit(b, at, at, (Str){p, 1});
        at++;
        syntax_update(syn);
    }
    bool valid;
    CHECK(same_as_full_parse(syn, b, c, &valid));
    CHECK(valid);
    CHECK_EQ(style_of(syn, b, "for"), SYN_keyword);
    CHECK_EQ(style_of(syn, b, "\"%d"), SYN_string);
    syntax_free(syn);
    buf_free(b);
}

// Background parsing: edits keep coming while a parse is running.
TEST(syntax_background_parse) {
    ThreadPool *pool = pool_new(2);
    const Language *c = registry_find(reg(), S("c"));
    Buffer *b = buf_new(1, S(""));
    for (int i = 0; i < 400; i++) buf_edit(b, buf_len(b), buf_len(b), str_from_cstr(k_c_source));
    Syntax *syn = syntax_new(b, reg(), c, pool);
    CHECK(syntax_is_stale(syn)); // the first parse is not done yet
    Rng rng = rng_seed(8);
    for (int step = 0; step < 60; step++) {
        valid_c_edit(b, &rng);
        syntax_update(syn);
        pool_run_main(pool);
        u8 styles[64];
        u32 at = rng_below(&rng, buf_len(b) - 64);
        syntax_highlight(syn, at, at + 64, styles); // usable at any time, even when stale
    }
    // Let everything settle.
    for (int i = 0; i < 200 && syntax_is_stale(syn); i++) {
        pool_wait_idle(pool);
        pool_run_main(pool);
        syntax_update(syn);
    }
    CHECK(!syntax_is_stale(syn));
    bool valid;
    CHECK(same_as_full_parse(syn, b, c, &valid));
    // Freeing with a parse in flight must be safe.
    buf_edit(b, 0, 0, S("x"));
    syntax_update(syn);
    syntax_free(syn);
    pool_wait_idle(pool);
    pool_run_main(pool);
    pool_free(pool);
    buf_free(b);
}

// A big buffer whose background parse never reports back, so that everything
// typed is colored by the spots.
typedef struct Held {
    LanguageRegistry *reg;
    ThreadPool *pool;
    const Language *lang;
    Buffer *buf;
    Syntax *syn;
} Held;

static Held held_new(const char *lang, const char *before, const char *item, u32 count,
                     const char *after) {
    Held h = {.reg = registry_new(true), .pool = pool_new(1)};
    ByteBuf text = {0};
    array_append(&text, (const u8 *)before, strlen(before));
    for (u32 i = 0; i < count; i++) array_append(&text, (const u8 *)item, strlen(item));
    array_append(&text, (const u8 *)after, strlen(after));
    h.lang = registry_find(h.reg, str_from_cstr(lang));
    h.buf = buf_new(1, (Str){(char *)text.items, text.len});
    h.syn = syntax_new(h.buf, h.reg, h.lang, h.pool);
    syntax_parse_now(h.syn);
    array_free(&text);
    return h;
}

static void held_free(Held *h) {
    syntax_free(h->syn);
    pool_wait_idle(h->pool);
    pool_run_main(h->pool);
    pool_free(h->pool);
    buf_free(h->buf);
    registry_free(h->reg);
}

// Bytes colored differently than by a tree of the whole text.
static u32 held_wrong(Held *h, u32 start, u32 end) {
    static u8 a[8192], b[8192];
    ASSERT(end - start <= sizeof a);
    Syntax *full = syntax_new(h->buf, h->reg, h->lang, NULL);
    syntax_highlight(h->syn, start, end, a);
    syntax_highlight(full, start, end, b);
    u32 wrong = 0;
    for (u32 i = 0; i < end - start; i++) wrong += a[i] != b[i];
    syntax_free(full);
    return wrong;
}

TEST(syntax_spots_color_what_is_typed) {
    static const struct {
        const char *lang, *before, *item, *after, *typed;
    } cases[] = {
        {"c", "", "int f(int a) {\n    return a; // c\n}\n\n", "",
         "int value = compute(a, \"b\") + 3; // note\n"},
        {"c", "#ifndef X_H\n#define X_H\n", "int f(int a) {\n    return a;\n}\n\n", "#endif\n",
         "static const char *s = \"b\"; /* note */\n"},
        {"cpp", "namespace a {\nclass B : C {\npublic:\n", "    int f() const { return 1; }\n",
         "};\n}\n", "    auto g() { return \"x\"; } // note\n"},
        {"python", "class A(B):\n", "    def f(self):\n        return 1\n\n", "",
         "    def g(self):  # note\n        return \"x\"\n"},
        {"json", "[\n", "  { \"id\": 1, \"on\": true },\n", "  {}\n]\n",
         "  { \"new\": [1, null] },\n"},
        {"markdown", "# T\n\n", "## Part\n\nSome *text*.\n\n```c\nint a;\n```\n\n", "",
         "With **bold** and `code`\n\n"},
    };
    for (usize c = 0; c < ARRAY_LEN(cases); c++) {
        u32 count = (u32)(60000 / strlen(cases[c].item));
        Held h = held_new(cases[c].lang, cases[c].before, cases[c].item, count, cases[c].after);
        u32 at = (u32)(strlen(cases[c].before) + strlen(cases[c].item) * (count / 2)), from = at;
        // All of it typed while the tree still is that of the old text. (The
        // sanitizers may make a spot too slow for its budget: not a failure.)
        for (const char *t = cases[c].typed; *t; t++) {
            buf_edit(h.buf, at, at, (Str){t, 1});
            at++;
            syntax_update(h.syn);
            CHECK(syntax_is_stale(h.syn));
        }
        if (syntax_colors_are_current(h.syn)) CHECK_EQ(held_wrong(&h, from - 300, at + 300), 0);
        held_free(&h);
    }
}

TEST(syntax_spots_survive_any_edit) {
    static const char *const bits[] = {"{",  "}",       "(",        "\"",           "/*", "*/",
                                       "\n", "#if 1\n", "int x;\n", "\xE2\x82\xAC", "'",  "x"};
    Rng rng = rng_seed(77);
    Held h = held_new("c", "#ifndef X\n", "int f(int a) {\n    return a;\n}\n", 1500, "#endif\n");
    static u8 styles[4098];
    for (u32 i = 0; i < 400; i++) {
        u32 len = buf_len(h.buf), start = rng_below(&rng, len + 1);
        u32 end = MIN(len, start + rng_below(&rng, i % 50 ? 20 : 20000));
        start = rope_clip(buf_text(h.buf), start, false);
        end = MAX(start, rope_clip(buf_text(h.buf), end, false));
        buf_edit(h.buf, start, end, str_from_cstr(bits[rng_below(&rng, ARRAY_LEN(bits))]));
        if (i % 7 == 0) buf_undo(h.buf);
        if (i % 11 == 0) syntax_parse_now(h.syn);
        if (i % 3) syntax_update(h.syn);
        u32 to = MIN(buf_len(h.buf), start + 4096), from = MIN(start, to);
        styles[0] = styles[to - from + 1] = 0xAB;
        syntax_highlight(h.syn, from, to, styles + 1);
        CHECK(styles[0] == 0xAB && styles[to - from + 1] == 0xAB);
    }
    held_free(&h);
}

TEST(language_loaded_from_library) {
    LanguageRegistry *r = registry_new(false);
    CHECK_EQ(registry_count(r), 0);
    CHECK_EQ(registry_load_dir(r, WYE_TEST_GRAMMAR_DIR), 1);
    CHECK_EQ(registry_load_dir(r, "/nonexistent/dir"), 0);
    const Language *json = registry_for_path(r, S("settings.jsonc"));
    CHECK(json != NULL);
    if (json) {
        CHECK(language_has_grammar(json));
        CHECK_EQ(language_settings(json).indent_width, 2);
        Buffer *b = buf_new(1, S("{ \"key\": [1, 2] }"));
        Syntax *syn = syntax_new(b, r, json, NULL);
        CHECK_EQ(style_of(syn, b, "\"key\""), SYN_property);
        CHECK_EQ(style_of(syn, b, "1"), SYN_number);
        syntax_free(syn);
        buf_free(b);
    }
    registry_free(r);
}

// A language with queries of the test's own, over the JSON grammar of the test build: for
// the query features no built-in query uses all of.
static const Language *add_query_language(LanguageRegistry *r, Arena *a, char *dir,
                                          const char *const files[][2], usize count) {
    for (usize i = 0; i < count; i++) {
        char path[600];
        snprintf(path, sizeof path, "%s/%s", dir, files[i][0]);
        CHECK(os_write_file(path, str_from_cstr(files[i][1])));
    }
    LanguageSpec spec = {.name = S("probe"),
                         .library = WYE_TEST_GRAMMAR_DIR "/json/json.so",
                         .queries_dir = dir,
                         .symbol = S("tree_sitter_json")};
    spec.settings.use_tabs = -1;
    Str error;
    const Language *lang = registry_add(r, &spec, a, &error);
    CHECK_STR(error, S(""));
    return lang;
}

static void remove_query_dir(const char *dir, const char *const files[][2], usize count) {
    for (usize i = 0; i < count; i++) {
        char path[600];
        snprintf(path, sizeof path, "%s/%s", dir, files[i][0]);
        os_remove_file(path);
    }
    rmdir(dir);
}

// (#defined? @x "KIND") and its negation, against the @definition.KIND captures of the
// locals query; other captures there define nothing.
TEST(syntax_defined_names) {
    static const char *const files[][2] = {
        {"locals.scm", "(pair key: (string (string_content) @definition.thing) value: (number))\n"
                       "(pair key: (string (string_content) @notdefined.thing) value: (array))\n"},
        {"highlights.scm", "(string_content) @string\n"
                           "((string_content) @keyword (#defined? @keyword \"thing\"))\n"
                           "((string_content) @constant (#not-defined? @constant \"thing\"))\n"
                           "((string_content) @function (#defined? @function \"thin\"))\n"}};
    char dir[] = "/tmp/wye-defined-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    Arena *a = arena_new(0);
    LanguageRegistry *r = registry_new(false);
    const Language *lang = add_query_language(r, a, dir, files, ARRAY_LEN(files));
    if (lang) {
        Buffer *b = buf_new(1, S("{\"swap\": 1, \"aa\": [\"swap\", \"zz\"]}"));
        Syntax *syn = syntax_new(b, r, lang, NULL);
        syntax_parse_now(syn);
        CHECK_EQ(style_of(syn, b, "swap\": 1"), SYN_keyword);
        CHECK_EQ(style_of(syn, b, "swap\", "), SYN_keyword); // a use of the name
        CHECK_EQ(style_of(syn, b, "zz"), SYN_constant);
        CHECK_EQ(style_of(syn, b, "aa"), SYN_constant); // not a @definition. capture
        syntax_free(syn);
        buf_free(b);
        // Several names, defined out of order; a kind that is the start of another is not it.
        b = buf_new(1, S("{\"zz\": 1, \"x\": 2, \"mm\": 3, \"aa\": [\"x\", \"zz\", \"mm\", "
                         "\"nn\", \"gx\"]}"));
        syn = syntax_new(b, r, lang, NULL);
        syntax_parse_now(syn);
        CHECK_EQ(style_of(syn, b, "x\", \"zz"), SYN_keyword);
        CHECK_EQ(style_of(syn, b, "zz\", \"mm"), SYN_keyword);
        CHECK_EQ(style_of(syn, b, "mm\", \"nn"), SYN_keyword);
        CHECK_EQ(style_of(syn, b, "nn"), SYN_constant);
        CHECK_EQ(style_of(syn, b, "gx"), SYN_constant); // "thin" + "gx" is not "thing" + "x"
        syntax_free(syn);
        buf_free(b);
        // At most 5000 names are kept, the first ones in the text.
        Str many = S("{");
        for (u32 i = 0; i <= 5000; i++) many = str_fmt(a, "%.*s\"k%u\": 1, ", STR_ARG(many), i);
        many = str_fmt(a, "%.*s\"use\": [\"k4999\", \"k5000\"]}", STR_ARG(many));
        b = buf_new(1, many);
        syn = syntax_new(b, r, lang, NULL);
        syntax_parse_now(syn);
        CHECK_EQ(style_of(syn, b, "k4999\", "), SYN_keyword);
        CHECK_EQ(style_of(syn, b, "k5000\"]"), SYN_constant);
        syntax_free(syn);
        buf_free(b);
    }
    registry_free(r);
    arena_free(a);
    remove_query_dir(dir, files, ARRAY_LEN(files));
}

// (#offset! @name 0 START 0 END) moves the outline's name at both ends, never before the
// start of the text nor inside out; with a row, or a value that is not a small number, it
// is ignored.
TEST(syntax_outline_offset) {
    static const char *const files[][2] = {
        {"outline.scm",
         "(pair key: (string) @name value: (object) (#offset! @name 0 -5 0 -1)) @item\n"
         "(pair key: (string) @name value: (number) (#offset! @name 0 1 0 -1)) @item\n"
         "(pair key: (string) @name value: (array) (#offset! @name 0 3 0 -3)) @item\n"
         "(pair key: (string) @name value: (true) (#offset! @name 0 1 0 9)) @item\n"
         "(pair key: (string) @name value: (null) (#offset! @name 1 1 0 -1)) @item\n"
         "(pair key: (string) @name value: (false) (#offset! @name 0 x 0 -1)) @item\n"
         "(pair key: (string) @name value: (string) (#offset! @name 0 100 0 0)) @item\n"}};
    char dir[] = "/tmp/wye-offset-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    Arena *a = arena_new(0);
    LanguageRegistry *r = registry_new(false);
    const Language *lang = add_query_language(r, a, dir, files, ARRAY_LEN(files));
    if (lang) {
        Buffer *b =
            buf_new(1, S("{\"o\": {}, \"swap\": 1, \"aaaa\": [], \"bb\": true, \"cc\": null, "
                         "\"dd\": false, \"ee\": \"-\"}"));
        Syntax *syn = syntax_new(b, r, lang, NULL);
        syntax_parse_now(syn);
        Outline outline = {0};
        syntax_outline(syn, a, &outline);
        static const char *names[] = {"{\"o",   "swap",   "",      "bb\": true, \"",
                                      "\"cc\"", "\"dd\"", "\"ee\""};
        CHECK_EQ(outline.len, ARRAY_LEN(names));
        for (usize i = 0; i < MIN(outline.len, ARRAY_LEN(names)); i++)
            CHECK_STR(outline.items[i].name, str_from_cstr(names[i]));
        array_free(&outline);
        syntax_free(syn);
        buf_free(b);
    }
    registry_free(r);
    arena_free(a);
    remove_query_dir(dir, files, ARRAY_LEN(files));
}

// Wye's own sources parse without errors: a broad check of the C grammar,
// its queries and the reader that feeds tree-sitter from the rope.
TEST(syntax_parses_wye_sources) {
    static const char *files[] = {"src/text/buffer.c",     "src/editor/editor.c",
                                  "src/language/syntax.c", "README.md",
                                  "tools/gen_unicode.py",  "queries/sql/highlights.scm"};
    Arena *a = arena_new(0);
    for (usize i = 0; i < ARRAY_LEN(files); i++) {
        Str text;
        char *path = str_cstr(a, str_fmt(a, WYE_SOURCE_DIR "/%s", files[i]));
        if (!os_read_file(a, path, &text)) {
            CHECK(!"cannot read source file");
            continue;
        }
        Buffer *b = buf_new(1, text);
        Syntax *syn = syntax_new(b, reg(), registry_for_path(reg(), str_from_cstr(files[i])), NULL);
        char *sexp = syntax_sexp(syn);
        CHECK(sexp != NULL);
        if (sexp && (str_ends_with(str_from_cstr(files[i]), S(".c")) ||
                     str_ends_with(str_from_cstr(files[i]), S(".scm"))))
            CHECK(strstr(sexp, "ERROR") == NULL);
        free(sexp);
        u8 *styles = arena_push(a, text.len + 1, 1);
        syntax_highlight(syn, 0, (u32)text.len, styles);
        usize colored = 0;
        for (usize k = 0; k < text.len; k++) colored += styles[k] != SYN_none;
        CHECK(colored > text.len / 20);
        Outline outline = {0};
        syntax_outline(syn, a, &outline);
        CHECK(outline.len > 0);
        array_free(&outline);
        syntax_free(syn);
        buf_free(b);
    }
    arena_free(a);
}

// A name that starts with a dot keeps its language with something added: ".bashrc.local" is
// Bash as ".bashrc" is, as "Dockerfile.dev" is a Dockerfile.
TEST(language_dotfile_with_suffix) {
    const Language *bash = registry_find(reg(), S("bash"));
    CHECK(bash != NULL);
    CHECK(registry_for_path(reg(), S("home/.bashrc.local")) == bash);
    CHECK(registry_for_path(reg(), S(".zshrc.bak")) == bash);
    CHECK(registry_for_path(reg(), S(".unknown.local")) == NULL);
    CHECK(registry_for_path(reg(), S(".nothing")) == NULL);
    CHECK(registry_for_path(reg(), S("..")) == NULL);
}

TEST(language_all_queries_compile) {
    LanguageRegistry *r = registry_new(true);
    CHECK_EQ(registry_query_errors(r), 0);
    CHECK(registry_count(r) >= 20);
    static const char *paths[][2] = {{"a.cpp", "cpp"},
                                     {"a.hpp", "cpp"},
                                     {"a.c++", "cpp"},
                                     {"a.h++", "cpp"},
                                     {"math.cppm", "cpp"},
                                     {"math.ixx", "cpp"},
                                     {"math.ccm", "cpp"},
                                     {"math.cxxm", "cpp"},
                                     {"math.c++m", "cpp"},
                                     {"math.mpp", "cpp"},
                                     {"vec.ipp", "cpp"},
                                     {"vec.tpp", "cpp"},
                                     {"vec.txx", "cpp"},
                                     {"vec.inl", "cpp"},
                                     {"Blink.ino", "arduino"},
                                     {"lib.rs", "rust"},
                                     {"app.js", "javascript"},
                                     {"app.jsx", "javascript"},
                                     {"app.ts", "typescript"},
                                     {"run.sh", "bash"},
                                     {".zshrc", "bash"},
                                     {"ci.yml", "yaml"},
                                     {"Cargo.toml", "toml"},
                                     {"paper.tex", "latex"},
                                     {"style.sty", "latex"},
                                     {"thesis.cls", "latex"},
                                     {"db/schema.sql", "sql"},
                                     {"init.psql", "sql"},
                                     {"functions.pgsql", "sql"},
                                     {"Cargo.lock", "toml"},
                                     {"uv.lock", "toml"},
                                     {"poetry.lock", "toml"},
                                     {"pdm.lock", "toml"},
                                     {"lib/app.ex", "elixir"},
                                     {"mix.exs", "elixir"},
                                     {"mix.lock", "elixir"},
                                     {"src/app.erl", "erlang"},
                                     {"app.hrl", "erlang"},
                                     {"init.lua", "lua"},
                                     {"Main.hs", "haskell"},
                                     {"a.ml", "ocaml"},
                                     {"a.mli", "ocaml_interface"},
                                     {"Main.lean", "lean"},
                                     {"core.clj", "clojure"},
                                     {"app.gleam", "gleam"},
                                     {"plot.R", "r"},
                                     {"main.roc", "roc"},
                                     {"app.rb", "ruby"},
                                     {"Gemfile", "ruby"},
                                     {"main.zig", "zig"},
                                     {"main.go", "go"},
                                     {"go.mod", "gomod"},
                                     {"Dockerfile", "dockerfile"},
                                     {"Dockerfile.dev", "dockerfile"},
                                     {"Caddyfile", "caddyfile"},
                                     {"docker/zitadel.Caddyfile", "caddyfile"},
                                     {"Caddyfile.prod", "caddyfile"},
                                     {"Makefile", "makefile"},
                                     {"a.mk", "makefile"},
                                     {"site.css", "css"},
                                     {"App.tsx", "tsx"},
                                     {"theme.scss", "scss"},
                                     {"theme.less", "less"},
                                     {"index.html", "html"},
                                     {"old.htm", "html"},
                                     {"main.rkt", "racket"},
                                     {"start.S", "asm"},
                                     {"util.lisp", "commonlisp"},
                                     {"init.el", "elisp"},
                                     {"main.ss", "lisp"},
                                     {"index.php", "php"},
                                     {"App.m", "objc"},
                                     {"Lib.fs", "fsharp"},
                                     {"Lib.fsi", "fsharp_signature"},
                                     {"App.csproj", "xml"},
                                     {"Lib.fsproj", "xml"},
                                     {"Old.vbproj", "xml"},
                                     {"App.slnx", "xml"},
                                     {"Directory.Build.props", "xml"},
                                     {"Demo.nuspec", "xml"},
                                     {"nuget.config", "xml"},
                                     {"NuGet.Config", "xml"},
                                     {"src/App/app.config", "xml"},
                                     {"Web.config", "xml"},
                                     {"packages.config", "xml"},
                                     {"main.jl", "julia"},
                                     {"app.nim", "nim"},
                                     {"Main.elm", "elm"},
                                     {"api.proto", "proto"},
                                     {"main.adb", "ada"},
                                     {"setup.cfg", "ini"},
                                     {".editorconfig", "ini"},
                                     {"default.po", "po"},
                                     {"priv/gettext/default.pot", "po"},
                                     {".env", "dotenv"},
                                     {".env.local", "dotenv"},
                                     {"fix.patch", "diff"},
                                     {".git/COMMIT_EDITMSG", "gitcommit"},
                                     {"data.csv", "csv"},
                                     {"data.tsv", "tsv"},
                                     {"Main.java", "java"},
                                     {"Main.kt", "kotlin"},
                                     {"Program.cs", "csharp"},
                                     {"main.swift", "swift"},
                                     {"family.pro", "prolog"},
                                     {"family.prolog", "prolog"},
                                     {"app.pl", "perl"},
                                     {"lib/Counter.pm", "perl"},
                                     {"t/basic.t", "perl"},
                                     {"Makefile.PL", "perl"},
                                     {"cpanfile", "perl"},
                                     {"a.scala", "scala"},
                                     {"a.scad", "openscad"},
                                     {"a.stl", "stl"},
                                     {"a.step", "step"},
                                     {"PART.STP", "step"},
                                     {"a.p21", "step"},
                                     {"house.ifc", "step"},
                                     {"ws2812.pio", "pio"},
                                     {"build.sbt", "scala"},
                                     {"a.graphql", "graphql"},
                                     {"a.gql", "graphql"},
                                     {"a.hcl", "hcl"},
                                     {"a.tf", "terraform"},
                                     {"a.tfvars", "terraform"},
                                     {"doc.scrbl", "racket"},
                                     {"flake.nix", "nix"},
                                     {"feed.xml", "xml"},
                                     {"schema.xsd", "xml"},
                                     {"note.dtd", "dtd"},
                                     {"Info.plist", "xml"},
                                     {"intro.livemd", "markdown"},
                                     {"events.jsonl", "jsonl"},
                                     {"log.ndjson", "jsonl"},
                                     {"a/package.json", "json"},
                                     {"a/.wye/tasks.json", "jsonc"},
                                     {".vscode/settings.json", "jsonc"},
                                     {"tsconfig.json", "jsonc"},
                                     {"tsconfig.app.json", "jsonc"},
                                     {"a.jsonc", "jsonc"},
                                     {"a/x.wye/b.json", "json"}};
    for (usize i = 0; i < ARRAY_LEN(paths); i++) {
        const Language *lang = registry_for_path(r, str_from_cstr(paths[i][0]));
        CHECK(lang != NULL);
        if (lang) CHECK_STR(language_name(lang), str_from_cstr(paths[i][1]));
    }
    registry_free(r);
}

typedef struct LangCase {
    const char *lang, *source;
    const char *needle[6];
    int style[6];
    const char *outline_first;
} LangCase;

TEST(syntax_more_languages) {
    static const LangCase cases[] = {
        {"cpp",
         "namespace app {\nclass Widget : public Base {\npublic:\n    int size() const { return "
         "42; }\n"
         "};\n}  // end\n",
         {"namespace", "class", "42", "// end", "return"},
         {SYN_keyword, SYN_keyword, SYN_number, SYN_comment, SYN_keyword},
         "app"},
        {"rust",
         "use std::fmt;\n\n/// Doc.\npub fn add(a: i32, b: i32) -> i32 {\n    let s = \"hi\";\n"
         "    a + b\n}\n\nstruct Point { x: f64 }\n",
         {"pub", "fn", "\"hi\"", "/// Doc", "i32"},
         {SYN_keyword, SYN_keyword, SYN_string, SYN_comment, SYN_type},
         "add"},
        {"javascript",
         "import fs from 'fs';\n\nfunction greet(name) {\n  const n = 7; // count\n"
         "  return `hi ${name}`;\n}\n\nclass Box {}\n",
         {"function", "const", "7", "// count", "'fs'"},
         {SYN_keyword, SYN_keyword, SYN_number, SYN_comment, SYN_string},
         "greet"},
        {"typescript",
         "interface Shape { area(): number }\n\nexport function size(s: Shape): number {\n"
         "  return s.area();\n}\n\ntype Id = string;\n",
         {"interface", "export", "return", "number }"},
         {SYN_keyword, SYN_keyword, SYN_keyword, SYN_type},
         "Shape"},
        {"bash",
         "#!/bin/sh\n# setup\nbuild() {\n  if [ -f x ]; then\n    echo \"done\"\n  fi\n}\n",
         {"# setup", "if", "\"done\"", "then"},
         {SYN_comment, SYN_keyword, SYN_string, SYN_keyword},
         "build"},
        {"yaml",
         "name: wye\njobs:\n  test:\n    steps: [a, b]\n    count: 3  # three\n",
         {"name", "# three", "3 "},
         {SYN_property, SYN_comment, SYN_number},
         "name"},
        {"toml",
         "# config\n[package]\nname = \"wye\"\nversion = 4\nfast = true\nlist = [\n  1,\n]\n",
         {"# config", "\"wye\"", "4", "true"},
         {SYN_comment, SYN_string, SYN_number, SYN_constant},
         "package"},
        {"elixir",
         "defmodule App.Math do\n  @limit 10\n\n  # Adds.\n  def add(a, b) when is_integer(a) do\n"
         "    case a do\n      0 -> b\n      _ -> \"sum: #{a + b}\"\n    end\n  end\n\n"
         "  defp helper(x), do: {:ok, x}\nend\n",
         {"defmodule", "def add", "10", "# Adds", "\"sum: ", ":ok"},
         {SYN_keyword, SYN_keyword, SYN_number, SYN_comment, SYN_string, SYN_constant},
         "App.Math"},
        {"erlang",
         "-module(math).\n-export([add/2]).\n-record(point, {x, y = 0}).\n\n%% Adds.\n"
         "add(0, B) ->\n    B;\nadd(A, B) when is_integer(A) ->\n    case A of\n"
         "        1 -> \"one\";\n        _ -> A + B\n    end.\n",
         {"module", "%% Adds", "\"one\"", "case", "0, B"},
         {SYN_keyword, SYN_comment, SYN_string, SYN_keyword, SYN_number},
         "math"},
        {"lua",
         "-- Adds.\nlocal function add(a, b)\n    if a > 1 then\n        return a + 10\n    end\n"
         "    local t = { x = \"two\" }\nend\n",
         {"-- Adds", "function", "10", "\"two\"", "add"},
         {SYN_comment, SYN_keyword, SYN_number, SYN_string, SYN_function},
         "add"},
        {"haskell",
         "module Main where\n\n-- note\ndata Shape = Circle Double\n  | Square Double\n\n"
         "main :: IO ()\nmain = do\n  let xs = [1, 42]\n  putStrLn \"hi\"\n",
         {"module", "-- note", "Double", "42", "\"hi\"", "xs"},
         {SYN_keyword, SYN_comment, SYN_type, SYN_number, SYN_string, SYN_variable},
         "Shape"},
        {"ocaml",
         "(* Adds. *)\nmodule Shape = struct\n  type t = { w : int }\nend\nlet rec add a b =\n"
         "  match a with\n  | 0 -> b\n  | n -> add (n - 12) b\nlet s = \"hi\"\n",
         {"(* Adds", "module", "int", "12", "\"hi\"", "add"},
         {SYN_comment, SYN_keyword, SYN_type, SYN_number, SYN_string, SYN_function},
         "Shape"},
        {"ocaml_interface",
         "(** Adds. *)\nval add : int -> int\nmodule type S = sig\n  val x : int\nend\n",
         {"(** Adds", "val", "add", "int"},
         {SYN_comment, SYN_keyword, SYN_function, SYN_type},
         "add"},
        {"lean",
         "/-- A point. -/\nstructure Point where\n  x : Nat\n\ndef add (a b : Nat) : Nat :=\n"
         "  match a with\n  | 0 => b\n  | n + 1 => add n 42\n\ndef main : IO Unit := do\n"
         "  IO.println \"hi\"\n",
         {"/-- A", "structure", "Point", "42", "\"hi\"", "def"},
         {SYN_comment, SYN_keyword, SYN_type, SYN_number, SYN_string, SYN_keyword},
         "Point"},
        {"clojure",
         "(ns app.core)\n\n; note\n(defn add\n  [a b]\n  (let [x 42]\n    (println \"hi\" :key)\n  "
         "  (+ a x)))\n",
         {"ns", "; note", "defn", "add", "42", "\"hi\""},
         {SYN_keyword, SYN_comment, SYN_keyword, SYN_function, SYN_number, SYN_string},
         "app.core"},
        {"gleam",
         "import gleam/io\n\n// note\npub fn add(a: Int, b: Int) -> Int {\n  case a {\n    0 -> "
         "b\n    _ -> a + 42\n  }\n}\n\nconst s = \"hi\"\n",
         {"// note", "fn", "add", "Int", "42", "\"hi\""},
         {SYN_comment, SYN_keyword, SYN_function, SYN_type, SYN_number, SYN_string},
         "add"},
        {"r",
         "# note\nadd <- function(a, b = 42) {\n  if (a > 1) {\n    print(\"hi\")\n  }\n  a + "
         "b\n}\n",
         {"# note", "add", "function", "42", "if", "\"hi\""},
         {SYN_comment, SYN_function, SYN_keyword, SYN_number, SYN_keyword, SYN_string},
         "add"},
        {"roc",
         "module [add]\n\n# note\nadd = |a, b| {\n    x = 42\n    a + b + x\n}\n\ns = \"hi\"\n",
         {"module", "# note", "42", "\"hi\""},
         {SYN_keyword, SYN_comment, SYN_number, SYN_string},
         "add"},
        {"ruby",
         "# note\nclass Point\n  def add(a)\n    @x = 42\n    puts \"hi\" if a == :ok\n  "
         "end\nend\n",
         {"# note", "class", "add", "42", "\"hi\"", ":ok"},
         {SYN_comment, SYN_keyword, SYN_function, SYN_number, SYN_string, SYN_constant},
         "Point"},
        {"zig",
         "const std = @import(\"std\");\n\n// note\npub fn add(a: u32) u32 {\n    const x = 42;\n  "
         "  return a + x;\n}\n\nconst Point = struct {\n    y: f32,\n};\n",
         {"\"std\"", "// note", "fn", "add", "u32", "42"},
         {SYN_string, SYN_comment, SYN_keyword, SYN_function, SYN_type, SYN_number},
         "add"},
        {"go",
         "package main\n\n// note\nfunc add(a int) int {\n	x := 42\n	return a + "
         "x\n}\n\ntype Point struct {\n	Y string\n}\n\nvar s = \"hi\"\n",
         {"package", "// note", "add", "int", "42", "\"hi\""},
         {SYN_keyword, SYN_comment, SYN_function, SYN_type, SYN_number, SYN_string},
         "add"},
        {"gomod",
         "module example.com/app\n\ngo 1.22\n\nrequire (\n	golang.org/x/text v0.3.0 // "
         "note\n)\n",
         {"module", "v0.3.0", "// note"},
         {SYN_keyword, SYN_string, SYN_comment},
         "example.com/app"},
        {"dockerfile",
         "# note\nFROM debian:12 AS base\nENV A=\"hi\"\nRUN if true; then \\\n    echo one; "
         "fi\nCOPY . /app\n",
         {"# note", "FROM", "\"hi\"", "if true", "then"},
         {SYN_comment, SYN_keyword, SYN_string, SYN_keyword, SYN_keyword},
         "base"},
        {"caddyfile",
         "# note\n{\n\temail ops@example.com\n}\n\nexample.com {\n\t@api path /api/*\n"
         "\treverse_proxy @api localhost:8080\n\theader X-Id \"hi\"\n\tencode {$ENC}\n}\n",
         {"# note", "example.com {", "@api path", "reverse_proxy", "\"hi\"", "{$ENC}"},
         {SYN_comment, SYN_keyword, SYN_function, SYN_property, SYN_string, SYN_constant},
         "example.com"},
        {"makefile",
         "# note\nCC := clang\nall: main.o\n	@$(CC) -o app main.o\n\nifeq ($(CC),gcc)\nX = "
         "1\nendif\n",
         {"# note", "all", "ifeq"},
         {SYN_comment, SYN_function, SYN_keyword},
         "all"},
        {"css",
         "/* note */\n.box > a:hover {\n  color: #fff;\n  margin: 42px;\n  content: "
         "\"hi\";\n}\n@media print {\n  a { top: 0; }\n}\n",
         {"/* note", "color", "42", "\"hi\"", "@media"},
         {SYN_comment, SYN_property, SYN_number, SYN_string, SYN_keyword},
         ".box > a:hover"},
        {"tsx",
         "// note\ninterface Props { name: string }\n\nexport function Hello(p: Props) {\n"
         "  return (\n    <div className=\"box\">\n      <Title size={42} />\n    </div>\n  "
         ");\n}\n",
         {"// note", "interface", "div", "className", "Title", "42"},
         {SYN_comment, SYN_keyword, SYN_tag, SYN_attribute, SYN_type, SYN_number},
         "Props"},
        {"scss",
         "// note\n$size: 42px;\n@mixin pad($n) {\n  padding: $n;\n}\n.box {\n  color: #fff;\n"
         "  &:hover { @include pad(2px); }\n}\n",
         {"// note", "@mixin", "color", "42"},
         {SYN_comment, SYN_keyword, SYN_property, SYN_number},
         "pad"},
        {"less",
         "// note\n@size: 42px;\n.box {\n  color: #fff;\n  .inner { margin: @size; }\n}\n",
         {"// note", "color", "42", "margin"},
         {SYN_comment, SYN_property, SYN_number, SYN_property},
         ".box"},
        {"html",
         "<!DOCTYPE html>\n<!-- note -->\n<html>\n  <body>\n    <h1>Title</h1>\n"
         "    <div id=\"main\" class=\"a\">\n      <p>Text</p>\n    </div>\n  </body>\n</html>\n",
         {"<!-- note", "body", "class", "main\"", "DOCTYPE"},
         {SYN_comment, SYN_tag, SYN_attribute, SYN_string, SYN_constant},
         "Title"},
    };
    Arena *a = arena_new(0);
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        const LangCase *c = &cases[i];
        const Language *lang = registry_find(reg(), str_from_cstr(c->lang));
        CHECK(lang != NULL);
        if (!lang) continue;
        Buffer *b = buf_new(1, str_from_cstr(c->source));
        Syntax *syn = syntax_new(b, reg(), lang, NULL);
        char *sexp = syntax_sexp(syn);
        if (!sexp || strstr(sexp, "ERROR"))
            test_fail(__FILE__, __LINE__, "%s: the sample does not parse cleanly", c->lang);
        free(sexp);
        for (int k = 0; k < 6 && c->needle[k]; k++) {
            int got = style_of(syn, b, c->needle[k]);
            if (got != c->style[k])
                test_fail(__FILE__, __LINE__, "%s: \"%s\" has style %d, expected %d", c->lang,
                          c->needle[k], got, c->style[k]);
        }
        Outline outline = {0};
        syntax_outline(syn, a, &outline);
        if (outline.len == 0 || !str_eq(outline.items[0].name, str_from_cstr(c->outline_first)))
            test_fail(__FILE__, __LINE__, "%s: outline starts with \"%.*s\", expected \"%s\"",
                      c->lang, outline.len ? (int)outline.items[0].name.len : 0,
                      outline.len ? outline.items[0].name.ptr : "", c->outline_first);
        array_free(&outline);
        // Every language can fold and indent something in its sample.
        u32 end, row;
        bool folds = false, indents = false;
        for (u32 r = 0; r < rope_line_count(buf_text(b)); r++) {
            folds |= syntax_fold_at(syn, r, &end);
            indents |= syntax_indent_parent(syn, rope_line_end(buf_text(b), r), &row);
        }
        if (!folds) test_fail(__FILE__, __LINE__, "%s: nothing folds", c->lang);
        if (!indents) test_fail(__FILE__, __LINE__, "%s: nothing indents", c->lang);
        syntax_free(syn);
        buf_free(b);
    }
    arena_free(a);
}

TEST(syntax_brackets_follow_the_grammar) {
    Buffer *b =
        buf_new(1, S("int f(void) {\n    char *s = \"a ) } b\"; /* ( */\n    g(x[1]);\n}\n"));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("c")), NULL);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(b), scratch.arena);
    u32 open, close;
    // The function's braces pair up, past the brace inside the string.
    u32 brace = (u32)str_find(text, S("{"));
    CHECK_EQ(syntax_bracket_pair(syn, brace, &open, &close), BRACKET_FOUND);
    CHECK(open == brace && close == text.len - 2);
    CHECK_EQ(syntax_bracket_pair(syn, (u32)text.len - 2, &open, &close), BRACKET_FOUND);
    CHECK(open == brace);
    // Brackets inside a string or a comment are not brackets.
    CHECK_EQ(syntax_bracket_pair(syn, (u32)str_find(text, S(") }")), &open, &close), BRACKET_NONE);
    CHECK_EQ(syntax_bracket_pair(syn, (u32)str_find(text, S("( */")), &open, &close), BRACKET_NONE);
    // Nested pairs of different kinds.
    u32 sq = (u32)str_find(text, S("[1]"));
    CHECK_EQ(syntax_bracket_pair(syn, sq, &open, &close), BRACKET_FOUND);
    CHECK(open == sq && close == sq + 2);
    u32 call = (u32)str_find(text, S("(x["));
    CHECK_EQ(syntax_bracket_pair(syn, call, &open, &close), BRACKET_FOUND);
    CHECK(close == call + 5);
    // A stale tree gives no answer rather than a wrong one.
    buf_edit(b, 0, 0, S(" "));
    CHECK_EQ(syntax_bracket_pair(syn, brace + 1, &open, &close), BRACKET_UNKNOWN);
    scratch_end(scratch);
    syntax_free(syn);
    buf_free(b);
}

TEST(syntax_quotes_follow_the_grammar) {
    const char *src = "char c = '\"'; char *s = u8\"it's\"; /* 'x' */\n";
    Buffer *b = buf_new(1, str_from_cstr(src));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("c")), NULL);
    Str text = str_from_cstr(src);
    u32 open, close, chr = (u32)str_find(text, S("'\"'")), str = (u32)str_find(text, S("\"it"));
    CHECK_EQ(syntax_quote_pair(syn, chr, &open, &close), BRACKET_FOUND);
    CHECK(open == chr && close == chr + 2);
    // A double quote inside a character, an apostrophe inside a string, quotes in a comment.
    CHECK_EQ(syntax_quote_pair(syn, chr + 1, &open, &close), BRACKET_NONE);
    CHECK_EQ(syntax_quote_pair(syn, str + 3, &open, &close), BRACKET_NONE);
    CHECK_EQ(syntax_quote_pair(syn, (u32)str_find(text, S("'x")), &open, &close), BRACKET_NONE);
    // The prefix is not the quote.
    CHECK_EQ(syntax_quote_pair(syn, str + 5, &open, &close), BRACKET_FOUND);
    CHECK(open == str && close == str + 5);
    CHECK_EQ(syntax_quote_pair(syn, str - 2, &open, &close), BRACKET_NONE);
    buf_edit(b, 0, 0, S(" "));
    CHECK_EQ(syntax_quote_pair(syn, chr + 1, &open, &close), BRACKET_UNKNOWN);
    syntax_free(syn);
    buf_free(b);
}

// An edit reparses the layers it touches and reuses all the others.
TEST(syntax_layers_are_reused) {
    ByteBuf md = {0};
    for (int i = 0; i < 60; i++) {
        char para[160];
        int n = snprintf(para, sizeof para,
                         "Paragraph %d with *emphasis* and `code`.\n\n```c\nint v%d = %d;\n```\n\n",
                         i, i, i);
        array_append(&md, (const u8 *)para, (usize)n);
    }
    Buffer *b = buf_new(1, (Str){(const char *)md.items, md.len});
    array_free(&md);
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("markdown")), NULL);
    u32 layers = syntax_layer_count(syn);
    CHECK(layers >= 120); // an inline layer and a C layer per paragraph
    u64 first = syntax_layer_parses(syn);
    CHECK_EQ(first, layers);
    // Type inside one code block, in the middle of the document.
    ArenaMark scratch = scratch_begin(NULL);
    u32 at = (u32)str_find(rope_to_str(buf_text(b), scratch.arena), S("v30 ="));
    scratch_end(scratch);
    for (int i = 0; i < 10; i++) {
        buf_edit(b, at, at, S("x"));
        syntax_update(syn);
    }
    CHECK_EQ(syntax_layer_count(syn), layers);
    CHECK(syntax_layer_parses(syn) - first <= 10); // one layer per keystroke, not 120
    CHECK_EQ(style_of(syn, b, "int xxxxxxxxxxv30"), SYN_type);
    CHECK_EQ(style_of(syn, b, "int v59"), SYN_type); // layers after the edit moved with it
    syntax_free(syn);
    buf_free(b);
}

// Combined injections: every match goes into one tree, and the text between
// the ranges keeps the colors of the language around it.
TEST(syntax_combined_and_nested_injections) {
    LanguageRegistry *r = registry_new(false);
    CHECK_EQ(registry_load_dir(r, WYE_TEST_INJECT_DIR), 1);
    const Language *json = registry_find(r, S("json"));
    CHECK(json != NULL);
    if (json) {
        Buffer *b = buf_new(1, S("[\"[1, 2]\", \"[3]\"]"));
        Syntax *syn = syntax_new(b, r, json, NULL);
        // One layer for both strings, and one more inside it: none, as the
        // inner text has no strings. So exactly one.
        CHECK_EQ(syntax_layer_count(syn), 1);
        CHECK_EQ(style_of(syn, b, "1, 2"), SYN_number); // inside a string, parsed as JSON
        CHECK_EQ(style_of(syn, b, "3]"), SYN_number);
        CHECK_EQ(style_of(syn, b, "\", \""), SYN_string); // between the two ranges
        syntax_free(syn);
        buf_free(b);
    }
    registry_free(r);

    // Nested: Markdown -> a JavaScript block -> JSON in a tagged template.
    Buffer *b = buf_new(
        1, S("# T\n\n```js\nconst a = json`[1, true]`;\nconst b = json`{\"k\": 2}`;\n```\n"));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("markdown")), NULL);
    CHECK_EQ(style_of(syn, b, "const"), SYN_keyword);  // JavaScript, depth 1
    CHECK_EQ(style_of(syn, b, "true"), SYN_constant);  // JSON, depth 2
    CHECK_EQ(style_of(syn, b, "\"k\""), SYN_property); // JSON key, in the same combined layer
    // Selection grows through all three languages.
    ArenaMark scratch = scratch_begin(NULL);
    u32 at = (u32)str_find(rope_to_str(buf_text(b), scratch.arena), S("true"));
    scratch_end(scratch);
    u32 s = at, e = at, steps = 0;
    while (syntax_enclosing(syn, s, e, &s, &e) && steps < 40) steps++;
    CHECK(s == 0 && e == buf_len(b) && steps >= 5);
    syntax_free(syn);
    buf_free(b);
}

TEST(language_options_reset) {
    LanguageRegistry *r = registry_new(true);
    u32 before = language_settings(registry_find(r, S("python"))).indent_width;
    registry_set_option(r, S("python"), S("indent_width"), 8);
    registry_set_option(r, S("c"), S("use_tabs"), 1);
    CHECK_EQ(language_settings(registry_find(r, S("python"))).indent_width, 8);
    registry_reset_options(r);
    CHECK_EQ(language_settings(registry_find(r, S("python"))).indent_width, before);
    CHECK_EQ(language_settings(registry_find(r, S("c"))).use_tabs, -1);
    registry_free(r);
}

// tree-sitter's allocations are counted once asked: a tree adds to them, and freeing it gives
// them back. The allocator stays in place for the tests after this one; it only counts.
TEST(syntax_memory_counts_trees) {
    syntax_count_memory();
    Buffer *b = buf_new(1, str_from_cstr(k_c_source));
    u64 before = syntax_memory();
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("c")), NULL);
    u64 with = syntax_memory();
    CHECK(with > before + 1000); // a tree of a few hundred nodes, its parser and cursors
    syntax_free(syn);
    u64 after = syntax_memory();
    CHECK(after < with);
    // What a tree and its parser took is all given back: a second one ends where the first did
    // (what stays is the language's compiled queries, made once).
    for (int i = 0; i < 2; i++) {
        syn = syntax_new(b, reg(), registry_find(reg(), S("c")), NULL);
        buf_edit(b, 0, 0, S("int x;\n")); // an edit: the tree is parsed again, reallocated
        syntax_update(syn);
        syntax_free(syn);
        CHECK_EQ(syntax_memory(), after);
    }
    buf_free(b);
}

// --- brackets by depth -----------------------------------------------------------------------

static u32 depth_at(const SyntaxBracket *b, u32 n, u32 offset) {
    for (u32 i = 0; i < n; i++)
        if (b[i].offset == offset) return b[i].depth;
    return 99; // not a bracket
}

TEST(syntax_bracket_depths_count_the_pairs_around) {
    Buffer *b =
        buf_new(1, S("int f(void) {\n    char *s = \"a ) } b\"; /* ( */\n    g(x[1]);\n}\n"));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("c")), NULL);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(b), scratch.arena);
    SyntaxBracket br[32];
    u32 n = syntax_bracket_depths(syn, 0, (u32)text.len, br, ARRAY_LEN(br));
    // f( ) { g( x[ ] ) }: eight brackets, none of those in the string or the comment.
    CHECK_EQ(n, 8);
    for (u32 i = 1; i < n; i++) CHECK(br[i].offset > br[i - 1].offset);
    CHECK_EQ(depth_at(br, n, (u32)str_find(text, S("(void"))), 0);
    CHECK_EQ(depth_at(br, n, (u32)str_find(text, S(") {"))), 0);
    u32 brace = (u32)str_find(text, S("{"));
    CHECK_EQ(depth_at(br, n, brace), 0);
    CHECK_EQ(depth_at(br, n, (u32)text.len - 2), 0);
    // The call is inside the braces, the index inside the call: a pair has one depth.
    u32 call = (u32)str_find(text, S("(x["));
    CHECK_EQ(depth_at(br, n, call), 1);
    CHECK_EQ(depth_at(br, n, call + 5), 1);
    CHECK_EQ(depth_at(br, n, call + 2), 2);
    CHECK_EQ(depth_at(br, n, call + 4), 2);
    CHECK_EQ(depth_at(br, n, (u32)str_find(text, S(") }"))), 99);
    CHECK_EQ(depth_at(br, n, (u32)str_find(text, S("( */"))), 99);
    // A part of the text: the same depths, only for the brackets in it.
    u32 from = call, to = call + 6;
    n = syntax_bracket_depths(syn, from, to, br, ARRAY_LEN(br));
    CHECK_EQ(n, 4);
    CHECK_EQ(br[0].offset, call);
    CHECK_EQ(br[0].depth, 1);
    CHECK_EQ(br[1].depth, 2);
    CHECK_EQ(br[3].offset, call + 5);
    CHECK_EQ(br[3].depth, 1);
    // No room, nothing asked, the range the wrong way round.
    CHECK_EQ(syntax_bracket_depths(syn, 0, (u32)text.len, br, 3), 3);
    CHECK_EQ(syntax_bracket_depths(syn, 0, (u32)text.len, br, 0), 0);
    CHECK_EQ(syntax_bracket_depths(syn, 9, 9, br, ARRAY_LEN(br)), 0);
    CHECK_EQ(syntax_bracket_depths(syn, 9, 4, br, ARRAY_LEN(br)), 0);
    scratch_end(scratch);
    syntax_free(syn);
    buf_free(b);
}

// The depth is what the text shows: brackets that close before others open do not hold them,
// whatever node they belong to.
TEST(syntax_bracket_depths_follow_the_text_not_the_nodes) {
    Buffer *b = buf_new(1, S("int f(void) { y = (int)g(1); return x[h(2)] + k(3)[4]; }\n"));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("c")), NULL);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(b), scratch.arena);
    SyntaxBracket br[32];
    u32 n = syntax_bracket_depths(syn, 0, (u32)text.len, br, ARRAY_LEN(br));
    CHECK_EQ(n, 16);
    // The cast's parentheses close before g's open: both pairs are inside the braces alone.
    u32 cast = (u32)str_find(text, S("(int)"));
    CHECK_EQ(depth_at(br, n, cast), 1);
    CHECK_EQ(depth_at(br, n, cast + 4), 1);
    CHECK_EQ(depth_at(br, n, (u32)str_find(text, S("(1)"))), 1);
    // An index holds what is between its brackets: h's parentheses are one deeper.
    u32 index = (u32)str_find(text, S("[h("));
    CHECK_EQ(depth_at(br, n, index), 1);
    CHECK_EQ(depth_at(br, n, index + 2), 2);
    CHECK_EQ(depth_at(br, n, index + 4), 2);
    CHECK_EQ(depth_at(br, n, index + 5), 1);
    // The call before an index is not inside it.
    CHECK_EQ(depth_at(br, n, (u32)str_find(text, S("(3)"))), 1);
    CHECK_EQ(depth_at(br, n, (u32)str_find(text, S("[4]"))), 1);
    // Asked from the middle of the index: the same depths, as if read from the start.
    u32 from = index + 1;
    n = syntax_bracket_depths(syn, from, (u32)text.len, br, ARRAY_LEN(br));
    CHECK_EQ(br[0].offset, index + 2);
    CHECK_EQ(br[0].depth, 2);
    CHECK_EQ(depth_at(br, n, index + 5), 1);
    // A bracket right at the end of the range is not in it; one right at its start is.
    n = syntax_bracket_depths(syn, cast, cast + 4, br, ARRAY_LEN(br));
    CHECK_EQ(n, 1);
    CHECK_EQ(br[0].offset, cast);
    n = syntax_bracket_depths(syn, cast + 1, cast + 5, br, ARRAY_LEN(br));
    CHECK_EQ(n, 1);
    CHECK_EQ(br[0].offset, cast + 4);
    scratch_end(scratch);
    syntax_free(syn);
    buf_free(b);
}

// A closing bracket that nothing opened is shown at the depth it is at, and does not take
// one away from what is around it.
TEST(syntax_bracket_depths_of_a_closer_with_no_opener) {
    Buffer *b = buf_new(1, S("[1, [2]]]\n"));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("json")), NULL);
    SyntaxBracket br[16];
    u32 n = syntax_bracket_depths(syn, 0, 10, br, ARRAY_LEN(br));
    CHECK(n >= 4);
    CHECK_EQ(br[0].depth, 0);
    CHECK_EQ(br[1].depth, 1);
    CHECK_EQ(br[2].depth, 1);
    CHECK_EQ(br[3].depth, 0);
    for (u32 i = 4; i < n; i++) CHECK_EQ(br[i].depth, 0);
    syntax_free(syn);
    buf_free(b);
}

// After an error a node may leave a bracket open: the brackets after the node do not count
// it, as it pairs with nothing outside the node.
TEST(syntax_bracket_depths_after_a_bracket_left_open) {
    Buffer *b = buf_new(1, S("int f(void) {\n    g(1;\n    h(2);\n}\n"));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("c")), NULL);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(b), scratch.arena);
    SyntaxBracket br[16];
    u32 n = syntax_bracket_depths(syn, 0, (u32)text.len, br, ARRAY_LEN(br));
    CHECK_EQ(depth_at(br, n, (u32)str_find(text, S("(1"))), 1);
    CHECK_EQ(depth_at(br, n, (u32)str_find(text, S("(2"))), 1);
    CHECK_EQ(depth_at(br, n, (u32)str_find(text, S(");"))), 1);
    CHECK_EQ(depth_at(br, n, (u32)text.len - 2), 0);
    scratch_end(scratch);
    syntax_free(syn);
    buf_free(b);
}

TEST(syntax_bracket_depths_of_an_empty_document) {
    Buffer *b = buf_new(1, S(""));
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("json")), NULL);
    SyntaxBracket br[4] = {{7, 7}};
    CHECK_EQ(syntax_bracket_depths(syn, 0, 1, br, ARRAY_LEN(br)), 0);
    CHECK_EQ(br[0].offset, 7);
    syntax_free(syn);
    buf_free(b);
}

TEST(syntax_bracket_depths_need_a_tree) {
    Buffer *b = buf_new(1, S("(a [b] {c})"));
    Syntax *syn = syntax_new(b, reg(), NULL, NULL);
    SyntaxBracket br[8];
    CHECK_EQ(syntax_bracket_depths(syn, 0, 11, br, ARRAY_LEN(br)), 0);
    syntax_free(syn);
    buf_free(b);
}

TEST(syntax_bracket_depths_of_deeply_nested_text) {
    // A thousand lists inside one another, in JSON: deeper than what is remembered, and
    // nothing is read past the end of the table of ancestors.
    ByteBuf text = {0};
    for (int i = 0; i < 1000; i++) array_push(&text, '[');
    for (int i = 0; i < 1000; i++) array_push(&text, ']');
    Buffer *b = buf_new(1, (Str){(const char *)text.items, text.len});
    Syntax *syn = syntax_new(b, reg(), registry_find(reg(), S("json")), NULL);
    SyntaxBracket *br = malloc(2000 * sizeof *br);
    u32 n = syntax_bracket_depths(syn, 0, 2000, br, 2000);
    CHECK_EQ(n, 2000);
    CHECK_EQ(br[0].depth, 0);
    CHECK_EQ(br[1999].depth, 0);
    CHECK_EQ(br[5].depth, 5);
    CHECK_EQ(br[1994].depth, 5);
    // The open brackets of the first 512 levels of the tree are counted, no deeper: a
    // bracket's depth grows with its nesting up to 511, then stays there.
    CHECK_EQ(br[400].depth, 400);
    CHECK_EQ(br[510].depth, 510);
    CHECK_EQ(br[511].depth, 511);
    CHECK_EQ(br[515].depth, 511);
    CHECK_EQ(br[999].depth, 511);
    CHECK_EQ(br[1000].depth, 511);
    free(br);
    array_free(&text);
    syntax_free(syn);
    buf_free(b);
}

// A copy in a buffer of its exact size, so that a read past its end is seen.
static char *exact_copy(const char *s) {
    usize len = strlen(s);
    char *p = malloc(len ? len : 1);
    memcpy(p, s, len);
    return p;
}

static Str content_language(const char *head, const char *tail) {
    if (!tail) tail = head;
    char *h = exact_copy(head), *t = exact_copy(tail);
    const Language *lang =
        registry_for_content(reg(), (Str){h, strlen(head)}, (Str){t, strlen(tail)});
    free(h);
    free(t);
    return lang ? language_name(lang) : S("");
}

TEST(language_from_content) {
    // "#!" lines, by their interpreter, whatever its folder, version and env's options.
    CHECK_STR(content_language("#!/usr/bin/env python3\nprint(1)\n", NULL), S("python"));
    CHECK_STR(content_language("#!/usr/bin/python3.12 -u\n", NULL), S("python"));
    CHECK_STR(content_language("#!/bin/sh\n", NULL), S("bash"));
    CHECK_STR(content_language("#! /bin/zsh -f\n", NULL), S("bash"));
    CHECK_STR(content_language("#!/usr/bin/env -S deno run --allow-net\n", NULL), S("typescript"));
    CHECK_STR(content_language("#!/usr/bin/env -u HOME LANG=C node\n", NULL), S("javascript"));
    CHECK_STR(content_language("#!/usr/local/bin/ruby\r\n", NULL), S("ruby"));
    CHECK_STR(content_language("#!/usr/bin/perl -w\n", NULL), S("perl"));
    CHECK_STR(content_language("#!/usr/bin/env Rscript\n", NULL), S("r"));
    CHECK_STR(content_language("#!/usr/bin/awk -f\n", NULL), S("awk"));
    CHECK_STR(content_language("#!/usr/bin/make -f\n", NULL), S("makefile"));
    CHECK_STR(content_language("#!/usr/bin/env lua5.4\n", NULL), S("lua"));
    CHECK_STR(content_language("\xEF\xBB\xBF#!/bin/bash\n", NULL), S("bash"));
    CHECK_STR(content_language("#!/usr/bin/env frobnicate\n", NULL), S(""));
    // Emacs mode lines: on the first line, or the second after "#!".
    CHECK_STR(content_language("# -*- mode: ruby; coding: utf-8 -*-\n", NULL), S("ruby"));
    CHECK_STR(content_language("/* -*- C++ -*- */\n", NULL), S("cpp"));
    CHECK_STR(content_language("#!/usr/bin/env frobnicate\n# -*- Mode: Python -*-\n", NULL),
              S("python"));
    CHECK_STR(content_language("x\n# -*- mode: python -*-\n", NULL), S(""));
    // Vim modelines, in the first or the last five lines; a name Wye does not use is tried as
    // an extension.
    CHECK_STR(content_language("# vim: set ft=sh ts=4:\nx\n", NULL), S("bash"));
    CHECK_STR(content_language("a\n", "a\nb\n// vim: filetype=javascript\n\n"), S("javascript"));
    CHECK_STR(content_language("a\n", "x\n# vi: syntax=yml\n"), S("yaml"));
    CHECK_STR(content_language("a\n", "#vim: ft=python\n"), S(""));
    CHECK_STR(content_language("1\n2\n3\n4\n5\n6 vim: ft=c\n", "6 vim: ft=c\n1\n2\n3\n4\n5\n"),
              S(""));
    // First lines only one kind of file starts with.
    CHECK_STR(content_language("<?php echo 1;\n", NULL), S("php"));
    CHECK_STR(content_language("<?xml version=\"1.0\"?>\n", NULL), S("xml"));
    CHECK_STR(content_language("<!DOCTYPE html>\n", NULL), S("html"));
    CHECK_STR(content_language("diff --git a/x b/x\n", NULL), S("diff"));
    CHECK_STR(content_language("From 1f2e Mon Sep 17 00:00:00 2001\n", NULL), S("diff"));
    CHECK_STR(content_language("\\documentclass{article}\n", NULL), S("latex"));
    CHECK_STR(content_language("plain words\n", NULL), S(""));
    CHECK_STR(content_language("", NULL), S(""));
    CHECK_STR(content_language("#!", NULL), S(""));
    // Interpreters: the name alone, in capitals, with any digits; env's -u takes a value.
    CHECK_STR(content_language("#!python", NULL), S("python"));
    CHECK_STR(content_language("#!/bin/sh", NULL), S("bash"));
    CHECK_STR(content_language("#!/usr/bin/pypy3\n", NULL), S("python"));
    CHECK_STR(content_language("#!/usr/bin/env ZSH\n", NULL), S("bash"));
    CHECK_STR(content_language("#!/usr/bin/env AWK\n", NULL), S("awk"));
    CHECK_STR(content_language("#!/usr/bin/python9\n", NULL), S("python"));
    CHECK_STR(content_language("#!/usr/bin/python0\n", NULL), S("python"));
    CHECK_STR(content_language("#!/usr/bin/env -u node ruby\n", NULL), S("ruby"));
    CHECK_STR(content_language("#!/usr/bin/env -C /tmp perl\n", NULL), S("perl"));
    // Emacs: without blanks, and the mode among other variables.
    CHECK_STR(content_language("-*-ruby-*-\n", NULL), S("ruby"));
    CHECK_STR(content_language("# -*- coding: utf-8; mode: ruby -*-\n", NULL), S("ruby"));
    CHECK_STR(content_language("# -*- foo; mode: ruby -*-\n", NULL), S("ruby"));
    CHECK_STR(content_language("# -*- coding: utf-8 -*-\n", NULL), S(""));
    // Vim: at the very start, ended by a colon, a name known only as an extension, none.
    CHECK_STR(content_language("vim: ft=sh", NULL), S("bash"));
    CHECK_STR(content_language("# vim: ft=sh:\n", NULL), S("bash"));
    CHECK_STR(content_language("# vim: ft=rs\n", NULL), S("rust"));
    CHECK_STR(content_language("# vim: set ts=4:\n", NULL), S(""));
    CHECK_STR(content_language("<?php", NULL), S("php"));
    CHECK_STR(content_language("year 2001\n", NULL), S(""));
    // The first five lines of the start, the last five of the end, blank lines at the end
    // not counted; nothing past the first and last kilobyte.
    CHECK_STR(content_language("1\n2\n3\n4\n# vim: ft=sh\n", "x\n"), S("bash"));
    CHECK_STR(content_language("1\n2\n3\n4\n5\n# vim: ft=sh\n", "x\n"), S(""));
    CHECK_STR(content_language("x\n", "# vim: ft=sh\n2\n3\n4\n5\n"), S("bash"));
    CHECK_STR(content_language("x\n", "# vim: ft=sh\n2\n3\n4\n5\n6\n"), S(""));
    CHECK_STR(content_language("x\n", "# vim: ft=sh\n\n\n\n\n\n"), S("bash"));
    CHECK_STR(content_language("x\n", "# vim: ft=sh\r\n\r\n\r\n\r\n\r\n\r\n"), S("bash"));
    ArenaMark scratch = scratch_begin(NULL);
    Str pad = str_fmt(scratch.arena, "%1100s", "");
    const char *late =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s\n# vim: ft=sh\n", STR_ARG(pad)));
    const char *early =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "# vim: ft=sh\n%.*s\n", STR_ARG(pad)));
    CHECK_STR(content_language(late, "x\n"), S(""));
    CHECK_STR(content_language("x\n", early), S(""));
    scratch_end(scratch);
}

TEST(language_from_content_is_ready_to_parse) {
    LanguageRegistry *own = registry_new(true);
    Str text = S("#!/usr/bin/env python\ndef f():\n    pass\n");
    const Language *lang = registry_for_content(own, text, text);
    CHECK(lang && language_has_grammar(lang));
    Buffer *b = buf_new(1, text);
    Syntax *syn = syntax_new(b, own, lang, NULL);
    CHECK_EQ(style_of(syn, b, "def"), SYN_keyword);
    syntax_free(syn);
    buf_free(b);
    registry_free(own);
}

TEST(language_pairs_of_each_language) {
    const LanguageRegistry *r = reg();
    CHECK_STR(language_pairs(NULL), S("([{\"'"));
    CHECK_STR(language_pairs(registry_find(r, S("c"))), S("([{\"'"));
    CHECK_STR(language_pairs(registry_find(r, S("markdown"))), S("([{\"'`"));
    CHECK_STR(language_pairs(registry_find(r, S("haskell"))), S("([{\"`"));
    CHECK_STR(language_pairs(registry_find(r, S("rust"))), S("([{\""));
    CHECK_STR(language_pairs(registry_find(r, S("latex"))), S("([{"));
}

TEST(language_exact_case_wins) {
    // A language that claims ".C" and "MAKEFILE" takes those as written, and nothing more.
    LanguageRegistry *own = registry_new(true);
    Arena *a = arena_new(0);
    Str ext = S("C"), name = S("MAKEFILE"), error = {0};
    LanguageSpec spec = {.name = S("shouty"),
                         .extensions = &ext,
                         .extension_count = 1,
                         .filenames = &name,
                         .filename_count = 1};
    CHECK(registry_add(own, &spec, a, &error) != NULL);
    CHECK_STR(language_name(registry_for_path(own, S("x.C"))), S("shouty"));
    CHECK_STR(language_name(registry_for_path(own, S("x.c"))), S("c"));
    CHECK_STR(language_name(registry_for_path(own, S("MAKEFILE"))), S("shouty"));
    CHECK_STR(language_name(registry_for_path(own, S("Makefile"))), S("makefile"));
    CHECK_STR(language_name(registry_for_path(own, S("Makefile.am"))), S("makefile"));
    CHECK_STR(language_name(registry_for_path(own, S("MAKEFILE.am"))), S("shouty"));
    CHECK_STR(language_name(registry_for_path(own, S("x.ZIG"))), S("zig"));
    CHECK_STR(language_name(registry_for_path(own, S("x.Zig"))), S("zig"));
    arena_free(a);
    registry_free(own);
}

TEST(language_first_registered_is_found_by_name) {
    // The only language of a registry, found by its name, with something added, in any case.
    LanguageRegistry *own = registry_new(false);
    Arena *a = arena_new(0);
    Str names[] = {S("Quxfile"), S("Foofile")}, error = {0};
    LanguageSpec spec = {.name = S("foo"), .filenames = names, .filename_count = 2};
    CHECK(registry_add(own, &spec, a, &error) != NULL);
    CHECK_STR(language_name(registry_for_path(own, S("src/Foofile"))), S("foo"));
    CHECK_STR(language_name(registry_for_path(own, S("src/Foofile.bak"))), S("foo"));
    CHECK_STR(language_name(registry_for_path(own, S("FOOFILE.bak"))), S("foo"));
    CHECK(registry_for_path(own, S("Barfile.bak")) == NULL);
    CHECK(registry_for_path(own, S("Barfile")) == NULL);
    arena_free(a);
    registry_free(own);
}

TEST(language_known_name_with_a_suffix_in_another_case) {
    CHECK_STR(language_name(registry_for_path(reg(), S("DOCKERFILE.dev"))), S("dockerfile"));
    CHECK_STR(language_name(registry_for_path(reg(), S("docker/containerfile.prod"))),
              S("dockerfile"));
}

TEST(language_from_content_edges) {
    // "env" with nothing after it, or only options, names no interpreter.
    CHECK(registry_for_content(reg(), S("#!/usr/bin/env\nx\n"), S("")) == NULL);
    CHECK(registry_for_content(reg(), S("#!/usr/bin/env -i\nx\n"), S("")) == NULL);
    CHECK(registry_for_content(reg(), S("#!/usr/bin/env -i FOO=1"), S("")) == NULL);
    // A modeline whose file type is empty names none, whatever follows its colon.
    CHECK(registry_for_content(reg(), S("x\n# vim: set ft=:.py\n"), S("")) == NULL);
    CHECK(registry_for_content(reg(), S("x\n# vim: set ft=,.py\n"), S("")) == NULL);
    CHECK_STR(language_name(registry_for_content(reg(), S("x\n# vim: set ft=python:\n"), S(""))),
              S("python"));
}

TEST(language_for_path_reads_the_whole_path_and_no_more) {
    // A slash first; a path in a buffer of exactly its length, so a byte read past it is seen.
    CHECK_STR(language_name(registry_for_path(reg(), S("/Makefile"))), S("makefile"));
    char *path = malloc(3);
    memcpy(path, "a.c", 3);
    CHECK_STR(language_name(registry_for_path(reg(), (Str){path, 3})), S("c"));
    free(path);
}

TEST(language_for_path_json_with_comments) {
    // JSON in an editor's settings folder allows comments; elsewhere, and other languages there,
    // stay as they are.
    CHECK_STR(language_name(registry_for_path(reg(), S("p/.vscode/settings.json"))), S("jsonc"));
    CHECK_STR(language_name(registry_for_path(reg(), S("tsconfig.base.json"))), S("jsonc"));
    CHECK_STR(language_name(registry_for_path(reg(), S("p/package.json"))), S("json"));
    CHECK_STR(language_name(registry_for_path(reg(), S("p/.vscode/run.py"))), S("python"));
}

// The coverage command of each runnable, "-" for one that has none.
static Str coverage_commands_of(const char *path, Str source, Arena *a) {
    Buffer *b = buf_new(1, source);
    Syntax *syn = syntax_new(b, reg(), registry_for_path(reg(), str_from_cstr(path)), NULL);
    syntax_parse_now(syn);
    Runnables runs = {0};
    syntax_runnables(syn, a, &runs);
    Str out = S("");
    for (usize i = 0; i < runs.len; i++) {
        Runnable *r = &runs.items[i];
        out = str_fmt(a, "%.*s%.*s: %.*s\n", STR_ARG(out), STR_ARG(r->name),
                      STR_ARG(r->coverage.len ? r->coverage : S("-")));
    }
    array_free(&runs);
    syntax_free(syn);
    buf_free(b);
    return out;
}

TEST(syntax_runnables_say_how_to_run_with_coverage) {
    Arena *a = arena_new(0);
    // Tests have a second command that writes a report to {coverage}; what is no test has none.
    CHECK_STR(coverage_commands_of("math_test.go",
                                   S("package math\n\nfunc TestAdd(t *testing.T) {}\n\n"
                                     "func BenchmarkAdd(b *testing.B) {}\n\nfunc main() {}\n"),
                                   a),
              S("TestAdd: go test -v -coverprofile={coverage} -covermode=count -run '^{name}$' .\n"
                "BenchmarkAdd: -\nmain: -\n"));
    Str py = coverage_commands_of("test_calc.py", S("def test_add():\n    pass\n"), a);
    CHECK(str_find(py, S("--cov --cov-branch --cov-report=lcov:{coverage}")) != STR_NPOS);
    Str rs = coverage_commands_of(
        "src/lib.rs", S("#[cfg(test)]\nmod tests {\n    #[test]\n    fn adds() {}\n}\n"), a);
    CHECK(str_find(rs, S("cargo llvm-cov --lcov --output-path {coverage} test")) != STR_NPOS);
    arena_free(a);
}
