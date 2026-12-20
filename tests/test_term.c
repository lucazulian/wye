#include "test.h"

#include "base/array.h"
#include "term/sixel.h"
#include "term/term.h"

typedef struct Capture {
    ByteBuf written;
    char title[256];
    usize title_len;
    int titles;
    int bells;
} Capture;

static void on_write(void *user, const u8 *data, usize len) {
    Capture *c = user;
    array_append(&c->written, data, len);
}

static void on_title(void *user, Str title) {
    Capture *c = user;
    c->title_len = MIN(title.len, sizeof c->title);
    memcpy(c->title, title.ptr, c->title_len);
    c->titles++;
}

static void on_bell(void *user) {
    ((Capture *)user)->bells++;
}

static Term *make(u32 cols, u32 rows, u32 scrollback, Capture *c) {
    TermCallbacks cb = {0};
    if (c) {
        memset(c, 0, sizeof *c);
        cb = (TermCallbacks){c, on_write, on_title, on_bell};
    }
    return term_new(cols, rows, scrollback, cb);
}

static void feed(Term *t, const char *s) {
    term_feed(t, (const u8 *)s, strlen(s));
}

// Text of one row with trailing blanks removed. The result lives in one of a
// few rotating buffers so several calls fit in one CHECK.
static Str row_text(const Term *t, i32 row) {
    static ByteBuf bufs[4];
    static u32 next;
    ByteBuf *b = &bufs[next++ % ARRAY_LEN(bufs)];
    array_clear(b);
    if (!term_row(t, row)) return S("<null>");
    term_copy_text(t, row, 0, row, term_cols(t) - 1, b);
    return (Str){(const char *)b->items, b->len};
}

static Str written(const Capture *c) {
    return (Str){(const char *)c->written.items, c->written.len};
}

#define CHECK_CURSOR(t, col, row)                                                                  \
    do {                                                                                           \
        u32 cx_, cy_;                                                                              \
        term_cursor((t), &cx_, &cy_, NULL);                                                        \
        CHECK_EQ(cx_, (col));                                                                      \
        CHECK_EQ(cy_, (row));                                                                      \
    } while (0)

TEST(term_plain_text_and_newlines) {
    Term *t = make(10, 4, 0, NULL);
    CHECK_EQ(term_cols(t), 10);
    CHECK_EQ(term_rows(t), 4);
    u64 gen = term_generation(t);
    feed(t, "hello\r\nworld");
    CHECK(term_generation(t) > gen);
    CHECK_STR(row_text(t, 0), S("hello"));
    CHECK_STR(row_text(t, 1), S("world"));
    CHECK_CURSOR(t, 5, 1);
    // LF alone keeps the column.
    feed(t, "\nx");
    CHECK_STR(row_text(t, 2), S("     x"));
    CHECK(term_row(t, 4) == NULL);
    CHECK(term_row(t, -1) == NULL);
    const TermCell *row = term_row(t, 0);
    CHECK_EQ(row[0].cp, 'h');
    CHECK_EQ(row[5].cp, 0);
    term_free(t);
}

TEST(term_wrap_and_pending_wrap) {
    Term *t = make(5, 3, 0, NULL);
    feed(t, "abcde");
    // The cursor stays on the last column until another character arrives.
    CHECK_CURSOR(t, 4, 0);
    CHECK(!term_row_wrapped(t, 0));
    feed(t, "f");
    CHECK_CURSOR(t, 1, 1);
    CHECK(term_row_wrapped(t, 0));
    CHECK_STR(row_text(t, 0), S("abcde"));
    CHECK_STR(row_text(t, 1), S("f"));
    // CR cancels a pending wrap, so the newline does not skip a row.
    feed(t, "\x1b[2J\x1b[H12345\r\nz");
    CHECK_STR(row_text(t, 0), S("12345"));
    CHECK_STR(row_text(t, 1), S("z"));
    // So does a cursor movement: the next character overwrites in place.
    feed(t, "\x1b[2J\x1b[H12345\x1b[DX");
    CHECK_STR(row_text(t, 0), S("123X5"));
    // Without autowrap the last column is overwritten.
    feed(t, "\x1b[2J\x1b[H\x1b[?7labcdefg");
    CHECK_STR(row_text(t, 0), S("abcdg"));
    CHECK_STR(row_text(t, 1), S(""));
    feed(t, "\x1b[?7h");
    term_free(t);
}

TEST(term_cursor_movement) {
    Term *t = make(20, 10, 0, NULL);
    feed(t, "\x1b[5;10H");
    CHECK_CURSOR(t, 9, 4);
    feed(t, "\x1b[2A");
    CHECK_CURSOR(t, 9, 2);
    feed(t, "\x1b[B");
    CHECK_CURSOR(t, 9, 3);
    feed(t, "\x1b[3C");
    CHECK_CURSOR(t, 12, 3);
    feed(t, "\x1b[5D");
    CHECK_CURSOR(t, 7, 3);
    feed(t, "\x1b[2E");
    CHECK_CURSOR(t, 0, 5);
    feed(t, "\x1b[4C\x1b[F");
    CHECK_CURSOR(t, 0, 4);
    feed(t, "\x1b[7G");
    CHECK_CURSOR(t, 6, 4);
    feed(t, "\x1b[2d");
    CHECK_CURSOR(t, 6, 1);
    feed(t, "\x1b[3;4f");
    CHECK_CURSOR(t, 3, 2);
    // Everything clamps to the screen.
    feed(t, "\x1b[999;999H");
    CHECK_CURSOR(t, 19, 9);
    feed(t, "\x1b[999A\x1b[999D");
    CHECK_CURSOR(t, 0, 0);
    feed(t, "\x1b[H\x1b[99999999999999999999B");
    CHECK_CURSOR(t, 0, 9);
    feed(t, "\x1b[H");
    CHECK_CURSOR(t, 0, 0);
    // Backspace stops at the margin.
    feed(t, "ab\b\b\b");
    CHECK_CURSOR(t, 0, 0);
    // Save and restore, both spellings.
    feed(t, "\x1b[4;5H\x1b"
            "7\x1b[H\x1b"
            "8");
    CHECK_CURSOR(t, 4, 3);
    feed(t, "\x1b[2;3H\x1b[s\x1b[H\x1b[u");
    CHECK_CURSOR(t, 2, 1);
    term_free(t);
}

TEST(term_index_and_reverse_index) {
    Term *t = make(5, 3, 0, NULL);
    feed(t, "a\r\nb\r\nc");
    feed(t, "\x1b"
            "D");
    CHECK_STR(row_text(t, 0), S("b"));
    CHECK_STR(row_text(t, 1), S("c"));
    CHECK_STR(row_text(t, 2), S(""));
    feed(t, "\x1b[H\x1bM");
    CHECK_STR(row_text(t, 0), S(""));
    CHECK_STR(row_text(t, 1), S("b"));
    CHECK_STR(row_text(t, 2), S("c"));
    feed(t, "\x1b[2;3H\x1b"
            "E");
    CHECK_CURSOR(t, 0, 2);
    term_free(t);
}

TEST(term_erase) {
    Term *t = make(6, 3, 0, NULL);
    const char *fill = "\x1b[H"
                       "aaaaaa\r\nbbbbbb\r\ncccccc";
    feed(t, fill);
    feed(t, "\x1b[2;3H\x1b[K");
    CHECK_STR(row_text(t, 1), S("bb"));
    feed(t, fill);
    feed(t, "\x1b[2;3H\x1b[1K");
    CHECK_STR(row_text(t, 1), S("   bbb"));
    feed(t, "\x1b[2K");
    CHECK_STR(row_text(t, 1), S(""));
    feed(t, fill);
    feed(t, "\x1b[2;3H\x1b[J");
    CHECK_STR(row_text(t, 0), S("aaaaaa"));
    CHECK_STR(row_text(t, 1), S("bb"));
    CHECK_STR(row_text(t, 2), S(""));
    feed(t, fill);
    feed(t, "\x1b[2;3H\x1b[1J");
    CHECK_STR(row_text(t, 0), S(""));
    CHECK_STR(row_text(t, 1), S("   bbb"));
    CHECK_STR(row_text(t, 2), S("cccccc"));
    feed(t, fill);
    feed(t, "\x1b[2;3H\x1b[2J");
    CHECK_STR(row_text(t, 0), S(""));
    CHECK_STR(row_text(t, 2), S(""));
    CHECK_CURSOR(t, 2, 1);
    feed(t, fill);
    feed(t, "\x1b[2;2H\x1b[3X");
    CHECK_STR(row_text(t, 1), S("b   bb"));
    // Erased cells take the current background colour.
    feed(t, "\x1b[44m\x1b[1;1H\x1b[K\x1b[m");
    const TermCell *row = term_row(t, 0);
    CHECK_EQ(row[3].cp, 0);
    CHECK_EQ(row[3].bg.kind, 1);
    CHECK_EQ(row[3].bg.r, 4);
    term_free(t);
}

TEST(term_insert_delete_chars) {
    Term *t = make(8, 2, 0, NULL);
    feed(t, "abcdefgh\x1b[1;3H\x1b[2@");
    CHECK_STR(row_text(t, 0), S("ab  cdef"));
    feed(t, "\x1b[3P");
    CHECK_STR(row_text(t, 0), S("abdef"));
    feed(t, "\x1b[999P");
    CHECK_STR(row_text(t, 0), S("ab"));
    feed(t, "\x1b[999@");
    CHECK_STR(row_text(t, 0), S("ab"));
    // Insert mode shifts the rest of the line.
    feed(t, "\x1b[2K\rabcd\x1b[1;2H\x1b[4hXY\x1b[4lZ");
    CHECK_STR(row_text(t, 0), S("aXYZcd"));
    term_free(t);
}

