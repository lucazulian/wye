// A Python value as a table: which expressions are evaluated, the code that asks, and the
// reader of the answer. That the code is Python that pandas, polars and NumPy accept is what
// `make jupyter` checks, against a real kernel.
#include "test.h"

#include "base/json.h"
#include "base/utf8.h"
#include "workspace/python_data.h"

#include <string.h>

TEST(python_data_only_names_are_evaluated) {
    const char *names[] = {"df", "_x", "self.frame", "a.b.c", "x1", "A_b.C9", "z", "Z", "a0", "a9"};
    const char *others[] = {"",    ".",    "a.",  ".a",       "a..b",
                            "1a",  "a.1",  "a b", "f()",      "a[0]",
                            "a;b", "a\nb", "a,b", "x)",       "__import__('os').system('x')",
                            "a-b", "a'",   "a\"", "\xc3\xa8", "a.b c",
                            "{",   "[",    "`",   "@",        "a/",
                            "a:"};
    for (u32 i = 0; i < ARRAY_LEN(names); i++) CHECK(python_data_is_name(str_from_cstr(names[i])));
    for (u32 i = 0; i < ARRAY_LEN(others); i++)
        CHECK(!python_data_is_name(str_from_cstr(others[i])));
    char longest[202];
    memset(longest, 'a', sizeof longest);
    CHECK(python_data_is_name((Str){longest, 200}));
    CHECK(!python_data_is_name((Str){longest, 201}));
}

TEST(python_data_code_asks_for_a_page) {
    Arena *a = arena_new(0);
    Str e = python_data_expression(a, S("frames.df"), 400, 2, true);
    CHECK(str_starts_with(e, S("(lambda ns: (exec('import json\\nMAXC = 200\\nMAXL = 200\\n")));
    CHECK(str_ends_with(e, S("({\"v\": (frames.df), \"offset\": 400, \"limit\": 200, \"sort\": 2, "
                             "\"desc\": True})")));
    // One expression on one line, whatever the helper holds.
    CHECK(str_find_char(e, '\n') == STR_NPOS);
    CHECK(str_find(e, S(PYDATA_MARK)) != STR_NPOS);
    // The helper's own quotes and backslashes are escaped for the string it is in.
    CHECK(str_find(e, S("s[:MAXL] + \"\\\\u2026\"")) != STR_NPOS);
    e = python_data_expression(a, S("x"), 0, -1, false);
    CHECK(str_ends_with(e, S("\"offset\": 0, \"limit\": 200, \"sort\": -1, \"desc\": False})")));
    e = python_data_expression(a, S("x"), 0, -7, false);
    CHECK(str_ends_with(e, S("\"sort\": -1, \"desc\": False})")));
    e = python_data_expression(a, S("x"), 0, 0, false);
    CHECK(str_ends_with(e, S("\"sort\": 0, \"desc\": False})")));
    CHECK_STR(python_data_expression(a, S("x; import os"), 0, -1, false), S(""));
    CHECK_STR(python_data_code(a, S("f()"), 0, -1, false), S(""));
    Str code = python_data_code(a, S("x"), 0, -1, false);
    CHECK(str_starts_with(code, S("try:\n    print((lambda ns:")));
    CHECK(str_find(code, S("except Exception as _wye_e:")) != STR_NPOS);
    CHECK(str_ends_with(code, S("    del _wye_e\n")));
    arena_free(a);
}

TEST(python_data_unquote_reads_what_a_debugger_shows) {
    Arena *a = arena_new(0);
    CHECK_STR(python_data_unquote(a, S("'{\"a\": \"it\\'s\"}'")), S("{\"a\": \"it's\"}"));
    CHECK_STR(python_data_unquote(a, S("  '{\"a\": \"x\\\\ny\"}' ")), S("{\"a\": \"x\\ny\"}"));
    CHECK_STR(python_data_unquote(a, S("\"a\\\"b\"")), S("a\"b"));
    CHECK_STR(python_data_unquote(a, S("'a\\nb\\tc\\rd'")), S("a\nb\tc\rd"));
    CHECK_STR(python_data_unquote(a, S("'\\\\u00e8 \\x41'")), S("\\u00e8 \\x41"));
    // Not in quotes, or not closed by the quote it opens with: as it is.
    CHECK_STR(python_data_unquote(a, S("{\"a\": 1}")), S("{\"a\": 1}"));
    CHECK_STR(python_data_unquote(a, S("'a\"")), S("'a\""));
    CHECK_STR(python_data_unquote(a, S("'")), S("'"));
    CHECK_STR(python_data_unquote(a, S("")), S(""));
    CHECK_STR(python_data_unquote(a, S("''")), S(""));
    // A backslash that ends the string is no escape.
    CHECK_STR(python_data_unquote(a, S("'a\\'")), S("a\\"));
    arena_free(a);
}

