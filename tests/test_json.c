#include "test.h"

#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/utf8.h"

#include <math.h>

static JsonValue *parse(Arena *a, const char *text) {
    return json_parse(a, str_from_cstr(text), NULL);
}

// The error message for text, or "" when it parses.
static Str parse_error(Arena *a, const char *text) {
    Str error = S("unset");
    JsonValue *v = json_parse(a, str_from_cstr(text), &error);
    CHECK((v == NULL) == (error.len > 0));
    return error;
}

static Str written(Arena *a, const JsonValue *v) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_write_value(&w, v);
    CHECK_EQ(w.depth, 0);
    Str s = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

// Parses text and writes it back compactly.
static Str rewrite(Arena *a, const char *text) {
    JsonValue *v = parse(a, text);
    CHECK(v != NULL);
    return v ? written(a, v) : S("<parse error>");
}

TEST(json_scalars) {
    Arena *a = arena_new(0);
    JsonValue *v = parse(a, "null");
    CHECK(v && v->type == JSON_NULL);
    v = parse(a, " true ");
    CHECK(v && v->type == JSON_BOOL && v->boolean);
    v = parse(a, "false");
    CHECK(v && v->type == JSON_BOOL && !v->boolean);
    v = parse(a, "\"hi\"");
    CHECK(v && v->type == JSON_STRING);
    CHECK_STR(v->string, S("hi"));
    v = parse(a, "\"\"");
    CHECK(v && v->type == JSON_STRING && v->string.len == 0);
    v = parse(a, "42");
    CHECK(v && v->type == JSON_NUMBER && v->number == 42);
    arena_free(a);
}

TEST(json_containers) {
    Arena *a = arena_new(0);
    JsonValue *v = parse(a, "[]");
    CHECK(v && v->type == JSON_ARRAY && v->item_count == 0);
    v = parse(a, "{}");
    CHECK(v && v->type == JSON_OBJECT && v->member_count == 0);
    v = parse(a, "\t[1, \"two\", [3], {\"four\": 4}, null]\r\n");
    CHECK(v && v->type == JSON_ARRAY);
    CHECK_EQ(v->item_count, 5);
    CHECK(v->items[0]->number == 1);
    CHECK_STR(v->items[1]->string, S("two"));
    CHECK_EQ(v->items[2]->item_count, 1);
    CHECK_EQ(v->items[3]->member_count, 1);
    CHECK(v->items[4]->type == JSON_NULL);

    // Members keep their source order.
    v = parse(a, "{\"z\": 1, \"a\": 2, \"m\": {\"k\": []}}");
    CHECK(v && v->type == JSON_OBJECT);
    CHECK_EQ(v->member_count, 3);
    CHECK_STR(v->members[0].key, S("z"));
    CHECK_STR(v->members[1].key, S("a"));
    CHECK_STR(v->members[2].key, S("m"));
    CHECK(v->members[2].value->type == JSON_OBJECT);
    arena_free(a);
}