TEST(term_insert_delete_lines) {
    Term *t = make(4, 5, 10, NULL);
    feed(t, "1\r\n2\r\n3\r\n4\r\n5");
    feed(t, "\x1b[2;1H\x1b[2L");
    CHECK_STR(row_text(t, 0), S("1"));
    CHECK_STR(row_text(t, 1), S(""));
    CHECK_STR(row_text(t, 2), S(""));
    CHECK_STR(row_text(t, 3), S("2"));
    CHECK_STR(row_text(t, 4), S("3"));
    feed(t, "\x1b[1;1H\x1b[3M");
    CHECK_STR(row_text(t, 0), S("2"));
    CHECK_STR(row_text(t, 1), S("3"));
    CHECK_STR(row_text(t, 2), S(""));
    // Deleted lines are gone, not history.
    CHECK_EQ(term_scrollback_count(t), 0);
    feed(t, "\x1b[99999L");
    CHECK_STR(row_text(t, 0), S(""));
    CHECK_STR(row_text(t, 4), S(""));
    term_free(t);
}

TEST(term_scroll_region) {
    Term *t = make(4, 5, 10, NULL);
    feed(t, "1\r\n2\r\n3\r\n4\r\n5");
    feed(t, "\x1b[2;4r");
    CHECK_CURSOR(t, 0, 0);
    feed(t, "\x1b[4;1H\n");
    CHECK_STR(row_text(t, 0), S("1"));
    CHECK_STR(row_text(t, 1), S("3"));
    CHECK_STR(row_text(t, 2), S("4"));
    CHECK_STR(row_text(t, 3), S(""));
    CHECK_STR(row_text(t, 4), S("5"));
    // A partial region never feeds the scrollback.
    CHECK_EQ(term_scrollback_count(t), 0);
    feed(t, "\x1b[2;1H\x1bM");
    CHECK_STR(row_text(t, 1), S(""));
    CHECK_STR(row_text(t, 2), S("3"));
    CHECK_STR(row_text(t, 3), S("4"));
    feed(t, "\x1b[S");
    CHECK_STR(row_text(t, 1), S("3"));
    CHECK_STR(row_text(t, 3), S(""));
    feed(t, "\x1b[2T");
    CHECK_STR(row_text(t, 1), S(""));
    CHECK_STR(row_text(t, 3), S("3"));
    CHECK_STR(row_text(t, 0), S("1"));
    CHECK_STR(row_text(t, 4), S("5"));
    // Cursor movement stops at the margins from inside the region.
    feed(t, "\x1b[3;1H\x1b[99B");
    CHECK_CURSOR(t, 0, 3);
    feed(t, "\x1b[99A");
    CHECK_CURSOR(t, 0, 1);
    // Origin mode addresses rows relative to the region.
    feed(t, "\x1b[?6h");
    CHECK_CURSOR(t, 0, 1);
    feed(t, "\x1b[2;2H");
    CHECK_CURSOR(t, 1, 2);
    feed(t, "\x1b[99;1H");
    CHECK_CURSOR(t, 0, 3);
    feed(t, "\x1b[?6l\x1b[r\x1b[5;1H\n");
    CHECK_EQ(term_scrollback_count(t), 1);
    CHECK_STR(row_text(t, -1), S("1"));
    // An invalid region is ignored.
    feed(t, "\x1b[4;2r\x1b[5;1H\n");
    CHECK_EQ(term_scrollback_count(t), 2);
    term_free(t);
}

TEST(term_scrollback) {
    Term *t = make(6, 3, 4, NULL);
    for (int i = 1; i <= 9; i++) {
        char line[16];
        snprintf(line, sizeof line, "%sline%d", i > 1 ? "\r\n" : "", i);
        feed(t, line);
    }
    // 9 lines through 3 rows: 6 scrolled off, the ring keeps the last 4.
    CHECK_EQ(term_scrollback_count(t), 4);
    CHECK_STR(row_text(t, 0), S("line7"));
    CHECK_STR(row_text(t, 2), S("line9"));
    CHECK_STR(row_text(t, -1), S("line6"));
    CHECK_STR(row_text(t, -4), S("line3"));
    CHECK(term_row(t, -5) == NULL);
    // ED 3 clears the history only.
    feed(t, "\x1b[3J");
    CHECK_EQ(term_scrollback_count(t), 0);
    CHECK(term_row(t, -1) == NULL);
    CHECK_STR(row_text(t, 0), S("line7"));
    term_free(t);

    t = make(6, 2, 0, NULL);
    feed(t, "a\r\nb\r\nc\r\nd");
    CHECK_EQ(term_scrollback_count(t), 0);
    CHECK_STR(row_text(t, 0), S("c"));
    term_free(t);
}

TEST(term_sgr) {
    Term *t = make(20, 2, 0, NULL);
    feed(t, "\x1b[1;3;4;7;2;9mA\x1b[22;23mB\x1b[24;27;29mC\x1b[1m\x1b[mD");
    const TermCell *r = term_row(t, 0);
    CHECK_EQ(r[0].attrs,
             TERM_BOLD | TERM_ITALIC | TERM_UNDERLINE | TERM_INVERSE | TERM_DIM | TERM_STRIKE);
    CHECK_EQ(r[1].attrs, TERM_UNDERLINE | TERM_INVERSE | TERM_STRIKE);
    CHECK_EQ(r[2].attrs, 0);
    CHECK_EQ(r[3].attrs, 0);
    CHECK_EQ(r[0].fg.kind, 0);

    feed(t, "\r\x1b[31;42mA\x1b[91;102mB\x1b[39mC\x1b[49mD");
    r = term_row(t, 0);
    CHECK(r[0].fg.kind == 1 && r[0].fg.r == 1 && r[0].bg.kind == 1 && r[0].bg.r == 2);
    CHECK(r[1].fg.r == 9 && r[1].bg.r == 10);
    CHECK(r[2].fg.kind == 0 && r[2].bg.kind == 1);
    CHECK(r[3].fg.kind == 0 && r[3].bg.kind == 0);

    // 256 colours and RGB, semicolon and colon forms, followed by more attributes.
    feed(t, "\r\x1b[0;38;5;200;48;2;1;2;3;1mA\x1b[0;38:5:17mB\x1b[38:2:10:20:30mC"
            "\x1b[48:2::40:50:60;4mD\x1b[0;4:3mE\x1b[4:0mF");
    r = term_row(t, 0);
    CHECK(r[0].fg.kind == 1 && r[0].fg.r == 200);
    CHECK(r[0].bg.kind == 2 && r[0].bg.r == 1 && r[0].bg.g == 2 && r[0].bg.b == 3);
    CHECK_EQ(r[0].attrs, TERM_BOLD);
    CHECK(r[1].fg.kind == 1 && r[1].fg.r == 17 && r[1].bg.kind == 0 && r[1].attrs == 0);
    CHECK(r[2].fg.kind == 2 && r[2].fg.r == 10 && r[2].fg.g == 20 && r[2].fg.b == 30);
    CHECK(r[3].bg.kind == 2 && r[3].bg.r == 40 && r[3].bg.g == 50 && r[3].bg.b == 60);
    CHECK_EQ(r[3].attrs, TERM_UNDERLINE);
    CHECK_EQ(r[4].attrs, TERM_UNDERLINE);
    CHECK_EQ(r[5].attrs, 0);

    // A truncated colour must not turn its arguments into attributes.
    feed(t, "\r\x1b[0m\x1b[38;5mA\x1b[38;2;1;4mB");
    r = term_row(t, 0);
    CHECK(r[0].fg.kind == 0 && r[0].attrs == 0);
    CHECK(r[1].fg.kind == 0 && r[1].attrs == 0);
    // Private-marker lookalikes are not SGR.
    feed(t, "\r\x1b[>4;1mA");
    CHECK_EQ(term_row(t, 0)[0].attrs, 0);
    term_free(t);
}

TEST(term_alt_screen) {
    Term *t = make(8, 3, 5, NULL);
    feed(t, "one\r\ntwo\r\nthree\r\nfour");
    CHECK_EQ(term_scrollback_count(t), 1);
    feed(t, "\x1b[31m\x1b[?1049h");
    CHECK(term_alt_screen(t));
    CHECK_EQ(term_scrollback_count(t), 0);
    CHECK(term_row(t, -1) == NULL);
    CHECK_STR(row_text(t, 0), S(""));
    feed(t, "\x1b[m\x1b[Halt\r\n1\r\n2\r\n3\r\n4");
    CHECK_STR(row_text(t, 2), S("4"));
    feed(t, "\x1b[?1049l");
    CHECK(!term_alt_screen(t));
    // Nothing the alternate screen scrolled reached the history.
    CHECK_EQ(term_scrollback_count(t), 1);
    CHECK_STR(row_text(t, -1), S("one"));
    CHECK_STR(row_text(t, 0), S("two"));
    CHECK_STR(row_text(t, 2), S("four"));
    CHECK_CURSOR(t, 4, 2);
    // The pen came back with the cursor.
    feed(t, "!");
    CHECK_EQ(term_row(t, 2)[4].fg.r, 1);
    // The alternate screen is cleared on every entry.
    feed(t, "\x1b[?1049h");
    CHECK_STR(row_text(t, 0), S(""));
    feed(t, "\x1b[?1049l\x1b[?47hx\x1b[?47l");
    CHECK(!term_alt_screen(t));
    CHECK_STR(row_text(t, 0), S("two"));
    term_free(t);
}

