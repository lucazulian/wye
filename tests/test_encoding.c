#include "test.h"

#include "base/pool.h"
#include "base/sha256.h"
#include "base/utf8.h"
#include "collab/hosting.h"
#include "platform/os.h"
#include "text/document.h"
#include "text/encoding.h"
#include "workspace/project.h"
#include "workspace/project_search.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char *temp_path(Arena *a, const char *name) {
    const char *dir = getenv("TMPDIR");
    if (!dir || !*dir) dir = "/tmp";
    char *path = str_cstr(a, str_fmt(a, "%s/wye-test-encoding-%d-%s", dir, (int)getpid(), name));
    test_temp_path(path);
    return path;
}

static Str encoded(Arena *a, Encoding e, Str text, bool *ok) {
    ByteBuf out = {0};
    *ok = encoding_encode(&out, e, text);
    Str bytes = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return bytes;
}

static Str doc_text(Arena *a, const Document *doc) {
    return rope_to_str(buf_text(doc->buf), a);
}

TEST(encoding_names_are_found_whatever_their_case) {
    for (u32 e = 0; e < ENCODING_COUNT; e++) {
        Encoding got = ENCODING_COUNT;
        CHECK(encoding_from_name(str_from_cstr(encoding_name((Encoding)e)), &got));
        CHECK_EQ(got, e);
        CHECK(strlen(encoding_label((Encoding)e)) > 0);
    }
    static const struct {
        const char *name;
        Encoding encoding;
    } cases[] = {
        {"UTF-8", ENCODING_UTF8},          {"utf8", ENCODING_UTF8},
        {"UTF-16LE", ENCODING_UTF16LE},    {"utf-16", ENCODING_UTF16LE},
        {"utf16be", ENCODING_UTF16BE},     {"latin1", ENCODING_ISO_8859_1},
        {"Latin-1", ENCODING_ISO_8859_1},  {"iso8859-1", ENCODING_ISO_8859_1},
        {"LATIN2", ENCODING_ISO_8859_2},   {"latin9", ENCODING_ISO_8859_15},
        {"CP1250", ENCODING_WINDOWS_1250}, {"cp1251", ENCODING_WINDOWS_1251},
        {"cp1252", ENCODING_WINDOWS_1252}, {"Windows-1252", ENCODING_WINDOWS_1252},
        {"macintosh", ENCODING_MAC_ROMAN}, {"macroman", ENCODING_MAC_ROMAN},
    };
    for (u32 i = 0; i < ARRAY_LEN(cases); i++) {
        Encoding got = ENCODING_COUNT;
        CHECK(encoding_from_name(str_from_cstr(cases[i].name), &got));
        CHECK_EQ(got, cases[i].encoding);
    }
    Encoding kept = ENCODING_MAC_ROMAN;
    static const char *const unknown[] = {
        "",      "utf",     "utf-8 ", " utf-8",  "latin", "cp1253",   "utf-8x", "utf8 l",
        "atin1", "utf-16l", "cp",     "latin1 ", "l",     "utf8utf8", "xtf-8",  "xatin1"};
    for (u32 i = 0; i < ARRAY_LEN(unknown); i++) {
        CHECK(!encoding_from_name(str_from_cstr(unknown[i]), &kept));
        CHECK_EQ(kept, ENCODING_MAC_ROMAN);
    }
    // An unknown number is UTF-8's name rather than a read past the table.
    CHECK(strcmp(encoding_name(ENCODING_COUNT), "utf-8") == 0);
    CHECK(strcmp(encoding_name((Encoding)-1), "utf-8") == 0);
    CHECK(strcmp(encoding_name(ENCODING_MAC_ROMAN), "mac-roman") == 0);
    CHECK(strcmp(encoding_label(ENCODING_WINDOWS_1252), "Western (Windows 1252)") == 0);
    CHECK(strcmp(encoding_label(ENCODING_COUNT), "UTF-8") == 0);
}

TEST(encoding_kinds_and_marks) {
    CHECK(!encoding_is_single_byte(ENCODING_UTF8));
    CHECK(!encoding_is_single_byte(ENCODING_UTF16LE));
    CHECK(!encoding_is_single_byte(ENCODING_UTF16BE));
    for (u32 e = ENCODING_ISO_8859_1; e < ENCODING_COUNT; e++) {
        CHECK(encoding_is_single_byte((Encoding)e));
        CHECK_EQ(encoding_bom((Encoding)e).len, 0);
    }
    CHECK(!encoding_is_single_byte(ENCODING_COUNT));
    CHECK_STR(encoding_bom(ENCODING_UTF8), S("\xEF\xBB\xBF"));
    CHECK_STR(encoding_bom(ENCODING_UTF16LE), S("\xFF\xFE"));
    CHECK_STR(encoding_bom(ENCODING_UTF16BE), S("\xFE\xFF"));
}

