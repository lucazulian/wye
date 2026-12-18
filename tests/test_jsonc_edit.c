#include "test.h"

#include "base/json.h"
#include "base/jsonc_edit.h"

#include <stdlib.h>
#include <string.h>

// jsonc_set on a dotted path ("cursor.width"), into `out`; false when it refuses.
static bool set(Arena *arena, const char *text, const char *dotted, const char *value, Str *out) {
    Str parts[8];
    u32 n = 0;
    Str rest = str_from_cstr(dotted);
    while (rest.len && n < 8) {
        usize dot = str_find_char(rest, '.');
        parts[n++] = dot == STR_NPOS ? rest : str_sub(rest, 0, dot);
        rest = dot == STR_NPOS ? S("") : str_sub(rest, dot + 1, rest.len);
    }
    Str error = {0};
    return jsonc_set(str_from_cstr(text), parts, n, str_from_cstr(value), arena, out, &error);
}

static Str edited(Arena *arena, const char *text, const char *dotted, const char *value) {
    Str out = S("<refused>");
    set(arena, text, dotted, value, &out);
    return out;
}

TEST(jsonc_replace_changes_only_the_value) {
    Arena *a = arena_new(0);
    const char *text = "// mine\n{\n    \"font_size\": 13, // big\n    \"tab_width\": 4,\n}\n";
    CHECK_STR(edited(a, text, "font_size", "16"),
              S("// mine\n{\n    \"font_size\": 16, // big\n    \"tab_width\": 4,\n}\n"));
    CHECK_STR(edited(a, text, "tab_width", "\"x\""),
              S("// mine\n{\n    \"font_size\": 13, // big\n    \"tab_width\": \"x\",\n}\n"));
    arena_free(a);
}

TEST(jsonc_replace_a_nested_value) {
    Arena *a = arena_new(0);
    const char *text = "{\n  \"cursor\": {\n    \"shape\": \"bar\",\n    \"blink\": true\n  }\n}";
    CHECK_STR(edited(a, text, "cursor.blink", "false"),
              S("{\n  \"cursor\": {\n    \"shape\": \"bar\",\n    \"blink\": false\n  }\n}"));
    // An object replaced by a value whole.
    CHECK_STR(edited(a, text, "cursor", "\"block\""), S("{\n  \"cursor\": \"block\"\n}"));
    arena_free(a);
}

TEST(jsonc_insert_goes_last_with_a_comma_and_the_indentation) {
    Arena *a = arena_new(0);
    CHECK_STR(edited(a, "{\n  \"a\": 1\n}\n", "b", "true"),
              S("{\n  \"a\": 1,\n  \"b\": true\n}\n"));
    // A trailing comma is kept as the file's habit.
    CHECK_STR(edited(a, "{\n    \"a\": 1,\n}\n", "b", "2"),
              S("{\n    \"a\": 1,\n    \"b\": 2,\n}\n"));
    // The comment at the end of the last member's line stays on that line.
    CHECK_STR(edited(a, "{\n    \"a\": 1 // one\n}\n", "b", "2"),
              S("{\n    \"a\": 1, // one\n    \"b\": 2\n}\n"));
    CHECK_STR(edited(a, "{\n    \"a\": 1, /* one */\n}\n", "b", "2"),
              S("{\n    \"a\": 1, /* one */\n    \"b\": 2,\n}\n"));
    // Tabs.
    CHECK_STR(edited(a, "{\n\t\"a\": 1\n}", "b", "2"), S("{\n\t\"a\": 1,\n\t\"b\": 2\n}"));
    arena_free(a);
}

TEST(jsonc_insert_into_one_line_and_empty_objects) {
    Arena *a = arena_new(0);
    CHECK_STR(edited(a, "{\"a\": 1}", "b", "2"), S("{\"a\": 1, \"b\": 2}"));
    CHECK_STR(edited(a, "{\"a\": 1,}", "b", "2"), S("{\"a\": 1, \"b\": 2,}"));
    CHECK_STR(edited(a, "{}", "b", "2"), S("{\n    \"b\": 2\n}"));
    CHECK_STR(edited(a, "{ }\n", "b", "2"), S("{\n    \"b\": 2\n}\n"));
    CHECK_STR(edited(a, "{\n}\n", "b", "2"), S("{\n    \"b\": 2\n}\n"));
    CHECK_STR(edited(a, "{\n    // nothing yet\n}\n", "b", "2"),
              S("{\n    // nothing yet\n    \"b\": 2\n}\n"));
    CHECK_STR(edited(a, "{\n    \"x\": {}\n}", "x.y", "1"),
              S("{\n    \"x\": {\n        \"y\": 1\n    }\n}"));
    arena_free(a);
}