TEST(term_modes) {
    Term *t = make(8, 3, 0, NULL);
    bool visible = false;
    term_cursor(t, NULL, NULL, &visible);
    CHECK(visible);
    CHECK(!term_app_cursor_keys(t) && !term_bracketed_paste(t) && !term_mouse_sgr(t));
    CHECK_EQ(term_mouse_mode(t), 0);
    feed(t, "\x1b[?1;25;2004;1002;1006h");
    CHECK(term_app_cursor_keys(t) && term_bracketed_paste(t) && term_mouse_sgr(t));
    CHECK_EQ(term_mouse_mode(t), 1002);
    feed(t, "\x1b[?25l");
    term_cursor(t, NULL, NULL, &visible);
    CHECK(!visible);
    feed(t, "\x1b[?1000l");
    CHECK_EQ(term_mouse_mode(t), 1002);
    feed(t, "\x1b[?1003h");
    CHECK_EQ(term_mouse_mode(t), 1003);
    CHECK_EQ(term_paste_asks(t), 1);
    feed(t, "\x1b[?1003;1;2004;1006l");
    CHECK(!term_app_cursor_keys(t) && !term_bracketed_paste(t) && !term_mouse_sgr(t));
    CHECK_EQ(term_mouse_mode(t), 0);
    // Turning it off is not asking, and asking twice counts twice: a prompt each time.
    CHECK_EQ(term_paste_asks(t), 1);
    feed(t, "\x1b[?2004h\x1b[?2004h");
    CHECK_EQ(term_paste_asks(t), 3);
    feed(t, "\x1b[?2004l");
    feed(t, "\x1b[5 q");
    CHECK_EQ(term_cursor_shape(t), 5);
    // RIS puts everything back.
    feed(t, "abc\x1b[?1h\x1b[?1049h\x1b"
            "c");
    CHECK(!term_alt_screen(t) && !term_app_cursor_keys(t));
    CHECK_EQ(term_cursor_shape(t), 0);
    CHECK_STR(row_text(t, 0), S(""));
    CHECK_CURSOR(t, 0, 0);
    term_free(t);
}

TEST(term_wide_chars) {
    Term *t = make(6, 3, 0, NULL);
    feed(t, "a\xe4\xb8\xad"
            "b"); // a 中 b
    const TermCell *r = term_row(t, 0);
    CHECK_EQ(r[1].cp, 0x4E2D);
    CHECK(r[1].attrs & TERM_WIDE);
    CHECK(r[2].attrs & TERM_WIDE_TAIL);
    CHECK_EQ(r[2].cp, 0);
    CHECK_EQ(r[3].cp, 'b');
    CHECK_CURSOR(t, 4, 0);
    CHECK_STR(row_text(t, 0), S("a\xe4\xb8\xad"
                                "b"));
    // Overwriting half of a wide character removes all of it.
    feed(t, "\x1b[1;3Hx");
    r = term_row(t, 0);
    CHECK_EQ(r[1].cp, 0);
    CHECK_EQ(r[1].attrs & (TERM_WIDE | TERM_WIDE_TAIL), 0);
    CHECK_EQ(r[2].cp, 'x');
    CHECK_STR(row_text(t, 0), S("a xb"));
    // A wide character that does not fit wraps whole.
    feed(t, "\x1b[2J\x1b[Habcde\xf0\x9f\x98\x80"); // U+1F600
    CHECK_STR(row_text(t, 0), S("abcde"));
    CHECK(term_row_wrapped(t, 0));
    r = term_row(t, 1);
    CHECK_EQ(r[0].cp, 0x1F600);
    CHECK(r[0].attrs & TERM_WIDE);
    CHECK_CURSOR(t, 2, 1);
    // Filling the last two columns leaves a pending wrap.
    feed(t, "\x1b[2J\x1b[Habcd\xe4\xb8\xad");
    CHECK_CURSOR(t, 5, 0);
    feed(t, "z");
    CHECK_CURSOR(t, 1, 1);
    // Erasing half erases the pair.
    feed(t, "\x1b[2J\x1b[H\xe4\xb8\xad\xe4\xb8\xad\x1b[1;2H\x1b[K");
    r = term_row(t, 0);
    CHECK_EQ(r[0].cp, 0);
    CHECK_EQ(r[0].attrs, 0);
    term_free(t);
}

TEST(term_combining_chars) {
    Term *t = make(4, 2, 0, NULL);
    feed(t, "e\xcc\x81\xcc\x82\xcc\x83x"); // e + acute + circumflex + tilde
    const TermCell *r = term_row(t, 0);
    CHECK_EQ(r[0].cp, 'e');
    CHECK_EQ(r[0].combining[0], 0x301);
    CHECK_EQ(r[0].combining[1], 0x302); // the third mark is dropped
    CHECK_EQ(r[1].cp, 'x');
    CHECK_STR(row_text(t, 0), S("e\xcc\x81\xcc\x82x"));
    // A mark after the last column attaches to it despite the pending wrap.
    feed(t, "yz\xcc\x81");
    r = term_row(t, 0);
    CHECK_EQ(r[3].combining[0], 0x301);
    CHECK_CURSOR(t, 3, 0);
    // A mark after a wide character lands on its first cell.
    feed(t, "\r\n\xe4\xb8\xad\xcc\x81");
    r = term_row(t, 1);
    CHECK_EQ(r[0].combining[0], 0x301);
    CHECK_EQ(r[1].combining[0], 0);
    // A mark with nothing before it is dropped.
    feed(t, "\x1b[2J\x1b[H\xcc\x81");
    CHECK_EQ(term_row(t, 0)[0].cp, 0);
    term_free(t);
}

TEST(term_split_input) {
    // Every way of cutting the stream in two gives the same screen.
    const char *input =
        "ab\x1b[1;31mc\xe4\xb8\xad\x1b[2;3H\xc3\xa9\x1b]2;title\x1b\\z\x1b[38;2;1;2;3mq";
    usize len = strlen(input);
    Capture ref_cap;
    Term *ref = make(10, 3, 0, &ref_cap);
    feed(ref, input);
    CHECK_STR(row_text(ref, 0), S("abc\xe4\xb8\xad"));
    CHECK_STR(row_text(ref, 1), S("  \xc3\xa9zq"));
    for (usize cut = 0; cut <= len; cut++) {
        Capture cap;
        Term *t = make(10, 3, 0, &cap);
        term_feed(t, (const u8 *)input, cut);
        term_feed(t, (const u8 *)input + cut, len - cut);
        for (i32 row = 0; row < 3; row++)
            CHECK(memcmp(term_row(t, row), term_row(ref, row), 10 * sizeof(TermCell)) == 0);
        CHECK_EQ(cap.titles, 1);
        CHECK_STR(((Str){cap.title, cap.title_len}), S("title"));
        term_free(t);
    }
    // One byte at a time too.
    Capture cap;
    Term *t = make(10, 3, 0, &cap);
    for (usize i = 0; i < len; i++) term_feed(t, (const u8 *)input + i, 1);
    for (i32 row = 0; row < 3; row++)
        CHECK(memcmp(term_row(t, row), term_row(ref, row), 10 * sizeof(TermCell)) == 0);
    term_free(t);
    term_free(ref);
}

TEST(term_invalid_utf8) {
    Term *t = make(12, 2, 0, NULL);
    // Lone continuation, overlong, surrogate, truncated sequence, too large.
    feed(t, "a\x80"
            "b\xc0\xaf"
            "c\xed\xa0\x80"
            "d\xe4\xb8"
            "e\xf5"
            "f");
    const TermCell *r = term_row(t, 0);
    CHECK_EQ(r[0].cp, 'a');
    CHECK_EQ(r[1].cp, 0xFFFD);
    CHECK_EQ(r[2].cp, 'b');
    CHECK_EQ(r[3].cp, 0xFFFD);
    CHECK_EQ(r[4].cp, 0xFFFD);
    CHECK_EQ(r[5].cp, 'c');
    for (u32 x = 0; x < 12; x++)
        CHECK(r[x].cp <= 0x10FFFF && (r[x].cp < 0xD800 || r[x].cp > 0xDFFF));
    // A sequence interrupted by an escape is replaced and the escape still works.
    feed(t, "\x1b[2J\x1b[H\xe4\xb8\x1b[31mx");
    r = term_row(t, 0);
    CHECK_EQ(r[0].cp, 0xFFFD);
    CHECK_EQ(r[1].cp, 'x');
    CHECK_EQ(r[1].fg.r, 1);
    term_free(t);
}