TEST(encoding_detect_reads_marks_then_utf8_then_falls_back) {
    bool bom = false;
    CHECK_EQ(encoding_detect(S("\xEF\xBB\xBFhi"), ENCODING_WINDOWS_1252, &bom), ENCODING_UTF8);
    CHECK(bom);
    CHECK_EQ(encoding_detect(S("\xFF\xFEh\0"), ENCODING_WINDOWS_1252, &bom), ENCODING_UTF16LE);
    CHECK(bom);
    CHECK_EQ(encoding_detect(S("\xFE\xFF\0h"), ENCODING_WINDOWS_1252, &bom), ENCODING_UTF16BE);
    CHECK(bom);
    // A mark alone, and a mark before bytes that are not what it says.
    CHECK_EQ(encoding_detect(S("\xFF\xFE"), ENCODING_WINDOWS_1252, &bom), ENCODING_UTF16LE);
    CHECK(bom);
    CHECK_EQ(encoding_detect(S("\xEF\xBB\xBF\xFF"), ENCODING_WINDOWS_1252, &bom), ENCODING_UTF8);
    CHECK(bom);

    CHECK_EQ(encoding_detect(S(""), ENCODING_WINDOWS_1252, &bom), ENCODING_UTF8);
    CHECK(!bom);
    CHECK_EQ(encoding_detect(S("plain"), ENCODING_ISO_8859_2, &bom), ENCODING_UTF8);
    CHECK(!bom);
    CHECK_EQ(encoding_detect(S("caf\xC3\xA9"), ENCODING_ISO_8859_2, &bom), ENCODING_UTF8);
    CHECK(!bom);
    CHECK_EQ(encoding_detect(S("caf\xE9"), ENCODING_WINDOWS_1252, &bom), ENCODING_WINDOWS_1252);
    CHECK(!bom);
    CHECK_EQ(encoding_detect(S("caf\xE9"), ENCODING_MAC_ROMAN, NULL), ENCODING_MAC_ROMAN);
    // Half a mark is no mark.
    CHECK_EQ(encoding_detect(S("\xEF\xBB"), ENCODING_ISO_8859_1, &bom), ENCODING_ISO_8859_1);
    CHECK(!bom);
    CHECK_EQ(encoding_detect(S("\xFF"), ENCODING_ISO_8859_1, &bom), ENCODING_ISO_8859_1);
    // A fallback that is not single-byte reads the bytes as UTF-8, damaged as they are.
    CHECK_EQ(encoding_detect(S("caf\xE9"), ENCODING_UTF8, NULL), ENCODING_UTF8);
    CHECK_EQ(encoding_detect(S("caf\xE9"), ENCODING_UTF16LE, NULL), ENCODING_UTF8);
    CHECK_EQ(encoding_detect(S("caf\xE9"), ENCODING_UTF16BE, NULL), ENCODING_UTF8);
    CHECK_EQ(encoding_detect(S("caf\xE9"), ENCODING_COUNT, NULL), ENCODING_UTF8);
}

TEST(encoding_detect_tells_utf16_without_a_mark_by_its_zeros) {
    bool bom = true;
    CHECK_EQ(encoding_detect((Str){"h\0i\0", 4}, ENCODING_WINDOWS_1252, &bom), ENCODING_UTF16LE);
    CHECK(!bom);
    CHECK_EQ(encoding_detect((Str){"\0h\0i", 4}, ENCODING_WINDOWS_1252, &bom), ENCODING_UTF16BE);
    CHECK(!bom);
    // The shortest there is.
    CHECK_EQ(encoding_detect((Str){"h\0", 2}, ENCODING_WINDOWS_1252, NULL), ENCODING_UTF16LE);
    CHECK_EQ(encoding_detect((Str){"\0h", 2}, ENCODING_WINDOWS_1252, NULL), ENCODING_UTF16BE);
    // An odd length is not UTF-16, nor is a lone zero byte.
    CHECK_EQ(encoding_detect((Str){"h\0i", 3}, ENCODING_WINDOWS_1252, NULL), ENCODING_UTF8);
    CHECK_EQ(encoding_detect((Str){"\0", 1}, ENCODING_WINDOWS_1252, NULL), ENCODING_UTF8);
    // Zeros on both sides are no text of either order.
    CHECK_EQ(encoding_detect((Str){"\0\0", 2}, ENCODING_WINDOWS_1252, NULL), ENCODING_UTF8);
    CHECK_EQ(encoding_detect((Str){"h\0\0i", 4}, ENCODING_WINDOWS_1252, NULL), ENCODING_UTF8);
    // Exactly half of the high bytes zero passes ("hé" then two Greek letters); one less
    // does not.
    CHECK_EQ(encoding_detect((Str){"h\0\xE9\0\xB1\x03\xB2\x03", 8}, ENCODING_WINDOWS_1252, NULL),
             ENCODING_UTF16LE);
    CHECK_EQ(encoding_detect((Str){"\0h\0\xE9\x03\xB1\x03\xB2", 8}, ENCODING_WINDOWS_1252, NULL),
             ENCODING_UTF16BE);
    CHECK_EQ(encoding_detect((Str){"h\0\xB1\x03\xB2\x03", 6}, ENCODING_WINDOWS_1252, NULL),
             ENCODING_WINDOWS_1252);
    CHECK_EQ(encoding_detect((Str){"\0h\x03\xB1\x03\xB2", 6}, ENCODING_WINDOWS_1252, NULL),
             ENCODING_WINDOWS_1252);
}

TEST(encoding_detect_looks_at_the_first_bytes_only) {
    Arena *a = arena_new(0);
    // UTF-16 for the whole sample, then bytes that are not: the sample decides.
    usize len = ENCODING_UTF16_SAMPLE + 4;
    char *bytes = arena_push(a, len, 1);
    for (usize i = 0; i < len; i++) bytes[i] = i % 2 ? 0 : 'a';
    bytes[ENCODING_UTF16_SAMPLE] = 0; // a zero of the other side, just past the sample
    CHECK_EQ(encoding_detect((Str){bytes, len}, ENCODING_WINDOWS_1252, NULL), ENCODING_UTF16LE);
    bytes[ENCODING_UTF16_SAMPLE - 2] = 0; // and one inside it
    CHECK_EQ(encoding_detect((Str){bytes, len}, ENCODING_WINDOWS_1252, NULL), ENCODING_UTF8);
    // The last pair of the sample counts.
    for (usize i = 0; i < len; i++) bytes[i] = i % 2 ? 'a' : 0;
    CHECK_EQ(encoding_detect((Str){bytes, len}, ENCODING_WINDOWS_1252, NULL), ENCODING_UTF16BE);
    bytes[ENCODING_UTF16_SAMPLE - 1] = 0;
    CHECK_EQ(encoding_detect((Str){bytes, len}, ENCODING_WINDOWS_1252, NULL), ENCODING_UTF8);
    arena_free(a);
}

