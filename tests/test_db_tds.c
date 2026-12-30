// SQL Server's protocol: packets, PRELOGIN, LOGIN7, the token stream and every value type,
// the session driven by hand, then end to end against tests/fake_mssql.c.
#include "test.h"

#include "base/arena.h"
#include "base/array.h"
#include "db/catalog.h"
#include "db/db.h"
#include "db/tds.h"
#include "platform/os.h"
#include "platform/process.h"
#include "platform/tls.h"
#include "tds_server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// --- packets, PRELOGIN, LOGIN7 -----------------------------------------------------------

TEST(tds_packets_split_at_the_packet_size_and_join_again) {
    u8 payload[10000];
    for (usize i = 0; i < sizeof payload; i++) payload[i] = (u8)(i * 7);
    ByteBuf out = {0};
    tds_packets(&out, TDS_SQL_BATCH, payload, sizeof payload, 4096);
    CHECK_EQ(out.len, sizeof payload + 3 * TDS_HEADER);
    TdsParser p = {0};
    // In pieces of 1000 bytes: packets come out whole, in order.
    ByteBuf joined = {0};
    u32 packets = 0, ends = 0;
    for (usize at = 0; at < out.len; at += 1000) {
        tds_parser_feed(&p, out.items + at, MIN(1000, out.len - at));
        TdsPacket pk;
        while (tds_parser_next(&p, &pk) == 1) {
            CHECK_EQ(pk.type, TDS_SQL_BATCH);
            CHECK(pk.payload.len <= 4096 - TDS_HEADER);
            array_append(&joined, (const u8 *)pk.payload.ptr, pk.payload.len);
            packets++;
            ends += pk.status & TDS_STATUS_EOM;
            // The packet number counts from 1.
            CHECK_EQ((u8)pk.payload.ptr[-2], packets);
        }
    }
    CHECK_EQ(packets, 3);
    CHECK_EQ(ends, 1);
    CHECK_EQ(joined.len, sizeof payload);
    CHECK(!memcmp(joined.items, payload, sizeof payload));
    // An empty message is one packet, the end of itself (as an attention is).
    array_clear(&out);
    tds_packets(&out, TDS_ATTENTION, NULL, 0, 4096);
    u8 attention[] = {6, 1, 0, 8, 0, 0, 1, 0};
    CHECK_EQ(out.len, 8);
    CHECK(!memcmp(out.items, attention, 8));
    // A length shorter than the header, or too long, is refused.
    TdsParser bad = {0};
    u8 short_len[] = {4, 1, 0, 7, 0, 0, 1, 0};
    tds_parser_feed(&bad, short_len, sizeof short_len);
    TdsPacket pk;
    CHECK_EQ(tds_parser_next(&bad, &pk), -1);
    tds_parser_free(&bad);
    u8 long_len[] = {4, 1, 0x80, 0, 0, 0, 1, 0};
    tds_parser_feed(&bad, long_len, sizeof long_len);
    CHECK_EQ(tds_parser_next(&bad, &pk), -1);
    tds_parser_free(&bad);
    // The largest packet TDS allows is read.
    ByteBuf largest = {0};
    u8 *big = calloc(1, TDS_MAX_PACKET_SIZE);
    tds_packets(&largest, TDS_REPLY, big, TDS_MAX_PACKET_SIZE - TDS_HEADER, TDS_MAX_PACKET_SIZE);
    free(big);
    tds_parser_feed(&bad, largest.items, largest.len);
    CHECK_EQ(tds_parser_next(&bad, &pk), 1);
    CHECK_EQ(pk.payload.len, TDS_MAX_PACKET_SIZE - TDS_HEADER);
    tds_parser_free(&bad);
    array_free(&largest);
    // A packet of the header alone, as an attention is, has an empty payload.
    tds_parser_feed(&bad, attention, sizeof attention);
    CHECK_EQ(tds_parser_next(&bad, &pk), 1);
    CHECK_EQ(pk.payload.len, 0);
    CHECK_EQ(pk.status, TDS_STATUS_EOM);
    tds_parser_free(&bad);
    // More than 64 KB read, a packet half there: what was read is dropped, the half kept.
    array_clear(&out);
    tds_packets(&out, TDS_REPLY, payload, sizeof payload, 4096);
    tds_packets(&out, TDS_REPLY, payload, sizeof payload, 4096);
    tds_packets(&out, TDS_REPLY, payload, sizeof payload, 4096);
    tds_packets(&out, TDS_REPLY, payload, sizeof payload, 4096);
    tds_packets(&out, TDS_REPLY, payload, sizeof payload, 4096);
    tds_packets(&out, TDS_REPLY, payload, sizeof payload, 4096);
    tds_packets(&out, TDS_REPLY, payload, sizeof payload, 4096);
    usize half = out.len - 1000;
    tds_parser_feed(&bad, out.items, half);
    u32 whole = 0;
    while (tds_parser_next(&bad, &pk) == 1) whole++;
    CHECK_EQ(whole, 20);
    tds_parser_feed(&bad, out.items + half, out.len - half);
    CHECK_EQ(tds_parser_next(&bad, &pk), 1);
    CHECK_EQ(pk.status, TDS_STATUS_EOM);
    CHECK(!memcmp(pk.payload.ptr, payload + 2 * (4096 - TDS_HEADER), pk.payload.len));
    CHECK_EQ(tds_parser_next(&bad, &pk), 0);
    tds_parser_free(&bad);
    tds_parser_free(&p);
    array_free(&out);
    array_free(&joined);
}