TEST(term_replies) {
    Capture cap;
    Term *t = make(20, 10, 0, &cap);
    feed(t, "\x1b[3;7H\x1b[6n");
    CHECK_STR(written(&cap), S("\x1b[3;7R"));
    array_clear(&cap.written);
    feed(t, "\x1b[5n");
    CHECK_STR(written(&cap), S("\x1b[0n"));
    array_clear(&cap.written);
    feed(t, "\x1b[c");
    CHECK(str_starts_with(written(&cap), S("\x1b[?")) && str_ends_with(written(&cap), S("c")));
    array_clear(&cap.written);
    feed(t, "\x1b[>c");
    CHECK(str_starts_with(written(&cap), S("\x1b[>")) && str_ends_with(written(&cap), S("c")));
    array_clear(&cap.written);
    // The report is relative to the region in origin mode.
    feed(t, "\x1b[3;8r\x1b[?6h\x1b[2;2H\x1b[6n");
    CHECK_STR(written(&cap), S("\x1b[2;2R"));
    array_free(&cap.written);
    feed(t, "\a\a");
    CHECK_EQ(cap.bells, 2);
    term_free(t);

    // No callbacks: nothing to call, nothing to crash.
    t = make(5, 2, 0, NULL);
    feed(t, "\x1b[6n\x1b[c\a\x1b]0;x\a");
    term_free(t);
}

TEST(term_title_and_strings) {
    Capture cap;
    Term *t = make(20, 2, 0, &cap);
    feed(t, "\x1b]0;hello world\a");
    CHECK_STR(((Str){cap.title, cap.title_len}), S("hello world"));
    feed(t, "\x1b]2;caf\xc3\xa9;x\x1b\\");
    CHECK_STR(((Str){cap.title, cap.title_len}), S("caf\xc3\xa9;x"));
    CHECK_EQ(cap.titles, 2);
    // Other strings are swallowed whole, with either terminator.
    feed(t, "a\x1b]52;c;Zm9v\a"
            "b\x1bP1$r0m\x1b\\c\x1b_payload\x1b\\d\x1b^pm\x1b\\e\x1b]8;;http://x\x1b\\f");
    CHECK_EQ(cap.titles, 2);
    CHECK_STR(row_text(t, 0), S("abcdef"));
    // An oversized title is truncated, not buffered without bound.
    feed(t, "\x1b]2;");
    for (int i = 0; i < 20000; i++) feed(t, "x");
    feed(t, "\a!");
    CHECK_EQ(cap.titles, 3);
    CHECK(cap.title_len > 0 && cap.title_len <= sizeof cap.title);
    CHECK_STR(row_text(t, 0), S("abcdef!"));
    // CAN aborts a string; invalid UTF-8 in a title is replaced.
    feed(t, "\x1b]2;lost\x18\x1b]2;a\xff"
            "b\a");
    CHECK_EQ(cap.titles, 4);
    CHECK_STR(((Str){cap.title, cap.title_len}), S("a\xef\xbf\xbd"
                                                   "b"));
    term_free(t);
}

TEST(term_tabs) {
    Term *t = make(30, 2, 0, NULL);
    feed(t, "\tx");
    CHECK_CURSOR(t, 9, 0);
    feed(t, "\t\t");
    CHECK_CURSOR(t, 24, 0);
    // The last column is the final stop.
    feed(t, "\t\t\t");
    CHECK_CURSOR(t, 29, 0);
    // Set a stop at column 4, clear the one at 8.
    feed(t, "\r\x1b[5G\x1bH\x1b[9G\x1b[g\r\ta\tb");
    CHECK_STR(row_text(t, 0), S("    a   x       b"));
    // Back tab from just past a stop lands on that stop, then on the one before.
    feed(t, "\x1b[Z");
    CHECK_CURSOR(t, 16, 0);
    feed(t, "\x1b[Z");
    CHECK_CURSOR(t, 4, 0);
    feed(t, "\x1b[2I");
    CHECK_CURSOR(t, 24, 0);
    feed(t, "\x1b[99Z");
    CHECK_CURSOR(t, 0, 0);
    feed(t, "\x1b[99I");
    CHECK_CURSOR(t, 29, 0);
    // No stops at all: a tab runs to the margin.
    feed(t, "\x1b[3g\r\t");
    CHECK_CURSOR(t, 29, 0);
    term_free(t);
}

TEST(term_resize) {
    Term *t = make(6, 4, 10, NULL);
    feed(t, "aaaaaa\r\nbbb\r\nccc\r\nddd");
    u64 gen = term_generation(t);
    // Narrower and shorter: the long line wraps, rows above the cursor move into history.
    term_resize(t, 4, 2);
    CHECK(term_generation(t) > gen);
    CHECK_EQ(term_cols(t), 4);
    CHECK_EQ(term_rows(t), 2);
    CHECK_STR(row_text(t, 0), S("ccc"));
    CHECK_STR(row_text(t, 1), S("ddd"));
    CHECK_EQ(term_scrollback_count(t), 3);
    CHECK_STR(row_text(t, -1), S("bbb"));
    CHECK_STR(row_text(t, -2), S("aa"));
    CHECK_STR(row_text(t, -3), S("aaaa"));
    CHECK(term_row_wrapped(t, -3));
    CHECK_CURSOR(t, 3, 1);
    // Bigger again: history comes back, and the line is whole.
    term_resize(t, 8, 5);
    CHECK_EQ(term_scrollback_count(t), 0);
    CHECK_STR(row_text(t, 0), S("aaaaaa"));
    CHECK(!term_row_wrapped(t, 0));
    CHECK_STR(row_text(t, 1), S("bbb"));
    CHECK_STR(row_text(t, 3), S("ddd"));
    CHECK_STR(row_text(t, 4), S(""));
    CHECK_CURSOR(t, 3, 3);
    feed(t, "\x1b[1;8HZ");
    CHECK_EQ(term_row(t, 0)[7].cp, 'Z');
    // New columns get default tab stops.
    term_resize(t, 20, 5);
    feed(t, "\x1b[5;1H\t\tq");
    CHECK_CURSOR(t, 17, 4);
    // A wide character the new edge would cut in half goes to the next row.
    feed(t, "\x1b[2J\x1b[1;3H\xe4\xb8\xad");
    term_resize(t, 3, 5);
    CHECK_EQ(term_row(t, 0)[2].cp, 0);
    CHECK_EQ(term_row(t, 0)[2].attrs, 0);
    CHECK(term_row_wrapped(t, 0));
    CHECK_EQ(term_row(t, 1)[0].cp, 0x4E2D);
    CHECK(term_row(t, 1)[1].attrs & TERM_WIDE_TAIL);
    // The scroll region is reset and the terminal keeps working at 1x1.
    feed(t, "\x1b[2;3r");
    term_resize(t, 1, 1);
    feed(t, "abc\r\n\xe4\xb8\xad\x1b[5;5H\x1b[2J\x1b[L\x1b[Mx");
    CHECK_CURSOR(t, 0, 0);
    CHECK_STR(row_text(t, 0), S("x"));
    term_resize(t, 0, 0);
    CHECK_EQ(term_cols(t), 1);
    term_free(t);

    // Resizing while on the alternate screen keeps the main screen's rows.
    t = make(4, 3, 10, NULL);
    feed(t, "1\r\n2\r\n3\x1b[?1049h");
    term_resize(t, 4, 2);
    feed(t, "\x1b[?1049l");
    CHECK_STR(row_text(t, 0), S("2"));
    CHECK_STR(row_text(t, 1), S("3"));
    CHECK_STR(row_text(t, -1), S("1"));
    CHECK_CURSOR(t, 1, 1);
    term_free(t);
}

// Text of everything the terminal holds, history included, without the blank rows at the end.
static Str all_text(const Term *t) {
    static ByteBuf b;
    array_clear(&b);
    term_copy_text(t, -(i32)term_scrollback_count(t), 0, (i32)term_rows(t) - 1, term_cols(t) - 1,
                   &b);
    while (b.len && b.items[b.len - 1] == '\n') b.len--;
    return (Str){(const char *)b.items, b.len};
}