TEST(jsonc_insert_makes_the_objects_of_the_path) {
    Arena *a = arena_new(0);
    CHECK_STR(edited(a, "{\n    \"a\": 1\n}\n", "x.y.z", "true"),
              S("{\n    \"a\": 1,\n    \"x\": {\n        \"y\": {\n            \"z\": true\n"
                "        }\n    }\n}\n"));
    CHECK_STR(edited(a, "{\"a\": 1}", "x.y", "2"), S("{\"a\": 1, \"x\": {\"y\": 2}}"));
    CHECK_STR(edited(a, "{\n    \"x\": {\n        \"k\": 0\n    }\n}", "x.y", "2"),
              S("{\n    \"x\": {\n        \"k\": 0,\n        \"y\": 2\n    }\n}"));
    arena_free(a);
}

TEST(jsonc_remove_takes_the_member_its_comma_and_its_line) {
    Arena *a = arena_new(0);
    const char *text = "{\n    // the size\n    \"font_size\": 16,\n    \"b\": 2, // two\n"
                       "    \"c\": 3\n}\n";
    CHECK_STR(edited(a, text, "b", ""),
              S("{\n    // the size\n    \"font_size\": 16,\n    \"c\": 3\n}\n"));
    // The last one: the comma of the one before goes too.
    CHECK_STR(edited(a, text, "c", ""),
              S("{\n    // the size\n    \"font_size\": 16,\n    \"b\": 2 // two\n}\n"));
    // Comments that belong to other members stay.
    CHECK_STR(edited(a, text, "font_size", ""),
              S("{\n    // the size\n    \"b\": 2, // two\n    \"c\": 3\n}\n"));
    // On one line.
    CHECK_STR(edited(a, "{\"a\": 1, \"b\": 2}", "a", ""), S("{\"b\": 2}"));
    CHECK_STR(edited(a, "{\"a\": 1, \"b\": 2}", "b", ""), S("{\"a\": 1}"));
    CHECK_STR(edited(a, "{\"a\": 1}", "a", ""), S("{}"));
    arena_free(a);
}

TEST(jsonc_remove_leaves_an_emptied_object) {
    Arena *a = arena_new(0);
    CHECK_STR(
        edited(a, "{\n    \"cursor\": {\n        \"width\": 2\n    }\n}\n", "cursor.width", ""),
        S("{\n    \"cursor\": {\n    }\n}\n"));
    arena_free(a);
}

TEST(jsonc_remove_of_what_is_not_there_changes_nothing) {
    Arena *a = arena_new(0);
    const char *text = "{\n    \"cursor\": \"block\" // c\n}\n";
    CHECK_STR(edited(a, text, "nope", ""), str_from_cstr(text));
    CHECK_STR(edited(a, text, "cursor.width", ""), str_from_cstr(text));
    CHECK_STR(edited(a, text, "x.y", ""), str_from_cstr(text));
    CHECK_STR(edited(a, "", "x", ""), S(""));
    arena_free(a);
}

TEST(jsonc_duplicate_keys_change_the_last_and_remove_all) {
    Arena *a = arena_new(0);
    const char *text = "{\n    \"a\": 1,\n    \"a\": 2\n}";
    CHECK_STR(edited(a, text, "a", "3"), S("{\n    \"a\": 1,\n    \"a\": 3\n}"));
    CHECK_STR(edited(a, text, "a", ""), S("{\n}"));
    arena_free(a);
}

TEST(jsonc_empty_or_comment_only_file_gets_an_object) {
    Arena *a = arena_new(0);
    CHECK_STR(edited(a, "", "font_size", "14"), S("{\n    \"font_size\": 14\n}\n"));
    CHECK_STR(edited(a, "  \n", "a.b", "1"),
              S("  \n{\n    \"a\": {\n        \"b\": 1\n    }\n}\n"));
    CHECK_STR(edited(a, "// mine", "x", "1"), S("// mine\n{\n    \"x\": 1\n}\n"));
    arena_free(a);
}

TEST(jsonc_comment_only_file_keeps_a_nul_inside_a_comment) {
    Arena *a = arena_new(0);
    Str text = S("/* a\0b */");
    Str path[] = {S("x")};
    Str out = {0}, error = {0};
    CHECK(jsonc_set(text, path, 1, S("1"), a, &out, &error));
    CHECK_STR(out, S("/* a\0b */\n{\n    \"x\": 1\n}\n"));
    CHECK(json_parse(a, out, NULL) != NULL);
    arena_free(a);
}