TEST(tds_prelogin_says_whether_to_encrypt) {
    ByteBuf b = {0};
    tds_prelogin(&b, TDS_ENCRYPT_ON);
    u8 enc = 9;
    u32 version;
    CHECK(tds_decode_prelogin((Str){(const char *)b.items, b.len}, &enc, &version));
    CHECK_EQ(enc, TDS_ENCRYPT_ON);
    CHECK_EQ(version, 0x00010000u);
    // Cut anywhere, it does not read.
    for (usize n = 0; n < b.len - 13; n++)
        CHECK(!tds_decode_prelogin((Str){(const char *)b.items, n}, &enc, &version));
    // An option pointing past the end, and an ENCRYPTION value that does not exist.
    u8 past[] = {1, 0, 50, 0, 1, 0xFF};
    CHECK(!tds_decode_prelogin((Str){(const char *)past, sizeof past}, &enc, &version));
    u8 odd[] = {1, 0, 6, 0, 1, 0xFF, 7};
    CHECK(!tds_decode_prelogin((Str){(const char *)odd, sizeof odd}, &enc, &version));
    u8 req[] = {1, 0, 6, 0, 1, 0xFF, 3};
    CHECK(tds_decode_prelogin((Str){(const char *)req, sizeof req}, &enc, &version));
    CHECK_EQ(enc, TDS_ENCRYPT_REQ);
    // A server's answer, its data past the first 256 bytes: offsets are big-endian, and the
    // version is major, minor and a two-byte build.
    u8 far[307] = {0, 1, 0x2C, 0, 6, 1, 1, 0x32, 0, 1, 0xFF};
    u8 server_version[] = {16, 0, 0x10, 0x27, 0, 0};
    memcpy(far + 300, server_version, 6);
    far[306] = TDS_ENCRYPT_NOT_SUP;
    CHECK(tds_decode_prelogin((Str){(const char *)far, sizeof far}, &enc, &version));
    CHECK_EQ(enc, TDS_ENCRYPT_NOT_SUP);
    CHECK_EQ(version, 0x10001027u);
    // A VERSION too short to hold one is not read.
    u8 short_version[] = {0, 0, 11, 0, 3, 1, 0, 14, 0, 1, 0xFF, 16, 0, 0x10, 2};
    CHECK(tds_decode_prelogin((Str){(const char *)short_version, sizeof short_version}, &enc,
                              &version));
    CHECK_EQ(version, 0);
    // Four bytes are enough: the build's sub-number is not read.
    u8 four[] = {0, 0, 11, 0, 4, 1, 0, 15, 0, 1, 0xFF, 16, 0, 0x10, 0x27, 2};
    CHECK(tds_decode_prelogin((Str){(const char *)four, sizeof four}, &enc, &version));
    CHECK_EQ(version, 0x10001027u);
    // Options that end where the payload does, without 0xFF, are not read past.
    u8 *exact = malloc(5);
    memcpy(exact, (u8[]){1, 0, 4, 0, 1}, 5);
    CHECK(!tds_decode_prelogin((Str){(const char *)exact, 5}, &enc, &version));
    free(exact);
    array_free(&b);
}

TEST(tds_password_scrambling) {
    // MS-TDS: swap the nibbles, then XOR 0xA5. "a" in UTF-16 is 61 00.
    u8 a[] = {0x61, 0x00};
    tds_scramble(a, 2);
    CHECK_EQ(a[0], 0xB3);
    CHECK_EQ(a[1], 0xA5);
    tds_unscramble(a, 2);
    CHECK_EQ(a[0], 0x61);
    CHECK_EQ(a[1], 0x00);
}

static Str login_text(const ByteBuf *b, usize slot, Arena *a, bool password) {
    usize off = b->items[slot] | (usize)b->items[slot + 1] << 8;
    usize n = 2 * (b->items[slot + 2] | (usize)b->items[slot + 3] << 8);
    u8 *copy = arena_push(a, n + 1, 1);
    memcpy(copy, b->items + off, n);
    if (password) tds_unscramble(copy, n);
    return tds_utf16_to_utf8(a, (Str){(const char *)copy, n});
}

TEST(tds_login7_names_the_login_and_scrambles_the_password) {
    ArenaMark s = scratch_begin(NULL);
    ByteBuf b = {0};
    TdsLogin l = {"", "me", "pässwörd", "Wye", "db.example", "app", 4096};
    tds_login7(&b, &l);
    CHECK_EQ(b.items[0] | b.items[1] << 8, b.len); // its length first
    CHECK_EQ(b.items[4], 0x04);
    CHECK_EQ(b.items[7], 0x74);  // TDS 7.4
    CHECK_EQ(b.items[24], 0xE0); // USE_DB, INIT_DB_FATAL, SET_LANG
    CHECK_EQ(b.items[25], 0x03); // INIT_LANG_FATAL, ODBC
    // After the table, ClientID is zero, and SSPI, AtchDBFile, ChangePassword and cbSSPILong
    // are empty (their offsets point at the end).
    for (usize i = 72; i < 78; i++) CHECK_EQ(b.items[i], 0);
    for (usize i = 80; i < 94; i += 4) CHECK_EQ(b.items[i] | b.items[i + 1] << 8, 0);
    CHECK_EQ(b.items[92] | b.items[93] << 8, 0);
    CHECK_STR(login_text(&b, 36 + 4, s.arena, false), S("me"));
    CHECK_STR(login_text(&b, 36 + 8, s.arena, true), S("pässwörd"));
    CHECK_STR(login_text(&b, 36 + 16, s.arena, false), S("db.example"));
    CHECK_STR(login_text(&b, 36 + 32, s.arena, false), S("app"));
    // The password is not there in clear.
    ByteBuf clear = {0};
    tds_utf8_to_utf16(&clear, S("pässwörd"));
    CHECK(!memmem(b.items, b.len, clear.items, clear.len));
    array_free(&clear);
    array_free(&b);
    scratch_end(s);
}