TEST(term_reflow) {
    Term *t = make(10, 6, 100, NULL);
    feed(t, "0123456789abcde\r\nxy");
    CHECK(term_row_wrapped(t, 0));
    // Wider: the rows autowrap joined become one.
    term_resize(t, 20, 6);
    CHECK_STR(row_text(t, 0), S("0123456789abcde"));
    CHECK(!term_row_wrapped(t, 0));
    CHECK_STR(row_text(t, 1), S("xy"));
    CHECK_CURSOR(t, 2, 1);
    // Narrower: cut again at the new width; the real line break stays.
    term_resize(t, 5, 6);
    CHECK_STR(row_text(t, 0), S("01234"));
    CHECK_STR(row_text(t, 1), S("56789"));
    CHECK_STR(row_text(t, 2), S("abcde"));
    CHECK_STR(row_text(t, 3), S("xy"));
    CHECK(term_row_wrapped(t, 0) && term_row_wrapped(t, 1) && !term_row_wrapped(t, 2));
    CHECK_CURSOR(t, 2, 3);
    CHECK_STR(all_text(t), S("0123456789abcde\nxy"));
    // Typing goes on where the cursor stayed.
    feed(t, "z");
    CHECK_STR(row_text(t, 3), S("xyz"));
    term_resize(t, 10, 6);
    CHECK_STR(all_text(t), S("0123456789abcde\nxyz"));
    CHECK_CURSOR(t, 3, 2);
    term_free(t);

    // A pending wrap is kept: the next character goes after the last one, not over it.
    t = make(2, 2, 10, NULL);
    feed(t, "aa");
    term_resize(t, 2, 1);
    feed(t, "X");
    CHECK_STR(all_text(t), S("aaX"));
    term_resize(t, 3, 1);
    feed(t, "Y");
    CHECK_STR(all_text(t), S("aaXY"));
    term_free(t);

    // On the alternate screen a new width drops a pending wrap: the program draws again.
    t = make(2, 2, 10, NULL);
    feed(t, "\x1b[?1049haa");
    term_resize(t, 3, 2);
    feed(t, "X");
    CHECK_STR(row_text(t, 0), S("aX"));
    term_free(t);

    // The line at the top of the screen stays there when the cursor allows it.
    t = make(4, 2, 10, NULL);
    feed(t, "11112222\r\n3\r\n4\x1b[H");
    term_resize(t, 8, 2);
    CHECK_STR(row_text(t, 0), S("3"));
    CHECK_STR(row_text(t, 1), S("4"));
    CHECK_EQ(term_scrollback_count(t), 1);
    CHECK_STR(row_text(t, -1), S("11112222"));
    CHECK_CURSOR(t, 0, 0);
    term_free(t);

    // Lines that ended with a line break are never joined.
    t = make(8, 3, 10, NULL);
    feed(t, "abc\r\ndef");
    term_resize(t, 20, 3);
    CHECK_STR(row_text(t, 0), S("abc"));
    CHECK_STR(row_text(t, 1), S("def"));
    term_free(t);

    // A wide character that did not fit at the edge joins its line again when there is room.
    t = make(5, 3, 10, NULL);
    feed(t, "abcd\xe4\xb8\xad");
    CHECK(term_row_wrapped(t, 0));
    term_resize(t, 6, 3);
    CHECK_STR(row_text(t, 0), S("abcd\xe4\xb8\xad"));
    CHECK_EQ(term_row(t, 0)[4].cp, 0x4E2D);
    CHECK(term_row(t, 0)[5].attrs & TERM_WIDE_TAIL);
    CHECK_CURSOR(t, 5, 0);
    term_free(t);

    // History takes part: a line split between history and screen is whole again.
    t = make(4, 2, 10, NULL);
    feed(t, "aaaabbbbcccc\r\nd");
    CHECK_EQ(term_scrollback_count(t), 2);
    term_resize(t, 12, 2);
    CHECK_EQ(term_scrollback_count(t), 0);
    CHECK_STR(row_text(t, 0), S("aaaabbbbcccc"));
    CHECK_STR(row_text(t, 1), S("d"));
    CHECK_CURSOR(t, 1, 1);
    // Narrower than the history can hold: the oldest rows go.
    term_resize(t, 1, 2);
    CHECK_EQ(term_scrollback_count(t), 10);
    CHECK_STR(row_text(t, 1), S("d"));
    CHECK_STR(row_text(t, 0), S("c"));
    CHECK_STR(row_text(t, -10), S("a"));
    CHECK_STR(row_text(t, -7), S("b"));
    CHECK_STR(row_text(t, -3), S("c"));
    term_free(t);

    // On the alternate screen, the main screen is laid out again behind it.
    t = make(6, 3, 10, NULL);
    feed(t, "abcdefgh\x1b[?1049h");
    term_resize(t, 10, 3);
    feed(t, "\x1b[?1049l");
    CHECK_STR(row_text(t, 0), S("abcdefgh"));
    CHECK_CURSOR(t, 8, 0);
    term_free(t);

    // Colored blanks at the end of a line are not content to carry over.
    t = make(6, 3, 10, NULL);
    feed(t, "ab\x1b[41m\x1b[K\x1b[0m\r\nc");
    term_resize(t, 3, 3);
    CHECK_STR(row_text(t, 0), S("ab"));
    CHECK_STR(row_text(t, 1), S("c"));
    term_free(t);
}

static Str found(const Term *t, Str needle, u32 flags, TermMatches *m) {
    static char buf[256];
    array_clear(m);
    const char *error = NULL;
    if (!term_search(t, needle, flags, 100, m, &error)) return str_from_cstr(error);
    usize n = 0;
    for (usize i = 0; i < m->len && n + 40 < sizeof buf; i++)
        n +=
            (usize)snprintf(buf + n, sizeof buf - n, "%s%d:%u-%d:%u", i ? " " : "", m->items[i].row,
                            m->items[i].col, m->items[i].end_row, m->items[i].end_col);
    return (Str){buf, n};
}

TEST(term_search) {
    Term *t = make(8, 3, 10, NULL);
    feed(t, "Hello world\r\nhello\r\nsay hello.");
    // History: "Hello wo" (wrapped), "rld"; screen: "hello", "say hell" (wrapped), "o.".
    CHECK_EQ(term_scrollback_count(t), 2);
    TermMatches m = {0};
    CHECK_STR(found(t, S("hello"), 0, &m), S("-2:0--2:4 0:0-0:4 1:4-2:0"));
    CHECK_STR(found(t, S("hello"), TERM_FIND_CASE, &m), S("0:0-0:4 1:4-2:0"));
    // A match may cross rows joined by autowrap.
    CHECK_STR(found(t, S("world"), 0, &m), S("-2:6--1:2"));
    CHECK_STR(found(t, S("o."), 0, &m), S("2:0-2:1"));
    // Punctuation is literal unless it is a regular expression.
    CHECK_STR(found(t, S("o.*"), 0, &m), S(""));
    CHECK_STR(found(t, S("l+o"), TERM_FIND_REGEX, &m), S("-2:2--2:4 0:2-0:4 1:6-2:0"));
    CHECK_STR(found(t, S("hell"), TERM_FIND_WORD, &m), S(""));
    CHECK_STR(found(t, S("say"), TERM_FIND_WORD, &m), S("1:0-1:2"));
    CHECK_STR(found(t, S("(x"), TERM_FIND_REGEX, &m), S("missing )"));
    CHECK_STR(found(t, S(""), 0, &m), S(""));
    // Words: a letter, a digit or an underscore before or after breaks one.
    feed(t, "\x1b[2J\x1b[Hx1 _x x-y");
    CHECK_STR(found(t, S("x"), TERM_FIND_WORD, &m), S("0:6-0:6"));
    CHECK_STR(found(t, S("y"), TERM_FIND_WORD, &m), S("1:0-1:0"));
    CHECK_STR(found(t, S("ello"), TERM_FIND_WORD, &m), S(""));
    // Blanks at the end of a line are not text.
    feed(t, "\x1b[2J\x1b[Hab   ");
    CHECK_STR(found(t, S("b "), 0, &m), S(""));
    // Real line breaks are not part of the text searched.
    CHECK_STR(found(t, S("rldhello"), 0, &m), S(""));
    // Wide characters: the match covers both cells.
    feed(t, "\x1b[2J\x1b[Ha\xe4\xb8\xad"
            "b");
    CHECK_STR(found(t,
                    S("\xe4\xb8\xad"
                      "b"),
                    0, &m),
              S("0:1-0:3"));
    // The limit is kept.
    array_clear(&m);
    CHECK(term_search(t, S("Hello"), 0, 1, &m, NULL));
    CHECK_EQ(m.len, 1);
    array_free(&m);
    term_free(t);
}

TEST(term_line_drawing) {
    Term *t = make(10, 2, 0, NULL);
    feed(t, "\x1b(0lqk\x1b(Blqk");
    const TermCell *r = term_row(t, 0);
    CHECK_EQ(r[0].cp, 0x250C);
    CHECK_EQ(r[1].cp, 0x2500);
    CHECK_EQ(r[2].cp, 0x2510);
    CHECK_EQ(r[3].cp, 'l');
    // G1 through shift out / shift in.
    feed(t, "\r\n\x1b)0x\x0ex\x0fx");
    r = term_row(t, 1);
    CHECK_EQ(r[0].cp, 'x');
    CHECK_EQ(r[1].cp, 0x2502);
    CHECK_EQ(r[2].cp, 'x');
    // Upper case is untouched by the graphics set.
    feed(t, "\r\x1b(0A\x1b(B");
    CHECK_EQ(term_row(t, 1)[0].cp, 'A');
    term_free(t);
}

TEST(term_rep_and_bounds) {
    Term *t = make(5, 3, 2, NULL);
    feed(t, "a\x1b[3b");
    CHECK_STR(row_text(t, 0), S("aaaa"));
    // Hostile counts and parameter lists stay cheap and leave state sane.
    // The count is clamped to one screenful (15 cells): the screen scrolls
    // once and the last row is one short.
    feed(t, "\x1b[99999999999b");
    CHECK_STR(row_text(t, 0), S("aaaaa"));
    CHECK_STR(row_text(t, 1), S("aaaaa"));
    CHECK_STR(row_text(t, 2), S("aaaa"));
    CHECK_EQ(term_scrollback_count(t), 1);
    CHECK_CURSOR(t, 4, 2);
    feed(t, "\x1b[2J\x1b[H\x1b[4294967296;99999999999999S\x1b[99999999T\x1b[9999999X\x1b[99999@");
    feed(t, "\x1b[");
    for (int i = 0; i < 5000; i++) feed(t, "1;");
    feed(t, "mok");
    CHECK_STR(row_text(t, 0), S("ok"));
    // Unknown sequences disappear without printing their bytes.
    feed(t, "\x1b[?9999h\x1b[1;2;3y\x1b[=5u\x1b[<1;2;3M\x1b[1$}\x1b%G\x1b"
            "6\x1b[?1;2$y!");
    CHECK_STR(row_text(t, 0), S("ok!"));
    // A control character inside a sequence still acts, and CAN aborts one.
    feed(t, "\x1b[2J\x1b[H\x1b[1\r\nCx\x1b[3\x18"
            "Ay");
    CHECK_STR(row_text(t, 1), S(" xAy"));
    term_free(t);
}