#define ANSWER(body) "{\"" PYDATA_MARK "\": 1, " body "}"

TEST(python_data_parse_reads_a_page) {
    Arena *a = arena_new(0);
    PyTable t;
    Str error;
    CHECK(python_data_parse(
        a,
        S("something the program printed\n" ANSWER(
            "\"kind\": \"DataFrame\", \"rows\": 1000, \"width\": 300, \"columns\": [{\"name\": "
            "\"index\", \"numeric\": true}, {\"name\": \"city\", \"numeric\": false}], \"data\": "
            "[[\"0\", \"Rome\"], [\"1\", null], [\"2\", \"a\\nb\\u00e8\"]]") "\n"),
        &t, &error));
    CHECK_STR(error, S(""));
    CHECK_STR(t.kind, S("DataFrame"));
    CHECK_EQ(t.total, 1000);
    CHECK_EQ(t.total_cols, 300);
    CHECK_EQ(t.col_count, 2);
    CHECK_EQ(t.row_count, 3);
    CHECK_STR(t.names[0], S("index"));
    CHECK_STR(t.names[1], S("city"));
    CHECK(t.numeric[0] && !t.numeric[1]);
    CHECK_STR(t.cells[0], S("0"));
    CHECK_STR(t.cells[1], S("Rome"));
    CHECK(!t.nulls[0] && !t.nulls[1] && !t.nulls[2] && t.nulls[3]);
    CHECK_STR(t.cells[3], S(""));
    CHECK_STR(t.cells[5], S("a b\xc3\xa8")); // a cell is one line

    // No rows and no columns is a table too; a width or a count that says less than is
    // there is put right.
    CHECK(
        python_data_parse(a, S(ANSWER("\"rows\": 0, \"columns\": [], \"data\": []")), &t, &error));
    CHECK_EQ(t.total, 0);
    CHECK_EQ(t.col_count, 0);
    CHECK_EQ(t.row_count, 0);
    CHECK_STR(t.kind, S(""));
    CHECK(python_data_parse(a,
                            S(ANSWER("\"rows\": 0, \"width\": 0, \"columns\": [{\"name\": 7}], "
                                     "\"data\": [[5]]")),
                            &t, &error));
    CHECK_EQ(t.total, 1);
    CHECK_EQ(t.total_cols, 1);
    CHECK_STR(t.names[0], S(""));
    CHECK(!t.numeric[0]);
    CHECK(t.nulls[0]); // only strings are cells

    // An error the code reports is the reason, on one line and not too long.
    CHECK(!python_data_parse(a, S(ANSWER("\"error\": \"NameError: name 'x'\\nis not defined\"")),
                             &t, &error));
    CHECK_STR(error, S("NameError: name 'x' is not defined"));
    CHECK_EQ(t.col_count, 0);
    CHECK(!python_data_parse(a, S(ANSWER("\"error\": 5")), &t, &error));
    CHECK_STR(error, S("it cannot be shown"));
    char *big = arena_push(a, 1000, 1);
    memset(big, 'e', 1000);
    CHECK(!python_data_parse(a, str_fmt(a, ANSWER("\"error\": \"%.*s\""), 1000, big), &t, &error));
    CHECK_EQ(error.len, 300);
    arena_free(a);
}