TEST(json_numbers) {
    Arena *a = arena_new(0);
    CHECK(json_num(parse(a, "0"), -1) == 0);
    CHECK(json_num(parse(a, "-17"), 0) == -17);
    CHECK(json_num(parse(a, "3.25"), 0) == 3.25);
    CHECK(json_num(parse(a, "1e3"), 0) == 1000);
    CHECK(json_num(parse(a, "1E+3"), 0) == 1000);
    CHECK(json_num(parse(a, "25e-1"), 0) == 2.5);
    CHECK(json_num(parse(a, "-1.5e2"), 0) == -150);
    CHECK(json_num(parse(a, "0.1"), 0) == 0.1);
    CHECK(json_num(parse(a, "1.7976931348623157e308"), 0) == 1.7976931348623157e308);
    CHECK(json_num(parse(a, "9007199254740992"), 0) == 9007199254740992.0);
    CHECK(json_num(parse(a, "123456789012345678901234567890"), 0) == 1.2345678901234568e29);
    // Underflow rounds to zero rather than failing.
    CHECK(json_num(parse(a, "1e-400"), 1) == 0);

    JsonValue *neg_zero = parse(a, "-0");
    CHECK(neg_zero && neg_zero->number == 0 && signbit(neg_zero->number));
    CHECK_STR(written(a, neg_zero), S("-0"));
    CHECK_STR(rewrite(a, "-0.0"), S("-0"));

    CHECK_EQ(json_int(parse(a, "-9007199254740991"), 0), -9007199254740991ll);
    CHECK_EQ(json_int(parse(a, "2.9"), 0), 2);
    CHECK_EQ(json_int(parse(a, "-2.9"), 0), -2);
    CHECK_EQ(json_int(parse(a, "1e300"), 0), INT64_MAX);
    CHECK_EQ(json_int(parse(a, "-1e300"), 0), INT64_MIN);

    static const char *bad[] = {"01",   "-",   "+1",    ".5",     "1.",  "1.e2",     "1e",  "1e+",
                                "0x10", "--1", "1e400", "-1e999", "NaN", "Infinity", "- 1", "1 2"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        if (parse(a, bad[i])) test_fail(__FILE__, __LINE__, "accepted number '%s'", bad[i]);
    }
    CHECK_STR(parse_error(a, "[1e400]"), S("line 1, column 2: number out of range"));
    CHECK_STR(parse_error(a, "012"), S("line 1, column 1: invalid number"));
    arena_free(a);
}

TEST(json_string_escapes) {
    Arena *a = arena_new(0);
    JsonValue *v = parse(a, "\"a\\\"b\\\\c\\/d\\be\\ff\\ng\\rh\\ti\"");
    CHECK(v != NULL);
    CHECK_STR(json_str(v, S("")), S("a\"b\\c/d\be\ff\ng\rh\ti"));

    v = parse(a, "\"\\u0041\\u00e9\\u20AC\\u0000z\"");
    CHECK(v != NULL);
    CHECK_STR(json_str(v, S("")), ((Str){"A\xC3\xA9\xE2\x82\xAC\0z", 8}));

    // Surrogate pair -> one code point (U+1F600).
    CHECK_STR(json_str(parse(a, "\"\\uD83D\\uDE00\""), S("")), S("\xF0\x9F\x98\x80"));
    CHECK_STR(json_str(parse(a, "\"\\ud83d\\ude00!\""), S("")), S("\xF0\x9F\x98\x80!"));
    // Lone surrogates become U+FFFD, and what follows a lone high one survives.
    CHECK_STR(json_str(parse(a, "\"\\uD83D\""), S("")), S("\xEF\xBF\xBD"));
    CHECK_STR(json_str(parse(a, "\"\\uDE00\""), S("")), S("\xEF\xBF\xBD"));
    CHECK_STR(json_str(parse(a, "\"\\uD83Dx\""), S("")), S("\xEF\xBF\xBDx"));
    CHECK_STR(json_str(parse(a, "\"\\uD83D\\u0041\""), S("")), S("\xEF\xBF\xBD"
                                                                 "A"));
    CHECK_STR(json_str(parse(a, "\"\\uD83D\\n\""), S("")), S("\xEF\xBF\xBD\n"));
    CHECK_STR(json_str(parse(a, "\"\\uD83D\\uD83D\\uDE00\""), S("")),
              S("\xEF\xBF\xBD\xF0\x9F\x98\x80"));
    CHECK_STR(json_str(parse(a, "\"\\uDE00\\uD83D\""), S("")), S("\xEF\xBF\xBD\xEF\xBF\xBD"));

    // Raw UTF-8 passes through; keys are unescaped too.
    CHECK_STR(json_str(parse(a, "\"h\xC3\xA9llo \xE4\xB8\x96\xE7\x95\x8C\""), S("")),
              S("h\xC3\xA9llo \xE4\xB8\x96\xE7\x95\x8C"));
    v = parse(a, "{\"k\\u00e9\\n\": 1}");
    CHECK(v != NULL);
    CHECK_STR(v->members[0].key, S("k\xC3\xA9\n"));

    static const char *bad[] = {
        "\"abc",          "\"",       "\"\\\"",     "\"\\x41\"",     "\"\\u12\"",
        "\"\\u12G4\"",    "\"\\u\"",  "\"a\nb\"",   "\"tab\there\"", "\"\\",
        "\"\\uD83D\\u\"", "'single'", "\"\\u123\"", "\"\\ \"",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        if (parse(a, bad[i])) test_fail(__FILE__, __LINE__, "accepted string %s", bad[i]);
    }
    arena_free(a);
}