TEST(term_copy_text) {
    Term *t = make(6, 3, 10, NULL);
    feed(t, "one\r\ntwo  \r\nabcdefghi\r\n  x");
    // History: "one", "two"; screen: "abcdef" (wrapped), "ghi", "  x".
    CHECK_EQ(term_scrollback_count(t), 2);
    ByteBuf out = {0};
    term_copy_text(t, -2, 0, 2, 5, &out);
    CHECK_STR(((Str){(const char *)out.items, out.len}), S("one\ntwo\nabcdefghi\n  x"));
    array_clear(&out);
    term_copy_text(t, -2, 1, -1, 1, &out);
    CHECK_STR(((Str){(const char *)out.items, out.len}), S("ne\ntw"));
    array_clear(&out);
    // Reversed endpoints and out-of-range rows are tolerated.
    term_copy_text(t, 1, 1, 0, 4, &out);
    CHECK_STR(((Str){(const char *)out.items, out.len}), S("efgh"));
    array_clear(&out);
    term_copy_text(t, -50, 3, 50, 0, &out);
    CHECK_STR(((Str){(const char *)out.items, out.len}), S("one\ntwo\nabcdefghi\n  x"));
    array_clear(&out);
    term_copy_text(t, 7, 0, 9, 0, &out);
    CHECK_EQ(out.len, 0);
    // Wide and combining characters round-trip.
    feed(t, "\x1b[2J\x1b[H\xe4\xb8\xad"
            "e\xcc\x81");
    term_copy_text(t, 0, 1, 0, 5, &out);
    CHECK_STR(((Str){(const char *)out.items, out.len}), S("\xe4\xb8\xad"
                                                           "e\xcc\x81"));
    array_free(&out);
    term_free(t);
}

// The sequences a real full-screen program sends on start and exit.
TEST(term_fullscreen_session) {
    Capture cap;
    Term *t = make(20, 6, 50, &cap);
    feed(t, "$ vim\r\n");
    feed(
        t,
        "\x1b[?1049h\x1b[22;0;0t\x1b[?1h\x1b=\x1b[?2004h\x1b[1;6r\x1b[?12h\x1b[?12l\x1b[27m\x1b[23m"
        "\x1b[29m\x1b[m\x1b[H\x1b[2J\x1b[?25l\x1b[6;1H\"f.c\" 3L\x1b[1;1Hint main() {\r\n}\x1b[3;1H"
        "\x1b[94m~\x1b[m\x1b[6;10H1,1\x1b[1;1H\x1b[?25h");
    CHECK(term_alt_screen(t) && term_app_cursor_keys(t) && term_bracketed_paste(t));
    CHECK_STR(row_text(t, 0), S("int main() {"));
    CHECK_STR(row_text(t, 1), S("}"));
    CHECK_STR(row_text(t, 2), S("~"));
    CHECK_EQ(term_row(t, 2)[0].fg.r, 12);
    CHECK_STR(row_text(t, 5), S("\"f.c\" 3L 1,1"));
    CHECK_CURSOR(t, 0, 0);
    // Scroll the text area under a fixed status line, as vim does.
    feed(t, "\x1b[1;5r\x1b[5;1H\n\x1b[1;6r");
    CHECK_STR(row_text(t, 0), S("}"));
    CHECK_STR(row_text(t, 5), S("\"f.c\" 3L 1,1"));
    feed(t, "\x1b[?2004l\x1b[?1l\x1b>\x1b[?1049l\x1b[23;0;0t");
    CHECK(!term_alt_screen(t) && !term_app_cursor_keys(t) && !term_bracketed_paste(t));
    CHECK_STR(row_text(t, 0), S("$ vim"));
    CHECK_CURSOR(t, 0, 1);
    CHECK_EQ(cap.written.len, 0);
    array_free(&cap.written);
    term_free(t);
}

// The estimate of what a terminal holds: both screens and its scrollback as cells, a few bytes
// a line and a column beside them.
TEST(term_memory_grows_with_scrollback) {
    usize cell = sizeof(TermCell);
    Term *t = make(80, 24, 1000, NULL);
    usize empty = term_memory(t);
    CHECK(empty >= 2 * 24 * 80 * cell); // both screens
    // Lines scrolled off: a line of cells each, nothing more.
    for (int i = 0; i < 200; i++) feed(t, "line\r\n");
    CHECK_EQ(term_scrollback_count(t), 200 - 24 + 1);
    CHECK_EQ(term_memory(t), empty + 177 * 80 * cell);
    // Taller: a line of cells for each screen, and its place.
    Term *tall = make(80, 48, 1000, NULL);
    usize rows = term_memory(tall) - empty;
    CHECK_EQ(rows, 2 * 24 * 80 * cell + 2 * 24 * 2 * sizeof(void *)); // a line: cells, a flag
    // Wider: a cell for each line of both screens, and a tab stop.
    Term *wide = make(160, 24, 1000, NULL);
    CHECK_EQ(term_memory(wide) - empty, 2 * 24 * 80 * cell + 80);
    // A longer scrollback: room for a line each, filled or not.
    Term *deep = make(80, 24, 2000, NULL);
    usize places = term_memory(deep) - empty;
    CHECK(places >= 1000 * sizeof(void *) && places <= 1000 * 64);
    term_free(deep);
    term_free(wide);
    term_free(tall);
    term_free(t);
}

// --- pictures ------------------------------------------------------------------------------

