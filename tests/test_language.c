#include "test.h"

#include "base/rng.h"
#include "language/language.h"
#include "platform/os.h"

#include <stdlib.h>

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
    CHECK_STR(language_name(registry_for_path(r, S("tools/gen.py"))), S("python"));
    CHECK_STR(language_name(registry_for_path(r, S("README.md"))), S("markdown"));
    CHECK_STR(language_name(registry_for_path(r, S("/x/Makefile"))), S("makefile"));
    CHECK(registry_for_path(r, S("notes.txt")) == NULL);
    CHECK(registry_for_path(r, S("no_extension")) == NULL);
    // Make has no grammar here, only its conventions.
    const Language *make = registry_find(r, S("makefile"));
    CHECK(!language_has_grammar(make) && language_settings(make).use_tabs == 1);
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

// Wye's own sources parse without errors: a broad check of the C grammar,
// its queries and the reader that feeds tree-sitter from the rope.
TEST(syntax_parses_wye_sources) {
    static const char *files[] = {"src/text/buffer.c", "src/editor/editor.c",
                                  "src/language/syntax.c", "README.md", "tools/gen_unicode.py"};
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
        if (sexp && str_ends_with(str_from_cstr(files[i]), S(".c")))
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

TEST(language_all_queries_compile) {
    LanguageRegistry *r = registry_new(true);
    CHECK_EQ(registry_query_errors(r), 0);
    CHECK(registry_count(r) >= 15);
    static const char *paths[][2] = {
        {"a.cpp", "cpp"},         {"a.hpp", "cpp"},          {"lib.rs", "rust"},
        {"app.js", "javascript"}, {"app.jsx", "javascript"}, {"app.ts", "typescript"},
        {"run.sh", "bash"},       {".zshrc", "bash"},        {"ci.yml", "yaml"},
        {"Cargo.toml", "toml"},   {"Cargo.lock", "toml"},    {"lib/app.ex", "elixir"},
        {"mix.exs", "elixir"},    {"mix.lock", "elixir"},    {"src/app.erl", "erlang"},
        {"app.hrl", "erlang"}};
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
