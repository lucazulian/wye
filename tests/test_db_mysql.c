// MySQL: SHA-1, the protocol's decoders, and sessions against tests/fake_mysql.c.
#include "test.h"

#include "base/sha1.h"
#include "db/db.h"
#include "db/mysql.h"
#include "db/sqlite.h"
#include "db/tds.h"
#include "platform/os.h"
#include "platform/process.h"
#include "platform/tls.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static Str hex_of(Arena *arena, const u8 *b, usize n) {
    char *out = arena_alloc_n(arena, char, n * 2 + 1);
    for (usize i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", b[i]);
    return (Str){out, n * 2};
}

TEST(sha1_rfc3174_vectors) {
    ArenaMark s = scratch_begin(NULL);
    u8 d[20];
    sha1(d, "abc", 3);
    CHECK_STR(hex_of(s.arena, d, 20), S("a9993e364706816aba3e25717850c26c9cd0d89d"));
    sha1(d, "", 0);
    CHECK_STR(hex_of(s.arena, d, 20), S("da39a3ee5e6b4b0d3255bfef95601890afd80709"));
    const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    sha1(d, two, strlen(two));
    CHECK_STR(hex_of(s.arena, d, 20), S("84983e441c3bd26ebaae4aa1f95129e5e54670f1"));
    // A million 'a', fed in uneven pieces across block boundaries.
    Sha1 h;
    sha1_init(&h);
    char a[997];
    memset(a, 'a', sizeof a);
    usize left = 1000000;
    while (left) {
        usize n = MIN(left, sizeof a);
        sha1_update(&h, a, n);
        left -= n;
    }
    sha1_final(&h, d);
    CHECK_STR(hex_of(s.arena, d, 20), S("34aa973cd4c4daa4f61eeb2bdbad27316534016f"));
    // RFC 3174's fourth test: "01234567" repeated 80 times.
    sha1_init(&h);
    for (int i = 0; i < 80; i++) sha1_update(&h, "01234567", 8);
    sha1_final(&h, d);
    CHECK_STR(hex_of(s.arena, d, 20), S("dea356a2cddd90c7a7ecedc5ebb563934f460452"));
    scratch_end(s);
}

TEST(mysql_scrambles) {
    ArenaMark s = scratch_begin(NULL);
    const u8 *nonce = (const u8 *)"abcdefghijklmnopqrst";
    u8 native[20], sha2[32];
    my_scramble_native(native, S("secret"), nonce, 20);
    CHECK_STR(hex_of(s.arena, native, 20), S("8817c50fa779daef010ee7577825b0847df9842e"));
    my_scramble_sha2(sha2, S("secret"), nonce, 20);
    CHECK_STR(hex_of(s.arena, sha2, 32),
              S("c76e2898612a4cf042c77fa8c4702c4c64c0c2c557c53c4d75595aaa6abae809"));
    scratch_end(s);
}

TEST(mysql_frames_split_and_join) {
    // A payload of exactly 16 MB - 1 needs an empty frame after it.
    usize n = MY_MAX_FRAME;
    char *big = malloc(n + 10);
    for (usize i = 0; i < n + 10; i++) big[i] = (char)(i * 7);
    ByteBuf out = {0}, joined = {0};
    u8 seq = 3;
    my_frames_write(&out, &seq, (Str){big, n});
    CHECK_EQ(seq, 5);
    CHECK_EQ(out.len, n + 8);
    CHECK_EQ(out.items[n + 4], 0); // the empty frame's length
    u8 rseq = 3;
    usize used = 0;
    CHECK_EQ(my_frames_read((Str){(const char *)out.items, out.len}, &rseq, &joined, &used), 1);
    CHECK_EQ(used, out.len);
    CHECK_EQ(rseq, 5);
    CHECK_EQ(joined.len, n);
    CHECK(!memcmp(joined.items, big, n));
    // Missing its last frame: more is needed, nothing is taken.
    rseq = 3;
    CHECK_EQ(my_frames_read((Str){(const char *)out.items, out.len - 4}, &rseq, &joined, &used), 0);
    CHECK_EQ(rseq, 3);
    // Another sequence id than the one expected.
    rseq = 4;
    CHECK_EQ(my_frames_read((Str){(const char *)out.items, out.len}, &rseq, &joined, &used), -1);
    // One byte more than a frame: two frames, the second of one byte.
    array_clear(&out);
    seq = 0;
    my_frames_write(&out, &seq, (Str){big, n + 1});
    CHECK_EQ(seq, 2);
    CHECK_EQ(out.len, n + 1 + 8);
    // A small one, then an empty one.
    array_clear(&out);
    seq = 0;
    my_frames_write(&out, &seq, S("ab"));
    my_frames_write(&out, &seq, S(""));
    rseq = 0;
    CHECK_EQ(my_frames_read((Str){(const char *)out.items, out.len}, &rseq, &joined, &used), 1);
    CHECK_EQ(used, 6);
    CHECK_EQ(joined.len, 2);
    CHECK_EQ(my_frames_read((Str){(const char *)out.items + 6, 4}, &rseq, &joined, &used), 1);
    CHECK_EQ(joined.len, 0);
    CHECK_EQ(rseq, 2);
    array_free(&out);
    array_free(&joined);
    free(big);
}