TEST(json_invalid_documents) {
    Arena *a = arena_new(0);
    static const char *bad[] = {
        "",         "   ",       "[",         "]",         "{",           "}",
        "[1 2]",    "[,]",       "[1,,2]",    "[1,,]",     "{,}",         "{\"a\"}",
        "{\"a\":}", "{\"a\" 1}", "{a: 1}",    "{1: 2}",    "{\"a\":1,,}", "{\"a\":1 \"b\":2}",
        "tru",      "True",      "nul",       "nulll",     "truefalse",   "[1] []",
        "[1]]",     "{} x",      "[1}",       "{\"a\":1]", ":",           ",",
        "/",        "/* open",   "[1, /* */", "// only",   "[\"a\":1]",   "undefined",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        usize used = arena_used(a);
        if (parse(a, bad[i])) test_fail(__FILE__, __LINE__, "accepted '%s'", bad[i]);
        // A failed parse leaves nothing behind when no message is asked for.
        CHECK_EQ(arena_used(a), used);
    }
    // Invalid UTF-8 anywhere, even inside a comment.
    CHECK(!parse(a, "\"\xFF\""));
    CHECK(!parse(a, "\"\xC3\""));
    CHECK(!parse(a, "\"\xED\xA0\x80\"")); // encoded surrogate
    CHECK(!parse(a, "[1] // \x80"));
    CHECK_STR(parse_error(a, "[\"ok\",\n \"\xC3\xA9\xFF\"]"), S("line 2, column 4: invalid UTF-8"));
    // NUL bytes are not whitespace.
    CHECK(!json_parse(a, (Str){"[1]\0", 4}, NULL));
    CHECK(!json_parse(a, (Str){"\0", 1}, NULL));
    arena_free(a);
}

TEST(json_comments_and_trailing_commas) {
    Arena *a = arena_new(0);
    const char *config = "// Settings\n"
                         "{\n"
                         "  /* font */ \"font\": \"Mono\", // family\n"
                         "  \"size\": 14, /* multi\n"
                         "     line **/\n"
                         "  \"rulers\": [80, 100,],\n"
                         "  \"url\": \"http://x/*y*/\",\n"
                         "}\n"
                         "// end";
    JsonValue *v = parse(a, config);
    CHECK(v != NULL);
    CHECK_STR(json_str(json_get(v, "font"), S("")), S("Mono"));
    CHECK_EQ(json_int(json_get(v, "size"), 0), 14);
    CHECK_EQ(json_get(v, "rulers") ? json_get(v, "rulers")->item_count : 0, 2);
    // Comment markers inside strings are text.
    CHECK_STR(json_str(json_get(v, "url"), S("")), S("http://x/*y*/"));

    CHECK_STR(rewrite(a, "[1,]"), S("[1]"));
    CHECK_STR(rewrite(a, "{\"a\":1,}"), S("{\"a\":1}"));
    CHECK_STR(rewrite(a, "[[],{},]"), S("[[],{}]"));
    CHECK_STR(rewrite(a, "/**/[/**/1/**/,/**/2/**/]/**/"), S("[1,2]"));
    CHECK_STR(rewrite(a, "1 // one"), S("1"));
    CHECK_STR(rewrite(a, "[1//x\n,2]"), S("[1,2]"));
    CHECK_STR(rewrite(a, "/*/ */ 7"), S("7"));
    // A byte order mark is skipped, but only at the very start.
    CHECK_STR(rewrite(a, "\xEF\xBB\xBF{\"a\": 1}"), S("{\"a\":1}"));
    CHECK(!parse(a, " \xEF\xBB\xBF{}"));
    CHECK(!parse(a, "1,"));
    arena_free(a);
}

