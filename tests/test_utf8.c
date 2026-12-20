#include "test.h"

#include "base/array.h"
#include "base/grapheme.h"
#include "base/utf8.h"
#include "platform/os.h"

#include <stdlib.h>

TEST(utf8_roundtrip_all_scalars) {
    for (u32 cp = 0; cp <= 0x10FFFF; cp += (cp < 0x3000 ? 1 : 97)) {
        if (cp >= 0xD800 && cp <= 0xDFFF) continue;
        u8 buf[4];
        u32 n = utf8_encode(cp, buf);
        u32 out;
        bool ok;
        CHECK_EQ(utf8_decode(buf, n, &out, &ok), n);
        CHECK(ok);
        CHECK_EQ(out, cp);
    }
}

TEST(utf8_rejects_malformed) {
    static const char *bad[] = {
        "\x80",             // lone continuation
        "\xC0\x80",         // overlong NUL
        "\xC1\xBF",         // overlong
        "\xE0\x80\x80",     // overlong 3-byte
        "\xED\xA0\x80",     // surrogate
        "\xF0\x80\x80\x80", // overlong 4-byte
        "\xF4\x90\x80\x80", // above U+10FFFF
        "\xF5\x80\x80\x80", // invalid lead
        "\xE2\x82",         // truncated
        "\xFF",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        Str s = str_from_cstr(bad[i]);
        CHECK(!utf8_valid(s));
        u32 cp;
        bool ok;
        CHECK_EQ(utf8_decode((const u8 *)s.ptr, s.len, &cp, &ok), 1);
        CHECK(!ok);
        CHECK_EQ(cp, UTF8_REPLACEMENT);
    }
    CHECK(utf8_valid(S("")));
    CHECK(utf8_valid(S("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x99\x82")));
    CHECK_EQ(utf8_valid_prefix(S("ab\xFFzz")), 2);
}

TEST(utf8_sanitize_and_counts) {
    Arena *a = arena_new(0);
    Str fixed = utf8_sanitize(a, S("a\xFF"
                                   "b\xE2\x82"));
    CHECK_STR(fixed, S("a\xEF\xBF\xBD"
                       "b\xEF\xBF\xBD\xEF\xBF\xBD"));
    CHECK(utf8_valid(fixed));
    Str s = S("a\xC3\xA9\xF0\x9F\x99\x82"); // a, e-acute, emoji
    CHECK_EQ(utf8_count(s), 3);
    CHECK_EQ(utf8_utf16_len(s), 4);
    arena_free(a);
}

TEST(grapheme_basics) {
    // e + combining acute, family emoji with ZWJ, flag, CRLF, Hangul syllable.
    Str s = S("e\xCC\x81"
              "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7"
              "\xF0\x9F\x87\xAE\xF0\x9F\x87\xB9"
              "\r\n"
              "\xE1\x84\x80\xE1\x85\xA1\xE1\x86\xA8"
              "z");
    usize ends[] = {3, 21, 29, 31, 40, 41};
    usize off = 0;
    for (usize i = 0; i < ARRAY_LEN(ends); i++) {
        off = grapheme_next(s, off);
        CHECK_EQ(off, ends[i]);
    }
    CHECK_EQ(grapheme_count(s), 6);
    CHECK_EQ(grapheme_prev(s, 41), 40);
    CHECK_EQ(grapheme_prev(s, 21), 3);
    CHECK_EQ(grapheme_prev(s, 10), 3); // from inside a cluster
    CHECK_EQ(grapheme_prev(s, 0), 0);
    CHECK_EQ(grapheme_next(s, s.len), s.len);
}

// Cases generated from the Unicode data by tools/gen_unicode.py.
TEST(grapheme_conformance) {
    Arena *a = arena_new(0);
    Str data;
    if (!os_read_file(a, WYE_TEST_DATA_DIR "/grapheme_cases.txt", &data)) {
        CHECK(!"cannot read grapheme_cases.txt");
        arena_free(a);
        return;
    }
    usize cases = 0, failures = 0;
    ByteBuf text = {0};
    Array(usize) expected = {0};
    while (data.len) {
        usize eol = str_find_char(data, '\n');
        Str line = str_sub(data, 0, eol == STR_NPOS ? data.len : eol);
        data = str_sub(data, eol == STR_NPOS ? data.len : eol + 1, data.len);
        if (line.len == 0 || line.ptr[0] == '#') continue;
        array_clear(&text);
        array_clear(&expected);
        usize i = 0;
        while (i < line.len) {
            if (line.ptr[i] == ' ') {
                i++;
            } else if (line.ptr[i] == '|') {
                array_push(&expected, text.len);
                i++;
            } else {
                u32 cp = 0;
                while (i < line.len && line.ptr[i] != ' ') {
                    char c = line.ptr[i++];
                    cp = cp * 16 + (u32)(c <= '9' ? c - '0' : c - 'A' + 10);
                }
                u8 enc[4];
                u32 n = utf8_encode(cp, enc);
                array_append(&text, enc, n);
            }
        }
        array_push(&expected, text.len);
        Str s = {(const char *)text.items, text.len};
        usize off = 0, k = 0;
        bool ok = true;
        while (off < s.len) {
            off = grapheme_next(s, off);
            if (k >= expected.len || expected.items[k] != off) ok = false;
            k++;
        }
        if (k != expected.len) ok = false;
        cases++;
        if (!ok && failures++ < 5) test_fail(__FILE__, __LINE__, "case: %.*s", STR_ARG(line));
    }
    CHECK(cases > 5000);
    CHECK_EQ(failures, 0);
    array_free(&text);
    array_free(&expected);
    arena_free(a);
}