TEST(mysql_lenenc) {
    u64 values[] = {0, 250, 251, 0xffff, 0x10000, 0xffffff, 0x1000000, 0xffffffffffffffffull};
    usize sizes[] = {1, 1, 3, 3, 4, 4, 9, 9};
    for (usize i = 0; i < ARRAY_LEN(values); i++) {
        ByteBuf b = {0};
        my_put_lenenc(&b, values[i]);
        CHECK_EQ(b.len, sizes[i]);
        usize at = 0;
        u64 v;
        bool null;
        CHECK(my_lenenc((Str){(const char *)b.items, b.len}, &at, &v, &null));
        CHECK(!null);
        CHECK_EQ(at, b.len);
        CHECK(v == values[i]);
        // Cut short.
        at = 0;
        if (b.len > 1) CHECK(!my_lenenc((Str){(const char *)b.items, b.len - 1}, &at, &v, &null));
        array_free(&b);
    }
    usize at = 0;
    u64 v;
    bool null;
    CHECK(my_lenenc(S("\xfb"), &at, &v, &null));
    CHECK(null);
    at = 0;
    CHECK(!my_lenenc(S("\xff"), &at, &v, &null));
    at = 0;
    CHECK(!my_lenenc(S(""), &at, &v, &null));
    Str out;
    at = 0;
    CHECK(my_lenenc_str(S("\x03"
                          "abcd"),
                        &at, &out, &null));
    CHECK_STR(out, S("abc"));
    CHECK_EQ(at, 4);
    at = 0;
    CHECK(!my_lenenc_str(S("\x05"
                           "abc"),
                         &at, &out, &null));
}

// What tests/fake_mysql.c says first, as bytes.
static Str greeting(Arena *arena, bool plugin_auth) {
    ByteBuf b = {0};
    array_push(&b, 10);
    array_append(&b, (const u8 *)"8.0.36", 7);
    u8 id[4] = {42, 0, 0, 0};
    array_append(&b, id, 4);
    array_append(&b, (const u8 *)"abcdefgh", 8);
    array_push(&b, 0);
    u32 caps = MY_CLIENT_PROTOCOL_41 | MY_CLIENT_SECURE_CONNECTION | MY_CLIENT_SSL |
               MY_CLIENT_CONNECT_WITH_DB | (plugin_auth ? MY_CLIENT_PLUGIN_AUTH : 0);
    array_push(&b, (u8)caps);
    array_push(&b, (u8)(caps >> 8));
    array_push(&b, 45);
    array_push(&b, 2);
    array_push(&b, 0);
    array_push(&b, (u8)(caps >> 16));
    array_push(&b, (u8)(caps >> 24));
    array_push(&b, 21);
    for (int i = 0; i < 10; i++) array_push(&b, 0);
    array_append(&b, (const u8 *)"ijklmnopqrst", 12);
    array_push(&b, 0);
    if (plugin_auth) array_append(&b, (const u8 *)"caching_sha2_password", 22);
    Str s = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return s;
}