TEST(json_error_positions) {
    Arena *a = arena_new(0);
    CHECK_STR(parse_error(a, "[1, 2]"), S(""));
    CHECK_STR(parse_error(a, "{\"a\": 1,\n  \"b\" 2}"), S("line 2, column 7: expected ':'"));
    CHECK_STR(parse_error(a, ""), S("line 1, column 1: expected value"));
    CHECK_STR(parse_error(a, "[1,\n2,\n  x]"), S("line 3, column 3: expected value"));
    CHECK_STR(parse_error(a, "[1 2]"), S("line 1, column 4: expected ',' or ']'"));
    CHECK_STR(parse_error(a, "{\"a\":1 \"b\":2}"), S("line 1, column 8: expected ',' or '}'"));
    CHECK_STR(parse_error(a, "{a:1}"), S("line 1, column 2: expected string key"));
    CHECK_STR(parse_error(a, "[1] 2"), S("line 1, column 5: unexpected data after value"));
    CHECK_STR(parse_error(a, "\n\n \"abc"), S("line 3, column 2: unterminated string"));
    CHECK_STR(parse_error(a, "\"ab\\qcd\""), S("line 1, column 4: invalid escape"));
    CHECK_STR(parse_error(a, "\"\\u12x4\""), S("line 1, column 2: invalid \\u escape"));
    CHECK_STR(parse_error(a, "\"a\tb\""), S("line 1, column 3: control character in string"));
    CHECK_STR(parse_error(a, "[1,\n /* never closed"), S("line 2, column 2: unterminated comment"));
    CHECK_STR(parse_error(a, "[1,\r\n-]"), S("line 2, column 1: invalid number"));
    // Columns count code points: the two-byte e-acute is one column.
    CHECK_STR(parse_error(a, "[\"\xC3\xA9\xC3\xA9\" 1]"),
              S("line 1, column 7: expected ',' or ']'"));
    arena_free(a);
}

TEST(json_depth_limit) {
    Arena *a = arena_new(0);
    char text[2 * (JSON_MAX_DEPTH + 1) + 1];
    for (u32 depth = JSON_MAX_DEPTH; depth <= JSON_MAX_DEPTH + 1; depth++) {
        memset(text, '[', depth);
        memset(text + depth, ']', depth);
        text[2 * depth] = 0;
        JsonValue *v = parse(a, text);
        CHECK((v != NULL) == (depth <= JSON_MAX_DEPTH));
        if (v) {
            u32 seen = 0;
            for (JsonValue *cur = v; cur; cur = json_at(cur, 0)) seen++;
            CHECK_EQ(seen, depth);
            CHECK_EQ(written(a, v).len, 2 * depth);
        }
    }
    Str error;
    CHECK(!json_parse(a, str_from_cstr(text), &error));
    CHECK_STR(error, S("line 1, column 257: nesting too deep"));

    // Far too deep, objects and unclosed: an error, not a stack overflow.
    ByteBuf deep = {0};
    for (u32 i = 0; i < 200000; i++) array_append(&deep, (const u8 *)"{\"a\":[", 6);
    CHECK(!json_parse(a, (Str){(const char *)deep.items, deep.len}, NULL));
    array_free(&deep);
    // Siblings do not count as depth.
    ByteBuf wide = {0};
    array_push(&wide, '[');
    for (u32 i = 0; i < 5000; i++) array_append(&wide, (const u8 *)"[[]],", 5);
    array_push(&wide, ']');
    JsonValue *v = json_parse(a, (Str){(const char *)wide.items, wide.len}, NULL);
    CHECK(v && v->item_count == 5000);
    array_free(&wide);
    arena_free(a);
}

