#include "test.h"
#include "zip_writer.h"

#include "base/inflate.h"
#include "base/zip.h"
#include "platform/os.h"

static Str read_fixture(Arena *a, const char *name) {
    Str data = S("");
    CHECK(os_read_file(a, str_cstr(a, str_fmt(a, WYE_TEST_DATA_DIR "/office/%s", name)), &data));
    return data;
}

TEST(zip_crc32_matches_the_check_value) {
    CHECK_EQ(zip_crc32(0, "123456789", 9), 0xcbf43926u);
    CHECK_EQ(zip_crc32(0, "", 0), 0u);
    // Continued in two calls, the same as in one.
    CHECK_EQ(zip_crc32(zip_crc32(0, "1234", 4), "56789", 5), 0xcbf43926u);
}

TEST(zip_reads_stored_and_deflated_entries) {
    Arena *a = arena_new(0);
    ZipWriter w = {0};
    zw_add(&w, "a.txt", S("hello"), false);
    zw_add(&w, "dir/", S(""), false);
    zw_add(&w, "dir/b.txt", S("abcabcabcabcabcabcabc and more abcabc"), true);
    zw_add(&w, "empty", S(""), true);
    Zip z;
    Str error = S("");
    CHECK(zip_open(&z, a, zw_finish(&w), &error));
    CHECK_EQ(z.count, 4u);
    CHECK_STR(z.entries[0].name, S("a.txt"));
    CHECK_EQ(z.entries[0].method, 0);
    CHECK_EQ(z.entries[2].method, 8);
    CHECK_EQ(z.entries[2].size, 37u);
    CHECK(z.entries[2].packed < 37u);
    CHECK(zip_entry_is_dir(&z.entries[1]));
    CHECK(!zip_entry_is_dir(&z.entries[0]));
    CHECK(!zip_entry_encrypted(&z.entries[0]));
    CHECK_STR(zip_entry_time(a, &z.entries[0]), S("2024-03-15 12:00"));
    Str out;
    CHECK(zip_read(&z, zip_find(&z, S("a.txt")), a, 100, &out, &error));
    CHECK_STR(out, S("hello"));
    CHECK(zip_read(&z, zip_find(&z, S("dir/b.txt")), a, 100, &out, &error));
    CHECK_STR(out, S("abcabcabcabcabcabcabc and more abcabc"));
    CHECK(zip_read(&z, zip_find(&z, S("empty")), a, 100, &out, &error));
    CHECK_EQ(out.len, 0u);
    CHECK_EQ(z.inflated, 42u);
    CHECK(!zip_find(&z, S("missing")));
    CHECK(!zip_find(&z, S("a.tx")));
    zw_free(&w);
    arena_free(a);
}

TEST(zip_reads_deflate_in_several_and_stored_blocks) {
    Arena *a = arena_new(0);
    Str text = S("The quick brown fox jumps over the lazy dog. The quick brown fox again.");
    for (int stored = 0; stored < 2; stored++) {
        ZipWriter w = {.block_len = 10, .stored_blocks = stored};
        zw_add(&w, "t", text, true);
        Zip z;
        Str error, out;
        CHECK(zip_open(&z, a, zw_finish(&w), &error));
        CHECK(zip_read(&z, &z.entries[0], a, 1000, &out, &error));
        CHECK_STR(out, text);
        zw_free(&w);
    }
    arena_free(a);
}

TEST(zip_reads_an_archive_made_by_zlib) {
    // Made by Python's zipfile at level 9: dynamic Huffman codes, which the writer of these
    // tests does not make. tools/make_office_fixtures.py.
    Arena *a = arena_new(0);
    Zip z;
    Str error, out;
    CHECK(zip_open(&z, a, read_fixture(a, "mixed.zip"), &error));
    const ZipEntry *e = zip_find(&z, S("notes/long.txt"));
    CHECK(e != NULL);
    if (e) {
        CHECK_EQ(e->method, 8);
        CHECK(zip_read(&z, e, a, MB(1), &out, &error));
        CHECK(str_starts_with(out, S("line 0000 of a long text")));
        CHECK_EQ(out.len, e->size);
    }
    arena_free(a);
}