TEST(tds_utf16_both_ways) {
    ArenaMark s = scratch_begin(NULL);
    ByteBuf b = {0};
    tds_utf8_to_utf16(&b, S("a€😀"));
    CHECK_EQ(b.len, 2 + 2 + 4);
    CHECK_STR(tds_utf16_to_utf8(s.arena, (Str){(const char *)b.items, b.len}), S("a€😀"));
    // A lone surrogate, and an odd byte at the end, become U+FFFD.
    u8 lone[] = {0x00, 0xD8, 0x41, 0x00, 0x42};
    CHECK_STR(tds_utf16_to_utf8(s.arena, (Str){(const char *)lone, sizeof lone}),
              S("\xef\xbf\xbd"
                "A\xef\xbf\xbd"));
    array_free(&b);
    scratch_end(s);
}

// --- the token stream and values ---------------------------------------------------------

// Reads every token of a stream, its texts in the arena; the last COLMETADATA's columns kept.
typedef struct Tokens {
    TdsToken t[16];
    u32 n;
    TdsColumn *cols;
    u32 ncols;
} Tokens;

static bool read_all(Str data, Arena *a, Tokens *out) {
    memset(out, 0, sizeof *out);
    usize at = 0;
    while (at < data.len && out->n < 16) {
        usize used = 0;
        TdsToken *t = &out->t[out->n];
        int r = tds_token(str_sub(data, at, data.len), out->cols, out->ncols, a, t, &used);
        if (r != 1) {
            test_fail(__FILE__, __LINE__, "token %u at %zu: %d", out->n, at, r);
            return false;
        }
        // Every shorter piece of a token is not complete yet: never wrong, never a crash.
        for (usize cut = 0; cut < used; cut += 1 + used / 64) {
            TdsToken partial;
            usize u;
            if (tds_token(str_sub(data, at, at + cut), out->cols, out->ncols, a, &partial, &u) !=
                0) {
                test_fail(__FILE__, __LINE__, "token %u cut at %zu", out->n, cut);
                return false;
            }
        }
        if (t->type == TDS_TOKEN_COLMETADATA) {
            out->cols = t->columns;
            out->ncols = t->column_count;
        }
        at += used;
        out->n++;
    }
    return at == data.len;
}