TEST(mysql_decoders) {
    ArenaMark s = scratch_begin(NULL);
    MyHandshake h;
    Str g = greeting(s.arena, true);
    CHECK(my_decode_handshake(g, &h));
    CHECK_STR(h.version, S("8.0.36"));
    CHECK_EQ(h.connection_id, 42);
    CHECK(!memcmp(h.nonce, "abcdefghijklmnopqrst", 20));
    CHECK_STR(h.plugin, S("caching_sha2_password"));
    CHECK(h.capabilities & MY_CLIENT_SSL);
    CHECK_EQ(h.charset, 45);
    CHECK_EQ(h.status, 2);
    for (usize n = 0; n < g.len - 23; n++) CHECK(!my_decode_handshake(str_sub(g, 0, n), &h));
    CHECK(my_decode_handshake(greeting(s.arena, false), &h));
    CHECK_STR(h.plugin, S(""));
    Str v9 = str_dup(s.arena, g);
    ((char *)v9.ptr)[0] = 9;
    CHECK(!my_decode_handshake(v9, &h));

    MyOk ok;
    CHECK(my_decode_ok(S("\x00\x03\x05\x02\x00\x01\x00info"), &ok));
    CHECK(ok.affected == 3 && ok.insert_id == 5 && ok.status == 2 && ok.warnings == 1);
    CHECK_STR(ok.info, S("info"));
    CHECK(!my_decode_ok(S("\x00\x03\x05\x02\x00\x01"), &ok));
    CHECK(!my_decode_ok(S("\x01\x00\x00\x02\x00\x00\x00"), &ok));

    MyErr err;
    CHECK(my_decode_err(S("\xff\x7a\x04#42S02Table missing"), &err));
    CHECK_EQ(err.code, 1146);
    CHECK_STR(str_from_cstr(err.state), S("42S02"));
    CHECK_STR(err.message, S("Table missing"));
    CHECK(my_decode_err(S("\xff\x15\x04no state"), &err));
    CHECK_STR(str_from_cstr(err.state), S("HY000"));
    // '#' and five bytes that are not a SQLSTATE: the message, not the state.
    CHECK(my_decode_err((Str){"\xff\x15\x04#R\x03\x00\x84\x10!", 10}, &err));
    CHECK_STR(str_from_cstr(err.state), S("HY000"));
    CHECK_EQ(err.message.len, 7);
    CHECK(!my_decode_err(S("\xff\x15"), &err));
    CHECK(!my_decode_err(S("\x00\x15\x04"), &err));

    u16 w, st;
    CHECK(my_decode_eof(S("\xfe\x01\x00\x08\x00"), &w, &st));
    CHECK(w == 1 && st == 8);
    CHECK(!my_decode_eof(S("\xfe\x00\x00\x00\x00\x00\x00\x00\x00"), &w, &st));
    CHECK(my_is_eof(S("\xfe\x00\x00\x02\x00\x00\x00"), true));
    CHECK(my_is_eof(S("\xfe\x00\x00\x02\x00"), false));
    CHECK(!my_is_eof(S("\xfe\x00\x00\x02\x00\x00\x00\x00\x00"), false));
    CHECK(!my_is_eof(S("\x03"
                       "abc"),
                     true));

    ByteBuf col = {0};
    const char *parts[] = {"def", "app", "u", "users", "id", "id"};
    for (int i = 0; i < 6; i++) my_put_lenenc_str(&col, str_from_cstr(parts[i]));
    u8 fixed[] = {12, 63, 0, 11, 0, 0, 0, 3, 3, 0x42, 0, 0, 0};
    array_append(&col, fixed, sizeof fixed);
    MyColumn c;
    CHECK(my_decode_column((Str){(const char *)col.items, col.len}, &c));
    CHECK_STR(c.name, S("id"));
    CHECK_STR(c.schema, S("app"));
    CHECK_EQ(c.type, 3);
    CHECK_EQ(c.charset, 63);
    CHECK_EQ(c.length, 11);
    CHECK_EQ(c.flags, 0x4203);
    CHECK(!my_decode_column((Str){(const char *)col.items, col.len - 1}, &c));
    array_free(&col);

    Str cells[3];
    bool nulls[3];
    CHECK(my_decode_row(S("\x01"
                          "a\xfb\x02"
                          "bc"),
                        3, cells, nulls));
    CHECK_STR(cells[0], S("a"));
    CHECK(nulls[1]);
    CHECK_STR(cells[2], S("bc"));
    CHECK(!my_decode_row(S("\x01"
                           "a\xfb"),
                         3, cells, nulls));
    CHECK(!my_decode_row(S("\x01"
                           "a\xfb\x01"
                           "bx"),
                         3, cells, nulls)); // a byte too many

    Str plugin, data;
    CHECK(my_decode_auth_switch(S("\xfemysql_native_password\0abcdefghijklmnopqrst\0"), &plugin,
                                &data));
    CHECK_STR(plugin, S("mysql_native_password"));
    CHECK_EQ(data.len, 20);
    CHECK(!my_decode_auth_switch(S("\xfeno-nul"), &plugin, &data));

    CHECK_EQ(my_type_oid(3, 63), DB_OID_INT4);
    CHECK_EQ(my_type_oid(8, 63), DB_OID_INT8);
    CHECK_EQ(my_type_oid(1, 63), DB_OID_INT2);
    CHECK_EQ(my_type_oid(246, 63), DB_OID_NUMERIC);
    CHECK_EQ(my_type_oid(5, 63), DB_OID_FLOAT8);
    CHECK_EQ(my_type_oid(4, 63), DB_OID_FLOAT4);
    CHECK_EQ(my_type_oid(12, 63), DB_OID_TIMESTAMP);
    CHECK_EQ(my_type_oid(10, 63), DB_OID_DATE);
    CHECK_EQ(my_type_oid(11, 63), DB_OID_TIME);
    CHECK_EQ(my_type_oid(245, 63), DB_OID_JSON);
    CHECK_EQ(my_type_oid(252, 63), DB_OID_BYTEA);
    CHECK_EQ(my_type_oid(252, 255), DB_OID_TEXT);
    CHECK_EQ(my_type_oid(16, 63), DB_OID_BYTEA);
    CHECK_EQ(my_type_oid(253, 45), DB_OID_TEXT);
    scratch_end(s);
}

// --- sessions against tests/fake_mysql.c -----------------------------------------------

typedef struct FakeMy {
    Process *process;
    u16 port;
    char dir[64];
} FakeMy;

static const char *const k_my_cert_files[] = {"ca.pem",       "server.pem",  "server.key",
                                              "expired.pem",  "expired.key", "other_ca.pem",
                                              "stranger.pem", "stranger.key"};

// extra: more arguments, NULL-terminated, or NULL.
static FakeMy my_start(const char *auth, bool tls, const char *const *extra) {
    FakeMy f = {0};
    if (tls) {
        snprintf(f.dir, sizeof f.dir, "/tmp/wye_my_XXXXXX");
        char error[256];
        CHECK(test_temp_dir(f.dir) != NULL);
        CHECK(tls_make_test_certs(f.dir, error, sizeof error));
    }
    char *argv[16];
    int n = 0;
    argv[n++] = WYE_FAKE_MYSQL;
    argv[n++] = "--auth";
    argv[n++] = (char *)auth;
    argv[n++] = "--password";
    argv[n++] = "s3cret";
    if (tls) {
        argv[n++] = "--tls";
        argv[n++] = f.dir;
    }
    for (int i = 0; extra && extra[i] && n < 15; i++) argv[n++] = (char *)extra[i];
    argv[n] = NULL;
    f.process = process_start(argv, NULL, NULL, NULL, NULL);
    CHECK(f.process != NULL);
    ByteBuf out = {0};
    for (int i = 0; f.process && i < 30000 && !(out.len && out.items[out.len - 1] == '\n'); i++) {
        channel_receive(process_channel(f.process), &out);
        os_sleep_ms(1);
    }
    array_push(&out, 0);
    f.port = (u16)atoi((const char *)out.items);
    CHECK(f.port > 0);
    array_free(&out);
    return f;
}

static void my_stop(FakeMy *f) {
    if (f->process) process_stop(f->process, 1000);
    if (!f->dir[0]) return;
    char path[128];
    for (usize i = 0; i < ARRAY_LEN(k_my_cert_files); i++) {
        snprintf(path, sizeof path, "%s/%s", f->dir, k_my_cert_files[i]);
        os_remove_file(path);
    }
    rmdir(f->dir);
}