TEST(zip_reads_zip64_records) {
    Arena *a = arena_new(0);
    ZipWriter w = {.zip64 = true};
    zw_add(&w, "one", S("first entry"), true);
    zw_add(&w, "two", S("second"), false);
    Zip z;
    Str error, out;
    CHECK(zip_open(&z, a, zw_finish(&w), &error));
    CHECK_EQ(z.count, 2u);
    CHECK_EQ(z.entries[1].size, 6u);
    CHECK(z.entries[1].offset > 0);
    CHECK(zip_read(&z, &z.entries[1], a, 100, &out, &error));
    CHECK_STR(out, S("second"));
    CHECK(zip_read(&z, &z.entries[0], a, 100, &out, &error));
    CHECK_STR(out, S("first entry"));
    zw_free(&w);
    arena_free(a);
}

TEST(zip_finds_the_end_record_before_a_comment) {
    Arena *a = arena_new(0);
    ZipWriter w = {0};
    zw_add(&w, "x", S("y"), false);
    // A comment that holds the end record's signature does not fool the search.
    Zip z;
    Str error, out;
    CHECK(zip_open(&z, a, zw_finish_with_comment(&w, S("PK\5\6 a comment")), &error));
    CHECK_EQ(z.count, 1u);
    CHECK(zip_read(&z, &z.entries[0], a, 10, &out, &error));
    CHECK_STR(out, S("y"));
    zw_free(&w);
    arena_free(a);
}

TEST(zip_opens_an_empty_archive) {
    Arena *a = arena_new(0);
    ZipWriter w = {0};
    Str data = zw_finish(&w);
    CHECK(zip_is(data));
    Zip z;
    Str error;
    CHECK(zip_open(&z, a, data, &error));
    CHECK_EQ(z.count, 0u);
    zw_free(&w);
    arena_free(a);
}

TEST(zip_is_tells_by_the_first_bytes) {
    CHECK(zip_is(S("PK\3\4rest")));
    CHECK(!zip_is(S("PK\3")));
    CHECK(!zip_is(S("%PDF-1.7")));
    CHECK(!zip_is(S("PK\5\6")));
}

TEST(zip_refuses_what_it_does_not_read) {
    Arena *a = arena_new(0);
    ZipWriter w = {0};
    zw_add_with(&w, "secret", S("abc"), 0, 1);
    zw_add_with(&w, "lzma", S("abc"), 14, 0);
    zw_add(&w, "big", S("0123456789"), false);
    Zip z;
    Str error = S(""), out;
    CHECK(zip_open(&z, a, zw_finish(&w), &error));
    CHECK(zip_entry_encrypted(&z.entries[0]));
    CHECK(!zip_read(&z, &z.entries[0], a, 100, &out, &error));
    CHECK_STR(error, S("it is encrypted"));
    CHECK(!zip_read(&z, &z.entries[1], a, 100, &out, &error));
    CHECK_STR(error, S("it is compressed in a way other than DEFLATE"));
    CHECK(!zip_read(&z, &z.entries[2], a, 9, &out, &error));
    CHECK_STR(error, S("it is too large"));
    CHECK(zip_read(&z, &z.entries[2], a, 10, &out, &error));
    // What one archive inflates to is bounded across reads.
    z.inflated = ZIP_MAX_TOTAL - 9;
    CHECK(!zip_read(&z, &z.entries[2], a, 100, &out, &error));
    CHECK_STR(error, S("the archive inflates to too much"));
    z.inflated = ZIP_MAX_TOTAL - 10;
    CHECK(zip_read(&z, &z.entries[2], a, 100, &out, &error));
    zw_free(&w);
    arena_free(a);
}

static void put32(u8 *p, u32 v) {
    p[0] = (u8)v, p[1] = (u8)(v >> 8), p[2] = (u8)(v >> 16), p[3] = (u8)(v >> 24);
}