TEST(tds_every_type_as_text) {
    ArenaMark s = scratch_begin(NULL);
    // The row tests/fake_mssql.c sends for all_types, built the same way.
    ByteBuf t = {0};
    TwColumn cols[] = {
        {0x26, 1, 0, 0, "tiny"},     {0x26, 2, 0, 0, "small"},  {0x26, 4, 0, 0, "int"},
        {0x26, 8, 0, 0, "big"},      {0x68, 1, 0, 0, "bit"},    {0x6A, 9, 10, 2, "dec"},
        {0x6E, 8, 0, 0, "money"},    {0x6E, 4, 0, 0, "sm"},     {0x6D, 8, 0, 0, "float"},
        {0x6D, 4, 0, 0, "real"},     {0xEF, 10, 0, 0, "nc"},    {0xA7, 50, 0, 0, "vc"},
        {0xE7, 0xFFFF, 0, 0, "max"}, {0x28, 3, 0, 0, "date"},   {0x29, 0, 0, 3, "time"},
        {0x6F, 8, 0, 0, "dt"},       {0x6F, 4, 0, 0, "sdt"},    {0x2A, 0, 0, 7, "dt2"},
        {0x2B, 0, 0, 0, "dto"},      {0x24, 16, 0, 0, "guid"},  {0xA5, 100, 0, 0, "bin"},
        {0xF1, 0xFFFF, 0, 0, "xml"}, {0x6C, 17, 38, 0, "huge"}, {0x6C, 5, 18, 10, "tiny_dec"},
    };
    u32 n = ARRAY_LEN(cols);
    tw_metadata(&t, cols, n);
    array_push(&t, TDS_TOKEN_ROW);
    tw_intn(&t, 255, 1);
    tw_intn(&t, -2, 2);
    tw_intn(&t, -2147483647 - 1, 4);
    tw_intn(&t, 9007199254740993ll, 8);
    tw_intn(&t, 1, 1);
    tw_decimal(&t, true, 12345, 0, 8);
    tw_money8(&t, -12345678);
    tw_money4(&t, 10000);
    tw_float8(&t, 0.1);
    tw_float4(&t, 1.5f);
    tw_nvarchar(&t, "ab        ");
    const char latin[] = "caf\xe9 \x80";
    tw_short_bytes(&t, latin, (u16)strlen(latin));
    ByteBuf u = {0};
    tds_utf8_to_utf16(&u, S("long text: ✓"));
    tw_plp(&t, u.items, u.len, 7);
    array_free(&u);
    tw_date(&t, 739191);
    tw_time(&t, 33343123, 3);
    tw_datetime(&t, 45596, 300 * 3600 * 9 + 1);
    tw_smalldatetime(&t, 45596, 9 * 60 + 15);
    tw_datetime2(&t, 739191, 333431234567ull, 7);
    tw_datetimeoffset(&t, 739191, 23 * 3600 + 30 * 60, 0, 120);
    u8 guid[16] = {0x78, 0x56, 0x34, 0x12, 0x34, 0x12, 0x78, 0x56,
                   0x9A, 0xBC, 0xDE, 0xF0, 0x12, 0x34, 0x56, 0x78};
    tw_bytes_n(&t, guid, 16);
    u8 bin[3] = {0xDE, 0xAD, 0x01};
    tw_short_bytes(&t, bin, 3);
    ByteBuf x = {0};
    tds_utf8_to_utf16(&x, S("<a/>"));
    tw_plp(&t, x.items, x.len, 4096);
    array_free(&x);
    tw_decimal(&t, false, 0x098A223FFFFFFFFFull, 0x4B3B4CA85A86C47Aull, 16); // 10^38 - 1
    tw_decimal(&t, false, 1, 0, 4);
    array_push(&t, TDS_TOKEN_NBCROW);
    for (u32 i = 0; i < (n + 7) / 8; i++) array_push(&t, 0xFF);
    tw_done(&t, TDS_TOKEN_DONE, TDS_DONE_COUNT, 2);
    Tokens tk;
    CHECK(read_all((Str){(const char *)t.items, t.len}, s.arena, &tk));
    CHECK_EQ(tk.n, 4);
    const char *want[] = {"255",
                          "-2",
                          "-2147483648",
                          "9007199254740993",
                          "true",
                          "-123.45",
                          "-1234.5678",
                          "1.0000",
                          "0.1",
                          "1.5",
                          "ab        ",
                          "café €",
                          "long text: ✓",
                          "2024-11-02",
                          "09:15:43.123",
                          "2024-11-02 09:00:00.003",
                          "2024-11-02 09:15:00",
                          "2024-11-02 09:15:43.1234567",
                          "2024-11-03 01:30:00 +02:00",
                          "12345678-1234-5678-9ABC-DEF012345678",
                          "\\xdead01",
                          "<a/>",
                          "99999999999999999999999999999999999999",
                          "0.0000000001"};
    if (tk.n == 4) {
        CHECK_EQ(tk.t[0].column_count, n);
        CHECK_STR(tk.t[0].columns[5].name, S("dec"));
        for (u32 i = 0; i < n; i++) {
            CHECK(!tk.t[1].nulls[i]);
            if (strcmp(want[i], str_cstr(s.arena, tk.t[1].cells[i])))
                test_fail(__FILE__, __LINE__, "column %s: \"%.*s\", expected \"%s\"", cols[i].name,
                          STR_ARG(tk.t[1].cells[i]), want[i]);
            CHECK(tk.t[2].nulls[i]);
        }
        CHECK_EQ(tk.t[3].status, TDS_DONE_COUNT);
        CHECK_EQ(tk.t[3].rows, 2);
        CHECK_EQ(tds_type_oid(&tk.cols[0]), DB_OID_INT2);
        CHECK_EQ(tds_type_oid(&tk.cols[3]), DB_OID_INT8);
        CHECK_EQ(tds_type_oid(&tk.cols[4]), DB_OID_BOOL);
        CHECK_EQ(tds_type_oid(&tk.cols[5]), DB_OID_NUMERIC);
        CHECK_EQ(tds_type_oid(&tk.cols[6]), DB_OID_MONEY);
        CHECK_EQ(tds_type_oid(&tk.cols[9]), DB_OID_FLOAT4);
        CHECK_EQ(tds_type_oid(&tk.cols[12]), DB_OID_TEXT);
        CHECK_EQ(tds_type_oid(&tk.cols[18]), DB_OID_TIMESTAMPTZ);
        CHECK_EQ(tds_type_oid(&tk.cols[19]), DB_OID_UUID);
        CHECK_EQ(tds_type_oid(&tk.cols[20]), DB_OID_BYTEA);
        CHECK_EQ(tds_type_oid(&tk.cols[21]), DB_OID_XML);
    }
    array_free(&t);
    scratch_end(s);
}