TEST(encoding_decode_single_byte_tables) {
    Arena *a = arena_new(0);
    static const struct {
        Encoding encoding;
        const char *bytes, *text;
    } cases[] = {
        {ENCODING_ISO_8859_1, "caf\xE9 \xA4 \x80\xFF", "café ¤ \xC2\x80ÿ"},
        {ENCODING_ISO_8859_15, "caf\xE9 \xA4 \xBD\xA6", "café € œŠ"},
        {ENCODING_WINDOWS_1252, "\x80 \x93hi\x94 \xE9 \x81\x9F", "€ “hi” é \xC2\x81Ÿ"},
        {ENCODING_ISO_8859_2, "\xA1\xB3\xF8\xFF", "Ąłř˙"},
        {ENCODING_WINDOWS_1250, "\x8A\x9A\xB9\xF8\x80", "Ššąř€"},
        {ENCODING_WINDOWS_1251, "\xCF\xF0\xE8\xE2\xE5\xF2 \x80\xFF\x98", "Привет Ђя\xC2\x98"},
        {ENCODING_MAC_ROMAN, "\x8E\x80\xDB\xF0\xFF\xA5", "éÄ€\xEF\xA3\xBFˇ•"},
    };
    for (u32 i = 0; i < ARRAY_LEN(cases); i++) {
        bool lossy = true;
        Str text = encoding_decode(a, cases[i].encoding, str_from_cstr(cases[i].bytes), &lossy);
        CHECK_STR(text, str_from_cstr(cases[i].text));
        CHECK(!lossy);
        bool ok;
        CHECK_STR(encoded(a, cases[i].encoding, text, &ok), str_from_cstr(cases[i].bytes));
        CHECK(ok);
    }
    // Every byte of every table has a character of its own, and comes back.
    char all[256];
    for (u32 i = 0; i < 256; i++) all[i] = (char)i;
    for (u32 e = ENCODING_ISO_8859_1; e < ENCODING_COUNT; e++) {
        Str text = encoding_decode(a, (Encoding)e, (Str){all, 256}, NULL);
        CHECK(utf8_valid(text));
        CHECK_EQ(utf8_count(text), 256);
        CHECK(str_find(text, S("\xEF\xBF\xBD")) == STR_NPOS);
        bool ok;
        CHECK_STR(encoded(a, (Encoding)e, text, &ok), ((Str){all, 256}));
        CHECK(ok);
    }
    CHECK_STR(encoding_decode(a, ENCODING_WINDOWS_1252, S(""), NULL), S(""));
    arena_free(a);
}

TEST(encoding_decode_utf8_keeps_valid_text_and_marks_the_rest) {
    Arena *a = arena_new(0);
    Str valid = S("caf\xC3\xA9");
    bool lossy = true;
    Str got = encoding_decode(a, ENCODING_UTF8, valid, &lossy);
    CHECK(got.ptr == valid.ptr && got.len == valid.len); // not copied
    CHECK(!lossy);
    CHECK_STR(encoding_decode(a, ENCODING_UTF8, S("caf\xE9!"), &lossy), S("caf\xEF\xBF\xBD!"));
    CHECK(lossy);
    // An encoding that does not exist reads as UTF-8 does.
    CHECK_STR(encoding_decode(a, ENCODING_COUNT, S("a\xFF"), &lossy), S("a\xEF\xBF\xBD"));
    CHECK(lossy);
    arena_free(a);
}