TEST(json_lookups) {
    Arena *a = arena_new(0);
    JsonValue *v = parse(a, "{\"name\": \"wye\", \"n\": 3.5, \"on\": true, \"none\": null,"
                            " \"list\": [10, \"x\", false],"
                            " \"capabilities\": {\"textDocumentSync\": {\"change\": 2}},"
                            " \"dup\": 1, \"dup\": 2, \"\": {\"\": 9}}");
    CHECK(v != NULL);
    CHECK_STR(json_str(json_get(v, "name"), S("?")), S("wye"));
    CHECK_STR(json_str(json_get(v, "n"), S("?")), S("?"));
    CHECK_STR(json_str(json_get(v, "missing"), S("?")), S("?"));
    CHECK(json_num(json_get(v, "n"), 0) == 3.5);
    CHECK(json_num(json_get(v, "name"), 7) == 7);
    CHECK_EQ(json_int(json_get(v, "n"), 0), 3);
    CHECK_EQ(json_int(json_get(v, "name"), -1), -1);
    CHECK(json_bool(json_get(v, "on"), false));
    CHECK(json_bool(json_get(v, "n"), true));
    CHECK(!json_bool(json_get(v, "none"), false));
    CHECK(json_get(v, "none") && json_get(v, "none")->type == JSON_NULL);
    CHECK(json_get(v, "nam") == NULL && json_get(v, "names") == NULL);
    CHECK_EQ(json_int(json_get(v, "dup"), 0), 2);

    JsonValue *list = json_get(v, "list");
    CHECK_EQ(json_int(json_at(list, 0), 0), 10);
    CHECK_STR(json_str(json_at(list, 1), S("")), S("x"));
    CHECK(json_at(list, 3) == NULL);
    CHECK(json_at(v, 0) == NULL);
    CHECK(json_get(list, "0") == NULL);

    CHECK_EQ(json_int(json_path(v, "capabilities.textDocumentSync.change"), 0), 2);
    CHECK(json_path(v, "capabilities.textDocumentSync") != NULL);
    CHECK(json_path(v, "name") == json_get(v, "name"));
    CHECK(json_path(v, "capabilities.nope.change") == NULL);
    CHECK(json_path(v, "name.x") == NULL);
    CHECK(json_path(v, "list.0") == NULL);
    CHECK(json_path(v, "capabilities.") == NULL);
    CHECK_EQ(json_int(json_path(v, "."), 0), 9);

    // NULL flows through every lookup.
    CHECK(json_get(NULL, "a") == NULL && json_at(NULL, 0) == NULL);
    CHECK(json_path(NULL, "a.b") == NULL);
    CHECK_STR(json_str(NULL, S("fb")), S("fb"));
    CHECK(json_num(NULL, 1.5) == 1.5);
    CHECK_EQ(json_int(NULL, 5), 5);
    CHECK(json_bool(NULL, true));
    CHECK_EQ(json_int(json_at(json_get(json_get(v, "nope"), "deeper"), 2), 42), 42);
    arena_free(a);
}

TEST(json_writer_output) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "jsonrpc");
    json_write_str(&w, S("2.0"));
    json_key(&w, "id");
    json_write_int(&w, 7);
    json_key(&w, "params");
    json_begin_object(&w);
    json_key(&w, "empty");
    json_begin_array(&w);
    json_end_array(&w);
    json_key(&w, "list");
    json_begin_array(&w);
    json_write_int(&w, INT64_MIN);
    json_write_num(&w, 1.5);
    json_write_bool(&w, true);
    json_write_bool(&w, false);
    json_write_null(&w);
    json_begin_object(&w);
    json_end_object(&w);
    json_begin_array(&w);
    json_write_raw(&w, S("{\"raw\":1}"));
    json_write_raw(&w, S("2"));
    json_end_array(&w);
    json_end_array(&w);
    json_key(&w, "k\"\n");
    json_write_null(&w);
    json_end_object(&w);
    json_end_object(&w);
    CHECK_EQ(w.depth, 0);
    CHECK_STR(((Str){(const char *)out.items, out.len}),
              S("{\"jsonrpc\":\"2.0\",\"id\":7,\"params\":{\"empty\":[],\"list\":"
                "[-9223372036854775808,1.5,true,false,null,{},[{\"raw\":1},2]],"
                "\"k\\\"\\n\":null}}"));
    array_free(&out);
}