// Values whose bytes do not fit their type.
TEST(tds_values_that_do_not_fit_are_refused) {
    ArenaMark s = scratch_begin(NULL);
    Str out;
    TdsColumn dec = {.type = 0x6A, .precision = 10, .scale = 2};
    CHECK(!tds_value_text(&dec, S("\x01\x02\x03"), s.arena, &out));         // not 5, 9, 13 or 17
    CHECK(!tds_value_text(&dec, S("\x02\x00\x00\x00\x00"), s.arena, &out)); // sign 2
    TdsColumn time = {.type = 0x29, .scale = 0};
    // 86400 seconds: a day, not a time of day.
    CHECK(!tds_value_text(&time, S("\x80\x51\x01"), s.arena, &out));
    TdsColumn dt = {.type = 0x6F};
    CHECK(!tds_value_text(&dt, S("\x00\x00\x00\x00\x00\x82\x8B\x01"), s.arena, &out));
    TdsColumn guid = {.type = 0x24};
    CHECK(!tds_value_text(&guid, S("short"), s.arena, &out));
    TdsColumn dto = {.type = 0x2B, .scale = 0};
    // An offset of 15 hours.
    CHECK(!tds_value_text(&dto, (Str){"\x00\x00\x00\x00\x00\x00\x84\x03", 8}, s.arena, &out));
    // Past 9999-12-31 (day 3652058 from 0001-01-01) is no date SQL Server stores.
    TdsColumn dto7 = {.type = 0x2B, .scale = 7};
    CHECK(!tds_value_text(&dto7, (Str){"\0\0\0\0\0\xff\xff\xff\0\0", 10}, s.arena, &out));
    CHECK(tds_value_text(&dto7, (Str){"\0\0\0\0\0\xda\xb9\x37\0\0", 10}, s.arena, &out));
    CHECK_STR(out, S("9999-12-31 00:00:00.0000000 +00:00"));
    TdsColumn date = {.type = 0x28};
    CHECK(!tds_value_text(&date, S("\xdb\xb9\x37"), s.arena, &out));
    TdsColumn intn = {.type = 0x26};
    CHECK(!tds_value_text(&intn, S("\x01\x02\x03"), s.arena, &out));
    // A smallint is signed, a tinyint is not.
    CHECK(tds_value_text(&intn, S("\xff"), s.arena, &out));
    CHECK_STR(out, S("255"));
    CHECK(tds_value_text(&intn, S("\xff\xff"), s.arena, &out));
    CHECK_STR(out, S("-1"));
    // Before 1900: a negative day.
    TdsColumn old = {.type = 0x6F};
    CHECK(tds_value_text(&old, (Str){"\xff\xff\xff\xff\x00\x00\x00\x00", 8}, s.arena, &out));
    CHECK_STR(out, S("1899-12-31 00:00:00.000"));
    // char in a code page other than 1252 keeps ASCII only.
    TdsColumn greek = {.type = 0xA7, .collation = {0x08, 0x04, 0xD0, 0x00, 0x00}};
    CHECK(tds_value_text(&greek, S("a\xe1"), s.arena, &out));
    CHECK_STR(out, S("a\xef\xbf\xbd"));
    TdsColumn utf8 = {.type = 0xA7, .collation = {0x09, 0x04, 0xD0, 0x04, 0x00}};
    CHECK(tds_value_text(&utf8, S("caf\xc3\xa9"), s.arena, &out));
    CHECK_STR(out, S("café"));
    scratch_end(s);
}