TEST(jsonc_refuses_text_that_does_not_parse_or_is_not_an_object) {
    Arena *a = arena_new(0);
    Str out = S("kept"), error = {0};
    Str path[] = {S("a")};
    CHECK(!jsonc_set(S("{\"a\": }"), path, 1, S("1"), a, &out, &error));
    CHECK(error.len > 0);
    CHECK_STR(out, S("kept"));
    CHECK(!jsonc_set(S("[1, 2]"), path, 1, S("1"), a, &out, &error));
    CHECK(!jsonc_set(S("{\"a\": 1"), path, 1, S("1"), a, &out, &error));
    CHECK(!jsonc_set(S("{\"a\": 1}"), path, 0, S("1"), a, &out, &error));
    // A key on the path that holds something else.
    Str deep[] = {S("a"), S("b")};
    CHECK(!jsonc_set(S("{\"a\": 1}"), deep, 2, S("1"), a, &out, &error));
    CHECK_STR(error, S("\"a\" is not an object"));
    CHECK_STR(out, S("kept"));
    arena_free(a);
}

TEST(jsonc_keeps_crlf_line_breaks_and_a_bom) {
    Arena *a = arena_new(0);
    CHECK_STR(edited(a, "{\r\n    \"a\": 1\r\n}\r\n", "b", "2"),
              S("{\r\n    \"a\": 1,\r\n    \"b\": 2\r\n}\r\n"));
    CHECK_STR(edited(a, "{\r\n    \"a\": 1, // x\r\n    \"b\": 2\r\n}\r\n", "a", ""),
              S("{\r\n    \"b\": 2\r\n}\r\n"));
    CHECK_STR(edited(a, "\xEF\xBB\xBF{\"a\": 1}", "a", "2"), S("\xEF\xBB\xBF{\"a\": 2}"));
    arena_free(a);
}

TEST(jsonc_keys_with_escapes_and_strings_with_braces) {
    Arena *a = arena_new(0);
    // A key is matched by its value, not by how it is written.
    CHECK_STR(edited(a, "{\"\\u0061\": 1}", "a", "2"), S("{\"\\u0061\": 2}"));
    // Braces and comment markers inside strings are text.
    const char *text = "{\n    \"s\": \"{ // } /*\",\n    \"o\": {\"t\": \"}\"}\n}";
    CHECK_STR(edited(a, text, "o.t", "\"x\""),
              S("{\n    \"s\": \"{ // } /*\",\n    \"o\": {\"t\": \"x\"}\n}"));
    CHECK_STR(edited(a, text, "z", "[1, 2]"),
              S("{\n    \"s\": \"{ // } /*\",\n    \"o\": {\"t\": \"}\"},\n    \"z\": [1, 2]\n}"));
    // A new key is escaped.
    CHECK_STR(edited(a, "{}", "q\"k", "1"), S("{\n    \"q\\\"k\": 1\n}"));
    arena_free(a);
}

TEST(jsonc_member_followed_by_the_brace_on_its_line) {
    Arena *a = arena_new(0);
    CHECK_STR(edited(a, "{\n    \"a\": 1,\n    \"b\": 2 }", "b", ""), S("{\n    \"a\": 1 }"));
    CHECK_STR(edited(a, "{\n    \"a\": 1 }", "b", "2"), S("{\n    \"a\": 1,\n    \"b\": 2 }"));
    CHECK_STR(edited(a, "{ \"a\": 1,\n  \"b\": 2 }", "a", ""), S("{ \"b\": 2 }"));
    arena_free(a);
}

TEST(jsonc_every_result_parses) {
    Arena *a = arena_new(0);
    const char *texts[] = {
        "{}",
        "{\"a\": 1}",
        "{\n  \"a\": {\"b\": [1, {\"c\": 2}]}, // x\n  /* y */ \"d\": null,\n}",
        "// top\n{\n    \"a\": 1 /* tail */\n}\n// end\n",
    };
    const char *paths[] = {"a", "a.b", "d", "e.f", "a.c"};
    const char *values[] = {"", "1", "\"s\"", "{\"k\": [true]}"};
    for (usize t = 0; t < ARRAY_LEN(texts); t++)
        for (usize p = 0; p < ARRAY_LEN(paths); p++)
            for (usize v = 0; v < ARRAY_LEN(values); v++) {
                Str out;
                if (!set(a, texts[t], paths[p], values[v], &out)) continue;
                CHECK(json_parse(a, out, NULL) != NULL);
            }
    arena_free(a);
}

