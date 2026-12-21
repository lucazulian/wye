#include "test.h"

#include "text/hex.h"

#include <string.h>

static Str bytes_of(const HexDoc *h) {
    return (Str){(const char *)h->bytes.items, h->bytes.len};
}

TEST(hex_digits_overwrite_a_byte_at_a_time) {
    HexDoc h;
    hex_init(&h, S("ABCD"));
    CHECK(!hex_modified(&h));
    // Two digits make a byte, then the cursor moves on.
    CHECK(hex_type(&h, '6'));
    CHECK_STR(bytes_of(&h), S("aBCD")); // 0x61: the high half set, the low kept from 0x41
    CHECK(h.low);
    CHECK(hex_type(&h, 'F'));
    CHECK_STR(bytes_of(&h), S("oBCD"));
    CHECK_EQ(h.cursor, 1);
    CHECK(!h.low);
    CHECK(hex_modified(&h));
    // Not a digit: nothing.
    CHECK(!hex_type(&h, 'g'));
    CHECK(!hex_type(&h, ' '));
    // The characters' column: a printable character is the byte.
    hex_set_text_column(&h, true);
    CHECK(hex_type(&h, 'z'));
    CHECK_STR(bytes_of(&h), S("ozCD"));
    CHECK_EQ(h.cursor, 2);
    CHECK(!hex_type(&h, 0x7f));
    CHECK(!hex_type(&h, 0x1f));
    CHECK(!hex_type(&h, 0xe9));
    // The ends of printable ASCII are typed.
    CHECK(hex_type(&h, '~'));
    CHECK_STR(bytes_of(&h), S("oz~D"));
    hex_move(&h, -1);
    CHECK(hex_type(&h, ' '));
    CHECK_STR(bytes_of(&h), S("oz D"));
    hex_move_to(&h, 2);
    CHECK(hex_type(&h, 'C'));
    // At the last byte, the cursor stays.
    hex_move_to(&h, 99);
    CHECK_EQ(h.cursor, 3);
    hex_set_text_column(&h, false);
    CHECK(hex_type(&h, '3') && hex_type(&h, '0'));
    CHECK_STR(bytes_of(&h), S("ozC0"));
    CHECK_EQ(h.cursor, 3);
    CHECK(!h.low);
    // Changing columns starts the byte again at its first digit.
    hex_move_to(&h, 0);
    hex_type(&h, '4');
    CHECK(h.low);
    hex_set_text_column(&h, true);
    hex_set_text_column(&h, false);
    CHECK(!h.low);
    hex_type(&h, '5');
    CHECK_EQ(h.bytes.items[0], 0x5f);
    hex_free(&h);
}

TEST(hex_undo_and_redo_go_byte_by_byte) {
    HexDoc h;
    hex_init(&h, S("\x00\x01\x02"));
    hex_type(&h, 'f'), hex_type(&h, 'f'); // one change: both digits of a byte
    hex_type(&h, '1');                    // the high half of the next
    CHECK_EQ(h.undo.len, 2);
    CHECK(hex_undo(&h));
    CHECK_EQ(h.bytes.items[1], 0x01);
    CHECK_EQ(h.cursor, 1);
    CHECK(hex_undo(&h));
    CHECK_EQ(h.bytes.items[0], 0x00);
    CHECK(!hex_modified(&h));
    CHECK(!hex_undo(&h));
    CHECK(hex_redo(&h));
    CHECK_EQ(h.bytes.items[0], 0xff);
    CHECK(hex_modified(&h));
    // Saved here: undoing makes it modified again, and an edit after the undo loses the way
    // back to the saved state.
    hex_mark_saved(&h);
    CHECK(!hex_modified(&h));
    CHECK(hex_undo(&h));
    CHECK(hex_modified(&h));
    hex_move_to(&h, 2);
    hex_type(&h, '7');
    CHECK(!hex_redo(&h));
    CHECK(hex_modified(&h));
    CHECK(hex_undo(&h));
    CHECK(hex_modified(&h)); // byte 0 is back to 0x00, not the saved 0xff
    hex_free(&h);
    // Undo and redo take the cursor to the byte they change, at its first digit.
    hex_init(&h, S("abcdef"));
    hex_move_to(&h, 4);
    hex_type(&h, '3');
    hex_move_to(&h, 0);
    CHECK(hex_undo(&h));
    CHECK_EQ(h.cursor, 4);
    hex_move_to(&h, 1);
    hex_type(&h, '7');
    CHECK(h.low);
    hex_undo(&h);
    hex_move_to(&h, 5);
    CHECK(hex_redo(&h));
    CHECK_EQ(h.cursor, 1);
    CHECK(!h.low);
    hex_free(&h);
    // A second digit typed after a save is a change of its own.
    hex_init(&h, S("\x00"));
    hex_type(&h, '1');
    hex_mark_saved(&h);
    hex_type(&h, '2');
    CHECK(hex_modified(&h));
    CHECK(hex_undo(&h));
    CHECK_EQ(h.bytes.items[0], 0x10);
    CHECK(!hex_modified(&h));
    hex_free(&h);
}