TEST(encoding_decode_utf16) {
    Arena *a = arena_new(0);
    bool lossy = true;
    // "hé€" and U+1F600, in both orders.
    Str le = (Str){"h\0\xE9\0\xAC\x20\x3D\xD8\x00\xDE", 10};
    Str be = (Str){"\0h\0\xE9\x20\xAC\xD8\x3D\xDE\x00", 10};
    Str text = S("h\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80");
    CHECK_STR(encoding_decode(a, ENCODING_UTF16LE, le, &lossy), text);
    CHECK(!lossy);
    lossy = true;
    CHECK_STR(encoding_decode(a, ENCODING_UTF16BE, be, &lossy), text);
    CHECK(!lossy);
    bool ok;
    CHECK_STR(encoded(a, ENCODING_UTF16LE, text, &ok), le);
    CHECK(ok);
    CHECK_STR(encoded(a, ENCODING_UTF16BE, text, &ok), be);
    CHECK(ok);
    // The edges of the planes and of the surrogates.
    Str edges = S("\xEF\xBF\xBF\xF0\x90\x80\x80\xF4\x8F\xBF\xBF\xED\x9F\xBF\xEE\x80\x80");
    Str edges_le = (Str){"\xFF\xFF\x00\xD8\x00\xDC\xFF\xDB\xFF\xDF\xFF\xD7\x00\xE0", 14};
    CHECK_STR(encoded(a, ENCODING_UTF16LE, edges, &ok), edges_le);
    CHECK_STR(encoding_decode(a, ENCODING_UTF16LE, edges_le, &lossy), edges);
    CHECK(!lossy);
    // U+FFFD written in the file is a character like another.
    CHECK_STR(encoding_decode(a, ENCODING_UTF16LE, (Str){"\xFD\xFF", 2}, &lossy),
              S("\xEF\xBF\xBD"));
    CHECK(!lossy);
    CHECK_STR(encoding_decode(a, ENCODING_UTF16LE, S(""), &lossy), S(""));
    CHECK(!lossy);

    static const struct {
        const char *bytes;
        usize len;
        const char *text;
    } damaged[] = {
        {"a\0b", 3, "a\xEF\xBF\xBD"},    // a last odd byte
        {"b", 1, "\xEF\xBF\xBD"},        // nothing but one
        {"\x3D\xD8", 2, "\xEF\xBF\xBD"}, // a high half at the end
        {"\x3D\xD8"
         "a\0",
         4,
         "\xEF\xBF\xBD"
         "a"}, // a high half before a letter
        {"\x00\xDE"
         "a\0",
         4,
         "\xEF\xBF\xBD"
         "a"},                                                           // a low half first
        {"\x3D\xD8\x3D\xD8\x00\xDE", 6, "\xEF\xBF\xBD\xF0\x9F\x98\x80"}, // high, then a pair
        {"\x00\xDC", 2, "\xEF\xBF\xBD"},                                 // the first low half
        {"\xFF\xDF", 2, "\xEF\xBF\xBD"},                                 // the last low half
        {"\x00\xD8\xFF\xDB", 4, "\xEF\xBF\xBD\xEF\xBF\xBD"},             // two high halves
        {"\xFF\xDB"
         "a",
         3, "\xEF\xBF\xBD\xEF\xBF\xBD"}, // a high half and an odd byte
        {"\x00\xD8", 2, "\xEF\xBF\xBD"}, // the first high half
        // The unit before the high halves is a character, and takes no low half.
        {"\xFF\xD7\x00\xDC", 4, "\xED\x9F\xBF\xEF\xBF\xBD"},
        {"\x00\xDC\x00\xDC", 4, "\xEF\xBF\xBD\xEF\xBF\xBD"}, // two low halves
        // The unit after the low halves is a character, and completes nothing.
        {"\x3D\xD8\x00\xE0", 4, "\xEF\xBF\xBD\xEE\x80\x80"},
    };
    for (u32 i = 0; i < ARRAY_LEN(damaged); i++) {
        lossy = false;
        Str got =
            encoding_decode(a, ENCODING_UTF16LE, (Str){damaged[i].bytes, damaged[i].len}, &lossy);
        CHECK_STR(got, str_from_cstr(damaged[i].text));
        CHECK(lossy);
    }
    // A high half and an odd byte at the very end of an allocation: nothing is read past it.
    char *exact = malloc(3);
    memcpy(exact,
           "\xFF\xDB"
           "a",
           3);
    CHECK_STR(encoding_decode(a, ENCODING_UTF16LE, (Str){exact, 3}, &lossy),
              S("\xEF\xBF\xBD\xEF\xBF\xBD"));
    free(exact);
    arena_free(a);
}

TEST(encoding_encode_refuses_what_it_cannot_write) {
    Arena *a = arena_new(0);
    CHECK_EQ(encoding_unencodable(ENCODING_ISO_8859_1, S("caf\xC3\xA9 \xC3\xBF")), STR_NPOS);
    CHECK_EQ(encoding_unencodable(ENCODING_ISO_8859_1, S("")), STR_NPOS);
    // The euro, U+0100 (the first past Latin-1) and a character of four bytes.
    CHECK_EQ(encoding_unencodable(ENCODING_ISO_8859_1, S("ab\xE2\x82\xAC")), 2);
    CHECK_EQ(encoding_unencodable(ENCODING_ISO_8859_1, S("\xC3\xBF\xC4\x80")), 2);
    CHECK_EQ(encoding_unencodable(ENCODING_ISO_8859_1, S("a\xF0\x9F\x98\x80")), 1);
    CHECK_EQ(encoding_unencodable(ENCODING_WINDOWS_1252, S("ab\xE2\x82\xAC")), STR_NPOS);
    CHECK_EQ(encoding_unencodable(ENCODING_WINDOWS_1252, S("\xE2\x82\xAC\xC4\x85")), 3);
    CHECK_EQ(encoding_unencodable(ENCODING_ISO_8859_15, S("\xC2\xA4")), 0); // ¤ gave way to €
    CHECK_EQ(encoding_unencodable(ENCODING_ISO_8859_2, S("\xC4\x84z\xC3\xA5")), 3);
    // The first and the last character of a table are found.
    CHECK_EQ(encoding_unencodable(ENCODING_WINDOWS_1251, S("\xD0\x82\xD1\x8F")), STR_NPOS);
    CHECK_EQ(encoding_unencodable(ENCODING_MAC_ROMAN, S("\xC3\x84\xCB\x87")), STR_NPOS);
    // The Unicode encodings write every character.
    CHECK_EQ(encoding_unencodable(ENCODING_UTF8, S("a\xF0\x9F\x98\x80\xE2\x82\xAC")), STR_NPOS);
    CHECK_EQ(encoding_unencodable(ENCODING_UTF16LE, S("a\xF0\x9F\x98\x80")), STR_NPOS);
    CHECK_EQ(encoding_unencodable(ENCODING_UTF16BE, S("a\xF0\x9F\x98\x80")), STR_NPOS);
    // Bytes that are not UTF-8 are written by none.
    for (u32 e = 0; e < ENCODING_COUNT; e++)
        CHECK_EQ(encoding_unencodable((Encoding)e, S("ab\xFFz")), 2);
    // The first byte that is not ASCII starts no character.
    CHECK_EQ(encoding_unencodable(ENCODING_UTF8, S("a\x80")), 1);
    // A character cut short by the end of an allocation: nothing is read past it.
    char *cut = malloc(2);
    memcpy(cut, "a\xC3", 2);
    CHECK_EQ(encoding_unencodable(ENCODING_UTF8, (Str){cut, 2}), 1);
    free(cut);

    ByteBuf out = {0};
    array_push(&out, (u8)'>');
    CHECK(!encoding_encode(&out, ENCODING_ISO_8859_1, S("ab\xE2\x82\xAC")));
    CHECK_EQ(out.len, 1); // nothing appended
    CHECK(!encoding_encode(&out, ENCODING_UTF8, S("ab\xFF")));
    CHECK(!encoding_encode(&out, ENCODING_UTF16LE, S("ab\xFF")));
    CHECK_EQ(out.len, 1);
    CHECK(encoding_encode(&out, ENCODING_ISO_8859_1, S("\xC3\xA9")));
    CHECK(encoding_encode(&out, ENCODING_UTF8, S("\xC3\xA9")));
    CHECK(encoding_encode(&out, ENCODING_COUNT, S("z"))); // an unknown one writes UTF-8
    CHECK(encoding_encode(&out, ENCODING_UTF8, S("")));
    CHECK_STR(((Str){(const char *)out.items, out.len}), S(">\xE9\xC3\xA9z"));
    array_free(&out);
    arena_free(a);
}