static u32 pixel(const u8 *rgba, u32 w, u32 x, u32 y) {
    const u8 *p = rgba + ((usize)y * w + x) * 4;
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

TEST(sixel_decodes_colors_bands_and_repeats) {
    u32 w = 0, h = 0;
    // Raster attributes make it 4 wide; two columns of register 1, red, the rest unset.
    u8 *px = sixel_decode(S("\"1;1;4;6#1;2;100;0;0#1~~"), true, &w, &h);
    CHECK(px != NULL);
    CHECK_EQ(w, 4);
    CHECK_EQ(h, 6);
    CHECK_EQ(pixel(px, w, 0, 0), 0xFF0000FFu);
    CHECK_EQ(pixel(px, w, 1, 5), 0xFF0000FFu);
    CHECK_EQ(pixel(px, w, 3, 0), 0u); // transparent
    free(px);
    px = sixel_decode(S("\"1;1;4;6#1;2;100;0;0#1~~"), false, &w, &h);
    CHECK_EQ(pixel(px, w, 3, 0), 0x000000FFu); // register 0, black
    free(px);
    // A repeat, "$" back to the start of the band, "-" to the next band, HLS with DEC's hues.
    px = sixel_decode(S("#1;2;0;0;100#1!3~$#2;2;0;100;0#2A-#3;1;120;50;100#3@"), true, &w, &h);
    CHECK(px != NULL);
    CHECK_EQ(w, 3);
    CHECK_EQ(h, 7); // the second band's top row only
    CHECK_EQ(pixel(px, w, 0, 0), 0x0000FFFFu);
    CHECK_EQ(pixel(px, w, 0, 1), 0x00FF00FFu); // drawn over, in the second row
    CHECK_EQ(pixel(px, w, 2, 1), 0x0000FFFFu);
    CHECK_EQ(pixel(px, w, 0, 6), 0xFF0000FFu); // hue 120 is red
    CHECK_EQ(pixel(px, w, 1, 6), 0u);
    free(px);
    // The VT340's colors before any is defined: register 2 is red at 80%.
    px = sixel_decode(S("#2@"), true, &w, &h);
    CHECK_EQ(pixel(px, w, 0, 0), 0xCC2121FFu);
    free(px);
    CHECK(sixel_decode(S(""), true, &w, &h) == NULL);
    CHECK(sixel_decode(S("#1;2;1;2;3$-"), false, &w, &h) == NULL);
    // A side past the bound is cut there.
    px = sixel_decode(S("!99999~"), true, &w, &h);
    CHECK_EQ(w, SIXEL_MAX_SIDE);
    CHECK_EQ(h, 6);
    free(px);
}

// The color of the one pixel a sixel string draws at the top left, or 1 when it draws none.
static u32 sixel_first(const char *data) {
    u32 w = 0, h = 0;
    usize len = strlen(data);
    char *exact = malloc(len); // no terminator: a read past the end is caught
    memcpy(exact, data, len);
    u8 *px = sixel_decode((Str){exact, len}, true, &w, &h);
    u32 got = px ? pixel(px, w, 0, 0) : 1;
    free(px);
    free(exact);
    return got;
}

TEST(sixel_hls_colors_as_the_vt340) {
    // DEC's hues: 0 blue, 120 red, 240 green; the ramps between them; lightness and saturation.
    CHECK_EQ(sixel_first("#1;1;0;50;100#1@"), 0x0000FFFFu);
    CHECK_EQ(sixel_first("#1;1;120;50;100#1@"), 0xFF0000FFu);
    CHECK_EQ(sixel_first("#1;1;240;50;100#1@"), 0x00FF00FFu);
    CHECK_EQ(sixel_first("#1;1;140;50;100#1@"), 0xFF5500FFu);
    CHECK_EQ(sixel_first("#1;1;320;50;100#1@"), 0x00AAFFFFu);
    CHECK_EQ(sixel_first("#1;1;40;50;100#1@"), 0xAA00FFFFu);
    CHECK_EQ(sixel_first("#1;1;400;50;100#1@"), 0xAA00FFFFu); // past a turn: 40
    CHECK_EQ(sixel_first("#1;1;174;50;100#1@"), 0xFFE600FFu); // just before a ramp ends
    CHECK_EQ(sixel_first("#1;1;185;50;100#1@"), 0xEAFF00FFu); // just after
    CHECK_EQ(sixel_first("#1;1;140;75;100#1@"), 0xFFAA80FFu); // ramps that start above 0
    CHECK_EQ(sixel_first("#1;1;330;75;100#1@"), 0x80BFFFFFu);
    CHECK_EQ(sixel_first("#1;1;0;25;100#1@"), 0x000080FFu);
    CHECK_EQ(sixel_first("#1;1;0;75;100#1@"), 0x8080FFFFu);
    CHECK_EQ(sixel_first("#1;1;0;50;0#1@"), 0x808080FFu); // no saturation: gray
    CHECK_EQ(sixel_first("#1;1;0;150;0#1@"), 0xFFFFFFFFu);
    CHECK_EQ(sixel_first("#1;1;120;50;200#1@"), 0xFF0000FFu); // past 100 is 100
    CHECK_EQ(sixel_first("#1;2;101;0;0#1@"), 0xFF0000FFu);
    CHECK_EQ(sixel_first("#1;1;0;75;50#1@"), 0x9F9FDFFFu); // light, half saturated
    CHECK_EQ(sixel_first("#1;1;0;50#1@"), 0x3333CCFFu);    // four numbers define nothing
}

TEST(sixel_registers_and_parameters) {
    // The VT340's registers, each channel its own; past the sixteenth, black.
    CHECK_EQ(sixel_first("#2@"), 0xCC2121FFu);
    CHECK_EQ(sixel_first("#9@"), 0x545499FFu);
    CHECK_EQ(sixel_first("#15@"), 0xCCCCCCFFu);
    CHECK_EQ(sixel_first("#16@"), 0x000000FFu);
    // A definition needs all five numbers; fewer only choose the register.
    CHECK_EQ(sixel_first("#1;1#1@"), 0x3333CCFFu);
    CHECK_EQ(sixel_first("#1;2;100;0#1@"), 0x3333CCFFu);
    // A missing first number is 0; numbers stop at 65535, which is register 255.
    CHECK_EQ(sixel_first("#;2;100;0;0@"), 0xFF0000FFu);
    CHECK_EQ(sixel_first("#65792;2;0;100;0#255@"), 0x00FF00FFu);
    CHECK_EQ(sixel_first("#1;2;0;0;10"), 1u);    // ends inside a number
    CHECK_EQ(sixel_first("#1~!3"), 0x3333CCFFu); // ends inside a repeat
    CHECK_EQ(sixel_first("@"), 0x000000FFu);     // before any color is chosen: register 0
    CHECK_EQ(sixel_first("?"), 1u);              // a sixel with no pixel set draws nothing
    // Bytes that mean nothing are skipped.
    CHECK_EQ(sixel_first("\x01 \x7f"
                         "#1;2;100;0;0#1@"),
             0xFF0000FFu);
    u32 w = 0, h = 0;
    // A repeat of 0 is one; a repeat not followed by a sixel draws nothing.
    u8 *px = sixel_decode(S("!0~"), true, &w, &h);
    CHECK_EQ(w, 1);
    free(px);
    px = sixel_decode(S("!3 ~"), true, &w, &h);
    CHECK_EQ(w, 1);
    free(px);
    // The raster's size only counts whole: a width of 0 with nothing drawn is no picture.
    CHECK(sixel_decode(S("\"1;1;0;5"), true, &w, &h) == NULL);
    px = sixel_decode(S("\"1;1;10@"), true, &w, &h); // three numbers give no size
    CHECK_EQ(w, 1);
    free(px);
    px = sixel_decode(S("\"1;1;10;12@"), true, &w, &h);
    CHECK_EQ(w, 10);
    CHECK_EQ(h, 12);
    free(px);
}

TEST(sixel_large_pictures_grow_and_are_cut) {
    // Wider and taller than the first canvas: what was drawn before it grew stays.
    u32 w = 0, h = 0;
    Str many = S("#1;2;100;0;0#1!10~--------------------!300@");
    u8 *px = sixel_decode(many, true, &w, &h);
    CHECK(px != NULL);
    CHECK_EQ(w, 300);
    CHECK_EQ(h, 6 * 20 + 1);
    CHECK_EQ(pixel(px, w, 0, 0), 0xFF0000FFu);
    CHECK_EQ(pixel(px, w, 0, 5), 0xFF0000FFu);
    CHECK_EQ(pixel(px, w, 9, 5), 0xFF0000FFu);
    CHECK_EQ(pixel(px, w, 10, 0), 0u);
    CHECK_EQ(pixel(px, w, 0, 6), 0u);
    CHECK_EQ(pixel(px, w, 0, 63), 0u);
    CHECK_EQ(pixel(px, w, 299, 120), 0xFF0000FFu);
    CHECK_EQ(pixel(px, w, 299, 119), 0u);
    free(px);
    // A repeat past the right edge stops there, not on the next row.
    px = sixel_decode(S("#1;2;100;0;0#1~#2;2;0;100;0#2!5000@"), true, &w, &h);
    CHECK_EQ(w, SIXEL_MAX_SIDE);
    CHECK_EQ(pixel(px, w, 0, 1), 0xFF0000FFu);
    CHECK_EQ(pixel(px, w, 1, 0), 0x00FF00FFu);
    CHECK_EQ(pixel(px, w, 1, 1), 0u);
    free(px);
    // Past the bound, sixels are dropped and the picture is still given.
    px = sixel_decode(S("!4096~~~"), true, &w, &h);
    CHECK(px != NULL);
    CHECK_EQ(w, SIXEL_MAX_SIDE);
    free(px);
    ByteBuf tall = {0};
    for (u32 i = 0; i < 700; i++) array_append(&tall, (const u8 *)"~-", 2);
    array_append(&tall, (const u8 *)"!100~", 5); // below the bound: widens nothing
    px = sixel_decode((Str){(const char *)tall.items, tall.len}, true, &w, &h);
    CHECK(px != NULL);
    CHECK_EQ(w, 1);
    CHECK_EQ(h, SIXEL_MAX_SIDE);
    free(px);
    array_free(&tall);
}

TEST(term_sixel_lies_over_cells) {
    Capture c;
    Term *t = make(10, 4, 10, &c);
    term_set_cell_size(t, 2, 3);
    feed(t, "ab");
    // 4 by 6 pixels: 2 by 2 cells from the cursor.
    feed(t, "\x1bP0;1;0q\"1;1;4;6#1;2;100;0;0#1~~~~\x1b\\");
    const TermCell *row0 = term_row(t, 0), *row1 = term_row(t, 1);
    CHECK(row0[2].image != 0);
    CHECK_EQ(row0[2].image, row0[3].image);
    CHECK_EQ(row1[3].image, row0[2].image);
    CHECK_EQ(row1[3].image_col, 1);
    CHECK_EQ(row1[3].image_row, 1);
    CHECK_EQ(row0[4].image, 0);
    CHECK_EQ(row0[2].cp, 0);
    TermImage im;
    CHECK(term_image(t, row0[2].image, &im));
    CHECK_EQ(im.width, 4);
    CHECK_EQ(im.height, 6);
    CHECK(im.cols == 2.0f && im.rows == 2.0f);
    CHECK_EQ(pixel(im.rgba, im.width, 0, 0), 0xFF0000FFu);
    CHECK(!term_image(t, 0, &im));
    CHECK(!term_image(t, row0[2].image + 1, &im));
    CHECK_CURSOR(t, 2, 2); // the line below, at the column it began
    CHECK_STR(row_text(t, 0), S("ab"));
    // Text written over a cell takes its place.
    u16 id = row0[2].image;
    feed(t, "\x1b[1;3HX");
    CHECK_EQ(term_row(t, 0)[2].image, 0);
    CHECK_EQ(term_row(t, 0)[3].image, id);
    // Scrolled away, the cells keep the picture.
    feed(t, "\n\n\n\n\n");
    const TermCell *gone = term_row(t, -(i32)term_scrollback_count(t) + 1);
    CHECK_EQ(gone[3].image, id);
    CHECK(term_image(t, id, &im));
    usize before = term_memory(t);
    // A reset forgets every picture.
    feed(t, "\x1b"
            "c");
    CHECK(!term_image(t, id, &im));
    CHECK(term_memory(t) < before);
    term_free(t);
    array_free(&c.written);
}

TEST(term_tells_programs_about_pictures) {
    Capture c;
    Term *t = make(10, 4, 0, &c);
    term_set_cell_size(t, 2, 3);
    feed(t, "\x1b[c");
    CHECK_STR(written(&c), S("\x1b[?62;4;22c"));
    array_clear(&c.written);
    feed(t, "\x1b[16t\x1b[14t\x1b[18t");
    CHECK_STR(written(&c), S("\x1b[6;3;2t\x1b[4;12;20t\x1b[8;4;10t"));
    array_clear(&c.written);
    feed(t, "\x1b[?1;1;0S\x1b[?2;1;0S\x1b[?2;4;0S\x1b[?2;3;9;9S\x1b[?3;1;0S");
    CHECK_STR(written(&c),
              S("\x1b[?1;0;256S\x1b[?2;0;20;12S\x1b[?2;0;4096;4096S\x1b[?2;3;0;0S\x1b[?3;1;0S"));
    array_clear(&c.written);
    // The other items and actions: answered for those it knows, refused for the rest.
    feed(t, "\x1b[?1;4;0S\x1b[?1;0;0S\x1b[?1;5;0S\x1b[?2;2;0S\x1b[?3;2;0S");
    CHECK_STR(written(&c), S("\x1b[?1;0;256S\x1b[?1;1;0S\x1b[?1;1;0S\x1b[?2;3;0;0S\x1b[?3;1;0S"));
    array_clear(&c.written);
    // Only the primary device attributes are answered so; CSI 1 c asks nothing.
    feed(t, "\x1b[0c\x1b[1c");
    CHECK_STR(written(&c), S("\x1b[?62;4;22c"));
    term_free(t);
    array_free(&c.written);
}

TEST(term_kitty_pictures) {
    Capture c;
    Term *t = make(10, 4, 10, &c);
    term_set_cell_size(t, 2, 2);
    // RGB, 2 by 2: transmitted and shown at once; the cursor goes after it.
    feed(t, "\x1b_Ga=T,f=24,s=2,v=2,i=7;/wAAAP8AAAD/////\x1b\\");
    CHECK_STR(written(&c), S("\x1b_Gi=7;OK\x1b\\"));
    CHECK(term_row(t, 0)[0].image != 0);
    CHECK_EQ(term_row(t, 0)[1].image, 0);
    CHECK_CURSOR(t, 1, 0);
    TermImage im;
    CHECK(term_image(t, term_row(t, 0)[0].image, &im));
    CHECK_EQ(pixel(im.rgba, im.width, 1, 1), 0xFFFFFFFFu);
    array_clear(&c.written);
    // Compressed, quietly; straight alpha becomes premultiplied.
    feed(t, "\x1b_Ga=T,f=24,s=2,v=2,o=z,i=8,q=1;eJz7z8DA8B+EgQAAHe4F+w==\x1b\\");
    feed(t, "\x1b_Ga=T,f=32,s=2,v=1,i=9,q=1;/wAAgAD/AP8=\x1b\\");
    CHECK_EQ(c.written.len, 0);
    CHECK(term_image(t, term_row(t, 0)[1].image, &im));
    CHECK_EQ(pixel(im.rgba, im.width, 0, 0), 0xFF0000FFu);
    CHECK(term_image(t, term_row(t, 0)[2].image, &im));
    CHECK_EQ(pixel(im.rgba, im.width, 0, 0), 0x80000080u);
    // PNG; then shown again by its id over 4 by 2 cells, the cursor staying.
    feed(t,
         "\r\n\x1b_Ga=t,f=100,i=10;iVBORw0KGgoAAAANSUhEUgAAAAMAAAACCAIAAAASFvFNAAAAEElEQVR4nGPgEp"
         "GDIAY4CwANrAFp+FF+3AAAAABJRU5ErkJggg==\x1b\\");
    CHECK_STR(written(&c), S("\x1b_Gi=10;OK\x1b\\"));
    CHECK_EQ(term_row(t, 1)[0].image, 0); // only kept
    feed(t, "\x1b_Ga=p,i=10,c=4,r=2,C=1\x1b\\");
    CHECK_CURSOR(t, 0, 1);
    u16 png = term_row(t, 2)[3].image;
    CHECK(term_image(t, png, &im));
    CHECK_EQ(im.width, 3);
    CHECK(im.cols == 4.0f && im.rows == 2.0f);
    CHECK_EQ(pixel(im.rgba, im.width, 2, 1), 0x0A141EFFu);
    array_clear(&c.written);
    // In chunks, the keys with the first.
    feed(t, "\x1b_Ga=t,f=24,s=2,v=2,i=11,m=1;/wAAAP8A\x1b\\\x1b_Gm=0;AAD/////\x1b\\");
    CHECK_STR(written(&c), S("\x1b_Gi=11;OK\x1b\\"));
    array_clear(&c.written);
    // What is refused says why; a query keeps nothing.
    feed(t, "\x1b_Ga=p,i=99\x1b\\");
    feed(t, "\x1b_Ga=t,t=f,i=12;L3RtcC94\x1b\\");
    feed(t, "\x1b_Ga=t,f=24,s=2,v=2,i=13;!!!\x1b\\");
    feed(t, "\x1b_Ga=t,f=24,s=9,v=9,i=14;/wAA\x1b\\");
    feed(t, "\x1b_Ga=q,f=24,s=2,v=2,i=15,p=3;/wAAAP8AAAD/////\x1b\\");
    feed(t, "\x1b_Ga=t,f=24,s=2,v=2;/wAAAP8AAAD/////\x1b\\"); // no id: no answer
    CHECK_STR(written(&c), S("\x1b_Gi=99;ENOENT:no such image\x1b\\"
                             "\x1b_Gi=12;EBADF:direct data only\x1b\\"
                             "\x1b_Gi=13;EINVAL:bad base64\x1b\\"
                             "\x1b_Gi=14;EINVAL:bad image data\x1b\\"
                             "\x1b_Gi=15,p=3;OK\x1b\\"));
    array_clear(&c.written);
    feed(t, "\x1b_Ga=p,i=15\x1b\\");
    CHECK_STR(written(&c), S("\x1b_Gi=15;ENOENT:no such image\x1b\\"));
    // Deleted from the screen: by id, then all.
    feed(t, "\x1b_Ga=d,d=i,i=10\x1b\\");
    CHECK_EQ(term_row(t, 2)[3].image, 0);
    CHECK(term_row(t, 0)[0].image != 0);
    feed(t, "\x1b_Ga=d\x1b\\");
    CHECK_EQ(term_row(t, 0)[0].image, 0);
    // Malformed commands are ignored.
    array_clear(&c.written);
    feed(t, "\x1b_Ga=TT,i=1;\x1b\\\x1b_Gi=x\x1b\\\x1b_G=\x1b\\\x1b_Xnot kitty\x1b\\");
    CHECK_EQ(c.written.len, 0);
    term_free(t);
    array_free(&c.written);
}

// Pictures nobody can see any more are let go when room is needed.
TEST(term_pictures_on_the_screen_behind_are_kept) {
    Term *t = make(4, 3, 10, NULL);
    term_set_cell_size(t, 1, 6); // a band of sixels is one cell
    feed(t, "\x1bPq#1;2;100;0;0#1~\x1b\\");
    u16 main_picture = term_row(t, 0)[0].image;
    CHECK(main_picture != 0);
    // On the alternate screen, pictures come and go many times over one cell.
    feed(t, "\x1b[?1049h\x1b[H\x1bPq#2;2;0;100;0#2~\x1b\\");
    u16 alt_picture = term_row(t, 0)[0].image;
    for (int i = 0; i < 200; i++) feed(t, "\x1b[2;1H\x1bPq#1~\x1b\\");
    TermImage im;
    CHECK(term_image(t, alt_picture, &im));
    CHECK_EQ(pixel(im.rgba, im.width, 0, 0), 0x00FF00FFu);
    feed(t, "\x1b[?1049l");
    CHECK_EQ(term_row(t, 0)[0].image, main_picture);
    CHECK(term_image(t, main_picture, &im));
    CHECK_EQ(pixel(im.rgba, im.width, 0, 0), 0xFF0000FFu);
    term_free(t);
}

TEST(term_reset_forgets_pictures) {
    Term *t = make(4, 2, 10, NULL);
    feed(t, "\x1bPq#1;2;100;0;0#1!40~-!40~\x1b\\");
    CHECK(term_row(t, 0)[0].image != 0);
    usize shown = term_memory(t);
    feed(t, "\x1b"
            "c");
    // Every byte of the picture is given back.
    CHECK_EQ(shown - term_memory(t), 40 * 12 * 4);
    // A picture sent in pieces is cut off by the reset; its last piece alone shows nothing.
    feed(t, "\x1b_Ga=T,f=24,s=2,v=2,m=1;/wAAAP8A\x1b\\");
    feed(t, "\x1b"
            "c");
    feed(t, "\x1b_Gm=0;AAD/////\x1b\\");
    CHECK_EQ(term_row(t, 0)[0].image, 0);
    CHECK_EQ(term_row(t, 1)[0].image, 0);
    term_free(t);
}

TEST(term_pictures_scrolled_away_are_forgotten) {
    Term *t = make(4, 2, 1, NULL);
    term_set_cell_size(t, 1, 1);
    feed(t, "\x1bPq#1;2;100;0;0#1~\x1b\\");
    u16 first = 0;
    for (u32 r = 0; r < 2 && !first; r++)
        for (u32 x = 0; x < 4; x++)
            if (term_row(t, (i32)r)[x].image) first = term_row(t, (i32)r)[x].image;
    TermImage im;
    CHECK(term_image(t, first, &im));
    u64 serial = im.serial;
    feed(t, "\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n");
    // No cell names it, but it is only looked for after a few more pictures.
    CHECK(term_image(t, first, &im));
    usize kept = term_memory(t);
    for (int i = 0; i < 200; i++) feed(t, "\x1bPq#1~\x1b\\");
    // Its place went to another, and the memory does not grow with every picture.
    CHECK(!term_image(t, first, &im) || im.serial != serial);
    CHECK(term_memory(t) <= kept + 64 * 6 * 4);
    term_free(t);
}