static DbConn *my_open(const FakeMy *f, DbSslMode mode, bool read_only, const char *password) {
    DbConnect o = {.driver = SQL_MYSQL,
                   .host = "127.0.0.1",
                   .port = f->port,
                   .database = "app",
                   .user = "me",
                   .sslmode = mode,
                   .read_only = read_only,
                   .connect_timeout_ms = 5000};
    char pw[64];
    snprintf(pw, sizeof pw, "%s", password ? password : "");
    return db_open(&o, password ? pw : NULL, NULL, NULL);
}

typedef struct MySeen {
    char kinds[96];
    u32 rows;
    char text[256];
    char code[8];
    char cell[64]; // the first cell of the last page
    u32 type;      // the first column's type oid
} MySeen;

static MySeen my_wait(DbConn *c, const char *until) {
    static const char k_letters[] = "cPFLTRSKNED";
    MySeen s = {0};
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
        if (e.kind == PG_EV_ROWS) {
            s.rows += e.page->rows;
            if (e.page->cols) snprintf(s.cell, sizeof s.cell, "%.*s", STR_ARG(e.page->cells[0]));
        }
        if (e.kind == PG_EV_COLUMNS && e.column_count) s.type = e.columns[0].type_oid;
        if (e.text.len) snprintf(s.text, sizeof s.text, "%.*s", STR_ARG(e.text));
        if (e.has_notice && e.notice.code.len)
            snprintf(s.code, sizeof s.code, "%.*s", STR_ARG(e.notice.code));
        pg_event_free(&e);
        if (strchr(until, letter)) break;
    }
    s.kinds[n] = 0;
    return s;
}

static void my_expect(DbConn *c, const char *until, const char *expected, int line) {
    MySeen s = my_wait(c, until);
    if (strcmp(s.kinds, expected))
        test_fail(__FILE__, line, "events \"%s\", expected \"%s\" (%s)", s.kinds, expected, s.text);
}
#define MY_EXPECT(c, until, expected) my_expect(c, until, expected, __LINE__)

static MySeen my_run(DbConn *c, const char *sql, bool atomic) {
    db_run(c, &(PgQuery){.sql = str_from_cstr(sql), .simple = true, .atomic = atomic});
    return my_wait(c, "DLF");
}

TEST(mysql_session_native_password) {
    FakeMy f = my_start("native", false, NULL);
    DbConn *c = my_open(&f, DB_SSL_PREFER, false, "s3cret");
    MySeen s = my_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("c"));
    CHECK_STR(str_from_cstr(s.text), S("8.0.36-fake"));
    ArenaMark a = scratch_begin(NULL);
    CHECK_STR(db_parameter(c, "server_version", a.arena), S("8.0.36-fake"));
    CHECK_STR(db_parameter(c, "default_transaction_read_only", a.arena), S("off"));
    scratch_end(a);
    s = my_run(c, "SELECT n FROM numbers", false);
    CHECK_STR(str_from_cstr(s.kinds), S("TRRRKD"));
    CHECK_EQ(s.rows, 1200);
    CHECK_STR(str_from_cstr(s.text), S("SELECT 1200"));
    CHECK_EQ(s.type, DB_OID_INT8);
    s = my_run(c, "SELEC 1", false);
    CHECK_STR(str_from_cstr(s.kinds), S("ED"));
    CHECK_STR(str_from_cstr(s.code), S("42000"));
    // A script stops at its first error.
    s = my_run(c, "SELECT 1; SELECT * FROM missing_table; SELECT 2", false);
    CHECK_STR(str_from_cstr(s.kinds), S("TRKED"));
    CHECK_STR(str_from_cstr(s.code), S("42S02"));
    s = my_run(c, "UPDATE t SET a = 1 WHERE `id` = '3'", false);
    CHECK_STR(str_from_cstr(s.kinds), S("KD"));
    CHECK_STR(str_from_cstr(s.text), S("UPDATE 1"));
    s = my_run(c, "INSERT INTO t VALUES (1), (2), (3)", false);
    CHECK_STR(str_from_cstr(s.text), S("INSERT 0 3"));
    // Parameters are bound as literals.
    db_run(c, &(PgQuery){.sql = S("SELECT * FROM `app`.`users` WHERE (`id`) > ($1) LIMIT 2"),
                         .params = (Str[]){S("998")},
                         .param_count = 1});
    s = my_wait(c, "DLF");
    CHECK_EQ(s.rows, 2);
    CHECK_STR(str_from_cstr(s.cell), S("999"));
    s = my_run(c, "SELECT x'00ff'", false);
    CHECK_STR(str_from_cstr(s.cell), S("\\x00ff"));
    CHECK_EQ(s.type, DB_OID_BYTEA);
    s = my_run(c, "SELECT 'warn'", false);
    CHECK_STR(str_from_cstr(s.kinds), S("TRKND"));
    // A procedure's results, each its own, then the call's OK.
    s = my_run(c, "CALL multi()", false);
    CHECK_STR(str_from_cstr(s.kinds), S("TRKTRKKD"));
    s = my_run(c, "  -- nothing\n", false);
    CHECK_STR(str_from_cstr(s.kinds), S("D"));
    s = my_run(c, "SELECT 'open", false);
    CHECK_STR(str_from_cstr(s.kinds), S("ED"));
    db_close(c);
    my_stop(&f);
}