// --- documents ------------------------------------------------------------------------

TEST(encoding_document_opens_edits_and_saves_latin1) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "latin1.txt");
    CHECK(os_write_file(path, S("caf\xE9\r\nna\xEFve\r\n")));
    Document *doc = doc_open_as(1, path, ENCODING_ISO_8859_1);
    CHECK(doc != NULL);
    if (!doc) return;
    CHECK_EQ(doc->encoding, ENCODING_ISO_8859_1);
    CHECK_EQ(doc->fallback, ENCODING_ISO_8859_1);
    CHECK(!doc->has_bom && !doc->lossy && !doc->encoding_chosen);
    CHECK_EQ(doc->line_ending, LINE_ENDING_CRLF);
    CHECK_STR(doc_text(a, doc), S("café\nnaïve\n"));
    CHECK(!doc_is_dirty(doc));
    CHECK(!doc_unencodable(doc, NULL));

    buf_edit(doc->buf, 0, 0, S("Æ "));
    CHECK(doc_save(doc, NULL));
    Str data;
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, S("\xC6 caf\xE9\r\nna\xEFve\r\n"));
    CHECK(!doc_is_dirty(doc));

    // A character Latin-1 has no byte for: the save is refused and the file is as it was.
    buf_edit(doc->buf, 3, 3, S("€"));
    u32 at = 99;
    CHECK(doc_unencodable(doc, &at));
    CHECK_EQ(at, 3); // an offset in the buffer's text: after "Æ ", three bytes of UTF-8
    CHECK(!doc_save(doc, NULL));
    CHECK(doc_is_dirty(doc));
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, S("\xC6 caf\xE9\r\nna\xEFve\r\n"));
    // Windows 1252 has the euro.
    doc_set_encoding(doc, ENCODING_WINDOWS_1252, true);
    CHECK(doc->encoding_chosen);
    CHECK(!doc->has_bom); // no mark exists for it
    CHECK(!doc_unencodable(doc, &at));
    CHECK_EQ(at, 3); // left alone
    CHECK(doc_save(doc, NULL));
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, S("\xC6 \x80"
                      "caf\xE9\r\nna\xEFve\r\n"));
    doc_free(doc);
    os_remove_file(path);
    arena_free(a);
}

TEST(encoding_document_falls_back_as_told) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "fallback.txt");
    CHECK(os_write_file(path, S("\x80 \xA4\n")));
    Document *doc = doc_open(1, path); // Windows 1252 unless told
    CHECK_EQ(doc->encoding, ENCODING_WINDOWS_1252);
    CHECK_EQ(doc->fallback, ENCODING_FALLBACK_DEFAULT);
    CHECK_STR(doc_text(a, doc), S("€ ¤\n"));
    doc_free(doc);
    doc = doc_open_as(1, path, ENCODING_ISO_8859_15);
    CHECK_EQ(doc->encoding, ENCODING_ISO_8859_15);
    CHECK_STR(doc_text(a, doc), S("\xC2\x80 €\n"));
    CHECK(!doc->lossy);
    doc_free(doc);
    doc = doc_open_as(1, path, ENCODING_UTF8); // as it was before encodings: replaced
    CHECK_EQ(doc->encoding, ENCODING_UTF8);
    CHECK(doc->lossy);
    CHECK_STR(doc_text(a, doc), S("\xEF\xBF\xBD \xEF\xBF\xBD\n"));
    doc_free(doc);
    // A new document is UTF-8, and falls back as the default says once it has a file.
    doc = doc_new(1);
    CHECK_EQ(doc->encoding, ENCODING_UTF8);
    CHECK_EQ(doc->fallback, ENCODING_FALLBACK_DEFAULT);
    CHECK(!doc->has_bom && !doc->encoding_chosen);
    doc_free(doc);
    CHECK_STR(doc_decode(a, S("\xEF\xBB\xBF\xE9\r\n"), ENCODING_ISO_8859_1), S("\xEF\xBF\xBD\n"));
    CHECK_STR(doc_decode(a, S("\xE9\r\n"), ENCODING_ISO_8859_1), S("é\n"));
    CHECK_STR(doc_decode(a, S("\xA4"), ENCODING_ISO_8859_15), S("€"));
    CHECK_STR(doc_decode_as(a, S("\xC3\xA9\r\n"), ENCODING_ISO_8859_1), S("Ã©\n"));
    CHECK_STR(doc_decode_as(a, (Str){"\xFF\xFEh\0\r\0\n\0", 8}, ENCODING_UTF16LE), S("h\n"));
    CHECK_STR(doc_decode_as(a, (Str){"\xFF\xFEh\0", 4}, ENCODING_ISO_8859_1), S("ÿþh\0"));
    os_remove_file(path);
    arena_free(a);
}

