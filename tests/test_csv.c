#include "test.h"

#include "base/csv.h"

// Each text is a slice of a longer buffer, so a reader that looks one byte past the end of what
// it was given finds a real character there, not a terminator.
static Str slice(const char *buffer, usize len) {
    return (Str){buffer, len};
}

// The records of `text`, fields joined by '|' and records by ';', and the reader's error.
static Str records(Arena *a, Str text, u32 max_fields, CsvError *error) {
    CsvReader r = csv_reader(text);
    CsvRecord rec = {0};
    Str out = S("");
    while (csv_next(&r, a, &rec, max_fields)) {
        for (usize i = 0; i < rec.fields.len; i++)
            out =
                str_fmt(a, "%.*s%s%.*s", STR_ARG(out), i ? "|" : "", STR_ARG(rec.fields.items[i]));
        out = str_fmt(a, "%.*s;", STR_ARG(out));
    }
    *error = r.error;
    csv_record_free(&rec);
    return out;
}

TEST(csv_delimiter_counts_the_first_line_outside_quotes) {
    CHECK_EQ(csv_delimiter(S("a;b;c,d")), ';');
    CHECK_EQ(csv_delimiter(S("a,b;c")), ',');
    CHECK_EQ(csv_delimiter(S("a,b\n;;;;")), ',');
    CHECK_EQ(csv_delimiter(S("\"a;b;c\",d")), ',');
    CHECK_EQ(csv_delimiter(S("a;b")), ';');
    // A tie is a comma, and the byte after the text does not count.
    CHECK_EQ(csv_delimiter(slice("a;b,c;", 5)), ',');
}

TEST(csv_reader_skips_a_byte_order_mark) {
    Arena *a = arena_new(0);
    CsvError e;
    CHECK_STR(records(a,
                      S("\xEF\xBB\xBF"
                        "a,b"),
                      100, &e),
              S("a|b;"));
    CHECK_STR(records(a, S("\xEF\xBB\xBF"), 100, &e), S(""));
    CHECK_STR(records(a, slice("\xEF\xBB\xBF", 2), 100, &e), S("\xEF\xBB;"));
    CHECK_STR(records(a, S("\xEF\xBBx"), 100, &e), S("\xEF\xBBx;"));
    arena_free(a);
}

TEST(csv_next_stops_at_the_end_of_the_text) {
    Arena *a = arena_new(0);
    CsvError e;
    CHECK_STR(records(a, slice("a,\"", 2), 100, &e), S("a|;"));
    CHECK_EQ(e, CSV_OK);
    CHECK_STR(records(a, slice("\"ab\"", 3), 100, &e), S(""));
    CHECK_EQ(e, CSV_UNCLOSED);
    CHECK_STR(records(a, slice("\"a\"\"", 3), 100, &e), S("a;"));
    CHECK_EQ(e, CSV_OK);
    CHECK_STR(records(a, slice("\"a\"x", 3), 100, &e), S("a;"));
    CHECK_EQ(e, CSV_OK);
    CHECK_STR(records(a, slice("a,", 1), 100, &e), S("a;"));
    CHECK_STR(records(a, slice("a\rX", 2), 100, &e), S("a;"));
    arena_free(a);
}

TEST(csv_next_line_breaks) {
    Arena *a = arena_new(0);
    CsvError e;
    // A carriage return alone inside a field is kept; before "\n" or at the end it ends it.
    CHECK_STR(records(a, S("a\rb,c\r\nd\r"), 100, &e), S("a\rb|c;d;"));
    // After a quoted field, a carriage return alone ends the record.
    CHECK_STR(records(a, S("\"a\"\rb"), 100, &e), S("a;b;"));
    arena_free(a);
}

TEST(csv_next_refuses_more_fields_than_allowed) {
    Arena *a = arena_new(0);
    CsvError e;
    CHECK_STR(records(a, S("a,b\nc,d\n"), 2, &e), S("a|b;c|d;"));
    CHECK_EQ(e, CSV_OK);
    CHECK_STR(records(a, S("a,b\nc,d,e\n"), 2, &e), S("a|b;"));
    CHECK_EQ(e, CSV_TOO_MANY);
    // A mistake ends the records: the reader says false from then on.
    CHECK_STR(records(a, S("x\n\"open"), 2, &e), S("x;"));
    CHECK_EQ(e, CSV_UNCLOSED);
    arena_free(a);
}