TEST(mysql_session_without_deprecate_eof) {
    const char *extra[] = {"--deprecate-eof", "off", NULL};
    FakeMy f = my_start("native", false, extra);
    DbConn *c = my_open(&f, DB_SSL_DISABLE, false, "s3cret");
    MY_EXPECT(c, "cFL", "c");
    MySeen s = my_run(c, "SELECT n FROM numbers", false);
    CHECK_EQ(s.rows, 1200);
    CHECK_STR(str_from_cstr(s.kinds), S("TRRRKD"));
    s = my_run(c, "CALL multi()", false);
    CHECK_STR(str_from_cstr(s.kinds), S("TRKTRKKD"));
    s = my_run(c, "SELECT 'warn'", false);
    CHECK_STR(str_from_cstr(s.kinds), S("TRKND"));
    db_close(c);
    my_stop(&f);
}

TEST(mysql_session_caching_sha2_and_switch) {
    FakeMy f = my_start("caching_sha2", false, NULL);
    DbConn *c = my_open(&f, DB_SSL_PREFER, false, "s3cret");
    MY_EXPECT(c, "cFL", "c");
    db_close(c);
    c = my_open(&f, DB_SSL_PREFER, false, "wrong");
    MySeen s = my_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    CHECK_STR(str_from_cstr(s.code), S("28000"));
    db_close(c);
    // No password at all: the person is asked for one.
    c = my_open(&f, DB_SSL_PREFER, false, NULL);
    s = my_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("PF"));
    db_close(c);
    my_stop(&f);
    f = my_start("switch", false, NULL);
    c = my_open(&f, DB_SSL_PREFER, false, "s3cret");
    MY_EXPECT(c, "cFL", "c");
    db_close(c);
    my_stop(&f);
}

TEST(mysql_session_full_authentication_needs_tls) {
    const char *extra[] = {"--full-auth", NULL};
    FakeMy f = my_start("caching_sha2", false, extra);
    DbConn *c = my_open(&f, DB_SSL_PREFER, false, "s3cret");
    MySeen s = my_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    CHECK(strstr(s.text, "TLS") != NULL);
    db_close(c);
    // sslmode require on a server without TLS.
    c = my_open(&f, DB_SSL_REQUIRE, false, "s3cret");
    s = my_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    CHECK(strstr(s.text, "does not accept TLS") != NULL);
    db_close(c);
    my_stop(&f);
    f = my_start("caching_sha2", true, extra);
    c = my_open(&f, DB_SSL_REQUIRE, false, "s3cret");
    MY_EXPECT(c, "cFL", "c");
    s = my_run(c, "SELECT n FROM numbers", false);
    CHECK_EQ(s.rows, 1200);
    db_close(c);
    // verify-full checks the certificate against the test CA.
    DbConnect o = {.driver = SQL_MYSQL,
                   .host = "localhost",
                   .port = f.port,
                   .database = "app",
                   .user = "me",
                   .sslmode = DB_SSL_VERIFY_FULL,
                   .connect_timeout_ms = 5000};
    char rootcert[128], pw[] = "s3cret";
    snprintf(rootcert, sizeof rootcert, "%s/other_ca.pem", f.dir);
    o.sslrootcert = rootcert;
    c = db_open(&o, pw, NULL, NULL);
    s = my_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    db_close(c);
    snprintf(rootcert, sizeof rootcert, "%s/ca.pem", f.dir);
    char pw2[] = "s3cret";
    c = db_open(&o, pw2, NULL, NULL);
    MY_EXPECT(c, "cFL", "c");
    db_close(c);
    my_stop(&f);
}

TEST(mysql_session_atomic_and_read_only) {
    FakeMy f = my_start("native", false, NULL);
    DbConn *c = my_open(&f, DB_SSL_PREFER, false, "s3cret");
    MY_EXPECT(c, "cFL", "c");
    // An atomic script that fails is rolled back, and says nothing of its own BEGIN.
    MySeen s = my_run(c, "INSERT INTO t VALUES (1); INSERT INTO t VALUES ('duplicate')", true);
    CHECK_STR(str_from_cstr(s.kinds), S("KED"));
    CHECK_STR(str_from_cstr(s.code), S("23000"));
    s = my_run(c, "SELECT in_transaction", false);
    CHECK_STR(str_from_cstr(s.cell), S("0"));
    s = my_run(c, "INSERT INTO t VALUES (1); INSERT INTO t VALUES (2)", true);
    CHECK_STR(str_from_cstr(s.kinds), S("KKD"));
    db_close(c);
    c = my_open(&f, DB_SSL_PREFER, true, "s3cret");
    MY_EXPECT(c, "cFL", "c");
    ArenaMark a = scratch_begin(NULL);
    CHECK_STR(db_parameter(c, "default_transaction_read_only", a.arena), S("on"));
    scratch_end(a);
    s = my_run(c, "UPDATE t SET a = 1", false);
    CHECK_STR(str_from_cstr(s.kinds), S("ED"));
    CHECK_STR(str_from_cstr(s.code), S("25006"));
    db_close(c);
    my_stop(&f);
}

TEST(mysql_session_cancel_and_loss) {
    FakeMy f = my_start("native", false, NULL);
    DbConn *c = my_open(&f, DB_SSL_PREFER, false, "s3cret");
    MY_EXPECT(c, "cFL", "c");
    db_run(c, &(PgQuery){.sql = S("SELECT SLEEP(100)")});
    os_sleep_ms(100);
    db_cancel(c);
    MySeen s = my_wait(c, "DLF");
    CHECK_STR(str_from_cstr(s.kinds), S("ED"));
    CHECK_STR(str_from_cstr(s.code), S("70100"));
    // The session goes on after it.
    s = my_run(c, "SELECT 1", false);
    CHECK_STR(str_from_cstr(s.kinds), S("TRKD"));
    db_run(c, &(PgQuery){.sql = S("SELECT 'bye'")});
    s = my_wait(c, "LF");
    CHECK_STR(str_from_cstr(s.kinds), S("TEDL"));
    db_close(c);
    my_stop(&f);
}