TEST(encoding_document_reads_and_writes_utf16) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "utf16.txt");
    // With a mark, CRLF line endings: "hé\r\n€\r\n".
    Str le = (Str){"\xFF\xFEh\0\xE9\0\r\0\n\0\xAC\x20\r\0\n\0", 16};
    CHECK(os_write_file(path, le));
    Document *doc = doc_open(1, path);
    CHECK_EQ(doc->encoding, ENCODING_UTF16LE);
    CHECK(doc->has_bom && !doc->lossy);
    CHECK_EQ(doc->line_ending, LINE_ENDING_CRLF);
    CHECK_STR(doc_text(a, doc), S("hé\n€\n"));
    buf_edit(doc->buf, 0, 1, S("H"));
    CHECK(doc_save(doc, NULL));
    Str data;
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, ((Str){"\xFF\xFEH\0\xE9\0\r\0\n\0\xAC\x20\r\0\n\0", 16}));
    // The other order, as another file, with the mark that goes with it.
    char *other = temp_path(a, "utf16be.txt");
    doc_set_encoding(doc, ENCODING_UTF16BE, true);
    CHECK(doc->has_bom);
    CHECK(doc_save(doc, other));
    CHECK(os_read_file(a, other, &data));
    CHECK_STR(data, ((Str){"\xFE\xFF\0H\0\xE9\0\r\0\n\x20\xAC\0\r\0\n", 16}));
    doc_free(doc);

    // Without a mark: told by its zeros, and written back without one.
    CHECK(os_write_file(path, (Str){"\0h\0i\0\n", 6}));
    doc = doc_open(1, path);
    CHECK_EQ(doc->encoding, ENCODING_UTF16BE);
    CHECK(!doc->has_bom);
    CHECK_EQ(doc->line_ending, LINE_ENDING_LF);
    CHECK_STR(doc_text(a, doc), S("hi\n"));
    buf_edit(doc->buf, 2, 2, S("!"));
    CHECK(doc_save(doc, NULL));
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, ((Str){"\0h\0i\0!\0\n", 8}));
    doc_free(doc);

    // Half a pair: read with a replacement, and said so.
    CHECK(os_write_file(path, (Str){"\xFF\xFE\x3D\xD8", 4}));
    doc = doc_open(1, path);
    CHECK_EQ(doc->encoding, ENCODING_UTF16LE);
    CHECK(doc->lossy);
    CHECK_STR(doc_text(a, doc), S("\xEF\xBF\xBD"));
    doc_free(doc);
    os_remove_file(path);
    os_remove_file(other);
    arena_free(a);
}

TEST(encoding_document_utf8_marks_survive) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "bom.txt");
    CHECK(os_write_file(path, S("\xEF\xBB\xBFhé\n")));
    Document *doc = doc_open(1, path);
    CHECK_EQ(doc->encoding, ENCODING_UTF8);
    CHECK(doc->has_bom);
    CHECK(doc_save(doc, NULL));
    Str data;
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, S("\xEF\xBB\xBFhé\n"));
    doc_set_encoding(doc, ENCODING_UTF8, false);
    CHECK(doc_save(doc, NULL));
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, S("hé\n"));
    doc_set_encoding(doc, ENCODING_UTF8, true);
    CHECK(doc_save(doc, NULL));
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, S("\xEF\xBB\xBFhé\n"));
    doc_free(doc);
    os_remove_file(path);
    arena_free(a);
}