TEST(zip_refuses_sizes_that_lie) {
    Arena *a = arena_new(0);
    ZipWriter w = {0};
    zw_add(&w, "d", S("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"), true);
    zw_add(&w, "s", S("stored"), false);
    zw_finish(&w);
    Zip z;
    Str error = S(""), out;
    Str data = {(const char *)w.out.items, w.out.len};
    CHECK(zip_open(&z, a, data, &error));
    // Deflated beyond what DEFLATE can do: more than 1032 bytes out of each one in.
    ZipEntry e = z.entries[0];
    e.size = e.packed * ZIP_MAX_RATIO + ZIP_MAX_RATIO;
    CHECK(!zip_read(&z, &e, a, MB(1024), &out, &error));
    CHECK_STR(error, S("its sizes do not agree"));
    // Stored, but not the size it holds.
    e = z.entries[1];
    e.size = 5;
    CHECK(!zip_read(&z, &e, a, 100, &out, &error));
    CHECK_STR(error, S("its sizes do not agree"));
    // More than the stream holds.
    e = z.entries[0];
    e.size++;
    CHECK(!zip_read(&z, &e, a, 100, &out, &error));
    CHECK_STR(error, S("its compressed data is malformed"));
    // A checksum that does not match.
    e = z.entries[1];
    e.crc ^= 1;
    CHECK(!zip_read(&z, &e, a, 100, &out, &error));
    CHECK_STR(error, S("its CRC does not match"));
    // A local header that is not one, and data past the end.
    e = z.entries[1];
    e.offset = 1;
    CHECK(!zip_read(&z, &e, a, 100, &out, &error));
    CHECK_STR(error, S("its local header is missing"));
    e = z.entries[1];
    e.offset = data.len;
    CHECK(!zip_read(&z, &e, a, 100, &out, &error));
    CHECK_STR(error, S("its local header is missing"));
    e = z.entries[1];
    e.packed = e.size = data.len;
    CHECK(!zip_read(&z, &e, a, MB(1024), &out, &error));
    CHECK_STR(error, S("its data is cut short"));
    zw_free(&w);
    arena_free(a);
}

TEST(zip_refuses_malformed_directories) {
    Arena *a = arena_new(0);
    Zip z;
    Str error = S("");
    CHECK(!zip_open(&z, a, S("PK\3\4 not an archive at all"), &error));
    CHECK_STR(error, S("it has no end of central directory"));
    CHECK(!zip_open(&z, a, S(""), &error));
    ZipWriter w = {0};
    zw_add(&w, "x", S("abc"), false);
    zw_finish(&w);
    u8 *d = w.out.items;
    usize n = w.out.len, end = n - 22;
    Str data = {(const char *)d, n};
    CHECK(zip_open(&z, a, data, &error));
    // Every byte of the archive cut off one at a time: never a crash, and never an archive
    // read from what is left but the whole one.
    for (usize cut = 0; cut < n; cut++)
        CHECK(!zip_open(&z, a, (Str){(const char *)d, cut}, &error));
    // The central directory said to be elsewhere.
    put32(d + end + 16, (u32)n);
    CHECK(!zip_open(&z, a, data, &error));
    CHECK_STR(error, S("its central directory is outside the file"));
    put32(d + end + 16, 1);
    CHECK(!zip_open(&z, a, data, &error));
    CHECK_STR(error, S("its central directory is malformed"));
    put32(d + end + 16, (u32)(end - 46 - 1));
    // More entries than the directory has room for.
    d[end + 10] = 9;
    CHECK(!zip_open(&z, a, data, &error));
    CHECK_STR(error, S("its central directory is cut short"));
    d[end + 10] = 1;
    // On several disks.
    d[end + 4] = 1;
    CHECK(!zip_open(&z, a, data, &error));
    CHECK_STR(error, S("it spans several disks"));
    zw_free(&w);
    arena_free(a);
}

TEST(zip_refuses_a_zip64_record_that_is_missing) {
    Arena *a = arena_new(0);
    ZipWriter w = {.zip64 = true};
    zw_add(&w, "x", S("abc"), false);
    zw_finish(&w);
    u8 *d = w.out.items;
    usize n = w.out.len, locator = n - 22 - 20;
    Str data = {(const char *)d, n};
    Zip z;
    Str error = S("");
    CHECK(zip_open(&z, a, data, &error));
    // The locator points where there is no ZIP64 end record.
    d[locator + 8]++;
    CHECK(!zip_open(&z, a, data, &error));
    CHECK_STR(error, S("its ZIP64 end record is missing"));
    d[locator + 8]--;
    // An entry whose sizes are all ones with no extra field to give them.
    usize central = locator - 56 - (46 + 1 + 28);
    CHECK_EQ(d[central], 'P');
    d[central + 30] = 0;
    CHECK(!zip_open(&z, a, data, &error));
    zw_free(&w);
    arena_free(a);
}