// --- the session alone, fed what a server would say -----------------------------------------

typedef struct Direct {
    void *s;
    u8 seq; // of the next packet the server sends
} Direct;

static void direct_send(Direct *d, Str payload) {
    ByteBuf b = {0};
    my_frames_write(&b, &d->seq, payload);
    k_mysql_session.feed(d->s, b.items, b.len);
    array_free(&b);
}

// What the client wrote since last asked, as one payload (its first packet).
static Str direct_written(Direct *d, Arena *arena, u8 *seq) {
    Str out = k_mysql_session.out(d->s);
    ByteBuf p = {0};
    usize used = 0;
    u8 s = out.len >= 4 ? (u8)out.ptr[3] : 0;
    *seq = s;
    Str got = S("");
    if (out.len && my_frames_read(out, &s, &p, &used) == 1)
        got = str_dup(arena, (Str){(const char *)p.items, p.len});
    k_mysql_session.sent(d->s, out.len);
    array_free(&p);
    d->seq = (u8)(s);
    return got;
}

static void direct_events(Direct *d, char *kinds, usize cap, char *text, usize text_cap) {
    static const char k_letters[] = "cPFLTRSKNED";
    usize n = 0;
    PgEvent e;
    if (text) text[0] = 0;
    while (k_mysql_session.next_event(d->s, &e)) {
        if (n + 1 < cap) kinds[n++] = k_letters[e.kind];
        if (text && e.text.len) snprintf(text, text_cap, "%.*s", STR_ARG(e.text));
        pg_event_free(&e);
    }
    kinds[n] = 0;
}

static Direct direct_open(bool password, bool read_only, const char *plugin) {
    DbSessionOptions o = {.user = "me", .database = "app", .read_only = read_only};
    char pw[] = "pw";
    Direct d = {k_mysql_session.open(&o, password ? pw : NULL, password ? 2 : 0), 0};
    ArenaMark a = scratch_begin(NULL);
    ByteBuf g = {0};
    Str base = greeting(a.arena, true);
    // greeting() names caching_sha2_password; the method is swapped for the one asked.
    usize name_at = base.len - 22;
    array_append(&g, (const u8 *)base.ptr, name_at);
    array_append(&g, (const u8 *)plugin, strlen(plugin) + 1);
    direct_send(&d, (Str){(const char *)g.items, g.len});
    array_free(&g);
    scratch_end(a);
    return d;
}

static void direct_free(Direct *d) {
    k_mysql_session.free(d->s);
}