TEST(utf8_case_mapping) {
    CHECK_EQ(unicode_to_upper('a'), 'A');
    CHECK_EQ(unicode_to_lower('Z'), 'z');
    CHECK_EQ(unicode_to_upper(0xE8), 0xC8);   // è
    CHECK_EQ(unicode_to_upper(0xFF), 0x178);  // ÿ
    CHECK_EQ(unicode_to_upper(0x131), 'I');   // dotless i
    CHECK_EQ(unicode_to_upper(0x142), 0x141); // ł, in a run where the capital is odd
    CHECK_EQ(unicode_to_lower(0x141), 0x142);
    CHECK_EQ(unicode_to_upper(0x101), 0x100); // ā
    CHECK_EQ(unicode_to_upper(0x3C2), 0x3A3); // final sigma
    CHECK_EQ(unicode_to_upper(0x44F), 0x42F); // я
    CHECK_EQ(unicode_to_upper(0x451), 0x401); // ё
    CHECK_EQ(unicode_to_upper(0xD7), 0xD7);   // ×
    CHECK_EQ(unicode_to_upper(0xDF), 0xDF);   // ß has no one-letter capital
    CHECK_EQ(unicode_to_lower(0x4E2D), 0x4E2D);
    // Every small letter that has a capital comes back from it.
    for (u32 c = 0; c < 0x500; c++) {
        u32 u = unicode_to_upper(c);
        if (u != c && c != 0x131 && c != 0x17F && c != 0x3C2) CHECK_EQ(unicode_to_lower(u), c);
    }
}

TEST(utf8_case_folding) {
    CHECK_EQ(unicode_fold('A'), 'a');
    CHECK_EQ(unicode_fold('a'), 'a');
    CHECK_EQ(unicode_fold('['), '[');
    CHECK_EQ(unicode_fold(0xC9), 0xE9);     // É
    CHECK_EQ(unicode_fold(0x212A), 'k');    // Kelvin sign
    CHECK_EQ(unicode_fold(0x17F), 's');     // long s
    CHECK_EQ(unicode_fold(0x3A3), 0x3C3);   // Σ
    CHECK_EQ(unicode_fold(0x3C2), 0x3C3);   // ς
    CHECK_EQ(unicode_fold(0x10A0), 0x2D00); // Georgian
    CHECK_EQ(unicode_fold(0x13A0), 0x13A0); // Cherokee folds to its capitals
    CHECK_EQ(unicode_fold(0xAB70), 0x13A0);
    CHECK_EQ(unicode_fold(0x1E921), 0x1E943); // Adlam
    CHECK_EQ(unicode_fold(0x130), 0x130);     // İ has no simple folding
    CHECK_EQ(unicode_fold(0xDF), 0xDF);       // nor ß
    CHECK_EQ(unicode_fold(0x4E2D), 0x4E2D);
    CHECK_EQ(unicode_fold(0x10FFFF), 0x10FFFF);
    u32 out[4];
    u32 n = unicode_fold_sources('k', out, 4);
    CHECK_EQ(n, 2);
    CHECK(n == 2 && ((out[0] == 'K' && out[1] == 0x212A) || (out[0] == 0x212A && out[1] == 'K')));
    CHECK_EQ(unicode_fold_sources(0x3C3, out, 4), 2); // Σ and ς
    CHECK_EQ(unicode_fold_sources('1', out, 4), 0);
    CHECK_EQ(unicode_fold_sources('k', out, 1), 2); // counted, though only one fits
    u32 room[2] = {7, 7};
    unicode_fold_sources('k', room, 1);
    CHECK_EQ(room[1], 7); // nothing written past max
    // Folding twice changes nothing, every code point that folds somewhere is listed as a
    // source of where it goes, and no more than three fold to one.
    for (u32 c = 0; c < 0x110000; c++) {
        if (c >= 0xD800 && c <= 0xDFFF) continue;
        u32 f = unicode_fold(c);
        if (unicode_fold(f) != f) {
            CHECK_EQ(unicode_fold(f), f);
            break;
        }
        if (f == c) continue;
        u32 m = unicode_fold_sources(f, out, 4);
        if (m > 3) { // the regex's classes count on it
            CHECK(m <= 3);
            break;
        }
        bool listed = false;
        for (u32 i = 0; i < m && i < 4; i++) listed |= out[i] == c;
        if (!listed) {
            CHECK(listed);
            break;
        }
    }
    // Where the case mapping knows both cases, folding agrees with the small letter.
    for (u32 c = 0; c < 0x500; c++)
        if (c != 0x130 && c != 0x131 && unicode_to_lower(c) != c)
            CHECK_EQ(unicode_fold(c), unicode_to_lower(c));
}