TEST(json_writer_pretty_output) {
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 4);
    json_begin_object(&w);
    json_key(&w, "a");
    json_write_int(&w, 1);
    json_key(&w, "empty");
    json_begin_object(&w);
    json_end_object(&w);
    json_key(&w, "none");
    json_begin_array(&w);
    json_end_array(&w);
    json_key(&w, "list");
    json_begin_array(&w);
    json_write_str(&w, S("x"));
    json_begin_object(&w);
    json_key(&w, "b");
    json_write_bool(&w, true);
    json_end_object(&w);
    json_end_array(&w);
    json_end_object(&w);
    CHECK_EQ(w.depth, 0);
    CHECK_STR(((Str){(const char *)out.items, out.len}), S("{\n"
                                                           "    \"a\": 1,\n"
                                                           "    \"empty\": {},\n"
                                                           "    \"none\": [],\n"
                                                           "    \"list\": [\n"
                                                           "        \"x\",\n"
                                                           "        {\n"
                                                           "            \"b\": true\n"
                                                           "        }\n"
                                                           "    ]\n"
                                                           "}"));
    array_free(&out);
}

TEST(json_writer_pretty_scalar_alone) {
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 2);
    json_write_str(&w, S("only"));
    CHECK_STR(((Str){(const char *)out.items, out.len}), S("\"only\""));
    array_free(&out);
}

static Str write_num(Arena *a, f64 n) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_write_num(&w, n);
    Str s = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

static Str write_str(Arena *a, Str s) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_write_str(&w, s);
    Str r = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return r;
}

TEST(json_writer_numbers_and_strings) {
    Arena *a = arena_new(0);
    CHECK_STR(write_num(a, 0), S("0"));
    CHECK_STR(write_num(a, -0.0), S("-0"));
    CHECK_STR(write_num(a, 3), S("3"));
    CHECK_STR(write_num(a, -1200), S("-1200"));
    CHECK_STR(write_num(a, 0.1), S("0.1"));
    CHECK_STR(write_num(a, -2.5), S("-2.5"));
    CHECK_STR(write_num(a, 1e14), S("100000000000000"));
    CHECK_STR(write_num(a, 1e21), S("1e+21"));
    CHECK_STR(write_num(a, 1.0 / 3.0), S("0.3333333333333333"));
    CHECK_STR(write_num(a, (f64)NAN), S("null"));
    CHECK_STR(write_num(a, (f64)INFINITY), S("null"));
    CHECK_STR(write_num(a, -(f64)INFINITY), S("null"));
    // Whatever is printed reads back as the same double.
    static const f64 samples[] = {5e-324,
                                  2.2250738585072014e-308,
                                  1.7976931348623157e308,
                                  123456.789,
                                  1e15,
                                  1e15 + 2,
                                  9007199254740993.0,
                                  -1e-7,
                                  4.35,
                                  0.30000000000000004,
                                  1e22,
                                  6.02214076e23};
    for (usize i = 0; i < ARRAY_LEN(samples); i++) {
        JsonValue *v = json_parse(a, write_num(a, samples[i]), NULL);
        CHECK(v && v->type == JSON_NUMBER && v->number == samples[i]);
    }

    CHECK_STR(write_str(a, S("")), S("\"\""));
    CHECK_STR(write_str(a, (Str){0}), S("\"\""));
    CHECK_STR(write_str(a, S("plain")), S("\"plain\""));
    CHECK_STR(write_str(a, S("a\"b\\c/d")), S("\"a\\\"b\\\\c/d\""));
    CHECK_STR(write_str(a, S("\n\r\t\b\f\x01\x1f\x7f")),
              S("\"\\n\\r\\t\\u0008\\u000c\\u0001\\u001f\x7f\""));
    CHECK_STR(write_str(a, ((Str){"a\0b", 3})), S("\"a\\u0000b\""));
    CHECK_STR(write_str(a, S("\xC3\xA9 \xF0\x9F\x98\x80")), S("\"\xC3\xA9 \xF0\x9F\x98\x80\""));
    // Invalid bytes are replaced one by one, valid neighbours are kept.
    CHECK_STR(write_str(a, S("a\xFFz")), S("\"a\xEF\xBF\xBDz\""));
    CHECK_STR(write_str(a, S("\xC3")), S("\"\xEF\xBF\xBD\""));
    CHECK_STR(write_str(a, S("\xE2\x82\xC3\xA9")), S("\"\xEF\xBF\xBD\xEF\xBF\xBD\xC3\xA9\""));
    CHECK(utf8_valid(write_str(a, S("\xF0\x9F\x98\xED\xA0\x80\x80"))));
    arena_free(a);
}