TEST(mysql_session_answers_what_the_server_asks) {
    ArenaMark a = scratch_begin(NULL);
    char kinds[32], text[256];
    u8 seq;
    // The response: the user, the scramble of the method named, the database, the method.
    Direct d = direct_open(true, false, "mysql_native_password");
    Str r = direct_written(&d, a.arena, &seq);
    CHECK_EQ(seq, 1);
    CHECK(str_find(r, S("me\0")) != STR_NPOS);
    CHECK(str_find(r, S("app\0mysql_native_password")) != STR_NPOS);
    u32 caps =
        (u8)r.ptr[0] | (u32)(u8)r.ptr[1] << 8 | (u32)(u8)r.ptr[2] << 16 | (u32)(u8)r.ptr[3] << 24;
    CHECK(caps & MY_CLIENT_CONNECT_WITH_DB);
    CHECK(caps & MY_CLIENT_PROTOCOL_41);
    CHECK(!(caps & MY_CLIENT_SSL)); // sslmode disable
    CHECK(!(caps & MY_CLIENT_MULTI_STATEMENTS));
    CHECK_EQ((u8)r.ptr[8], 45);
    u8 want[20];
    my_scramble_native(want, S("pw"), (const u8 *)"abcdefghijklmnopqrst", 20);
    CHECK(memmem(r.ptr, r.len, want, 20) != NULL);
    // A switch to a method Wye does not speak.
    direct_send(&d, S("\xfe"
                      "auth_gssapi_client\0data\0"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("F"));
    CHECK(strstr(text, "auth_gssapi_client") != NULL);
    direct_free(&d);

    // A switch to clear text, without TLS: refused, saying how.
    d = direct_open(true, false, "caching_sha2_password");
    direct_written(&d, a.arena, &seq);
    direct_send(&d, S("\xfemysql_clear_password\0"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("F"));
    CHECK(strstr(text, "sslmode") != NULL);
    direct_free(&d);

    // A switch with a new nonce: the answer is the scramble of that one.
    d = direct_open(true, false, "caching_sha2_password");
    direct_written(&d, a.arena, &seq);
    direct_send(&d, S("\xfemysql_native_password\0ABCDEFGHIJKLMNOPQRST\0"));
    r = direct_written(&d, a.arena, &seq);
    my_scramble_native(want, S("pw"), (const u8 *)"ABCDEFGHIJKLMNOPQRST", 20);
    CHECK_EQ(r.len, 20);
    CHECK(r.len == 20 && !memcmp(r.ptr, want, 20));
    CHECK_EQ(seq, 3);
    // Then OK: connected, and the password is gone.
    direct_send(&d, S("\x00\x00\x00\x02\x00\x00\x00"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("c"));
    CHECK_STR(str_from_cstr(text), S("8.0.36"));
    CHECK_STR(k_mysql_session.parameter(d.s, "connection_id"), S("42"));
    CHECK_STR(k_mysql_session.parameter(d.s, "server_version"), S("8.0.36"));
    CHECK_STR(k_mysql_session.parameter(d.s, "default_transaction_read_only"), S("off"));
    CHECK_STR(k_mysql_session.parameter(d.s, "TimeZone"), S(""));
    CHECK_EQ(k_mysql_session.state(d.s), PG_IDLE);

    // LOAD DATA LOCAL asks for a file: an empty packet says there is none.
    k_mysql_session.run(d.s, 1,
                        &(PgQuery){.sql = S("LOAD DATA LOCAL INFILE '/etc/passwd' INTO TABLE t")});
    r = direct_written(&d, a.arena, &seq);
    CHECK_EQ(seq, 0);
    CHECK_EQ((u8)r.ptr[0], 0x03);
    CHECK_EQ(k_mysql_session.state(d.s), PG_BUSY);
    direct_send(&d, S("\xfb/etc/passwd"));
    r = direct_written(&d, a.arena, &seq);
    CHECK_EQ(r.len, 0);
    CHECK_EQ(seq, 2);
    direct_send(&d, S("\xff\x15\x04#HY000no file"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("ED"));
    CHECK_EQ(k_mysql_session.state(d.s), PG_IDLE);

    // DELETE and REPLACE count rows; a CREATE does not; warnings become a notice.
    k_mysql_session.run(
        d.s, 2,
        &(PgQuery){.sql = S("DELETE FROM t; REPLACE INTO t VALUES (1); CREATE TABLE u (a int)")});
    direct_written(&d, a.arena, &seq);
    direct_send(&d, S("\x00\x04\x00\x02\x00\x02\x00"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("KN"));
    CHECK_STR(str_from_cstr(text), S("2 warnings (SHOW WARNINGS lists them)"));
    direct_written(&d, a.arena, &seq);
    direct_send(&d, S("\x00\x01\x00\x02\x00\x01\x00"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("KN"));
    CHECK_STR(str_from_cstr(text), S("1 warning (SHOW WARNINGS lists them)"));
    direct_written(&d, a.arena, &seq);
    direct_send(&d, S("\x00\x00\x00\x02\x00\x00\x00"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("KD"));
    CHECK_STR(str_from_cstr(text), S("CREATE"));

    // A packet out of sequence ends the session.
    k_mysql_session.run(d.s, 3, &(PgQuery){.sql = S("SELECT 1")});
    direct_written(&d, a.arena, &seq);
    d.seq = 5;
    direct_send(&d, S("\x00\x00\x00\x02\x00\x00\x00"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("EDL"));
    CHECK(strstr(text, "sequence") != NULL);
    CHECK_EQ(k_mysql_session.state(d.s), PG_CLOSED);
    k_mysql_session.run(d.s, 4, &(PgQuery){.sql = S("SELECT 1")});
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("ED"));
    CHECK_STR(str_from_cstr(text), S("not connected"));
    direct_free(&d);
    scratch_end(a);
}

TEST(mysql_session_connecting_fails_clearly) {
    ArenaMark a = scratch_begin(NULL);
    char kinds[32], text[256];
    u8 seq;
    // An error instead of a greeting (too many connections, a host refused).
    DbSessionOptions o = {.user = "me"};
    Direct d = {k_mysql_session.open(&o, NULL, 0), 0};
    direct_send(&d, S("\xff\x10\x04Too many connections"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("F"));
    CHECK_STR(str_from_cstr(text), S("Too many connections"));
    CHECK_EQ(k_mysql_session.state(d.s), PG_FAILED);
    direct_free(&d);
    // Something else than a greeting.
    d = (Direct){k_mysql_session.open(&o, NULL, 0), 0};
    direct_send(&d, S("HTTP/1.1 400"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("F"));
    direct_free(&d);
    // Without a password, an empty answer; refused, the person is asked for one.
    d = direct_open(false, false, "mysql_native_password");
    Str r = direct_written(&d, a.arena, &seq);
    CHECK(str_find(r, S("app\0mysql_native_password")) != STR_NPOS);
    direct_send(&d, S("\xff\x15\x04#28000Access denied (using password: NO)"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("PF"));
    direct_free(&d);
    // With a password, refused: no question, the server's words.
    d = direct_open(true, false, "mysql_native_password");
    direct_written(&d, a.arena, &seq);
    direct_send(&d, S("\xff\x15\x04#28000Access denied"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("F"));
    CHECK_STR(str_from_cstr(text), S("Access denied"));
    direct_free(&d);
    // caching_sha2_password: the fast path, then OK; read-only asks the server to enforce it.
    d = direct_open(true, true, "caching_sha2_password");
    r = direct_written(&d, a.arena, &seq);
    u8 want[32];
    my_scramble_sha2(want, S("pw"), (const u8 *)"abcdefghijklmnopqrst", 20);
    CHECK(memmem(r.ptr, r.len, want, 32) != NULL);
    direct_send(&d, S("\x01\x03"));
    CHECK_EQ(k_mysql_session.out(d.s).len, 0);
    direct_send(&d, S("\x00\x00\x00\x02\x00\x00\x00"));
    r = direct_written(&d, a.arena, &seq);
    CHECK_STR(r, S("\x03SET SESSION TRANSACTION READ ONLY"));
    CHECK_EQ(seq, 0);
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S(""));
    CHECK_EQ(k_mysql_session.state(d.s), PG_STARTING);
    direct_send(&d, S("\x00\x00\x00\x02\x00\x00\x00"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("c"));
    CHECK_STR(k_mysql_session.parameter(d.s, "default_transaction_read_only"), S("on"));
    // Terminate says COM_QUIT once.
    k_mysql_session.terminate(d.s);
    r = direct_written(&d, a.arena, &seq);
    CHECK_STR(r, S("\x01"));
    k_mysql_session.terminate(d.s);
    CHECK_EQ(k_mysql_session.out(d.s).len, 0);
    direct_free(&d);
    // Read-only refused by the server: no session.
    d = direct_open(true, true, "mysql_native_password");
    direct_written(&d, a.arena, &seq);
    direct_send(&d, S("\x00\x00\x00\x02\x00\x00\x00"));
    direct_written(&d, a.arena, &seq);
    direct_send(&d, S("\xff\x15\x04#HY000nope"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("F"));
    CHECK(strstr(text, "read-only") != NULL);
    direct_free(&d);
    // The full path of caching_sha2_password without TLS: refused, saying how.
    d = direct_open(true, false, "caching_sha2_password");
    direct_written(&d, a.arena, &seq);
    direct_send(&d, S("\x01\x04"));
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("F"));
    CHECK(strstr(text, "TLS") != NULL);
    CHECK_EQ(k_mysql_session.out(d.s).len, 0); // the password never went out
    direct_free(&d);
    // Over a Unix socket (encrypted) it goes, with a NUL after it.
    o = (DbSessionOptions){.user = "me", .encrypted = true};
    char pw[] = "pw";
    d = (Direct){k_mysql_session.open(&o, pw, 2), 0};
    direct_send(&d, greeting(a.arena, true));
    direct_written(&d, a.arena, &seq);
    direct_send(&d, S("\x01\x04"));
    r = direct_written(&d, a.arena, &seq);
    CHECK_STR(r, S("pw\0"));
    direct_free(&d);
    scratch_end(a);
}

// TLS is asked for when sslmode wants it and the server offers it.
TEST(mysql_session_asks_for_tls) {
    ArenaMark a = scratch_begin(NULL);
    char kinds[32], text[256];
    u8 seq;
    DbSessionOptions o = {.user = "me", .sslmode = DB_SSL_PREFER};
    char pw[] = "pw";
    Direct d = {k_mysql_session.open(&o, pw, 2), 0};
    direct_send(&d, greeting(a.arena, true));
    Str r = direct_written(&d, a.arena, &seq);
    CHECK_EQ(r.len, 32); // an SSLRequest: the head of a response, nothing more
    CHECK_EQ(seq, 1);
    u32 caps =
        (u8)r.ptr[0] | (u32)(u8)r.ptr[1] << 8 | (u32)(u8)r.ptr[2] << 16 | (u32)(u8)r.ptr[3] << 24;
    CHECK(caps & MY_CLIENT_SSL);
    CHECK(!(caps & MY_CLIENT_CONNECT_WITH_DB)); // no database given
    CHECK_EQ(k_mysql_session.tls_wanted(d.s), DB_TLS_DIRECT);
    k_mysql_session.tls_done(d.s, true, "");
    CHECK_EQ(k_mysql_session.tls_wanted(d.s), DB_TLS_NONE);
    r = direct_written(&d, a.arena, &seq);
    CHECK_EQ(seq, 2);
    CHECK(str_find(r, S("caching_sha2_password")) != STR_NPOS);
    // Over TLS the full path sends the password.
    direct_send(&d, S("\x01\x04"));
    r = direct_written(&d, a.arena, &seq);
    CHECK_STR(r, S("pw\0"));
    direct_free(&d);
    // A failed handshake ends the session with its reason.
    d = (Direct){k_mysql_session.open(&o, NULL, 0), 0};
    direct_send(&d, greeting(a.arena, true));
    direct_written(&d, a.arena, &seq);
    k_mysql_session.tls_done(d.s, false, "TLS: certificate has expired");
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("F"));
    CHECK_STR(str_from_cstr(text), S("TLS: certificate has expired"));
    direct_free(&d);
    // Bytes behind the greeting, before TLS: refused.
    d = (Direct){k_mysql_session.open(&o, NULL, 0), 0};
    ByteBuf b = {0};
    u8 s0 = 0;
    my_frames_write(&b, &s0, greeting(a.arena, true));
    array_append(&b, (const u8 *)"\x01\x00\x00\x01x", 5);
    k_mysql_session.feed(d.s, b.items, b.len);
    array_free(&b);
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("F"));
    CHECK(strstr(text, "before the TLS handshake") != NULL);
    direct_free(&d);
    // sslmode disable: never asked; require without an offer: refused.
    o.sslmode = DB_SSL_REQUIRE;
    d = (Direct){k_mysql_session.open(&o, NULL, 0), 0};
    Str g = str_dup(a.arena, greeting(a.arena, true));
    ((char *)g.ptr)[22] = (char)((u8)g.ptr[22] & ~0x08); // MY_CLIENT_SSL off
    direct_send(&d, g);
    direct_events(&d, kinds, sizeof kinds, text, sizeof text);
    CHECK_STR(str_from_cstr(kinds), S("F"));
    CHECK(strstr(text, "\"require\"") != NULL);
    direct_free(&d);
    scratch_end(a);
}

TEST(db_sessions_take_nothing_sent_before_writing) {
    // The writer may ask with nothing queued, before any buffer exists.
    const DbSessionOps *ops[] = {&k_mysql_session, &k_tds_session, &k_sqlite_session};
    for (usize i = 0; i < ARRAY_LEN(ops); i++) {
        DbSessionOptions o = {.user = "me"};
        void *s = ops[i]->open(&o, NULL, 0);
        CHECK_EQ(ops[i]->out(s).len, 0);
        ops[i]->sent(s, 0);
        CHECK_EQ(ops[i]->out(s).len, 0);
        ops[i]->free(s);
    }
}