TEST(encoding_document_reopens_as_another) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "reopen.txt");
    // Cyrillic in Windows 1251, which Windows 1252 reads as accented letters.
    CHECK(os_write_file(path, S("\xCF\xF0\xE8\xE2\xE5\xF2\n")));
    Document *doc = doc_open(1, path);
    CHECK_EQ(doc->encoding, ENCODING_WINDOWS_1252);
    CHECK_STR(doc_text(a, doc), S("Ïðèâåò\n"));
    CHECK(doc_reload_as(doc, ENCODING_WINDOWS_1251));
    CHECK_EQ(doc->encoding, ENCODING_WINDOWS_1251);
    CHECK(doc->encoding_chosen && !doc->lossy && !doc_is_dirty(doc));
    CHECK_STR(doc_text(a, doc), S("Привет\n"));
    // The choice stays when the file changes on disk and is read again.
    CHECK(os_write_file(path, S("\xCF\xF0\xE8\n")));
    CHECK(doc_reload(doc));
    CHECK_EQ(doc->encoding, ENCODING_WINDOWS_1251);
    CHECK_STR(doc_text(a, doc), S("При\n"));
    // Even for bytes that would have been detected as something else.
    CHECK(os_write_file(path, S("plain\n")));
    CHECK(doc_reload(doc));
    CHECK_EQ(doc->encoding, ENCODING_WINDOWS_1251);
    // As UTF-8 the bytes are damaged.
    CHECK(os_write_file(path, S("\xCF\xF0\n")));
    CHECK(doc_reload_as(doc, ENCODING_UTF8));
    CHECK(doc->lossy && !doc->has_bom);
    CHECK_STR(doc_text(a, doc), S("\xEF\xBF\xBD\xEF\xBF\xBD\n"));
    // A mark is taken off when it is the chosen encoding's, and is text otherwise.
    CHECK(os_write_file(path, S("\xEF\xBB\xBFx")));
    CHECK(doc_reload_as(doc, ENCODING_UTF8));
    CHECK(doc->has_bom && !doc->lossy);
    CHECK_STR(doc_text(a, doc), S("x"));
    CHECK(doc_reload_as(doc, ENCODING_WINDOWS_1252));
    CHECK(!doc->has_bom);
    CHECK_STR(doc_text(a, doc), S("ï»¿x"));
    CHECK(doc_reload_as(doc, ENCODING_UTF16LE));
    CHECK(!doc->has_bom); // the mark's bytes are two units of text like the others
    // A file that cannot be read leaves the document as it was.
    os_remove_file(path);
    CHECK(!doc_reload_as(doc, ENCODING_MAC_ROMAN));
    CHECK_EQ(doc->encoding, ENCODING_UTF16LE);
    CHECK(doc->encoding_chosen);
    doc_free(doc);
    // Also one whose encoding was only detected.
    CHECK(os_write_file(path, S("x")));
    doc = doc_open(1, path);
    os_remove_file(path);
    CHECK(!doc_reload_as(doc, ENCODING_MAC_ROMAN));
    CHECK_EQ(doc->encoding, ENCODING_UTF8);
    CHECK(!doc->encoding_chosen);
    doc_free(doc);
    // A document with no file has nothing to read.
    doc = doc_new(1);
    CHECK(!doc_reload_as(doc, ENCODING_MAC_ROMAN));
    CHECK_EQ(doc->encoding, ENCODING_UTF8);
    doc_free(doc);
    arena_free(a);
}

TEST(encoding_document_loaded_in_the_background) {
    Arena *a = arena_new(0);
    ThreadPool *pool = pool_new(2);
    char *path = temp_path(a, "bg.txt");
    CHECK(os_write_file(path, S("\xA4 one\r\ntwo\r\n")));
    FileInfo info = os_file_info(path);
    Document *doc = doc_new_loading(1, path, info.size, info.mtime_ns);
    DocLoad *load = doc_load_new(path, 3, ENCODING_ISO_8859_15);
    doc_load_start(load, pool);
    pool_wait_idle(pool);
    pool_run_main(pool);
    CHECK(doc_load_finish(load, doc));
    doc_load_free(load);
    CHECK_EQ(doc->encoding, ENCODING_ISO_8859_15);
    CHECK_EQ(doc->fallback, ENCODING_ISO_8859_15);
    CHECK_EQ(doc->line_ending, LINE_ENDING_CRLF);
    CHECK_STR(doc_text(a, doc), S("€ one\ntwo\n"));
    CHECK(doc_save(doc, NULL));
    Str data;
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, S("\xA4 one\r\ntwo\r\n"));
    doc_free(doc);
    pool_free(pool);
    os_remove_file(path);
    arena_free(a);
}

TEST(encoding_project_search_reads_files_as_documents_do) {
    Arena *a = arena_new(0);
    char *root = str_cstr(a, str_fmt(a, "/tmp/wye-psearch-encoding-%d", (int)getpid()));
    test_temp_path(root);
    mkdir(root, 0755);
    char *latin = str_cstr(a, str_fmt(a, "%s/a-latin.txt", root));
    char *utf16 = str_cstr(a, str_fmt(a, "%s/b-utf16.txt", root));
    char *utf8 = str_cstr(a, str_fmt(a, "%s/c-utf8.txt", root));
    char *binary = str_cstr(a, str_fmt(a, "%s/d-binary.txt", root));
    os_write_file(latin, S("un caf\xE9\n"));
    os_write_file(utf16, (Str){"\xFF\xFE"
                               "c\0a\0f\0\xE9\0",
                               10});
    os_write_file(utf8, S("le café\n"));
    os_write_file(binary, (Str){"caf\xE9\0\0\0", 7});
    ThreadPool *pool = pool_new(2);
    ProjectSnapshot *snap = project_scan(root);
    for (int pass = 0; pass < 2; pass++) {
        // With UTF-8 as the fallback, the Latin-1 file is no text and is left out.
        Encoding fallback = pass ? ENCODING_UTF8 : ENCODING_WINDOWS_1252;
        ProjectSearch *ps =
            psearch_start(pool, snap, search_new(S("café"), 0, NULL), S(""), NULL, 0, fallback);
        u32 files = 0;
        while (!psearch_done(ps)) {
            FileHits f;
            if (!psearch_next(ps, &f)) {
                os_sleep_ms(1);
                continue;
            }
            files++;
            CHECK(str_find(f.path, S("binary")) == STR_NPOS);
            CHECK_EQ(f.hits.len, 1);
            CHECK(f.doc != NULL);
            if (f.doc && str_ends_with(f.path, S("a-latin.txt"))) {
                CHECK_EQ(f.doc->encoding, ENCODING_WINDOWS_1252);
                CHECK_EQ(f.hits.items[0].start, 3);
            }
            if (f.doc && str_ends_with(f.path, S("b-utf16.txt"))) {
                CHECK_EQ(f.doc->encoding, ENCODING_UTF16LE);
                CHECK_EQ(f.hits.items[0].start, 0);
            }
            doc_free(f.doc);
            array_free(&f.hits);
        }
        CHECK_EQ(files, pass ? 2 : 3);
        psearch_free(ps);
    }
    project_snapshot_free(snap);
    pool_free(pool);
    os_remove_file(latin);
    os_remove_file(utf16);
    os_remove_file(utf8);
    os_remove_file(binary);
    rmdir(root);
    arena_free(a);
}