TEST(hex_moves_within_the_file) {
    HexDoc h;
    hex_init(&h, S("0123456789"));
    hex_move(&h, 4);
    CHECK_EQ(h.cursor, 4);
    hex_move(&h, -10);
    CHECK_EQ(h.cursor, 0);
    hex_move(&h, 100);
    CHECK_EQ(h.cursor, 9);
    hex_move(&h, INT64_MAX);
    CHECK_EQ(h.cursor, 9);
    hex_move(&h, INT64_MIN + 1);
    CHECK_EQ(h.cursor, 0);
    hex_move(&h, -1);
    CHECK_EQ(h.cursor, 0);
    hex_move(&h, 5);
    hex_move(&h, -5);
    CHECK_EQ(h.cursor, 0);
    hex_move(&h, 5);
    hex_move(&h, INT64_MIN);
    CHECK_EQ(h.cursor, 0);
    hex_move(&h, 9);
    CHECK_EQ(h.cursor, 9);
    hex_move(&h, 0);
    CHECK_EQ(h.cursor, 9);
    hex_free(&h);
    // An empty file has nowhere to type.
    hex_init(&h, S(""));
    hex_move(&h, 3);
    CHECK_EQ(h.cursor, 0);
    CHECK(!hex_type(&h, 'a'));
    hex_set_text_column(&h, true);
    CHECK(!hex_type(&h, 'a'));
    hex_free(&h);
}

TEST(hex_offsets_as_written) {
    u64 v;
    CHECK(hex_parse_offset(S("4096"), &v) && v == 4096);
    CHECK(hex_parse_offset(S(" 0x1F "), &v) && v == 31);
    CHECK(hex_parse_offset(S("1000h"), &v) && v == 4096);
    CHECK(hex_parse_offset(S("0"), &v) && v == 0);
    CHECK(hex_parse_offset(S("7fffffffffffffffh"), &v) && v == INT64_MAX);
    CHECK(!hex_parse_offset(S("8000000000000000h"), &v));
    CHECK(!hex_parse_offset(S("1f"), &v));
    CHECK(!hex_parse_offset(S("1a"), &v));
    CHECK(hex_parse_offset(S("0X1f"), &v) && v == 31);
    CHECK(hex_parse_offset(S("1FH"), &v) && v == 31);
    CHECK(hex_parse_offset(S("0123"), &v) && v == 123); // a leading 0 is decimal
    CHECK(hex_parse_offset(S("0xfh"), &v) == false);
    CHECK(!hex_parse_offset(S("0x"), &v));
    CHECK(!hex_parse_offset(S("h"), &v));
    CHECK(!hex_parse_offset(S(""), &v));
    CHECK(!hex_parse_offset(S("-1"), &v));
    CHECK(!hex_parse_offset(S("0x10000000000000000"), &v));
    CHECK(!hex_parse_offset(S("99999999999999999999"), &v));
    CHECK_EQ(hex_shown_char('A'), 'A');
    CHECK_EQ(hex_shown_char(0), '.');
    CHECK_EQ(hex_shown_char(0x7f), '.');
    CHECK_EQ(hex_shown_char(0xff), '.');
    CHECK_EQ(hex_shown_char(' '), ' ');
    CHECK_EQ(hex_shown_char('~'), '~');
    CHECK_EQ(hex_shown_char(0x1f), '.');
}