TEST(inflate_raw_fills_exactly_or_fails) {
    ByteBuf packed = {0};
    zw_deflate(&packed, S("abcabcabc"), 0, false);
    Str in = {(const char *)packed.items, packed.len};
    u8 out[16];
    CHECK(inflate_raw(in, out, 9));
    CHECK(!memcmp(out, "abcabcabc", 9));
    CHECK(inflate_raw(in, out, 4));
    CHECK(!memcmp(out, "abca", 4));
    CHECK(!inflate_raw(in, out, 10));
    CHECK(!inflate_raw(S(""), out, 1));
    CHECK(inflate_raw(S(""), out, 0));
    // Block type 3 does not exist.
    CHECK(!inflate_raw(S("\x07"), out, 1));
    // zlib's two bytes of header, then the same stream.
    ByteBuf z = {0};
    array_append(&z, (const u8 *)"\x78\x9c", 2);
    array_append(&z, packed.items, packed.len);
    CHECK(zlib_inflate((Str){(const char *)z.items, z.len}, out, 9));
    CHECK(!memcmp(out, "abcabcabc", 9));
    CHECK(!zlib_inflate(S("\x78"), out, 1));
    CHECK(zlib_inflate(S("\x78\x9c"), out, 0)); // nothing asked, nothing needed
    array_free(&z);
    array_free(&packed);
}

typedef struct BitWriter {
    u8 bytes[128];
    u32 bits;
} BitWriter;

// A number, least significant bit first, as DEFLATE writes its fields.
static void bits_put(BitWriter *w, u32 value, u32 n) {
    for (u32 i = 0; i < n; i++, w->bits++)
        if (value >> i & 1) w->bytes[w->bits / 8] |= (u8)(1u << (w->bits % 8));
}

// A Huffman code, most significant bit first.
static void bits_code(BitWriter *w, u32 code, u32 n) {
    for (u32 i = n; i-- > 0;) bits_put(w, code >> i & 1, 1);
}

static Str bits_str(const BitWriter *w) {
    return (Str){(const char *)w->bytes, (w->bits + 7) / 8};
}

// The header of a dynamic block of 257 + more_lit literals and lengths and 1 + more_dist
// distances, where only 'A', 'B' and the end of block have codes, of the lengths given (0: no
// code). When 'A' has one bit, its code is 0.
static void dynamic_block_of(BitWriter *w, bool last, u32 a, u32 b, u32 end, u32 more_lit,
                             u32 more_dist) {
    bits_put(w, last, 1);
    bits_put(w, 2, 2); // dynamic codes
    bits_put(w, more_lit, 5);
    bits_put(w, more_dist, 5);
    bits_put(w, 15, 4); // 19 code length codes
    // Code lengths 0, 1, 2, 15 and 18 have a code of 3 bits: 000, 001, 010, 011 and 100.
    static const u8 order_lengths[19] = {0, 0, 3, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 3, 3};
    for (u32 i = 0; i < 19; i++) bits_put(w, order_lengths[i], 3);
    static const u32 length_code[16] = {[0] = 0, [1] = 1, [2] = 2, [15] = 3};
    bits_code(w, 4, 3), bits_put(w, 65 - 11, 7);                           // 0 to 64
    bits_code(w, length_code[a], 3);                                       // 'A'
    bits_code(w, length_code[b], 3);                                       // 'B'
    bits_code(w, 4, 3), bits_put(w, 138 - 11, 7);                          // 67 to 204
    bits_code(w, 4, 3), bits_put(w, 51 - 11, 7);                           // 205 to 255
    bits_code(w, length_code[end], 3);                                     // the end of block
    for (u32 i = 0; i < more_lit + 1 + more_dist; i++) bits_code(w, 0, 3); // no distance
}

static void dynamic_block(BitWriter *w, bool last, u32 a, u32 b, u32 end) {
    dynamic_block_of(w, last, a, b, end, 0, 0);
}