// The upper half of every table, as the text it reads to, against the hash of what Python's
// codecs give for the same bytes (the bytes an encoding leaves undefined read as the control
// character of the same number, as the WHATWG indexes have them).
TEST(encoding_tables_are_the_published_ones) {
    Arena *a = arena_new(0);
    static const struct {
        Encoding encoding;
        const char *sha256;
    } tables[] = {
        {ENCODING_ISO_8859_1, "96bf4cbcfe6fe5e989c7e02f2b5a4621879eabd6bb4689b133a5f05b7a77c64d"},
        {ENCODING_ISO_8859_2, "da4d3b2f8f06435d745a9ba3986ec349ffd4f0b3d76b8bbf2a294ab1766bb092"},
        {ENCODING_ISO_8859_15, "b9a4a2394ee585527d5f38c21d3801da923c0b26b9e2caf9d6c5f443e283cdaa"},
        {ENCODING_WINDOWS_1250, "52665a0c49e77322078adee42a1ae0be89476bc8df0cd26f14d28628d103642e"},
        {ENCODING_WINDOWS_1251, "153baf169d84e2698c2bd4d34a0b0edd382fa0dfe4d0e43d04ac3e75b2b3510e"},
        {ENCODING_WINDOWS_1252, "9ba654722668eee979b3e1b274ff8bcbb1f6b48bb85cbec5ec71309a7da35477"},
        {ENCODING_MAC_ROMAN, "94dcdcc19412eb4810dbe4b212c44329c25f980a8d29e8280a8acdaee5f39ff3"},
    };
    char high[128];
    for (u32 i = 0; i < 128; i++) high[i] = (char)(0x80 + i);
    u32 seen = 0;
    for (u32 i = 0; i < ARRAY_LEN(tables); i++) {
        Str text = encoding_decode(a, tables[i].encoding, (Str){high, 128}, NULL);
        Sha256 sha;
        char hex[65];
        sha256_init(&sha);
        sha256_update(&sha, text.ptr, text.len);
        sha256_finish(&sha, hex);
        CHECK_STR(str_from_cstr(hex), str_from_cstr(tables[i].sha256));
        seen |= 1u << tables[i].encoding;
    }
    // Every single-byte encoding is in the list above.
    for (u32 e = 0; e < ENCODING_COUNT; e++)
        CHECK_EQ((seen >> e) & 1, encoding_is_single_byte((Encoding)e));
    // The lower half is ASCII in all of them.
    char low[128];
    for (u32 i = 0; i < 128; i++) low[i] = (char)i;
    for (u32 e = 0; e < ENCODING_COUNT; e++) {
        if (!encoding_is_single_byte((Encoding)e)) continue;
        CHECK_STR(encoding_decode(a, (Encoding)e, (Str){low, 128}, NULL), ((Str){low, 128}));
    }
    arena_free(a);
}

// A folder shared without a window gives guests the text of a Latin-1 file, saves it as it
// came, and says why when a guest typed what the file's encoding cannot write.
TEST(encoding_project_host_serves_and_saves_a_latin1_file) {
    char dir[] = "/tmp/wye-host-encoding-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    char file[160], error[160] = "";
    snprintf(file, sizeof file, "%s/a.txt", dir);
    CHECK(os_write_file(file, S("caf\xE9\n")));
    ProjectHost *p = project_host_new(dir, false);
    CHECK(p != NULL);
    if (!p) return;
    SessionHostOps ops = project_host_ops(p);
    Arena *a = arena_new(0);
    Buffer *buf = ops.open(ops.user, S("a.txt"), error, sizeof error);
    CHECK(buf != NULL);
    if (buf) {
        CHECK_STR(rope_to_str(buf_text(buf), a), S("café\n"));
        buf_edit(buf, 0, 0, S("É"));
        CHECK(ops.save(ops.user, S("a.txt"), buf, error, sizeof error));
        Str disk;
        CHECK(os_read_file(a, file, &disk));
        CHECK_STR(disk, S("\xC9"
                          "caf\xE9\n"));

        buf_edit(buf, 0, 0, S("Ω"));
        error[0] = 0;
        CHECK(!ops.save(ops.user, S("a.txt"), buf, error, sizeof error));
        CHECK(strstr(error, "windows-1252") != NULL);
        CHECK(ops.dirty(ops.user, S("a.txt"), buf));
        // Nor does saving everything write it.
        ops.release(ops.user, S("a.txt"), buf);
        HostSaved all = project_host_save_all(p, S(""));
        CHECK_EQ(all.saved, 0); // and it is not counted as saved
        CHECK_EQ(all.lost, 1);
        CHECK(os_read_file(a, file, &disk));
        CHECK_STR(disk, S("\xC9"
                          "caf\xE9\n"));
    }
    project_host_free(p);
    arena_free(a);
    unlink(file);
    rmdir(dir);
}