TEST(python_data_parse_keeps_cells_on_one_line_and_numbers_in_their_limits) {
    Arena *a = arena_new(0);
    PyTable t;
    Str error;
    // Blanks before the answer; control characters are spaces, wherever they are, and what is
    // next to them in the table of characters stays.
    CHECK(python_data_parse(
        a,
        S("  \n " ANSWER("\"kind\": \"k\\tk\", \"rows\": 1, \"columns\": [{\"name\": \"\\nn\"}, "
                         "{\"name\": \"m\"}], \"data\": [[\"\\u0001a\\u001fb c~\\u007f\\u0080\", "
                         "\"\\r\"]]")),
        &t, &error));
    CHECK_STR(t.kind, S("k k"));
    CHECK_STR(t.names[0], S(" n"));
    CHECK_STR(t.cells[0], S(" a b c~ \xc2\x80"));
    CHECK_STR(t.cells[1], S(" "));
    // Bytes that are not UTF-8 never reach a cell.
    Str bad = S(ANSWER("\"rows\": 1, \"columns\": [{\"name\": \"n\"}], \"data\": [[\"a\xff\"]]"));
    if (python_data_parse(a, bad, &t, &error)) CHECK(utf8_valid(t.cells[0]));

    // The kind is a short word: forty bytes, not forty-one.
    char kind[42];
    memset(kind, 'K', sizeof kind);
    CHECK(python_data_parse(
        a,
        str_fmt(a, ANSWER("\"kind\": \"%.*s\", \"rows\": 0, \"columns\": [], \"data\": []"), 40,
                kind),
        &t, &error));
    CHECK_EQ(t.kind.len, 40);
    CHECK(python_data_parse(
        a,
        str_fmt(a, ANSWER("\"kind\": \"%.*s\", \"rows\": 0, \"columns\": [], \"data\": []"), 41,
                kind),
        &t, &error));
    CHECK_EQ(t.kind.len, 0);
    // As many rows as 1e15, and no more; a width up to a billion, else the columns there are.
    CHECK(python_data_parse(a, S(ANSWER("\"rows\": 1e15, \"columns\": [], \"data\": []")), &t,
                            &error));
    CHECK_EQ(t.total, 1000000000000000ull);
    CHECK(!python_data_parse(a, S(ANSWER("\"rows\": 1.5e15, \"columns\": [], \"data\": []")), &t,
                             &error));
    CHECK(python_data_parse(
        a, S(ANSWER("\"rows\": 0, \"width\": 999999999, \"columns\": [], \"data\": []")), &t,
        &error));
    CHECK_EQ(t.total_cols, 999999999);
    CHECK(python_data_parse(
        a, S(ANSWER("\"rows\": 0, \"width\": 1e9, \"columns\": [], \"data\": []")), &t, &error));
    CHECK_EQ(t.total_cols, 0);
    // A name or a cell of exactly as many bytes as one may hold is whole.
    char *wide = arena_push(a, PYDATA_MAX_CELL * 4 + 4, 1);
    memset(wide, 'w', PYDATA_MAX_CELL * 4 + 4);
    CHECK(python_data_parse(a,
                            str_fmt(a,
                                    ANSWER("\"rows\": 1, \"columns\": [{\"name\": \"n\"}], "
                                           "\"data\": [[\"%.*s\"]]"),
                                    PYDATA_MAX_CELL * 4 + 3, wide),
                            &t, &error));
    CHECK_EQ(t.cells[0].len, PYDATA_MAX_CELL * 4 + 3);
    arena_free(a);
}