static bool same(const JsonValue *x, const JsonValue *y) {
    if (x->type != y->type) return false;
    switch (x->type) {
    case JSON_NULL:
        return true;
    case JSON_BOOL:
        return x->boolean == y->boolean;
    case JSON_NUMBER:
        return x->number == y->number && signbit(x->number) == signbit(y->number);
    case JSON_STRING:
        return str_eq(x->string, y->string);
    case JSON_ARRAY:
        if (x->item_count != y->item_count) return false;
        for (u32 i = 0; i < x->item_count; i++) {
            if (!same(x->items[i], y->items[i])) return false;
        }
        return true;
    case JSON_OBJECT:
        if (x->member_count != y->member_count) return false;
        for (u32 i = 0; i < x->member_count; i++) {
            if (!str_eq(x->members[i].key, y->members[i].key)) return false;
            if (!same(x->members[i].value, y->members[i].value)) return false;
        }
        return true;
    }
    return false;
}

TEST(json_round_trip) {
    Arena *a = arena_new(0);
    static const char *docs[] = {
        "null",
        "[]",
        "{}",
        "[[[[]]], {\"\": {}}]",
        "{\"a\": [1, 2.5, -0, 1e100, 1e-100, 0.1, 123456789012345678],\n"
        " \"s\": \"q\\\"b\\\\ \\u0000 \\u001f \\uD83D\\uDE00 \\uD800 \xE4\xB8\x96\",\n"
        " \"k\\n\\t\": [true, false, null], \"dup\": 1, \"dup\": [2]}",
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"processId\":4242,"
        "\"rootUri\":\"file:///tmp/x\",\"capabilities\":{\"textDocument\":{\"hover\":"
        "{\"contentFormat\":[\"markdown\",\"plaintext\"]}}}}}",
    };
    for (usize i = 0; i < ARRAY_LEN(docs); i++) {
        JsonValue *first = parse(a, docs[i]);
        CHECK(first != NULL);
        if (!first) continue;
        Str text = written(a, first);
        Str error;
        JsonValue *second = json_parse(a, text, &error);
        if (!second) {
            test_fail(__FILE__, __LINE__, "doc %d: %.*s", (int)i, STR_ARG(error));
            continue;
        }
        CHECK(same(first, second));
        // Compact output is a fixed point.
        CHECK_STR(written(a, second), text);
    }
    CHECK_STR(rewrite(a, " { \"a\" : [ 1 , \"\\u00e9\" , { } ] , \"b\" : null } "),
              S("{\"a\":[1,\"\xC3\xA9\",{}],\"b\":null}"));
    // A NULL value writes null, so a failed lookup can be forwarded as is.
    CHECK_STR(written(a, NULL), S("null"));
    arena_free(a);
}