TEST(inflate_raw_refuses_more_codes_than_deflate_has) {
    u8 out[1];
    static const struct {
        u32 more_lit, more_dist;
        bool ok;
    } cases[] = {{29, 0, true}, {30, 0, false}, {0, 29, true}, {0, 30, false}};
    for (u32 i = 0; i < ARRAY_LEN(cases); i++) {
        BitWriter w = {0};
        dynamic_block_of(&w, true, 1, 0, 1, cases[i].more_lit, cases[i].more_dist);
        bits_code(&w, 0, 1); // 'A'
        CHECK_EQ(inflate_raw(bits_str(&w), out, 1), cases[i].ok);
    }
}

TEST(inflate_raw_refuses_a_code_with_too_many_symbols) {
    u8 out[1] = {0};
    BitWriter fits = {0};
    dynamic_block(&fits, true, 1, 0, 1);
    bits_code(&fits, 0, 1); // 'A'
    CHECK(inflate_raw(bits_str(&fits), out, 1));
    CHECK_EQ(out[0], 'A');
    // Three codes of one bit where two fit.
    BitWriter too_many = {0};
    dynamic_block(&too_many, true, 1, 1, 1);
    bits_code(&too_many, 0, 1);
    CHECK(!inflate_raw(bits_str(&too_many), out, 1));
}

TEST(inflate_raw_reads_codes_of_fifteen_bits) {
    u8 out[1] = {0};
    BitWriter w = {0};
    dynamic_block(&w, true, 1, 15, 2);
    bits_code(&w, 0, 1); // 'A'
    CHECK(inflate_raw(bits_str(&w), out, 1));
    CHECK_EQ(out[0], 'A');
}

TEST(inflate_raw_refuses_bits_that_are_no_code) {
    // A block where only 'A' has a code, then bits no code starts with: not an end of block,
    // even though a stored block with 'B' follows.
    BitWriter w = {0};
    dynamic_block(&w, false, 1, 0, 0);
    bits_code(&w, 0, 1);       // 'A'
    bits_code(&w, 0x7fff, 15); // no code
    bits_put(&w, 1, 1);        // the last block
    bits_put(&w, 0, 2);        // stored
    w.bits = ALIGN_UP(w.bits, 8);
    bits_put(&w, 1, 16);
    bits_put(&w, 0xfffe, 16);
    bits_put(&w, 'B', 8);
    u8 out[2];
    CHECK(!inflate_raw(bits_str(&w), out, 2));
}

// Each prefix of a stream in a buffer of exactly its size, so a read past its end is a
// sanitizer report.
static void inflate_every_prefix(Str stream, Str want) {
    for (usize cut = 0; cut < stream.len; cut++) {
        u8 *copy = malloc(cut ? cut : 1);
        memcpy(copy, stream.ptr, cut);
        u8 out[32];
        bool whole = inflate_raw((Str){(const char *)copy, cut}, out, want.len);
        CHECK(!whole || !memcmp(out, want.ptr, want.len));
        free(copy);
    }
}

TEST(inflate_raw_never_reads_past_a_cut_stream) {
    for (int stored = 0; stored < 2; stored++) {
        ByteBuf packed = {0};
        zw_deflate(&packed, S("abcabcabcxyz"), 0, stored);
        inflate_every_prefix((Str){(const char *)packed.items, packed.len}, S("abcabcabcxyz"));
        array_free(&packed);
    }
    BitWriter w = {0};
    dynamic_block(&w, true, 1, 15, 2);
    bits_code(&w, 0, 1); // 'A'
    inflate_every_prefix(bits_str(&w), S("A"));
    // A repeat whose distance has an extra bit, 1, after literals of 9 bits, so that the bit
    // falls at each position in a byte: cut before it, the distance must not be read as 7.
    for (u32 n = 8; n < 16; n++) {
        ByteBuf packed = {0};
        ZipBits b = {.out = &packed};
        zw_bits(&b, 1, 1); // the last block
        zw_bits(&b, 1, 2); // fixed codes
        u8 want[32];
        for (u32 i = 0; i < n; i++) want[i] = (u8)(144 + i), zw_literal(&b, want[i]);
        zw_match(&b, 3, 8);
        for (u32 i = 0; i < 3; i++) want[n + i] = want[n + i - 8];
        zw_literal(&b, 256);
        zw_flush(&b);
        inflate_every_prefix((Str){(const char *)packed.items, packed.len},
                             (Str){(const char *)want, n + 3});
        array_free(&packed);
    }
}