TEST(jsonc_find_names_where_a_key_is) {
    Str text = S("{\n    // c\n    \"a\": 1,\n    \"b\": { \"c\": 2 },\n    \"a\": 3\n}\n");
    Str ac[] = {S("b"), S("c")}, a[] = {S("a")}, bx[] = {S("b"), S("x")}, z[] = {S("z")},
        ax[] = {S("a"), S("x")};
    u32 at, depth;
    CHECK(jsonc_find(text, ac, 2, &at, &depth));
    CHECK_STR(str_sub(text, at, at + 3), S("\"c\""));
    CHECK_EQ(depth, 2);
    // The last copy, which is the one read.
    CHECK(jsonc_find(text, a, 1, &at, &depth));
    CHECK_STR(str_sub(text, at, at + 6), S("\"a\": 3"));
    // Not there: the deepest member that is.
    CHECK(!jsonc_find(text, bx, 2, &at, &depth));
    CHECK_STR(str_sub(text, at, at + 3), S("\"b\""));
    CHECK_EQ(depth, 1);
    CHECK(!jsonc_find(text, z, 1, &at, &depth));
    CHECK_EQ(at, 0);
    CHECK_EQ(depth, 0);
    // Through something that is not an object.
    CHECK(!jsonc_find(text, ax, 2, &at, &depth));
    CHECK_EQ(depth, 1);
    CHECK(!jsonc_find(S("{"), a, 1, &at, &depth));
    CHECK_EQ(at, 0);
    CHECK(!jsonc_find(S("[1]"), a, 1, &at, &depth));
    CHECK(!jsonc_find(S(""), a, 1, &at, &depth));
    // A byte order mark and blanks before the object.
    CHECK(!jsonc_find(S("\xEF\xBB\xBF  {}"), a, 1, &at, &depth));
    CHECK_EQ(at, 5);
}

// The same edits on a copy of each text in a buffer of its exact size, with no terminator
// after it: a byte read past the end is an error under AddressSanitizer, and the results agree
// with those on the literal.
TEST(jsonc_reads_nothing_past_the_end_of_the_text) {
    Arena *a = arena_new(0);
    const char *texts[] = {
        "{}",
        "{} ",
        "{}//c",
        "{}/*c*/",
        "{}/*c",
        "// only",
        "/* only */",
        "/* open",
        " \n",
        "/",
        "{\"a\":1}",
        "{\"a\": \"x\\\"}\"}",
        "{\"a\": [1, {\"b\": 2}] }",
        "{\n    \"a\": 1 // c\n}",
        "{\n    \"a\": 1, /* c */\n    \"b\": true\n}",
        "{\r\n    \"a\": 1\r\n}",
    };
    const char *paths[] = {"a", "a.b", "c"};
    const char *values[] = {"", "2"};
    for (usize t = 0; t < ARRAY_LEN(texts); t++) {
        usize len = strlen(texts[t]);
        char *exact = malloc(len ? len : 1);
        memcpy(exact, texts[t], len);
        Str text = {exact, len};
        for (usize p = 0; p < ARRAY_LEN(paths); p++) {
            Str parts[2];
            u32 n = 0;
            Str rest = str_from_cstr(paths[p]);
            for (usize dot; (dot = str_find_char(rest, '.')) != STR_NPOS;) {
                parts[n++] = str_sub(rest, 0, dot);
                rest = str_sub(rest, dot + 1, rest.len);
            }
            parts[n++] = rest;
            for (usize v = 0; v < ARRAY_LEN(values); v++) {
                Str out = S("<refused>"), error = {0};
                bool ok = jsonc_set(text, parts, n, str_from_cstr(values[v]), a, &out, &error);
                Str want = S("<refused>");
                bool want_ok = set(a, texts[t], paths[p], values[v], &want);
                CHECK_EQ(ok, want_ok);
                CHECK_STR(out, want);
            }
            u32 at = 7, depth = 7, want_at = 7, want_depth = 7;
            bool found = jsonc_find(text, parts, n, &at, &depth);
            bool want_found = jsonc_find(str_from_cstr(texts[t]), parts, n, &want_at, &want_depth);
            CHECK_EQ(found, want_found);
            CHECK_EQ(at, want_at);
            CHECK_EQ(depth, want_depth);
        }
        free(exact);
    }
    arena_free(a);
}