TEST(tds_tokens_of_a_login_and_of_messages) {
    ArenaMark s = scratch_begin(NULL);
    ByteBuf t = {0};
    tw_env_text(&t, TDS_ENV_DATABASE, "app", "master");
    tw_message(&t, TDS_TOKEN_ERROR, 208, 1, 16, "Invalid object name 'x'.", "p", 3);
    tw_loginack(&t);
    u8 d[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    tw_env_bytes(&t, TDS_ENV_BEGIN_TRAN, d, 8, NULL, 0);
    array_push(&t, TDS_TOKEN_RETURNSTATUS);
    tw_le(&t, (u32)-5, 4);
    array_push(&t, TDS_TOKEN_ORDER);
    tw_le(&t, 2, 2);
    tw_le(&t, 1, 2);
    tw_done(&t, TDS_TOKEN_DONEPROC, TDS_DONE_MORE, 0);
    Tokens tk;
    CHECK(read_all((Str){(const char *)t.items, t.len}, s.arena, &tk));
    CHECK_EQ(tk.n, 7);
    // A DONE that ends where the bytes do is read without a byte past them.
    ByteBuf done = {0};
    tw_done(&done, TDS_TOKEN_DONE, TDS_DONE_COUNT, 0x0102030405060708ull);
    u8 *exact = malloc(done.len);
    memcpy(exact, done.items, done.len);
    TdsToken dt;
    usize done_used = 0;
    CHECK_EQ(tds_token((Str){(const char *)exact, done.len}, NULL, 0, s.arena, &dt, &done_used), 1);
    CHECK_EQ(done_used, done.len);
    CHECK_EQ(dt.rows, 0x0102030405060708ull);
    free(exact);
    array_free(&done);
    CHECK_EQ(tk.t[0].env, TDS_ENV_DATABASE);
    CHECK_STR(tk.t[0].env_value, S("app"));
    CHECK_EQ(tk.t[1].number, 208);
    CHECK_EQ(tk.t[1].severity, 16);
    CHECK_STR(tk.t[1].message, S("Invalid object name 'x'."));
    CHECK_STR(tk.t[1].procedure, S("p"));
    CHECK_EQ(tk.t[1].line, 3);
    CHECK_STR(tk.t[2].program, S("Microsoft SQL Server"));
    CHECK_EQ(tk.t[2].version[0], 16);
    CHECK_EQ(tk.t[3].transaction, 0x0807060504030201ull);
    CHECK_EQ(tk.t[4].return_status, -5);
    CHECK_EQ(tk.t[6].type, TDS_TOKEN_DONEPROC);
    // An unknown token is malformed; a ROW before any COLMETADATA too.
    TdsToken one;
    usize used;
    CHECK_EQ(tds_token(S("\x01"), NULL, 0, s.arena, &one, &used), -1);
    CHECK_EQ(tds_token(S("\xd1\x00"), NULL, 0, s.arena, &one, &used), -1);
    // A message whose text runs past its length is malformed, not incomplete.
    u8 lying[] = {0xAB, 6, 0, 1, 0, 0, 0, 1, 0, 0xFF, 0xFF};
    CHECK_EQ(tds_token((Str){(const char *)lying, sizeof lying}, NULL, 0, s.arena, &one, &used),
             -1);
    array_free(&t);
    scratch_end(s);
}

// --- the session, by hand ----------------------------------------------------------------

static void reply_to(void *s, const ByteBuf *tokens, usize piece) {
    ByteBuf packets = {0};
    tds_packets(&packets, TDS_REPLY, tokens->items, tokens->len, 512);
    for (usize at = 0; at < packets.len; at += piece)
        k_tds_session.feed(s, packets.items + at, MIN(piece, packets.len - at));
    array_free(&packets);
}

static void kinds_of(void *s, char *out, usize cap, u32 *rows) {
    static const char k_letters[] = "cPFLTRSKNED";
    usize n = 0;
    PgEvent e;
    while (k_tds_session.next_event(s, &e)) {
        if (n + 1 < cap) out[n++] = k_letters[e.kind];
        if (e.kind == PG_EV_ROWS && rows) *rows += e.page->rows;
        pg_event_free(&e);
    }
    out[n] = 0;
}

static u8 first_out_type(void *s) {
    Str out = k_tds_session.out(s);
    u8 type = out.len ? (u8)out.ptr[0] : 0;
    k_tds_session.sent(s, out.len);
    return type;
}

TEST(tds_session_by_hand_byte_by_byte) {
    char pw[] = "secret";
    DbSessionOptions o = {.host = "db", .user = "me", .database = "app", .sslmode = DB_SSL_DISABLE};
    void *s = k_tds_session.open(&o, pw, strlen(pw));
    CHECK(!memcmp(pw, "\0\0\0\0\0\0", 6)); // wiped
    k_tds_session.start(s);
    CHECK_EQ(first_out_type(s), TDS_PRELOGIN);
    ByteBuf pl = {0}, packets = {0};
    tds_prelogin(&pl, TDS_ENCRYPT_NOT_SUP);
    tds_packets(&packets, TDS_REPLY, pl.items, pl.len, 4096);
    k_tds_session.feed(s, packets.items, packets.len);
    CHECK_EQ(k_tds_session.tls_wanted(s), DB_TLS_NONE);
    CHECK_EQ(first_out_type(s), TDS_LOGIN7);
    ByteBuf t = {0};
    tw_env_text(&t, TDS_ENV_DATABASE, "app", "master");
    tw_loginack(&t);
    tw_done(&t, TDS_TOKEN_DONE, 0, 0);
    reply_to(s, &t, 1);
    char kinds[64];
    kinds_of(s, kinds, sizeof kinds, NULL);
    CHECK_STR(str_from_cstr(kinds), S("c"));
    CHECK_STR(k_tds_session.parameter(s, "server_version"), S("16.0.4135"));
    CHECK_STR(k_tds_session.parameter(s, "database"), S("app"));
    CHECK_EQ(k_tds_session.state(s), PG_IDLE);
    // A batch with a parameter bound as a literal, and its reply a byte at a time.
    Str values[] = {S("O'Brien")};
    PgQuery q = {.sql = S("SELECT * FROM t WHERE name = $1"), .params = values, .param_count = 1};
    k_tds_session.run(s, 7, &q);
    Str out = k_tds_session.out(s);
    CHECK_EQ((u8)out.ptr[0], TDS_SQL_BATCH);
    ArenaMark m = scratch_begin(NULL);
    Str text = tds_utf16_to_utf8(m.arena, str_sub(out, TDS_HEADER + 22, out.len));
    CHECK_STR(text, S("SELECT * FROM t WHERE name = N'O''Brien'"));
    scratch_end(m);
    k_tds_session.sent(s, out.len);
    array_clear(&t);
    TwColumn col = {0xE7, 100, 0, 0, "name"};
    tw_metadata(&t, &col, 1);
    for (int i = 0; i < 3; i++) {
        array_push(&t, TDS_TOKEN_ROW);
        tw_nvarchar(&t, "O'Brien");
    }
    tw_done(&t, TDS_TOKEN_DONE, TDS_DONE_COUNT, 3);
    reply_to(s, &t, 1);
    u32 rows = 0;
    kinds_of(s, kinds, sizeof kinds, &rows);
    CHECK_STR(str_from_cstr(kinds), S("TRKD"));
    CHECK_EQ(rows, 3);
    // Bytes that are not TDS end the session.
    u8 junk[] = {0x04, 0x01, 0x00, 0x09, 0, 0, 1, 0, 0x42};
    k_tds_session.run(s, 8, &(PgQuery){.sql = S("SELECT 1")});
    k_tds_session.sent(s, k_tds_session.out(s).len);
    k_tds_session.feed(s, junk, sizeof junk);
    kinds_of(s, kinds, sizeof kinds, NULL);
    CHECK_STR(str_from_cstr(kinds), S("EDL"));
    CHECK_EQ(k_tds_session.state(s), PG_CLOSED);
    k_tds_session.free(s);
    array_free(&pl);
    array_free(&packets);
    array_free(&t);
}

// --- end to end, against tests/fake_mssql.c ----------------------------------------------

typedef struct FakeMssql {
    Process *process;
    u16 port;
    char dir[64];
} FakeMssql;

static const char *const k_cert_files[] = {"ca.pem",       "server.pem",  "server.key",
                                           "expired.pem",  "expired.key", "other_ca.pem",
                                           "stranger.pem", "stranger.key"};

static FakeMssql mssql_start(const char *encrypt, bool tls) {
    FakeMssql f = {0};
    if (tls) {
        snprintf(f.dir, sizeof f.dir, "/tmp/wye_ms_XXXXXX");
        char error[256];
        CHECK(test_temp_dir(f.dir) != NULL);
        CHECK(tls_make_test_certs(f.dir, error, sizeof error));
    }
    char *argv[] = {WYE_FAKE_MSSQL,  "--password",         "s3cret", "--encrypt",
                    (char *)encrypt, tls ? "--tls" : NULL, f.dir,    NULL};
    f.process = process_start(argv, NULL, NULL, NULL, NULL);
    CHECK(f.process != NULL);
    ByteBuf out = {0};
    for (int i = 0; f.process && i < 40000 && !(out.len && out.items[out.len - 1] == '\n'); i++) {
        channel_receive(process_channel(f.process), &out);
        os_sleep_ms(1);
    }
    array_push(&out, 0);
    f.port = (u16)atoi((const char *)out.items);
    CHECK(f.port > 0);
    array_free(&out);
    return f;
}

static void mssql_stop(FakeMssql *f) {
    if (f->process) process_stop(f->process, 1000);
    if (!f->dir[0]) return;
    char path[128];
    for (usize i = 0; i < ARRAY_LEN(k_cert_files); i++) {
        snprintf(path, sizeof path, "%s/%s", f->dir, k_cert_files[i]);
        os_remove_file(path);
    }
    rmdir(f->dir);
}

static DbConnect mssql_options(const FakeMssql *f, DbSslMode mode) {
    return (DbConnect){.driver = SQL_SQLSERVER,
                       .host = "127.0.0.1",
                       .port = f->port,
                       .database = "app",
                       .user = "me",
                       .sslmode = mode,
                       .connect_timeout_ms = 5000};
}

typedef struct Seen {
    char kinds[64];
    u32 rows;
    char text[256];
    char code[16];
} Seen;

static Seen wait_for(DbConn *c, const char *until) {
    static const char k_letters[] = "cPFLTRSKNED";
    Seen s = {0};
    usize n = 0;
    u64 end = os_now_ns() + 10000000000ull;
    while (os_now_ns() < end) {
        PgEvent e;
        if (!db_poll(c, &e)) {
            os_sleep_ms(1);
            continue;
        }
        char letter = k_letters[e.kind];
        if (n + 1 < sizeof s.kinds) s.kinds[n++] = letter;
        if (e.kind == PG_EV_ROWS) s.rows += e.page->rows;
        if (e.text.len) snprintf(s.text, sizeof s.text, "%.*s", STR_ARG(e.text));
        if (e.has_notice && e.notice.code.len)
            snprintf(s.code, sizeof s.code, "%.*s", STR_ARG(e.notice.code));
        pg_event_free(&e);
        if (strchr(until, letter)) break;
    }
    s.kinds[n] = 0;
    return s;
}

static void expect(DbConn *c, const char *until, const char *kinds, int line) {
    Seen s = wait_for(c, until);
    if (strcmp(s.kinds, kinds))
        test_fail(__FILE__, line, "events \"%s\", expected \"%s\" (%s)", s.kinds, kinds, s.text);
}
#define EXPECT(c, until, kinds) expect(c, until, kinds, __LINE__)

static void run(DbConn *c, const char *sql) {
    db_run(c, &(PgQuery){.sql = str_from_cstr(sql)});
}

static DbConn *connect_to(FakeMssql *f, DbSslMode mode, const char *password) {
    DbConnect o = mssql_options(f, mode);
    char pw[64];
    snprintf(pw, sizeof pw, "%s", password ? password : "");
    return db_open(&o, password ? pw : NULL, NULL, NULL);
}

TEST(tds_e2e_results_errors_and_messages) {
    FakeMssql f = mssql_start("notsup", false);
    DbConn *c = connect_to(&f, DB_SSL_PREFER, "s3cret");
    Seen s = wait_for(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("c"));
    CHECK_STR(str_from_cstr(s.text), S("Microsoft SQL Server 16.0.4135"));
    ArenaMark m = scratch_begin(NULL);
    CHECK_STR(db_parameter(c, "server_version", m.arena), S("16.0.4135"));
    scratch_end(m);
    run(c, "SELECT n FROM numbers");
    s = wait_for(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("TRRRKD"));
    CHECK_EQ(s.rows, 1200);
    run(c, "SELEC 1");
    s = wait_for(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("ED"));
    CHECK_STR(str_from_cstr(s.code), S("102"));
    run(c, "SELECT * FROM missing_table");
    s = wait_for(c, "D");
    CHECK_STR(str_from_cstr(s.code), S("208"));
    run(c, "PRINT 'hello'");
    EXPECT(c, "D", "NKD");
    run(c, "EXEC multi");
    EXPECT(c, "D", "TRKTRKD");
    run(c, "SELECT * FROM all_types");
    s = wait_for(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("TRKD"));
    CHECK_EQ(s.rows, 2);
    // GO batches: one after the other, each its statement.
    run(c, "SELECT 1\nGO\nSELECT n FROM numbers\n");
    s = wait_for(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("TRKTRRRKD"));
    CHECK_EQ(s.rows, 1201);
    // A page of a table, by its key.
    const char *keys[] = {"id"};
    Str after[] = {S("995")};
    TablePage page = {.dialect = SQL_SQLSERVER,
                      .schema = "dbo",
                      .table = "users",
                      .key_columns = keys,
                      .key_count = 1,
                      .after = after,
                      .limit = 500};
    PgQuery q;
    m = scratch_begin(NULL);
    catalog_table_query(&page, m.arena, &q);
    db_run(c, &q);
    scratch_end(m);
    s = wait_for(c, "D");
    CHECK_EQ(s.rows, 5);
    db_close(c);
    mssql_stop(&f);
    CHECK(db_wait_all(5000));
}

TEST(tds_e2e_atomic_scripts_roll_back) {
    FakeMssql f = mssql_start("notsup", false);
    DbConn *c = connect_to(&f, DB_SSL_DISABLE, "s3cret");
    EXPECT(c, "cFL", "c");
    db_run(c, &(PgQuery){.sql = S("INSERT INTO t VALUES (1), (2)"), .atomic = true});
    Seen s = wait_for(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("KD"));
    CHECK_STR(str_from_cstr(s.text), S("INSERT 2"));
    // The transaction was committed: there is none left to commit.
    run(c, "COMMIT");
    s = wait_for(c, "D");
    CHECK_STR(str_from_cstr(s.code), S("3902"));
    // A failure rolls back, and nothing is left open either.
    db_run(c, &(PgQuery){.sql = S("INSERT INTO t VALUES ('duplicate')"), .atomic = true});
    s = wait_for(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("ED"));
    CHECK_STR(str_from_cstr(s.code), S("2627"));
    run(c, "ROLLBACK");
    s = wait_for(c, "D");
    CHECK_STR(str_from_cstr(s.code), S("3902"));
    db_close(c);
    mssql_stop(&f);
    CHECK(db_wait_all(5000));
}

TEST(tds_e2e_cancel_and_lost) {
    FakeMssql f = mssql_start("notsup", false);
    DbConn *c = connect_to(&f, DB_SSL_DISABLE, "s3cret");
    EXPECT(c, "cFL", "c");
    run(c, "WAITFOR DELAY '00:10'");
    os_sleep_ms(200);
    db_cancel(c);
    Seen s = wait_for(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("ED"));
    CHECK(strstr(s.text, "cancelled") != NULL);
    run(c, "SELECT 1");
    EXPECT(c, "D", "TRKD");
    run(c, "SELECT 'bye'");
    EXPECT(c, "L", "TEDL");
    db_close(c);
    mssql_stop(&f);
    CHECK(db_wait_all(5000));
}

TEST(tds_e2e_logins) {
    FakeMssql f = mssql_start("notsup", false);
    DbConn *c = connect_to(&f, DB_SSL_DISABLE, "wrong");
    Seen s = wait_for(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    CHECK_STR(str_from_cstr(s.code), S("18456"));
    db_close(c);
    // Without a password the person is asked for one.
    c = connect_to(&f, DB_SSL_DISABLE, NULL);
    EXPECT(c, "cFL", "PF");
    db_close(c);
    // TLS required of a server without it.
    c = connect_to(&f, DB_SSL_REQUIRE, "s3cret");
    s = wait_for(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    CHECK(strstr(s.text, "does not support encryption") != NULL);
    db_close(c);
    mssql_stop(&f);
    // Encryption of the login only is refused.
    f = mssql_start("off", false);
    c = connect_to(&f, DB_SSL_PREFER, "s3cret");
    s = wait_for(c, "cFL");
    CHECK(strstr(s.text, "login only") != NULL);
    db_close(c);
    // And sslmode "disable" cannot reach a server that requires TLS.
    mssql_stop(&f);
    f = mssql_start("req", true);
    c = connect_to(&f, DB_SSL_DISABLE, "s3cret");
    s = wait_for(c, "cFL");
    CHECK(strstr(s.text, "requires encryption") != NULL);
    db_close(c);
    mssql_stop(&f);
    CHECK(db_wait_all(5000));
}

TEST(tds_e2e_tls_inside_prelogin) {
    FakeMssql f = mssql_start("on", true);
    char ca[128];
    snprintf(ca, sizeof ca, "%s/ca.pem", f.dir);
    DbConnect o = mssql_options(&f, DB_SSL_VERIFY_FULL);
    o.sslrootcert = ca;
    char pw[] = "s3cret";
    DbConn *c = db_open(&o, pw, NULL, NULL);
    Seen s = wait_for(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("c"));
    if (!strcmp(s.kinds, "c")) {
        run(c, "SELECT n FROM numbers");
        s = wait_for(c, "D");
        CHECK_STR(str_from_cstr(s.kinds), S("TRRRKD"));
        CHECK_EQ(s.rows, 1200);
    } else {
        test_fail(__FILE__, __LINE__, "%s", s.text);
    }
    db_close(c);
    // A certificate from another CA is refused when it is checked.
    char other[128];
    snprintf(other, sizeof other, "%s/other_ca.pem", f.dir);
    o.sslrootcert = other;
    char pw2[] = "s3cret";
    c = db_open(&o, pw2, NULL, NULL);
    s = wait_for(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    CHECK(strstr(s.text, "TLS") != NULL);
    db_close(c);
    mssql_stop(&f);
    CHECK(db_wait_all(5000));
}