TEST(inflate_raw_copies_every_length_and_distance) {
    // Random bytes as literals, then a repeat of each length and of distances at both ends of
    // each distance code's range, checked against a plain copy.
    enum { PREFIX = 32768 };
    static const u32 dists[] = {
        1,    2,    3,    4,    5,    6,    7,    8,     9,     12,    13,    16,    17,    24,
        25,   32,   33,   48,   49,   64,   65,   96,    97,    128,   129,   192,   193,   256,
        257,  384,  385,  512,  513,  768,  769,  1024,  1025,  1536,  1537,  2048,  2049,  3072,
        3073, 4096, 4097, 6144, 6145, 8192, 8193, 12288, 12289, 16384, 16385, 24576, 24577, 32768};
    ByteBuf want = {0}, packed = {0};
    ZipBits b = {.out = &packed};
    zw_bits(&b, 1, 1); // the last block
    zw_bits(&b, 1, 2); // fixed codes
    u32 seed = 12345;
    for (u32 i = 0; i < PREFIX; i++) {
        seed = seed * 1103515245u + 12345u;
        u8 c = (u8)(seed >> 16);
        zw_literal(&b, c);
        array_push(&want, c);
    }
    for (u32 k = 0; k < ARRAY_LEN(dists) + 256; k++) {
        u32 dist = k < ARRAY_LEN(dists) ? dists[k] : 1 + k * 97 % PREFIX;
        u32 len = 3 + k % 256;
        zw_match(&b, len, dist);
        for (u32 i = 0; i < len; i++) {
            u8 byte = want.items[want.len - dist];
            array_push(&want, byte);
        }
    }
    zw_literal(&b, 256);
    zw_flush(&b);
    u8 *out = malloc(want.len);
    CHECK(inflate_raw((Str){(const char *)packed.items, packed.len}, out, want.len));
    CHECK(!memcmp(out, want.items, want.len));
    free(out);
    array_free(&want);
    array_free(&packed);
}

TEST(inflate_raw_writes_nothing_past_what_was_asked) {
    // Literals and stored bytes beyond the output, in a buffer of exactly its size, so a write
    // past its end is a sanitizer report.
    for (int stored = 0; stored < 2; stored++) {
        ByteBuf packed = {0};
        zw_deflate(&packed, S("abcdefgh"), 0, stored);
        u8 *out = malloc(4);
        CHECK(inflate_raw((Str){(const char *)packed.items, packed.len}, out, 4));
        CHECK(!memcmp(out, "abcd", 4));
        free(out);
        array_free(&packed);
    }
}

TEST(inflate_raw_reads_a_stored_block_at_any_bit) {
    // A fixed block of n literals of 9 bits, then a stored block: its header starts at each of
    // the 8 positions in a byte.
    for (u32 n = 0; n < 8; n++) {
        ByteBuf packed = {0}, want = {0};
        ZipBits b = {.out = &packed};
        zw_bits(&b, 0, 1); // not the last block
        zw_bits(&b, 1, 2); // fixed codes
        for (u32 i = 0; i < n; i++) zw_literal(&b, 200), array_push(&want, 200);
        zw_literal(&b, 256);
        zw_bits(&b, 1, 1); // the last block
        zw_bits(&b, 0, 2); // stored
        zw_flush(&b);
        zw_bits(&b, 3, 16);
        zw_bits(&b, 0xfffc, 16);
        array_append(&packed, (const u8 *)"xyz", 3);
        array_append(&want, (const u8 *)"xyz", 3);
        u8 out[16];
        CHECK(inflate_raw((Str){(const char *)packed.items, packed.len}, out, want.len));
        CHECK(!memcmp(out, want.items, want.len));
        array_free(&packed);
        array_free(&want);
    }
}

TEST(inflate_raw_reads_stored_blocks_one_after_another) {
    ByteBuf packed = {0};
    zw_deflate(&packed, S("abcdefg"), 2, true);
    u8 out[7];
    CHECK(inflate_raw((Str){(const char *)packed.items, packed.len}, out, 7));
    CHECK(!memcmp(out, "abcdefg", 7));
    array_free(&packed);
}