TEST(python_data_parse_refuses_what_is_not_an_answer) {
    Arena *a = arena_new(0);
    PyTable t;
    Str error;
    const char *bad[] = {
        "",
        "42",
        "[]",
        "{",
        // Without the mark: JSON the program printed itself.
        "{\"rows\": 0, \"columns\": [], \"data\": []}",
        // The answer starts a line.
        "x " ANSWER("\"rows\": 0, \"columns\": [], \"data\": []"),
        ANSWER("\"columns\": [], \"data\": []"),
        ANSWER("\"rows\": -1, \"columns\": [], \"data\": []"),
        ANSWER("\"rows\": 1e16, \"columns\": [], \"data\": []"),
        ANSWER("\"rows\": \"3\", \"columns\": [], \"data\": []"),
        ANSWER("\"rows\": 1, \"columns\": {}, \"data\": []"),
        ANSWER("\"rows\": 1, \"columns\": [], \"data\": {}"),
        ANSWER("\"rows\": 1, \"columns\": []"),
        ANSWER("\"rows\": 1, \"data\": []"),
        // Rows that are not rows, or not as wide as the columns.
        ANSWER("\"rows\": 1, \"columns\": [{\"name\": \"a\"}], \"data\": [\"x\"]"),
        ANSWER("\"rows\": 1, \"columns\": [{\"name\": \"a\"}], \"data\": [[\"x\", \"y\"]]"),
        ANSWER("\"rows\": 1, \"columns\": [{\"name\": \"a\"}], \"data\": [[]]"),
    };
    for (u32 i = 0; i < ARRAY_LEN(bad); i++) {
        memset(&t, 0xAA, sizeof t);
        CHECK(!python_data_parse(a, str_from_cstr(bad[i]), &t, &error));
        CHECK_STR(error, S("the answer is not a table"));
        CHECK(t.col_count == 0 && t.row_count == 0 && t.cells == NULL);
    }
    // As many columns and rows as a page holds, and one more.
    for (u32 extra = 0; extra < 2; extra++) {
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        json_begin_object(&w);
        json_key(&w, PYDATA_MARK);
        json_write_int(&w, 1);
        json_key(&w, "rows");
        json_write_int(&w, 1);
        json_key(&w, "columns");
        json_begin_array(&w);
        for (u32 i = 0; i < PYDATA_MAX_COLS + extra; i++) {
            json_begin_object(&w);
            json_key(&w, "name");
            json_write_str(&w, S("c"));
            json_end_object(&w);
        }
        json_end_array(&w);
        json_key(&w, "data");
        json_begin_array(&w);
        json_end_array(&w);
        json_end_object(&w);
        CHECK_EQ(python_data_parse(a, (Str){(char *)b.items, b.len}, &t, &error), extra == 0);
        array_clear(&b);
        w = json_writer(&b);
        json_begin_object(&w);
        json_key(&w, PYDATA_MARK);
        json_write_int(&w, 1);
        json_key(&w, "rows");
        json_write_int(&w, 1);
        json_key(&w, "columns");
        json_write_raw(&w, S("[{\"name\":\"a\"}]"));
        json_key(&w, "data");
        json_begin_array(&w);
        for (u32 i = 0; i < PYDATA_PAGE + extra; i++) json_write_raw(&w, S("[\"x\"]"));
        json_end_array(&w);
        json_end_object(&w);
        CHECK_EQ(python_data_parse(a, (Str){(char *)b.items, b.len}, &t, &error), extra == 0);
        if (!extra) CHECK_EQ(t.total, PYDATA_PAGE); // more rows than it said
        array_free(&b);
    }
    // A cell or a name longer than any the code sends is cut where a character ends.
    char *wide = arena_push(a, 2000, 1);
    for (u32 i = 0; i < 2000; i += 2) memcpy(wide + i, "\xc3\xa8", 2);
    CHECK(python_data_parse(a,
                            str_fmt(a,
                                    ANSWER("\"rows\": 1, \"columns\": [{\"name\": \"%.*s\"}], "
                                           "\"data\": [[\"%.*s\"]]"),
                                    2000, wide, 2000, wide),
                            &t, &error));
    CHECK_EQ(t.cells[0].len, 802);
    CHECK_EQ(t.names[0].len, 802);
    arena_free(a);
}

#include "fake_table.h"

// The scripted kernel and adapter do not run Python: they read the end of the request. What
// they read is what the module writes, and their page is an answer the module reads.
TEST(python_data_stand_ins_read_the_request) {
    Arena *a = arena_new(0);
    FakeTableAsk ask;
    CHECK(fake_table_ask(python_data_code(a, S("box.df"), 400, 2, true), &ask));
    CHECK_STR(ask.name, S("box.df"));
    CHECK_EQ(ask.offset, 400);
    CHECK_EQ(ask.limit, PYDATA_PAGE);
    CHECK_EQ(ask.sort, 2);
    CHECK(ask.desc);
    CHECK(fake_table_ask(python_data_expression(a, S("x"), 0, -1, false), &ask));
    CHECK_STR(ask.name, S("x"));
    CHECK_EQ(ask.offset, 0);
    CHECK_EQ(ask.sort, -1);
    CHECK(!ask.desc);
    CHECK(!fake_table_ask(S("print(1)"), &ask));
    CHECK(!fake_table_ask(S("{\"v\": (x)}"), &ask));

    PyTable t;
    Str error;
    CHECK(fake_table_ask(python_data_code(a, S("df"), 200, 2, true), &ask));
    CHECK(python_data_parse(a, fake_table_page(a, &ask, 450), &t, &error));
    CHECK_EQ(t.total, 450);
    CHECK_EQ(t.row_count, 200);
    CHECK_EQ(t.col_count, 3);
    // Descending by the last column: after 45 nines come the eights, in their own order.
    CHECK_STR(t.cells[0 * 3 + 2], S("5"));
    CHECK(fake_table_ask(python_data_code(a, S("df"), 0, 2, true), &ask));
    CHECK(python_data_parse(a, fake_table_page(a, &ask, 450), &t, &error));
    CHECK_STR(t.cells[0], S("7"));
    CHECK_STR(t.cells[2], S("9"));
    CHECK_STR(t.cells[3], S("17"));
    CHECK_STR(t.cells[45 * 3 + 2], S("8"));
    CHECK(!python_data_parse(a, fake_table_error(a, "NameError: no ", S("x")), &t, &error));
    CHECK_STR(error, S("NameError: no x"));
    arena_free(a);
}
