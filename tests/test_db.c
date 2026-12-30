// Data sources: hashes, the PostgreSQL protocol, the session state machine, the SQL
// tokenizer and its safety rules, data source settings, passwords and the catalog.
#include "test.h"

#include "base/base64.h"
#include "base/json.h"
#include "base/md5.h"
#include "base/sha256.h"
#include "db/catalog.h"
#include "db/db.h"
#include "db/edit.h"
#include "db/export.h"
#include "db/pg.h"
#include "db/pg_proto.h"
#include "db/session.h"
#include "db/sources.h"
#include "db/sql.h"
#include "pg_server.h"
#include "platform/channel.h"
#include "platform/os.h"
#include "platform/process.h"
#include "platform/tls.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static Str hex32(Arena *a, const u8 *d, usize n) {
    char *out = arena_push(a, n * 2 + 1, 1);
    for (usize i = 0; i < n; i++) snprintf(out + i * 2, 3, "%02x", d[i]);
    return (Str){out, n * 2};
}

// --- hashes ------------------------------------------------------------------------------

TEST(db_md5_vectors) {
    static const char *const in[] = {
        "", "abc", "message digest", "abcdefghijklmnopqrstuvwxyz",
        "12345678901234567890123456789012345678901234567890123456789012345678901234567890"};
    static const char *const out[] = {
        "d41d8cd98f00b204e9800998ecf8427e", "900150983cd24fb0d6963f7d28e17f72",
        "f96b697d7cb7938d525a2f31aaf161d0", "c3fcd3d76192e4007dfb496cca67e13b",
        "57edf4a22be3c955ac49da2e2107b67a"};
    for (usize i = 0; i < ARRAY_LEN(in); i++) {
        Md5 m;
        u8 d[16];
        char hex[33];
        md5_init(&m);
        // In two pieces, so the block boundary is crossed in the middle of an update.
        usize half = strlen(in[i]) / 2;
        md5_update(&m, in[i], half);
        md5_update(&m, in[i] + half, strlen(in[i]) - half);
        md5_final(&m, d);
        md5_hex(d, hex);
        CHECK_STR(str_from_cstr(hex), str_from_cstr(out[i]));
    }
}

TEST(db_pbkdf2_vectors) {
    ArenaMark s = scratch_begin(NULL);
    u8 out[32];
    pbkdf2_sha256(out, "passwd", 6, "salt", 4, 1);
    CHECK_STR(hex32(s.arena, out, 32),
              S("55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"));
    pbkdf2_sha256(out, "password", 8, "salt", 4, 4096);
    CHECK_STR(hex32(s.arena, out, 32),
              S("c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a"));
    scratch_end(s);
}

TEST(db_base64_decode) {
    ArenaMark s = scratch_begin(NULL);
    static const char *const plain[] = {"", "f", "fo", "foo", "foob", "fooba", "foobar"};
    for (usize i = 0; i < ARRAY_LEN(plain); i++) {
        Str enc = base64_encode(s.arena, str_from_cstr(plain[i])), dec;
        CHECK(base64_decode(s.arena, enc, &dec));
        CHECK_STR(dec, str_from_cstr(plain[i]));
    }
    Str dec;
    CHECK(!base64_decode(s.arena, S("Zm9"), &dec));  // not a multiple of four
    CHECK(!base64_decode(s.arena, S("Zm=v"), &dec)); // padding in the middle
    CHECK(!base64_decode(s.arena, S("Zm9v!A=="), &dec));
    scratch_end(s);
}

// --- protocol ----------------------------------------------------------------------------

TEST(db_scram_rfc7677) {
    // The example of RFC 7677, section 3.
    ArenaMark s = scratch_begin(NULL);
    PgScram sc;
    Str first = pg_scram_first(&sc, s.arena, S("user"), "rOprNGfwEbeRWgbNEkqO");
    CHECK_STR(first, S("n,,n=user,r=rOprNGfwEbeRWgbNEkqO"));
    Str server_first = S("r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,"
                         "s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096");
    Str final;
    char err[200];
    CHECK(pg_scram_final(&sc, s.arena, server_first, S("pencil"), &final, err, sizeof err));
    CHECK_STR(final, S("c=biws,r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,"
                       "p=dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ="));
    CHECK(
        pg_scram_verify(&sc, S("v=6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4="), err, sizeof err));
    // A server that cannot prove it knows the password is refused.
    PgScram bad;
    pg_scram_first(&bad, s.arena, S("user"), "rOprNGfwEbeRWgbNEkqO");
    CHECK(pg_scram_final(&bad, s.arena, server_first, S("pencil"), &final, err, sizeof err));
    CHECK(!pg_scram_verify(&bad, S("v=AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA="), err,
                           sizeof err));
    // A nonce that does not extend ours, or an absurd iteration count.
    pg_scram_first(&bad, s.arena, S(""), "abc");
    CHECK(!pg_scram_final(&bad, s.arena, S("r=xyz123,s=QSXCR+Q6sek8bf92,i=4096"), S("p"), &final,
                          err, sizeof err));
    pg_scram_first(&bad, s.arena, S(""), "abc");
    CHECK(!pg_scram_final(&bad, s.arena, S("r=abc123,s=QSXCR+Q6sek8bf92,i=0"), S("p"), &final, err,
                          sizeof err));
    pg_scram_first(&bad, s.arena, S(""), "abc");
    CHECK(!pg_scram_final(&bad, s.arena, S("r=abc123,s=QSXCR+Q6sek8bf92,i=99999999"), S("p"),
                          &final, err, sizeof err));
    pg_scram_wipe(&sc);
    scratch_end(s);
}

TEST(db_md5_password) {
    char out[36];
    static const u8 salt[4] = {1, 2, 3, 4};
    pg_md5_password(out, S("postgres"), S("secret"), salt);
    CHECK_STR(str_from_cstr(out), S("md5bb41a296aab6baccb36ff243a562abff"));
}

TEST(db_parser_byte_at_a_time) {
    ByteBuf b = {0};
    be_auth(&b, 0, NULL, 0);
    be_param(&b, "server_version", "16.4");
    be_key(&b, 42, 7);
    be_ready(&b, 'I');
    const char *names[] = {"id", "name"};
    be_columns(&b, names, 2);
    const char *row[] = {"1", NULL};
    be_row(&b, row, 2);
    be_complete(&b, "SELECT 1");
    PgParser p;
    pg_parser_init(&p);
    char seen[16] = {0};
    u32 n = 0;
    for (usize i = 0; i < b.len; i++) {
        pg_parser_feed(&p, b.items + i, 1);
        PgMsg m;
        while (pg_parser_next(&p, &m) == 1 && n < 15) {
            seen[n++] = m.type;
            if (m.type == 'D') {
                Str cells[2];
                bool nulls[2];
                CHECK(pg_decode_data_row(m.body, 2, cells, nulls));
                CHECK_STR(cells[0], S("1"));
                CHECK(nulls[1]);
                CHECK(!pg_decode_data_row(m.body, 3, cells, nulls)); // the wrong count
            }
            if (m.type == 'C') {
                Str tag;
                u64 rows = 0;
                CHECK(pg_decode_command_complete(m.body, &tag));
                CHECK(pg_tag_rows(tag, &rows));
                CHECK_EQ(rows, 1);
            }
        }
    }
    CHECK_STR(str_from_cstr(seen), S("RSKZTDC"));
    CHECK_EQ(pg_parser_pending(&p), 0);
    pg_parser_free(&p);
    array_free(&b);
}

TEST(db_parser_rejects) {
    static const u8 short_len[] = {'Z', 0, 0, 0, 3};
    static const u8 huge[] = {'D', 0x7f, 0xff, 0xff, 0xff};
    static const u8 not_a_type[] = {0x01, 0, 0, 0, 4};
    const u8 *cases[] = {short_len, huge, not_a_type};
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        PgParser p;
        pg_parser_init(&p);
        pg_parser_feed(&p, cases[i], 5);
        PgMsg m;
        CHECK_EQ(pg_parser_next(&p, &m), -1);
        CHECK(p.error[0]);
        pg_parser_free(&p);
    }
    // A row description that claims more columns than its bytes can hold.
    ArenaMark s = scratch_begin(NULL);
    static const u8 lie[] = {0x06, 0x80};
    PgColumn *cols;
    u32 count;
    CHECK(!pg_decode_row_description((Str){(const char *)lie, 2}, s.arena, &cols, &count));
    // A data row cell longer than the message.
    static const u8 cell[] = {0, 1, 0, 0, 0, 9, 'a'};
    Str cells[1];
    bool nulls[1];
    CHECK(!pg_decode_data_row((Str){(const char *)cell, sizeof cell}, 1, cells, nulls));
    scratch_end(s);
}

TEST(db_notice_fields) {
    ByteBuf b = {0};
    be_notice(&b, 'E', "ERROR", "42601", "syntax error at or near \"FROM\"", 8);
    PgParser p;
    pg_parser_init(&p);
    pg_parser_feed(&p, b.items, b.len);
    PgMsg m;
    CHECK_EQ(pg_parser_next(&p, &m), 1);
    PgNotice n;
    CHECK(pg_decode_notice(m.body, &n));
    CHECK_STR(n.severity, S("ERROR"));
    CHECK_STR(n.code, S("42601"));
    CHECK_EQ(n.position, 8);
    pg_parser_free(&p);
    array_free(&b);
}

// --- the session -------------------------------------------------------------------------

// The types of the messages the client queued, consumed: "PBDEH". The startup message (which
// has no type) shows as '0'.
static void take_out(PgConn *c, char *types, usize cap, bool startup) {
    Str out = pg_conn_out(c);
    usize at = 0, n = 0;
    if (startup && out.len >= 4) {
        u32 len = (u32)((u8)out.ptr[0] << 24 | (u8)out.ptr[1] << 16 | (u8)out.ptr[2] << 8 |
                        (u8)out.ptr[3]);
        if (n + 1 < cap) types[n++] = '0';
        at = len;
    }
    while (at + 5 <= out.len) {
        u32 len = (u32)((u8)out.ptr[at + 1] << 24 | (u8)out.ptr[at + 2] << 16 |
                        (u8)out.ptr[at + 3] << 8 | (u8)out.ptr[at + 4]);
        if (n + 1 < cap) types[n++] = out.ptr[at];
        at += len + 1;
    }
    types[n] = 0;
    pg_conn_sent(c, out.len);
}

// The body of the first message of a type in what the client queued (not consumed).
static Str out_body(PgConn *c, char type) {
    Str out = pg_conn_out(c);
    usize at = 0;
    while (at + 5 <= out.len) {
        u32 len = (u32)((u8)out.ptr[at + 1] << 24 | (u8)out.ptr[at + 2] << 16 |
                        (u8)out.ptr[at + 3] << 8 | (u8)out.ptr[at + 4]);
        if (out.ptr[at] == type) return (Str){out.ptr + at + 5, len - 4};
        at += len + 1;
    }
    return S("");
}

static void feed(PgConn *c, ByteBuf *b) {
    pg_conn_feed(c, b->items, b->len);
    array_clear(b);
}

// The kinds of the events waiting, freed: "CRSD" for columns, rows, suspended, done...
static void take_events(PgConn *c, char *kinds, usize cap, u32 *rows) {
    static const char k_letters[] = "cPFLTRSKNED"; // in the order of PgEventKind
    PgEvent e;
    usize n = 0;
    if (rows) *rows = 0;
    while (pg_conn_next_event(c, &e)) {
        if (n + 1 < cap) kinds[n++] = k_letters[e.kind];
        if (e.kind == PG_EV_ROWS && rows) *rows += e.page->rows;
        pg_event_free(&e);
    }
    kinds[n] = 0;
}

// A session through startup with SCRAM, ready for requests.
static PgConn *connected(ByteBuf *b) {
    char password[] = "pencil";
    PgOptions o = {.user = "me", .database = "app"};
    PgConn *c = pg_conn_new(&o, password, strlen(password));
    CHECK(password[0] == 0); // the caller's copy is wiped at once
    pg_conn_start(c);
    char types[16];
    take_out(c, types, sizeof types, true);
    CHECK_STR(str_from_cstr(types), S("0"));
    ScramServer srv;
    static const u8 salt[] = {1, 2, 3, 4, 5, 6, 7, 8};
    scram_server_init(&srv, "pencil", salt, sizeof salt, 4096);
    be_auth(b, 10, "SCRAM-SHA-256\0\0", 15);
    feed(c, b);
    // SASLInitialResponse: mechanism, length, client-first.
    Str init = out_body(c, 'p');
    usize mech = strlen(init.ptr) + 1;
    Str first = str_sub(init, mech + 4, init.len);
    char server_first[512], server_final[256];
    CHECK(scram_server_first(&srv, first, server_first, sizeof server_first));
    take_out(c, types, sizeof types, false);
    be_auth(b, 11, server_first, strlen(server_first));
    feed(c, b);
    Str final = out_body(c, 'p');
    CHECK(scram_server_final(&srv, final, server_final, sizeof server_final));
    take_out(c, types, sizeof types, false);
    be_auth(b, 12, server_final, strlen(server_final));
    be_auth(b, 0, NULL, 0);
    be_param(b, "server_version", "16.4");
    be_key(b, 77, 1234);
    be_ready(b, 'I');
    feed(c, b);
    char kinds[16];
    take_events(c, kinds, sizeof kinds, NULL);
    CHECK_STR(str_from_cstr(kinds), S("c"));
    CHECK_EQ(pg_conn_state(c), PG_IDLE);
    CHECK_STR(pg_conn_parameter(c, "server_version"), S("16.4"));
    return c;
}

TEST(db_session_scram_and_paging) {
    ByteBuf b = {0};
    PgConn *c = connected(&b);
    PgQuery q = {.sql = S("SELECT n FROM t"), .page_rows = 2};
    pg_conn_run(c, 1, &q);
    char types[16], kinds[16];
    u32 rows;
    take_out(c, types, sizeof types, false);
    CHECK_STR(str_from_cstr(types), S("PBDEH")); // Flush, not Sync: the portal stays open
    const char *names[] = {"n"};
    const char *r1[] = {"1"}, *r2[] = {"2"}, *r3[] = {"3"};
    be_empty(&b, '1');
    be_empty(&b, '2');
    be_columns(&b, names, 1);
    be_row(&b, r1, 1);
    be_row(&b, r2, 1);
    be_empty(&b, 's');
    feed(c, &b);
    take_events(c, kinds, sizeof kinds, &rows);
    CHECK_STR(str_from_cstr(kinds), S("TRS"));
    CHECK_EQ(rows, 2);
    CHECK_EQ(pg_conn_state(c), PG_PORTAL);
    CHECK(pg_conn_deadline(c) > 0);
    pg_conn_fetch(c, 1);
    take_out(c, types, sizeof types, false);
    CHECK_STR(str_from_cstr(types), S("EH"));
    be_row(&b, r3, 1);
    be_complete(&b, "SELECT 3");
    feed(c, &b);
    take_out(c, types, sizeof types, false);
    CHECK_STR(str_from_cstr(types), S("S")); // the end of the result ends the transaction
    be_ready(&b, 'I');
    feed(c, &b);
    take_events(c, kinds, sizeof kinds, &rows);
    CHECK_STR(str_from_cstr(kinds), S("RKD"));
    CHECK_EQ(rows, 1);
    CHECK_EQ(pg_conn_state(c), PG_IDLE);
    pg_conn_free(c);
    array_free(&b);
}

TEST(db_session_next_statement_closes_portal) {
    ByteBuf b = {0};
    PgConn *c = connected(&b);
    PgQuery q = {.sql = S("SELECT n FROM t"), .page_rows = 1};
    pg_conn_run(c, 1, &q);
    char types[16], kinds[16];
    take_out(c, types, sizeof types, false);
    const char *names[] = {"n"};
    const char *r1[] = {"1"};
    be_empty(&b, '1');
    be_empty(&b, '2');
    be_columns(&b, names, 1);
    be_row(&b, r1, 1);
    be_empty(&b, 's');
    feed(c, &b);
    take_events(c, kinds, sizeof kinds, NULL);
    PgQuery q2 = {.sql = S("SELECT 2")};
    pg_conn_run(c, 2, &q2);
    take_out(c, types, sizeof types, false);
    CHECK_STR(str_from_cstr(types), S("CS")); // Close the portal, Sync
    be_empty(&b, '3');
    be_ready(&b, 'I');
    feed(c, &b);
    take_out(c, types, sizeof types, false);
    CHECK_STR(str_from_cstr(types), S("PBDES")); // then the next statement, to its end
    take_events(c, kinds, sizeof kinds, NULL);
    CHECK_STR(str_from_cstr(kinds), S("KD")); // the first one completes, truncated, and is done
    pg_conn_free(c);
    array_free(&b);
}

TEST(db_session_idle_portal_closes) {
    ByteBuf b = {0};
    PgConn *c = connected(&b);
    PgQuery q = {.sql = S("SELECT n FROM t"), .page_rows = 1};
    pg_conn_run(c, 1, &q);
    char types[16], kinds[16];
    take_out(c, types, sizeof types, false);
    const char *names[] = {"n"};
    const char *r1[] = {"1"};
    be_empty(&b, '1');
    be_empty(&b, '2');
    be_columns(&b, names, 1);
    be_row(&b, r1, 1);
    be_empty(&b, 's');
    feed(c, &b);
    take_events(c, kinds, sizeof kinds, NULL);
    pg_conn_tick(c, os_now_ns() + 30ull * 1000000000ull);
    take_out(c, types, sizeof types, false);
    CHECK_STR(str_from_cstr(types), S(""));
    pg_conn_tick(c, os_now_ns() + PG_PORTAL_IDLE_NS + 1000000000ull);
    take_out(c, types, sizeof types, false);
    CHECK_STR(str_from_cstr(types), S("CS"));
    be_empty(&b, '3');
    be_ready(&b, 'I');
    feed(c, &b);
    take_events(c, kinds, sizeof kinds, NULL);
    CHECK_STR(str_from_cstr(kinds), S("NKD"));
    pg_conn_free(c);
    array_free(&b);
}

TEST(db_session_error_with_position) {
    ByteBuf b = {0};
    PgConn *c = connected(&b);
    PgQuery q = {.sql = S("SELEC 1"), .page_rows = 500};
    pg_conn_run(c, 9, &q);
    char types[16], kinds[16];
    take_out(c, types, sizeof types, false);
    be_notice(&b, 'E', "ERROR", "42601", "syntax error at or near \"SELEC\"", 1);
    feed(c, &b);
    take_out(c, types, sizeof types, false);
    CHECK_STR(str_from_cstr(types), S("S")); // after an error, a Sync to get back
    be_ready(&b, 'I');
    feed(c, &b);
    PgEvent e;
    CHECK(pg_conn_next_event(c, &e));
    CHECK_EQ(e.kind, PG_EV_ERROR);
    CHECK_EQ(e.request, 9);
    CHECK_EQ(e.notice.position, 1);
    CHECK_STR(e.notice.code, S("42601"));
    pg_event_free(&e);
    take_events(c, kinds, sizeof kinds, NULL);
    CHECK_STR(str_from_cstr(kinds), S("D"));
    pg_conn_free(c);
    array_free(&b);
}

TEST(db_session_simple_protocol) {
    ByteBuf b = {0};
    PgConn *c = connected(&b);
    PgQuery q = {.sql = S("SELECT 1; UPDATE t SET a = 1 WHERE b"), .simple = true};
    pg_conn_run(c, 3, &q);
    char types[16], kinds[16];
    take_out(c, types, sizeof types, false);
    CHECK_STR(str_from_cstr(types), S("Q"));
    const char *names[] = {"?column?"};
    const char *r1[] = {"1"};
    be_columns(&b, names, 1);
    be_row(&b, r1, 1);
    be_complete(&b, "SELECT 1");
    be_notice(&b, 'N', "NOTICE", "00000", "a notice", 0);
    be_complete(&b, "UPDATE 4");
    be_ready(&b, 'I');
    feed(c, &b);
    PgEvent e;
    u32 n = 0;
    u64 last_rows = 0;
    while (pg_conn_next_event(c, &e)) {
        kinds[n++] = "cPFLTRSKNED"[e.kind];
        if (e.kind == PG_EV_COMPLETE) last_rows = e.rows;
        pg_event_free(&e);
    }
    kinds[n] = 0;
    CHECK_STR(str_from_cstr(kinds), S("TRKNKD"));
    CHECK_EQ(last_rows, 4);
    pg_conn_free(c);
    array_free(&b);
}

TEST(db_session_memory_cap) {
    char pw[] = "x";
    PgOptions o = {.user = "me", .max_result_bytes = 64};
    PgConn *c = pg_conn_new(&o, pw, 1);
    pg_conn_start(c);
    char types[16], kinds[16];
    take_out(c, types, sizeof types, true);
    ByteBuf b = {0};
    be_auth(&b, 0, NULL, 0);
    be_ready(&b, 'I');
    feed(c, &b);
    take_events(c, kinds, sizeof kinds, NULL);
    PgQuery q = {.sql = S("SELECT big")};
    pg_conn_run(c, 1, &q);
    take_out(c, types, sizeof types, false);
    const char *names[] = {"v"};
    const char *row[] = {"0123456789abcdef"};
    be_columns(&b, names, 1);
    for (int i = 0; i < 10; i++) be_row(&b, row, 1);
    be_complete(&b, "SELECT 10");
    be_ready(&b, 'I');
    feed(c, &b);
    PgEvent e;
    u32 kept = 0;
    bool truncated = false;
    while (pg_conn_next_event(c, &e)) {
        if (e.kind == PG_EV_ROWS) kept += e.page->rows;
        if (e.kind == PG_EV_COMPLETE) truncated = e.truncated;
        pg_event_free(&e);
    }
    CHECK(kept < 10 && kept > 0);
    CHECK(truncated);
    pg_conn_free(c);
    array_free(&b);
}

TEST(db_session_auth_refusals) {
    char kinds[16], types[16];
    ByteBuf b = {0};
    // Clear text over a connection that is not encrypted: never sent.
    char pw[] = "secret";
    PgOptions o = {.user = "me"};
    PgConn *c = pg_conn_new(&o, pw, strlen(pw));
    pg_conn_start(c);
    take_out(c, types, sizeof types, true);
    be_auth(&b, 3, NULL, 0);
    feed(c, &b);
    take_out(c, types, sizeof types, false);
    CHECK_STR(str_from_cstr(types), S(""));
    take_events(c, kinds, sizeof kinds, NULL);
    CHECK_STR(str_from_cstr(kinds), S("F"));
    CHECK_EQ(pg_conn_state(c), PG_FAILED);
    pg_conn_free(c);
    // No password at all: the person is to be asked.
    c = pg_conn_new(&o, NULL, 0);
    pg_conn_start(c);
    take_out(c, types, sizeof types, true);
    static const u8 salt[4] = {9, 9, 9, 9};
    be_auth(&b, 5, salt, 4);
    feed(c, &b);
    take_events(c, kinds, sizeof kinds, NULL);
    CHECK_STR(str_from_cstr(kinds), S("PF"));
    pg_conn_free(c);
    // AuthenticationOk in the middle of SCRAM: a server skipping the proof.
    char pw2[] = "pencil";
    c = pg_conn_new(&o, pw2, strlen(pw2));
    pg_conn_start(c);
    take_out(c, types, sizeof types, true);
    be_auth(&b, 10, "SCRAM-SHA-256\0\0", 15);
    be_auth(&b, 0, NULL, 0);
    be_ready(&b, 'I');
    feed(c, &b);
    take_events(c, kinds, sizeof kinds, NULL);
    CHECK_STR(str_from_cstr(kinds), S("F"));
    pg_conn_free(c);
    // A wrong password: the server's error, with its code.
    char pw3[] = "wrong";
    c = pg_conn_new(&o, pw3, strlen(pw3));
    pg_conn_start(c);
    take_out(c, types, sizeof types, true);
    be_notice(&b, 'E', "FATAL", "28P01", "password authentication failed for user \"me\"", 0);
    feed(c, &b);
    PgEvent e;
    CHECK(pg_conn_next_event(c, &e));
    CHECK_EQ(e.kind, PG_EV_FAILED);
    CHECK(e.has_notice);
    CHECK_STR(e.notice.code, S("28P01"));
    pg_event_free(&e);
    pg_conn_free(c);
    array_free(&b);
}

TEST(db_session_lost_midway) {
    ByteBuf b = {0};
    PgConn *c = connected(&b);
    PgQuery q = {.sql = S("SELECT pg_sleep(10)")};
    pg_conn_run(c, 5, &q);
    pg_conn_run(c, 6, &q);
    char types[16], kinds[16];
    take_out(c, types, sizeof types, false);
    pg_conn_eof(c, "the server closed the connection");
    take_events(c, kinds, sizeof kinds, NULL);
    CHECK_STR(str_from_cstr(kinds), S("EDEDL")); // both requests end, then the session
    CHECK_EQ(pg_conn_state(c), PG_CLOSED);
    pg_conn_run(c, 7, &q);
    take_events(c, kinds, sizeof kinds, NULL);
    CHECK_STR(str_from_cstr(kinds), S("ED"));
    pg_conn_free(c);
    array_free(&b);
}

TEST(db_session_read_only_startup) {
    PgOptions o = {.user = "me", .database = "app", .read_only = true};
    PgConn *c = pg_conn_new(&o, NULL, 0);
    pg_conn_start(c);
    Str out = pg_conn_out(c);
    // The startup parameters are NUL-separated: look for the setting and its value.
    bool found = false;
    for (usize i = 0; i + 33 < out.len; i++)
        if (!memcmp(out.ptr + i, "default_transaction_read_only\0on\0", 33)) found = true;
    CHECK(found);
    pg_conn_free(c);
}

// --- SQL ---------------------------------------------------------------------------------

static Str piece(Str text, SqlRange r) {
    return str_sub(text, r.start, r.end);
}

TEST(sql_split_statements) {
    Str text = S("SELECT 'a;b', \"c;d\" FROM t; -- one; two\n"
                 "SELECT $$ x; y $$, $tag$ ; $tag$;\n"
                 "/* a /* nested ; */ comment */ SELECT E'it\\'s; fine';\n"
                 ";;\n"
                 "CREATE FUNCTION f() RETURNS int LANGUAGE sql BEGIN ATOMIC SELECT 1; "
                 "SELECT CASE WHEN true THEN 1 END; END;\n"
                 "SELECT (1;2)");
    SqlRange r[8];
    u32 n = sql_split(SQL_POSTGRES, text, r, 8);
    CHECK_EQ(n, 5);
    CHECK_STR(piece(text, r[0]), S("SELECT 'a;b', \"c;d\" FROM t"));
    CHECK_STR(piece(text, r[1]), S("SELECT $$ x; y $$, $tag$ ; $tag$"));
    CHECK_STR(piece(text, r[2]), S("SELECT E'it\\'s; fine'"));
    CHECK(str_starts_with(piece(text, r[3]), S("CREATE FUNCTION")));
    CHECK(str_ends_with(piece(text, r[3]), S("END; END")));
    CHECK_STR(piece(text, r[4]), S("SELECT (1;2)"));
    // BEGIN ATOMIC is those two words side by side: columns of those names, or a BEGIN that
    // ended a statement before, open no body.
    CHECK_EQ(
        sql_split(SQL_POSTGRES, S("SELECT 1; SELECT begin, atomic FROM t; DROP TABLE x"), r, 8), 3);
    CHECK_EQ(sql_split(SQL_POSTGRES, S("BEGIN; atomic; DROP TABLE x"), r, 8), 3);
    // A comment ends at a carriage return too, as the server reads it.
    text = S("SELECT 2 --\r; DROP TABLE x\n; SELECT 3");
    CHECK_EQ(sql_split(SQL_POSTGRES, text, r, 8), 3);
    CHECK_STR(piece(text, r[1]), S("DROP TABLE x"));
}

TEST(sql_statement_under_cursor) {
    Str text = S("SELECT 1;\n\nSELECT 2;  \nSELECT\n  3;");
    SqlRange r;
    CHECK(sql_statement_at(SQL_POSTGRES, text, 3, &r));
    CHECK_STR(piece(text, r), S("SELECT 1"));
    CHECK(sql_statement_at(SQL_POSTGRES, text, 9, &r)); // just after the ';'
    CHECK_STR(piece(text, r), S("SELECT 1"));
    CHECK(sql_statement_at(SQL_POSTGRES, text, 10, &r)); // the blank line: the next one
    CHECK_STR(piece(text, r), S("SELECT 2"));
    CHECK(sql_statement_at(SQL_POSTGRES, text, 21, &r)); // after "SELECT 2;" on its line
    CHECK_STR(piece(text, r), S("SELECT 2"));
    CHECK(sql_statement_at(SQL_POSTGRES, text, (u32)text.len, &r));
    CHECK_STR(piece(text, r), S("SELECT\n  3"));
    CHECK(!sql_statement_at(SQL_POSTGRES, S("  -- nothing\n"), 0, &r));
}

static SqlKind kind_of(const char *s) {
    return sql_classify(SQL_POSTGRES, str_from_cstr(s)).kind;
}

static bool dangerous(const char *s) {
    return sql_classify(SQL_POSTGRES, str_from_cstr(s)).dangerous;
}

TEST(sql_classify_kinds) {
    CHECK_EQ(kind_of("select * from t"), SQL_READ);
    CHECK_EQ(kind_of("  -- note\n/* c */ SELECT 1"), SQL_READ);
    CHECK_EQ(kind_of("(SELECT 1) UNION (SELECT 2)"), SQL_READ);
    CHECK_EQ(kind_of("SHOW search_path"), SQL_READ);
    CHECK_EQ(kind_of("VALUES (1), (2)"), SQL_READ);
    CHECK_EQ(kind_of("TABLE users"), SQL_READ);
    CHECK_EQ(kind_of("EXPLAIN SELECT 1"), SQL_READ);
    CHECK_EQ(kind_of("EXPLAIN DELETE FROM t"), SQL_READ); // not run without ANALYZE
    CHECK_EQ(kind_of("EXPLAIN ANALYZE DELETE FROM t"), SQL_WRITE);
    CHECK_EQ(kind_of("EXPLAIN (ANALYZE, BUFFERS) UPDATE t SET a = 1"), SQL_WRITE);
    CHECK_EQ(kind_of("EXPLAIN (ANALYZE false) UPDATE t SET a = 1"), SQL_READ);
    CHECK_EQ(kind_of("EXPLAIN (ANALYSE) DELETE FROM t"), SQL_WRITE); // the other spelling
    CHECK_EQ(kind_of("EXPLAIN ANALYZE SELECT 1"), SQL_READ);
    CHECK_EQ(kind_of("WITH x AS (SELECT 1) SELECT * FROM x"), SQL_READ);
    CHECK_EQ(kind_of("WITH x AS (DELETE FROM t RETURNING *) SELECT * FROM x"), SQL_WRITE);
    CHECK_EQ(kind_of("WITH x AS (SELECT 1) INSERT INTO t SELECT * FROM x"), SQL_WRITE);
    CHECK_EQ(kind_of("SELECT * INTO new_table FROM t"), SQL_WRITE);
    CHECK_EQ(kind_of("SELECT * FROM t FOR UPDATE"), SQL_WRITE);
    CHECK_EQ(kind_of("SELECT * FROM t FOR NO KEY UPDATE"), SQL_WRITE);
    CHECK_EQ(kind_of("SELECT 'DELETE FROM t', $$UPDATE x$$ -- INSERT\n"), SQL_READ);
    CHECK_EQ(kind_of("/* SELECT */ DELETE FROM t"), SQL_WRITE);
    CHECK_EQ(kind_of("INSERT INTO t VALUES (1)"), SQL_WRITE);
    CHECK_EQ(kind_of("CREATE TABLE t (a int)"), SQL_WRITE);
    CHECK_EQ(kind_of("COPY t TO STDOUT"), SQL_WRITE);
    CHECK_EQ(kind_of("SET search_path TO app"), SQL_SESSION);
    CHECK_EQ(kind_of("BEGIN"), SQL_SESSION);
    CHECK_EQ(kind_of("ROLLBACK"), SQL_SESSION);
    CHECK_EQ(kind_of("BEGIN READ WRITE"), SQL_WRITE);
    CHECK_EQ(kind_of("SET default_transaction_read_only = off"), SQL_WRITE);
    CHECK_EQ(kind_of("SET SESSION CHARACTERISTICS AS TRANSACTION READ WRITE"), SQL_WRITE);
    CHECK_EQ(kind_of("set transaction_read_only to false"), SQL_WRITE);
    CHECK_EQ(kind_of("PREPARE p AS DELETE FROM t"), SQL_WRITE);
    CHECK_EQ(kind_of("PREPARE p AS SELECT 1"), SQL_SESSION);
    CHECK_EQ(kind_of("DECLARE c CURSOR FOR SELECT * FROM t"), SQL_SESSION);
    CHECK_EQ(kind_of("EXECUTE p"), SQL_WRITE);
    CHECK_EQ(kind_of("-- only a comment"), SQL_EMPTY);
    SqlInfo info = sql_classify(SQL_POSTGRES, S("delete from t"));
    CHECK_STR(str_from_cstr(info.verb), S("DELETE"));
}

TEST(sql_classify_dangerous) {
    CHECK(dangerous("DROP TABLE t"));
    CHECK(dangerous("TRUNCATE t"));
    CHECK(dangerous("ALTER TABLE t ADD COLUMN c int"));
    CHECK(dangerous("DELETE FROM t"));
    CHECK(dangerous("UPDATE t SET a = 1"));
    CHECK(dangerous("DELETE FROM t -- WHERE id = 1"));
    CHECK(dangerous("DELETE FROM t /* WHERE id = 1 */"));
    CHECK(dangerous("UPDATE t SET a = 'WHERE'"));
    CHECK(dangerous("WITH x AS (DELETE FROM t RETURNING *) SELECT * FROM x"));
    CHECK(dangerous("WITH x AS (SELECT 1) UPDATE t SET a = 1"));
    CHECK(dangerous("UPDATE t SET a = (SELECT b FROM u WHERE u.id = 1)")); // its WHERE is inside
    CHECK(!dangerous("DELETE FROM t WHERE id = 1"));
    CHECK(!dangerous("UPDATE t SET a = 1 FROM u WHERE t.id = u.id"));
    CHECK(!dangerous("DELETE FROM t WHERE CURRENT OF c"));
    CHECK(!dangerous("INSERT INTO t VALUES (1) ON CONFLICT (id) DO UPDATE SET a = 2"));
    CHECK(!dangerous("SELECT * FROM t FOR UPDATE"));
    CHECK(!dangerous("CREATE TABLE t (a int REFERENCES u ON DELETE CASCADE)"));
    CHECK(!dangerous("SELECT 1"));
    CHECK(sql_classify(SQL_POSTGRES, S("DELETE FROM t")).why[0]);
}

TEST(sql_quoting) {
    ArenaMark s = scratch_begin(NULL);
    CHECK_STR(sql_quote_ident(s.arena, SQL_POSTGRES, S("my \"table\"")), S("\"my \"\"table\"\"\""));
    CHECK_STR(sql_quote_literal(s.arena, SQL_POSTGRES, S("it's a \\ test")),
              S("E'it''s a \\\\ test'"));
    CHECK_STR(sql_qualified(s.arena, SQL_POSTGRES, S("public"), S("Users")),
              S("\"public\".\"Users\""));
    const char *why;
    CHECK(sql_fragment_ok(SQL_POSTGRES, S("status = 'a;b' AND (x > 1)"), &why));
    CHECK(!sql_fragment_ok(SQL_POSTGRES, S("1 = 1; DROP TABLE t"), &why));
    CHECK(!sql_fragment_ok(SQL_POSTGRES, S("1 = 1) OR (1 = 1"), &why));
    CHECK(!sql_fragment_ok(SQL_POSTGRES, S("name = 'open"), &why));
    CHECK(!sql_fragment_ok(SQL_POSTGRES, S("a /* open"), &why));
    CHECK(sql_fragment_ok(SQL_POSTGRES, S("a = 1 -- comment"), &why));
    // Positions count characters, not bytes.
    CHECK_EQ(sql_position_offset(S("SELECT 'è' FRM"), 12), 12);
    CHECK_EQ(sql_position_offset(S("SELECT 1"), 1), 0);
    scratch_end(s);
}

// --- what the sessions of the other servers share ---------------------------------------

TEST(db_script_statements_and_atomic_wrapping) {
    DbScript s;
    const char *why;
    Str values[] = {S("it's")};
    PgQuery q = {
        .sql = S("SELECT $1; -- one\n\nUPDATE t SET a = 1;"), .params = values, .param_count = 1};
    CHECK(db_script_make(&s, SQL_MYSQL, &q, "START TRANSACTION", "COMMIT", &why));
    CHECK_EQ(s.count, 2);
    CHECK_STR(s.steps[0].sql, S("SELECT 'it''s'"));
    CHECK_EQ(s.steps[1].statement, 1);
    CHECK(!s.steps[1].control);
    db_script_free(&s);
    q.atomic = true;
    CHECK(db_script_make(&s, SQL_MYSQL, &q, "START TRANSACTION", "COMMIT", &why));
    CHECK_EQ(s.count, 4);
    CHECK(s.steps[0].control);
    CHECK_STR(s.steps[0].sql, S("START TRANSACTION"));
    CHECK_EQ(s.steps[1].statement, 0);
    CHECK(s.steps[3].control);
    CHECK_STR(s.steps[3].sql, S("COMMIT"));
    db_script_free(&s);
    // SQL Server's units are batches: the statements between GO lines go together.
    PgQuery batch = {.sql = S("DECLARE @a int = 1\nSELECT @a\nGO\nSELECT 2\n")};
    CHECK(db_script_make(&s, SQL_SQLSERVER, &batch, "BEGIN TRANSACTION", "COMMIT", &why));
    CHECK_EQ(s.count, 2);
    CHECK_STR(s.steps[0].sql, S("DECLARE @a int = 1\nSELECT @a"));
    db_script_free(&s);
    // Nothing to run: no step, not even a transaction.
    PgQuery empty = {.sql = S("-- nothing\n"), .atomic = true};
    CHECK(db_script_make(&s, SQL_SQLITE, &empty, "BEGIN", "COMMIT", &why));
    CHECK_EQ(s.count, 0);
    db_script_free(&s);
    // A quote left open would swallow what is sent after it.
    PgQuery open = {.sql = S("SELECT 'unfinished")};
    CHECK(!db_script_make(&s, SQL_SQLITE, &open, "BEGIN", "COMMIT", &why));
    CHECK(why != NULL);
    db_script_free(&s);
}

TEST(db_results_pages_and_cap) {
    DbResults r;
    db_results_init(&r, 200);
    Str names[] = {S("a"), S("b")};
    u32 types[] = {DB_OID_INT8, 0};
    db_results_columns(&r, 7, 2, names, types, 2);
    Str row[] = {S("1"), S("")};
    bool nulls[] = {false, true};
    for (int i = 0; i < 10; i++) db_results_row(&r, row, nulls);
    CHECK_EQ(db_results_rows(&r), 10);
    db_results_complete(&r, 7, 2, S("SELECT 10"), db_results_rows(&r), 5);
    db_results_done(&r, 7, 6);
    PgEvent e;
    CHECK(db_results_next(&r, &e));
    CHECK_EQ(e.kind, PG_EV_COLUMNS);
    CHECK_EQ(e.column_count, 2);
    CHECK_EQ(e.columns[0].type_oid, DB_OID_INT8);
    CHECK_EQ(e.columns[1].type_oid, DB_OID_TEXT); // 0 is text
    CHECK_EQ(e.statement, 2);
    pg_event_free(&e);
    CHECK(db_results_next(&r, &e));
    CHECK_EQ(e.kind, PG_EV_ROWS);
    // The cap of 200 bytes holds some rows, not all: the rest are counted, not kept.
    CHECK(e.page->rows > 0 && e.page->rows < 10);
    CHECK(e.page->nulls[1]);
    CHECK_STR(e.page->cells[0], S("1"));
    pg_event_free(&e);
    CHECK(db_results_next(&r, &e));
    CHECK_EQ(e.kind, PG_EV_COMPLETE);
    CHECK(e.truncated);
    CHECK_EQ(e.rows, 10);
    CHECK_STR(e.text, S("SELECT 10"));
    pg_event_free(&e);
    CHECK(db_results_next(&r, &e));
    CHECK_EQ(e.kind, PG_EV_DONE);
    CHECK_EQ(e.request, 7);
    pg_event_free(&e);
    CHECK(!db_results_next(&r, &e));
    // An error drops the rows of the result it ends.
    db_results_columns(&r, 8, 0, names, types, 2);
    db_results_row(&r, row, nulls);
    PgNotice n = {.severity = S("ERROR"), .code = S("1064"), .message = S("bad")};
    db_results_error(&r, 8, 0, &n);
    CHECK(db_results_next(&r, &e));
    pg_event_free(&e);
    CHECK(db_results_next(&r, &e));
    CHECK_EQ(e.kind, PG_EV_ERROR);
    CHECK_STR(e.text, S("bad"));
    CHECK_STR(e.notice.code, S("1064"));
    pg_event_free(&e);
    CHECK(!db_results_next(&r, &e));
    db_results_free(&r);
}

// --- sources and secrets -----------------------------------------------------------------

TEST(sources_settings) {
    ArenaMark s = scratch_begin(NULL);
    Str json = S("{ \"dev\": { \"host\": \"db\", \"port\": 6543, \"database\": \"app\", "
                 "\"user\": \"ro\", \"password\": \"op://Company/Postgres dev/password\", "
                 "\"sslmode\": \"verify-full\", \"color\": \"green\", \"schemas\": [\"public\"] },"
                 "\"prod\": { \"password\": \"$PROD_PW\", \"production\": true, "
                 "\"read_only\": false },"
                 "\"bad\": { \"password\": \"hunter2\" },"
                 "\"odd\": { \"sslmode\": \"sometimes\", \"driver\": \"mysql\" },"
                 "\"tunnel\": { \"ssh\": { \"host\": \"bastion\", \"user\": \"me\" } } }");
    JsonValue *v = json_parse(s.arena, json, NULL);
    DataSources src = {0};
    sources_load(&src, v, false);
    CHECK_EQ(src.len, 5);
    const DataSource *dev = &src.items[sources_find(&src, S("dev"))];
    CHECK_STR(str_from_cstr(dev->host), S("db"));
    CHECK_EQ(dev->port, 6543);
    CHECK_EQ(dev->secret, SECRET_OP);
    CHECK_STR(str_from_cstr(dev->secret_ref), S("op://Company/Postgres dev/password"));
    CHECK_EQ(dev->sslmode, DB_SSL_VERIFY_FULL);
    CHECK(dev->read_only); // the default
    CHECK_EQ(dev->color, sources_color(S("green")));
    CHECK_EQ(dev->schema_count, 1);
    CHECK(!dev->error[0]);
    const DataSource *prod = &src.items[sources_find(&src, S("prod"))];
    CHECK_EQ(prod->secret, SECRET_ENV);
    CHECK_STR(str_from_cstr(prod->secret_ref), S("PROD_PW"));
    CHECK(!prod->read_only);
    CHECK_EQ(prod->color, sources_color(S("red"))); // production without a color
    const DataSource *bad = &src.items[sources_find(&src, S("bad"))];
    CHECK(bad->error[0]);
    // The literal is not kept anywhere in the source.
    CHECK(!memmem(bad, sizeof *bad, "hunter2", 7));
    const DataSource *odd = &src.items[sources_find(&src, S("odd"))];
    CHECK(odd->error[0]);
    const DataSource *tunnel = &src.items[sources_find(&src, S("tunnel"))];
    CHECK(tunnel->ssh.on);
    CHECK_EQ(tunnel->ssh.port, 22);
    CHECK_EQ(sources_color(S("#102030")), 0x102030ff);
    CHECK_EQ(sources_color(S("chartreuse")), 0);
    array_free(&src);
    scratch_end(s);
}

TEST(sources_drivers) {
    ArenaMark s = scratch_begin(NULL);
    Str json = S("{ \"pg\": { \"driver\": \"postgresql\", \"user\": \"me\" },"
                 "\"my\": { \"driver\": \"mysql\", \"host\": \"db\", \"user\": \"me\" },"
                 "\"maria\": { \"driver\": \"mariadb\", \"port\": 3307, \"database\": \"shop\" },"
                 "\"ms\": { \"driver\": \"sqlserver\", \"user\": \"sa\", \"database\": \"app\" },"
                 "\"ms_nouser\": { \"driver\": \"sqlserver\" },"
                 "\"lite\": { \"driver\": \"sqlite\", \"file\": \"data/app.db\" },"
                 "\"lite_nofile\": { \"driver\": \"sqlite\" },"
                 "\"oracle\": { \"driver\": \"oracle\" } }");
    JsonValue *v = json_parse(s.arena, json, NULL);
    DataSources src = {0};
    sources_load(&src, v, false);
    const DataSource *pg = &src.items[sources_find(&src, S("pg"))];
    CHECK_EQ(pg->driver, SQL_POSTGRES);
    CHECK_EQ(pg->port, 5432);
    CHECK_STR(str_from_cstr(pg->database), S("me")); // libpq's default
    const DataSource *my = &src.items[sources_find(&src, S("my"))];
    CHECK_EQ(my->driver, SQL_MYSQL);
    CHECK_EQ(my->port, 3306);
    CHECK(!my->database[0]); // the server's default for the login
    CHECK(!my->error[0]);
    const DataSource *maria = &src.items[sources_find(&src, S("maria"))];
    CHECK_EQ(maria->driver, SQL_MYSQL);
    CHECK_EQ(maria->port, 3307);
    const DataSource *ms = &src.items[sources_find(&src, S("ms"))];
    CHECK_EQ(ms->driver, SQL_SQLSERVER);
    CHECK_EQ(ms->port, 1433);
    CHECK(!ms->error[0]);
    CHECK(src.items[sources_find(&src, S("ms_nouser"))].error[0]);
    const DataSource *lite = &src.items[sources_find(&src, S("lite"))];
    CHECK_EQ(lite->driver, SQL_SQLITE);
    CHECK_STR(str_from_cstr(lite->file), S("data/app.db"));
    CHECK(!lite->error[0]);
    DbConnect o = sources_connect_options(lite);
    CHECK_EQ(o.driver, SQL_SQLITE);
    CHECK_STR(str_from_cstr(o.database), S("data/app.db"));
    CHECK(src.items[sources_find(&src, S("lite_nofile"))].error[0]);
    CHECK(src.items[sources_find(&src, S("oracle"))].error[0]);
    // The password file is PostgreSQL's alone.
    char out[64], err[128] = "";
    CHECK_EQ(sources_resolve(my, out, sizeof out, err, sizeof err), SECRET_MISSING);
    SqlDialect d;
    CHECK(!sources_driver_parse(S("Postgres"), &d));
    array_free(&src);
    scratch_end(s);
}

TEST(sources_pgpass_file) {
    char path[] = "/tmp/wye-pgpass-XXXXXX";
    CHECK(test_temp_file(path));
    CHECK(os_write_file(path, S("# comment\n"
                                "otherhost:5432:*:me:nope\n"
                                "db:*:app:me:pa\\:ss\\\\word\n"
                                "*:*:*:*:fallback\n")));
    chmod(path, 0600);
    char out[64];
    const char *warning;
    CHECK(sources_pgpass(path, "db", 5432, "app", "me", out, sizeof out, &warning));
    CHECK_STR(str_from_cstr(out), S("pa:ss\\word"));
    CHECK(sources_pgpass(path, "x", 1, "y", "z", out, sizeof out, &warning));
    CHECK_STR(str_from_cstr(out), S("fallback"));
    // Readable by others: ignored, as libpq does, with a warning.
    chmod(path, 0644);
    CHECK(!sources_pgpass(path, "db", 5432, "app", "me", out, sizeof out, &warning));
    CHECK(warning != NULL);
    CHECK(!sources_pgpass("/nonexistent/wye-pgpass", "db", 5432, "app", "me", out, sizeof out,
                          &warning));
    os_remove_file(path);
}

TEST(sources_resolve_environment) {
    DataSource d = {0};
    d.secret = SECRET_ENV;
    snprintf(d.secret_ref, sizeof d.secret_ref, "WYE_TEST_DB_PASSWORD");
    setenv("WYE_TEST_DB_PASSWORD", "from-env", 1);
    char out[64], err[128];
    CHECK_EQ(sources_resolve(&d, out, sizeof out, err, sizeof err), SECRET_FOUND);
    CHECK_STR(str_from_cstr(out), S("from-env"));
    unsetenv("WYE_TEST_DB_PASSWORD");
    CHECK_EQ(sources_resolve(&d, out, sizeof out, err, sizeof err), SECRET_FAILED);
    CHECK(err[0]);
}

// A stand-in for the 1Password CLI: it must get the reference as one argument, and its output
// is the password; a failure says why.
TEST(sources_resolve_op_reference) {
    char dir[] = "/tmp/wye-op-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    ArenaMark s = scratch_begin(NULL);
    char *good = str_cstr(s.arena, str_fmt(s.arena, "%s/op", dir));
    char *bad = str_cstr(s.arena, str_fmt(s.arena, "%s/op-bad", dir));
    CHECK(os_write_file(good, S("#!/bin/sh\n[ \"$1 $2\" = \"read --no-newline\" ] || exit 3\n"
                                "printf '%s' \"secret for $3\"\n")));
    CHECK(os_write_file(bad, S("#!/bin/sh\necho '[ERROR] not signed in' >&2\nexit 1\n")));
    chmod(good, 0700);
    chmod(bad, 0700);
    DataSource d = {0};
    d.secret = SECRET_OP;
    snprintf(d.secret_ref, sizeof d.secret_ref, "op://Company/Postgres dev/password");
    char out[128], err[256];
    sources_set_op_program(good);
    CHECK_EQ(sources_resolve(&d, out, sizeof out, err, sizeof err), SECRET_FOUND);
    CHECK_STR(str_from_cstr(out), S("secret for op://Company/Postgres dev/password"));
    sources_set_op_program(bad);
    CHECK_EQ(sources_resolve(&d, out, sizeof out, err, sizeof err), SECRET_FAILED);
    CHECK(strstr(err, "not signed in") != NULL);
    CHECK_EQ(out[0], 0); // nothing half-read is left behind
    sources_set_op_program(NULL);
    os_remove_file(good);
    os_remove_file(bad);
    rmdir(dir);
    scratch_end(s);
}

// --- catalog -----------------------------------------------------------------------------

// A page made by hand: cells row by row, NULL for SQL NULL.
static PgPage *page_of(const char *const *cells, u32 rows, u32 cols) {
    Arena *a = arena_new(0);
    PgPage *p = arena_alloc(a, PgPage);
    p->arena = a;
    p->rows = rows;
    p->cols = cols;
    p->cells = arena_alloc_n(a, Str, rows * cols);
    p->nulls = arena_alloc_n(a, bool, rows *cols);
    for (u32 i = 0; i < rows * cols; i++) {
        p->nulls[i] = cells[i] == NULL;
        p->cells[i] = cells[i] ? str_dup(a, str_from_cstr(cells[i])) : (Str){0};
    }
    return p;
}

static void fill(Catalog *c, CatNode *n, CatQuery q, const char *const *cells, u32 rows, u32 cols) {
    PgPage *p = page_of(cells, rows, cols);
    catalog_begin(c, n, q);
    catalog_rows(c, n, q, p);
    catalog_end(c, n, q, NULL);
    pg_page_free(p);
}

// Groups keep their order (tables, views, sequences, functions) whatever order the rows of
// their objects came in: a view named before every table does not put views first.
TEST(catalog_groups_keep_their_order) {
    Catalog c;
    catalog_init(&c, "dev", "app");
    const char *dbs[] = {"app"};
    fill(&c, c.root, CQ_DATABASES, dbs, 1, 1);
    const char *schemas[] = {"2200", "public"};
    fill(&c, c.root->children.items[0], CQ_SCHEMAS, schemas, 1, 2);
    CatNode *pub = c.root->children.items[0]->children.items[0];
    const char *rels[] = {"101", "active", "v",   "-1",    NULL, "102", "ids", "S",
                          "1",   NULL,     "100", "users", "r",  "12",  NULL};
    fill(&c, pub, CQ_RELATIONS, rels, 3, 5);
    const char *funcs[] = {"200", "add", "a integer", "f"};
    fill(&c, pub, CQ_FUNCTIONS, funcs, 1, 4);
    CHECK_EQ(pub->children.len, 4);
    const char *want[] = {"tables", "views", "sequences", "functions"};
    for (u32 i = 0; i < 4 && i < pub->children.len; i++)
        CHECK_STR(str_from_cstr(pub->children.items[i]->name), str_from_cstr(want[i]));
    catalog_free(&c);
}

TEST(catalog_tree_and_ddl) {
    Catalog c;
    catalog_init(&c, "dev", "app");
    CatQuery loads[3];
    CHECK_EQ(catalog_loads(c.root, loads), 1);
    CHECK_EQ(loads[0], CQ_DATABASES);
    const char *dbs[] = {"app", "other"};
    fill(&c, c.root, CQ_DATABASES, dbs, 2, 1);
    CHECK_EQ(c.root->children.len, 2);
    CatNode *app = c.root->children.items[0];
    CHECK(app->current);
    CHECK_EQ(catalog_loads(c.root->children.items[1], loads), 0); // not connected to it
    const char *schemas[] = {"2200", "public", "16400", "audit"};
    fill(&c, app, CQ_SCHEMAS, schemas, 2, 2);
    CatNode *pub = app->children.items[0];
    CHECK_EQ(pub->oid, 2200);
    ArenaMark s = scratch_begin(NULL);
    PgQuery q;
    catalog_query(&c, pub, CQ_RELATIONS, s.arena, &q);
    CHECK_EQ(q.param_count, 1);
    CHECK_STR(q.params[0], S("2200")); // a parameter, never pasted into the text
    const char *rels[] = {"100", "users", "r",   "12400",        "people", "101", "active", "v",
                          "-1",  NULL,    "102", "users_id_seq", "S",      "1",   NULL};
    fill(&c, pub, CQ_RELATIONS, rels, 3, 5);
    const char *funcs[] = {"200", "add", "a integer, b integer", "f"};
    fill(&c, pub, CQ_FUNCTIONS, funcs, 1, 4);
    // Groups: tables, views, sequences, functions.
    CHECK_EQ(pub->children.len, 4);
    CatNode *tables = pub->children.items[0];
    CHECK_STR(str_from_cstr(tables->name), S("tables"));
    CatNode *users = tables->children.items[0];
    CHECK_EQ(users->kind, CAT_TABLE);
    CHECK(users->estimate > 12000);
    CHECK_STR(str_from_cstr(users->comment), S("people"));
    CHECK_EQ(catalog_loads(users, loads), 3);
    const char *cols[] = {"1",     "id",   "uuid", "t",  "gen_random_uuid()", NULL, "2",
                          "email", "text", "f",    NULL, "where to write"};
    fill(&c, users, CQ_COLUMNS, cols, 2, 6);
    const char *cons[] = {"users_pkey",
                          "p",
                          "PRIMARY KEY (id)",
                          "{1}",
                          "-",
                          "users_email_check",
                          "c",
                          "CHECK ((email <> ''::text))",
                          NULL,
                          "-"};
    fill(&c, users, CQ_CONSTRAINTS, cons, 2, 5);
    const char *idx[] = {
        "users_pkey",  "CREATE UNIQUE INDEX users_pkey ON public.users USING btree (id)", "t", "t",
        "users_email", "CREATE INDEX users_email ON public.users USING btree (email)",    "f", "f"};
    fill(&c, users, CQ_INDEXES, idx, 2, 4);
    CHECK(users->children.items[0]->primary);
    CHECK(!users->children.items[1]->primary);
    Str ddl = catalog_table_ddl(&c, users, s.arena);
    CHECK(str_find(ddl, S("CREATE TABLE \"public\".\"users\" (")) != STR_NPOS);
    CHECK(str_find(ddl, S("\"id\" uuid DEFAULT gen_random_uuid() NOT NULL")) != STR_NPOS);
    CHECK(str_find(ddl, S("CONSTRAINT \"users_pkey\" PRIMARY KEY (id)")) != STR_NPOS);
    CHECK(str_find(ddl, S("CREATE INDEX users_email")) != STR_NPOS);
    CHECK(str_find(ddl, S("CREATE UNIQUE INDEX users_pkey")) == STR_NPOS); // the key's own
    CHECK(
        str_find(ddl, S("COMMENT ON COLUMN \"public\".\"users\".\"email\" IS E'where to write'")) !=
        STR_NPOS);
    // A view's definition is wrapped; a refresh throws away what was below.
    CatNode *active = pub->children.items[1]->children.items[0];
    CHECK_EQ(active->kind, CAT_VIEW);
    CHECK(catalog_ddl_query(&c, active, s.arena, &q));
    Str view = catalog_ddl_wrap(&c, active, S(" SELECT 1;"), s.arena);
    CHECK_STR(view, S("CREATE OR REPLACE VIEW \"public\".\"active\" AS\nSELECT 1;\n"));
    u64 serial = users->serial;
    CHECK(catalog_find(&c, serial) == users);
    catalog_clear(&c, pub);
    CHECK(catalog_find(&c, serial) == NULL);
    CHECK_EQ(pub->children.len, 0);
    scratch_end(s);
    catalog_free(&c);
}

TEST(catalog_table_pages) {
    ArenaMark s = scratch_begin(NULL);
    PgQuery q;
    const char *keys[] = {"id"};
    TablePage p = {
        .schema = "public", .table = "users", .key_columns = keys, .key_count = 1, .limit = 500};
    catalog_table_query(&p, s.arena, &q);
    CHECK_STR(q.sql, S("SELECT * FROM \"public\".\"users\" ORDER BY \"id\" LIMIT 500"));
    Str after[] = {S("42")};
    p.after = after;
    p.where = S("status = 'active' -- note");
    catalog_table_query(&p, s.arena, &q);
    CHECK_STR(q.sql, S("SELECT * FROM \"public\".\"users\" WHERE (\nstatus = 'active' -- note\n) "
                       "AND (\"id\") > ($1) ORDER BY \"id\" LIMIT 500"));
    CHECK_EQ(q.param_count, 1);
    // A sort of the person's own: pages by OFFSET.
    p.order_by = S("email DESC");
    p.offset = 1000;
    catalog_table_query(&p, s.arena, &q);
    CHECK(str_find(q.sql, S("ORDER BY\nemail DESC\n LIMIT 500 OFFSET 1000")) != STR_NPOS);
    CHECK_EQ(q.param_count, 0);
    catalog_count_query(SQL_POSTGRES, "public", "users", S(""), s.arena, &q);
    CHECK_STR(q.sql, S("SELECT count(*) FROM \"public\".\"users\""));
    scratch_end(s);
}

TEST(catalog_table_pages_of_sql_server) {
    ArenaMark s = scratch_begin(NULL);
    PgQuery q;
    const char *keys[] = {"a", "b"};
    TablePage p = {.dialect = SQL_SQLSERVER,
                   .schema = "dbo",
                   .table = "t",
                   .key_columns = keys,
                   .key_count = 2,
                   .limit = 500};
    catalog_table_query(&p, s.arena, &q);
    CHECK_STR(q.sql, S("SELECT * FROM [dbo].[t] ORDER BY [a], [b] OFFSET 0 ROWS FETCH NEXT 500 "
                       "ROWS ONLY"));
    // No row values in T-SQL: the keyset is spelled out.
    Str after[] = {S("1"), S("x")};
    p.after = after;
    catalog_table_query(&p, s.arena, &q);
    CHECK_STR(q.sql, S("SELECT * FROM [dbo].[t] WHERE (([a] > $1) OR ([a] = $1 AND [b] > $2)) "
                       "ORDER BY [a], [b] OFFSET 0 ROWS FETCH NEXT 500 ROWS ONLY"));
    CHECK_EQ(q.param_count, 2);
    // Without a key, the order is the server's, which OFFSET needs written.
    p.key_count = 0;
    p.after = NULL;
    p.offset = 1000;
    catalog_table_query(&p, s.arena, &q);
    CHECK_STR(q.sql, S("SELECT * FROM [dbo].[t] ORDER BY (SELECT NULL) OFFSET 1000 ROWS FETCH "
                       "NEXT 500 ROWS ONLY"));
    p.dialect = SQL_MYSQL;
    catalog_table_query(&p, s.arena, &q);
    CHECK_STR(q.sql, S("SELECT * FROM `dbo`.`t` LIMIT 500 OFFSET 1000"));
    scratch_end(s);
}

// The other servers find objects by name, and say which database is connected to.
TEST(catalog_queries_of_the_other_servers) {
    ArenaMark s = scratch_begin(NULL);
    Catalog c;
    catalog_init(&c, "lite", "/data/app.db");
    c.dialect = SQL_SQLITE;
    PgQuery q;
    catalog_query(&c, c.root, CQ_DATABASES, s.arena, &q);
    CHECK_EQ(q.param_count, 1);
    CHECK_STR(q.params[0], S("app.db"));
    Str cells[] = {S("app.db"), S("t")};
    bool nulls[2] = {0};
    PgPage page = {.rows = 1, .cols = 2, .cells = cells, .nulls = nulls};
    catalog_begin(&c, c.root, CQ_DATABASES);
    catalog_rows(&c, c.root, CQ_DATABASES, &page);
    catalog_end(&c, c.root, CQ_DATABASES, NULL);
    CatNode *db = c.root->children.items[0];
    CHECK(db->current);
    Str schema_cells[] = {S("0"), S("my \"main\"")};
    page.cells = schema_cells;
    catalog_begin(&c, db, CQ_SCHEMAS);
    catalog_rows(&c, db, CQ_SCHEMAS, &page);
    catalog_end(&c, db, CQ_SCHEMAS, NULL);
    CatNode *main = db->children.items[0];
    catalog_query(&c, main, CQ_RELATIONS, s.arena, &q);
    CHECK(str_find(q.sql, S("FROM \"my \"\"main\"\"\".sqlite_master")) != STR_NPOS);
    Str rel_cells[] = {S("0"), S("users"), S("r"), S(""), S("")};
    bool rel_nulls[5] = {0, 0, 0, 1, 1};
    PgPage rels = {.rows = 1, .cols = 5, .cells = rel_cells, .nulls = rel_nulls};
    catalog_begin(&c, main, CQ_RELATIONS);
    catalog_rows(&c, main, CQ_RELATIONS, &rels);
    catalog_end(&c, main, CQ_RELATIONS, NULL);
    CatNode *users = main->children.items[0]->children.items[0];
    CHECK_STR(str_from_cstr(users->name), S("users"));
    catalog_query(&c, users, CQ_COLUMNS, s.arena, &q);
    CHECK_EQ(q.param_count, 2);
    CHECK_STR(q.params[0], S("my \"main\""));
    CHECK_STR(q.params[1], S("users"));
    // SQLite writes the statement of a table: the DDL is asked for, not assembled.
    CHECK(catalog_ddl_query(&c, users, s.arena, &q));
    CHECK_STR(q.params[0], S("users"));
    CHECK_STR(catalog_ddl_wrap(&c, users, S("CREATE TABLE users(id)"), s.arena),
              S("CREATE TABLE users(id);\n"));
    c.dialect = SQL_MYSQL;
    CHECK(catalog_ddl_query(&c, users, s.arena, &q));
    CHECK_STR(q.sql, S("SHOW CREATE TABLE `my \"main\"`.`users`"));
    CHECK_EQ(catalog_ddl_column(&c, users), 1);
    c.dialect = SQL_SQLSERVER;
    CHECK(!catalog_ddl_query(&c, users, s.arena, &q)); // assembled from the catalog
    catalog_query(&c, main, CQ_SCHEMAS, s.arena, &q);
    CHECK_STR(q.params[0], S("false"));
    catalog_free(&c);
    scratch_end(s);
}

// --- end to end, against tests/fake_pg.c -------------------------------------------------

typedef struct FakePg {
    Process *process;
    u16 port;
    char dir[64]; // its certificates, when it speaks TLS
} FakePg;

static const char *const k_pg_cert_files[] = {"ca.pem",       "server.pem",  "server.key",
                                              "expired.pem",  "expired.key", "other_ca.pem",
                                              "stranger.pem", "stranger.key"};

static FakePg pg_start(const char *auth, bool tls) {
    FakePg f = {0};
    if (tls) {
        snprintf(f.dir, sizeof f.dir, "/tmp/wye_pg_XXXXXX");
        char error[256];
        CHECK(test_temp_dir(f.dir) != NULL);
        CHECK(tls_make_test_certs(f.dir, error, sizeof error));
    }
    char *argv[] = {WYE_FAKE_PG,          "--auth", (char *)auth, "--password", "s3cret",
                    tls ? "--tls" : NULL, f.dir,    NULL};
    f.process = process_start(argv, NULL, NULL, NULL, NULL);
    CHECK(f.process != NULL);
    ByteBuf out = {0};
    for (int i = 0; f.process && i < 5000 && !(out.len && out.items[out.len - 1] == '\n'); i++) {
        channel_receive(process_channel(f.process), &out);
        os_sleep_ms(1);
    }
    array_push(&out, 0);
    f.port = (u16)atoi((const char *)out.items);
    CHECK(f.port > 0);
    array_free(&out);
    return f;
}

static void pg_stop(FakePg *f) {
    if (f->process) process_stop(f->process, 1000);
    if (!f->dir[0]) return;
    char path[128];
    for (usize i = 0; i < ARRAY_LEN(k_pg_cert_files); i++) {
        snprintf(path, sizeof path, "%s/%s", f->dir, k_pg_cert_files[i]);
        os_remove_file(path);
    }
    rmdir(f->dir);
}

static DbConnect pg_options(const FakePg *f, DbSslMode mode) {
    return (DbConnect){.host = "127.0.0.1",
                       .port = f->port,
                       .database = "app",
                       .user = "me",
                       .application_name = "wye tests",
                       .sslmode = mode,
                       .read_only = true,
                       .connect_timeout_ms = 5000};
}

// What a connection reported, until an event of one of the kinds in `until` (letters as in
// take_events) or 5 seconds.
typedef struct Seen {
    char kinds[64];
    u32 rows;
    char text[256];
    char code[8];
    u32 position;
} Seen;

static Seen pg_wait(DbConn *c, const char *until) {
    static const char k_letters[] = "cPFLTRSKNED";
    Seen s = {0};
    usize n = 0;
    u64 end = os_now_ns() + 5000000000ull;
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
        if (e.has_notice && e.notice.code.len) {
            snprintf(s.code, sizeof s.code, "%.*s", STR_ARG(e.notice.code));
            s.position = e.notice.position;
        }
        pg_event_free(&e);
        if (strchr(until, letter)) break;
    }
    s.kinds[n] = 0;
    return s;
}

// The kinds a connection reports until one of `until`, compared with `expected`.
static void expect_kinds(DbConn *c, const char *until, const char *expected, int line) {
    Seen s = pg_wait(c, until);
    if (strcmp(s.kinds, expected))
        test_fail(__FILE__, line, "events \"%s\", expected \"%s\" (%s)", s.kinds, expected, s.text);
}
#define EXPECT_KINDS(c, until, expected) expect_kinds(c, until, expected, __LINE__)

static u64 run_sql(DbConn *c, const char *sql, u32 page_rows) {
    PgQuery q = {.sql = str_from_cstr(sql), .page_rows = page_rows};
    return db_run(c, &q);
}

// As through Warpgate: a clear-text password over TLS, then a notice with the login link
// before the session is ready. The notice belongs to no request.
TEST(db_e2e_notice_before_connected) {
    FakePg f = pg_start("password", true);
    char password[] = "s3cret";
    DbConnect o = pg_options(&f, DB_SSL_REQUIRE);
    o.user = "me#app";
    DbConn *c = db_open(&o, password, NULL, NULL);
    bool notice = false;
    u64 end = os_now_ns() + 5000000000ull;
    while (os_now_ns() < end) {
        PgEvent e;
        if (!db_poll(c, &e)) {
            os_sleep_ms(1);
            continue;
        }
        PgEventKind kind = e.kind;
        if (kind == PG_EV_NOTICE) {
            CHECK_EQ(e.request, 0);
            CHECK(str_find(e.notice.message, S("https://gate.example/login")) != STR_NPOS);
            notice = true;
        }
        pg_event_free(&e);
        if (kind == PG_EV_CONNECTED || kind == PG_EV_FAILED || kind == PG_EV_LOST) {
            CHECK(kind == PG_EV_CONNECTED);
            break;
        }
    }
    CHECK(notice);
    CHECK(db_ready(c));
    db_close(c);
    pg_stop(&f);
}

TEST(db_e2e_tls_scram_and_paging) {
    FakePg f = pg_start("scram", true);
    char ca[128], password[] = "s3cret";
    snprintf(ca, sizeof ca, "%s/ca.pem", f.dir);
    DbConnect o = pg_options(&f, DB_SSL_VERIFY_FULL);
    o.sslrootcert = ca;
    DbConn *c = db_open(&o, password, NULL, NULL);
    CHECK(password[0] == 0);
    Seen s = pg_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("c"));
    CHECK(db_ready(c));
    Arena *a = arena_new(KB(4));
    CHECK_STR(db_parameter(c, "server_version", a), S("16.4 (fake)"));
    arena_free(a);
    u64 id = run_sql(c, "SELECT n FROM numbers", 500);
    s = pg_wait(c, "SDE");
    CHECK_STR(str_from_cstr(s.kinds), S("TRS"));
    CHECK_EQ(s.rows, 500);
    db_fetch(c, id);
    s = pg_wait(c, "SDE");
    CHECK_STR(str_from_cstr(s.kinds), S("RS"));
    db_fetch(c, id);
    s = pg_wait(c, "DE");
    CHECK_STR(str_from_cstr(s.kinds), S("RKD"));
    CHECK_EQ(s.rows, 200);
    // The same connection takes the next one.
    run_sql(c, "SELECT 1", 0);
    s = pg_wait(c, "DE");
    CHECK_STR(str_from_cstr(s.kinds), S("TRKD"));
    db_close(c);
    pg_stop(&f);
}

TEST(db_e2e_wrong_password) {
    FakePg f = pg_start("scram", false);
    char password[] = "not it";
    DbConnect o = pg_options(&f, DB_SSL_PREFER);
    DbConn *c = db_open(&o, password, NULL, NULL);
    Seen s = pg_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    CHECK_STR(str_from_cstr(s.code), S("28P01"));
    CHECK(!db_ready(c));
    db_close(c);
    pg_stop(&f);
}

TEST(db_e2e_md5_without_tls) {
    FakePg f = pg_start("md5", false);
    char password[] = "s3cret";
    DbConnect o = pg_options(&f, DB_SSL_DISABLE);
    DbConn *c = db_open(&o, password, NULL, NULL);
    EXPECT_KINDS(c, "cFL", "c");
    db_close(c);
    pg_stop(&f);
}

TEST(db_e2e_clear_text_password_only_over_tls) {
    // In the clear, the password is not sent: the session fails without it.
    FakePg f = pg_start("password", false);
    char password[] = "s3cret";
    DbConnect o = pg_options(&f, DB_SSL_PREFER);
    DbConn *c = db_open(&o, password, NULL, NULL);
    Seen s = pg_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    CHECK(strstr(s.text, "clear text") != NULL);
    db_close(c);
    pg_stop(&f);
    // Over TLS it is.
    f = pg_start("password", true);
    char again[] = "s3cret";
    o = pg_options(&f, DB_SSL_REQUIRE);
    c = db_open(&o, again, NULL, NULL);
    EXPECT_KINDS(c, "cFL", "c");
    db_close(c);
    pg_stop(&f);
}

TEST(db_e2e_require_refused_without_tls) {
    FakePg f = pg_start("trust", false);
    DbConnect o = pg_options(&f, DB_SSL_REQUIRE);
    DbConn *c = db_open(&o, NULL, NULL, NULL);
    Seen s = pg_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    CHECK(strstr(s.text, "TLS") != NULL);
    db_close(c);
    // prefer goes on without it.
    o.sslmode = DB_SSL_PREFER;
    c = db_open(&o, NULL, NULL, NULL);
    EXPECT_KINDS(c, "cFL", "c");
    db_close(c);
    pg_stop(&f);
}

TEST(db_e2e_certificate_name_and_authority) {
    FakePg f = pg_start("trust", true);
    char ca[128], other[128];
    snprintf(ca, sizeof ca, "%s/ca.pem", f.dir);
    snprintf(other, sizeof other, "%s/other_ca.pem", f.dir);
    DbConnect o = pg_options(&f, DB_SSL_VERIFY_FULL);
    o.sslrootcert = ca;
    o.tls_host = "db.example.org"; // not a name the certificate carries
    DbConn *c = db_open(&o, NULL, NULL, NULL);
    EXPECT_KINDS(c, "cFL", "F");
    db_close(c);
    // verify-ca does not look at the name.
    o.sslmode = DB_SSL_VERIFY_CA;
    c = db_open(&o, NULL, NULL, NULL);
    EXPECT_KINDS(c, "cFL", "c");
    db_close(c);
    // But it does at the authority.
    o.sslrootcert = other;
    c = db_open(&o, NULL, NULL, NULL);
    EXPECT_KINDS(c, "cFL", "F");
    db_close(c);
    pg_stop(&f);
}

TEST(db_e2e_needs_password) {
    FakePg f = pg_start("scram", false);
    DbConnect o = pg_options(&f, DB_SSL_PREFER);
    DbConn *c = db_open(&o, NULL, NULL, NULL);
    EXPECT_KINDS(c, "FL", "PF");
    db_close(c);
    pg_stop(&f);
}

TEST(db_e2e_cancel) {
    FakePg f = pg_start("trust", true);
    DbConnect o = pg_options(&f, DB_SSL_REQUIRE);
    DbConn *c = db_open(&o, NULL, NULL, NULL);
    EXPECT_KINDS(c, "cFL", "c");
    run_sql(c, "SELECT pg_sleep(600)", 0);
    os_sleep_ms(100);
    u64 start = os_now_ns();
    db_cancel(c);
    Seen s = pg_wait(c, "DL");
    CHECK_STR(str_from_cstr(s.kinds), S("ED"));
    CHECK_STR(str_from_cstr(s.code), S("57014"));
    CHECK(os_now_ns() - start < 1000000000ull);
    // Still usable.
    run_sql(c, "SELECT 1", 0);
    EXPECT_KINDS(c, "DL", "TRKD");
    db_close(c);
    pg_stop(&f);
}

TEST(db_e2e_errors_notices_and_scripts) {
    FakePg f = pg_start("trust", false);
    DbConnect o = pg_options(&f, DB_SSL_PREFER);
    DbConn *c = db_open(&o, NULL, NULL, NULL);
    EXPECT_KINDS(c, "cFL", "c");
    run_sql(c, "SELEC 1", 0);
    Seen s = pg_wait(c, "DL");
    CHECK_STR(str_from_cstr(s.kinds), S("ED"));
    CHECK_STR(str_from_cstr(s.code), S("42601"));
    CHECK_EQ(s.position, 1);
    run_sql(c, "SELECT 'notice'", 0);
    EXPECT_KINDS(c, "DL", "TNRKD"); // raised while it runs, after the description
    PgQuery q = {.sql = S("SELECT 1; UPDATE t SET a = 1 WHERE false; SELEC 2; SELECT 3"),
                 .simple = true};
    db_run(c, &q);
    s = pg_wait(c, "DL");
    CHECK_STR(str_from_cstr(s.kinds), S("TRKKED"));
    CHECK_EQ(s.position, 43); // counted from 1 in the whole script
    db_close(c);
    pg_stop(&f);
}

TEST(db_e2e_connection_lost) {
    FakePg f = pg_start("trust", false);
    DbConnect o = pg_options(&f, DB_SSL_PREFER);
    DbConn *c = db_open(&o, NULL, NULL, NULL);
    EXPECT_KINDS(c, "cFL", "c");
    run_sql(c, "SELECT 'bye'", 0);
    Seen s = pg_wait(c, "L");
    CHECK_STR(str_from_cstr(s.kinds), S("TEDL")); // the request ends, then the session
    CHECK(!db_ready(c));
    db_close(c);
    // Nobody listening: the attempt fails, it does not hang.
    pg_stop(&f);
    c = db_open(&o, NULL, NULL, NULL);
    EXPECT_KINDS(c, "cFL", "F");
    db_close(c);
    CHECK(db_wait_all(3000));
}

// --- export ---------------------------------------------------------------------------------

static Str export_all(DbExport *e, const Str *values, const bool *nulls, u32 rows, Arena *a) {
    ByteBuf out = {0};
    db_export_begin(e, &out);
    for (u32 r = 0; r < rows; r++)
        db_export_row(e, &out, values + (usize)r * e->col_count, nulls + (usize)r * e->col_count);
    db_export_end(e, &out);
    Str s = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

// A Str in a static initializer, where S() (a compound literal) cannot go.
#define SV(lit) {(lit), sizeof(lit) - 1}

static const PgColumn k_export_cols[] = {
    {.name = SV("id"), .type_oid = 23},
    {.name = SV("note"), .type_oid = 25},
    {.name = SV("ok"), .type_oid = 16},
};
static const Str k_export_values[] = {
    SV("1"), SV("a, \"b\"\nc"),
    SV("t"), //
    SV("2"), SV(""),
    SV("f"),
};
static const bool k_export_nulls[] = {false, false, false, false, true, false};

TEST(db_export_csv_quotes_and_nulls) {
    Arena *a = arena_new(0);
    DbExport e = {.format = DB_EXPORT_CSV, .cols = k_export_cols, .col_count = 3, .header = true};
    CHECK_STR(export_all(&e, k_export_values, k_export_nulls, 2, a),
              S("id,note,ok\n1,\"a, \"\"b\"\"\nc\",t\n2,,f\n"));
    CHECK_EQ(e.rows, 2);
    e.header = false;
    CHECK_STR(export_all(&e, k_export_values, k_export_nulls, 0, a), S(""));
    arena_free(a);
}

TEST(db_export_tsv_escapes_as_copy_does) {
    Arena *a = arena_new(0);
    const Str values[] = {SV("1"), SV("tab\there\\"), SV("t")};
    const bool nulls[] = {false, false, true};
    DbExport e = {.format = DB_EXPORT_TSV, .cols = k_export_cols, .col_count = 3};
    CHECK_STR(export_all(&e, values, nulls, 1, a), S("id\tnote\tok\n1\ttab\\there\\\\\t\\N\n"));
    arena_free(a);
}

TEST(db_export_json_keeps_types) {
    Arena *a = arena_new(0);
    DbExport e = {.format = DB_EXPORT_JSON, .cols = k_export_cols, .col_count = 3};
    CHECK_STR(export_all(&e, k_export_values, k_export_nulls, 2, a),
              S("[\n  {\"id\": 1, \"note\": \"a, \\\"b\\\"\\nc\", \"ok\": true},\n"
                "  {\"id\": 2, \"note\": null, \"ok\": false}\n]\n"));
    CHECK_STR(export_all(&e, NULL, NULL, 0, a), S("[]\n"));
    // What parses back is what went in.
    Str text = export_all(&e, k_export_values, k_export_nulls, 2, a);
    const JsonValue *v = json_parse(a, text, NULL);
    CHECK(v && v->type == JSON_ARRAY && v->item_count == 2);
    // A number column whose text is not a JSON number stays a string.
    const Str odd[] = {SV("NaN"), SV("x"), SV("t")};
    const bool none[] = {false, false, false};
    CHECK(str_find(export_all(&e, odd, none, 1, a), S("\"id\": \"NaN\"")) != STR_NPOS);
    arena_free(a);
}

TEST(db_export_sql_inserts) {
    Arena *a = arena_new(0);
    DbExport e = {.format = DB_EXPORT_SQL,
                  .cols = k_export_cols,
                  .col_count = 3,
                  .target = S("\"public\".\"notes\"")};
    Str text = export_all(&e, k_export_values, k_export_nulls, 2, a);
    CHECK(str_starts_with(text, S("INSERT INTO \"public\".\"notes\" (\"id\", \"note\", \"ok\") "
                                  "VALUES (1, ")));
    CHECK(str_find(text, S("VALUES (1, E'a, \"b\"\nc', E't');\n")) != STR_NPOS);
    CHECK(str_ends_with(text, S("VALUES (2, NULL, E'f');\n")));
    arena_free(a);
}

TEST(db_export_markdown_and_html) {
    Arena *a = arena_new(0);
    const Str values[] = {SV("7"), SV("a|b\n<c>&"), SV("t")};
    const bool nulls[] = {false, false, true};
    DbExport e = {.format = DB_EXPORT_MARKDOWN, .cols = k_export_cols, .col_count = 3};
    CHECK_STR(export_all(&e, values, nulls, 1, a),
              S("| id | note | ok |\n| ---: | --- | --- |\n| 7 | a\\|b<br><c>& |  |\n"));
    e = (DbExport){
        .format = DB_EXPORT_HTML, .cols = k_export_cols, .col_count = 3, .title = S("a <table>")};
    Str html = export_all(&e, values, nulls, 1, a);
    CHECK(str_find(html, S("<title>a &lt;table&gt;</title>")) != STR_NPOS);
    CHECK(str_find(html, S("<tr><td class=\"number\">7</td><td>a|b\n&lt;c&gt;&amp;</td><td></td>"
                           "</tr>")) != STR_NPOS);
    CHECK(str_ends_with(html, S("</table>\n</body>\n</html>\n")));
    arena_free(a);
}

TEST(db_export_formats_by_name) {
    DbExportFormat f;
    CHECK(db_export_parse(S("csv"), &f) && f == DB_EXPORT_CSV);
    CHECK(db_export_parse(S("Markdown"), &f) && f == DB_EXPORT_MARKDOWN);
    CHECK(db_export_parse(S("md"), &f) && f == DB_EXPORT_MARKDOWN);
    CHECK(db_export_parse(S("SQL INSERT"), &f) && f == DB_EXPORT_SQL);
    CHECK(db_export_parse(S("insert"), &f) && f == DB_EXPORT_SQL);
    CHECK(db_export_parse(S("HTML"), &f) && f == DB_EXPORT_HTML);
    CHECK(!db_export_parse(S("xlsx"), &f));
    for (u32 i = 0; i < DB_EXPORT_COUNT; i++) {
        CHECK(db_export_parse(str_from_cstr(db_export_extension((DbExportFormat)i)), &f));
        CHECK_EQ(f, i);
    }
}

// --- changed cells -------------------------------------------------------------------------

// A grid of three rows: id, name, note; the note of row 1 is NULL.
static bool grid_cell(void *user, u64 row, u32 col, Str *value) {
    UNUSED(user);
    static const char *const k_cells[3][3] = {
        {"1", "ada", "first"}, {"2", "o'brien", NULL}, {"3", "back\\slash", "x"}};
    if (row >= 3 || col >= 3 || !k_cells[row][col]) return false;
    *value = str_from_cstr(k_cells[row][col]);
    return true;
}

// The statements for a table of PostgreSQL whose rows are grid_cell's.
static bool changes_sql(Arena *a, const DbChangeSet *cs, Str schema, Str table, const Str *names,
                        u32 cols, const u32 *keys, u32 key_count, Str *sql, Str *error) {
    DbTable t = {SQL_POSTGRES, schema, table, names, cols, keys, key_count};
    return db_changes_sql(a, cs, &t, grid_cell, NULL, sql, error);
}

TEST(db_edit_changes_are_kept_per_cell) {
    DbChangeSet cs = {0};
    Str v;
    grid_cell(NULL, 0, 1, &v);
    db_changes_set(&cs, 0, 1, S("grace"), false, v, false);
    db_changes_set(&cs, 0, 2, S(""), true, S("first"), false);
    db_changes_set(&cs, 1, 2, S("now set"), false, S(""), true);
    CHECK_EQ(cs.items.len, 3);
    CHECK_EQ(db_changes_rows(&cs), 2);
    const DbCellChange *c = db_changes_get(&cs, 0, 1);
    CHECK(c && !c->null);
    CHECK_STR(((Str){c->value, c->len}), S("grace"));
    CHECK(db_changes_get(&cs, 0, 2)->null);
    CHECK(db_changes_get(&cs, 2, 0) == NULL);
    // Set again: the last value counts; set back to what was read: no change at all.
    db_changes_set(&cs, 0, 1, S("hopper"), false, v, false);
    CHECK_EQ(cs.items.len, 3);
    CHECK_STR(((Str){db_changes_get(&cs, 0, 1)->value, db_changes_get(&cs, 0, 1)->len}),
              S("hopper"));
    db_changes_set(&cs, 0, 1, S("ada"), false, v, false);
    CHECK(db_changes_get(&cs, 0, 1) == NULL);
    db_changes_set(&cs, 1, 2, S(""), true, S(""), true); // NULL back to NULL
    CHECK(db_changes_get(&cs, 1, 2) == NULL);
    // An empty string is a value, not NULL.
    db_changes_set(&cs, 1, 2, S(""), false, S(""), true);
    CHECK(db_changes_get(&cs, 1, 2) && !db_changes_get(&cs, 1, 2)->null);
    CHECK(db_changes_revert(&cs, 1, 2));
    CHECK(!db_changes_revert(&cs, 1, 2));
    CHECK_EQ(db_changes_rows(&cs), 1);
    db_changes_clear(&cs);
    CHECK_EQ(cs.items.len, 0);
    CHECK_EQ(db_changes_rows(&cs), 0);
}

TEST(db_edit_updates_by_primary_key) {
    Arena *a = arena_new(0);
    DbChangeSet cs = {0};
    Str names[3] = {S("id"), S("name"), S("note")};
    u32 key = 0;
    Str sql, error;
    // Changes made out of order come out by row, then by column.
    db_changes_set(&cs, 2, 2, S(""), true, S("x"), false);
    db_changes_set(&cs, 1, 1, S("it's"), false, S("o'brien"), false);
    db_changes_set(&cs, 2, 1, S("a\\b"), false, S("back\\slash"), false);
    db_changes_set(&cs, 1, 0, S("20"), false, S("2"), false); // the key itself
    CHECK(changes_sql(a, &cs, S("public"), S("my \"users\""), names, 3, &key, 1, &sql, &error));
    CHECK_STR(sql, S("UPDATE \"public\".\"my \"\"users\"\"\" SET \"id\" = E'20', \"name\" = "
                     "E'it''s' WHERE \"id\" = E'2';\n"
                     "UPDATE \"public\".\"my \"\"users\"\"\" SET \"name\" = E'a\\\\b', "
                     "\"note\" = NULL WHERE \"id\" = E'3';\n"));
    // A key of two columns, one of them NULL in the row.
    u32 keys[2] = {0, 2};
    db_changes_clear(&cs);
    db_changes_set(&cs, 1, 1, S("x"), false, S("o'brien"), false);
    CHECK(changes_sql(a, &cs, S("s"), S("t"), names, 3, keys, 2, &sql, &error));
    CHECK_STR(sql, S("UPDATE \"s\".\"t\" SET \"name\" = E'x' WHERE \"id\" = E'2' AND \"note\" "
                     "IS NULL;\n"));
    db_changes_clear(&cs);
    // Made backwards, they come out forwards: rows, and the columns of a row.
    for (u32 r = 3; r-- > 0;)
        for (u32 c = 3; c-- > 1;) db_changes_set(&cs, r, c, S("v"), false, S("x"), true);
    CHECK(changes_sql(a, &cs, S("s"), S("t"), names, 3, &key, 1, &sql, &error));
    CHECK_STR(sql, S("UPDATE \"s\".\"t\" SET \"name\" = E'v', \"note\" = E'v' WHERE \"id\" = "
                     "E'1';\n"
                     "UPDATE \"s\".\"t\" SET \"name\" = E'v', \"note\" = E'v' WHERE \"id\" = "
                     "E'2';\n"
                     "UPDATE \"s\".\"t\" SET \"name\" = E'v', \"note\" = E'v' WHERE \"id\" = "
                     "E'3';\n"));
    db_changes_clear(&cs);
    arena_free(a);
}

TEST(db_edit_refuses_what_it_cannot_submit) {
    Arena *a = arena_new(0);
    DbChangeSet cs = {0};
    Str names[3] = {S("id"), S("name"), S("note")};
    u32 key = 0, bad_key = 7;
    Str sql, error;
    CHECK(!changes_sql(a, &cs, S("s"), S("t"), names, 3, &key, 1, &sql, &error));
    CHECK(str_find(error, S("no changes")) != STR_NPOS);
    db_changes_set(&cs, 0, 1, S("x"), false, S("ada"), false);
    CHECK(!changes_sql(a, &cs, S("s"), S("t"), names, 3, &key, 0, &sql, &error));
    CHECK(str_find(error, S("primary key")) != STR_NPOS);
    CHECK(!changes_sql(a, &cs, S("s"), S("t"), names, 3, &bad_key, 1, &sql, &error));
    // The bounds are exact, and every column of the key is looked at.
    u32 edge_key = 3, two_keys[2] = {0, 3};
    CHECK(!changes_sql(a, &cs, S("s"), S("t"), names, 3, &edge_key, 1, &sql, &error));
    CHECK(!changes_sql(a, &cs, S("s"), S("t"), names, 3, two_keys, 2, &sql, &error));
    CHECK(str_find(error, S("primary key")) != STR_NPOS);
    // A changed column at the edge, alone or sorted first.
    db_changes_clear(&cs);
    db_changes_set(&cs, 0, 3, S("x"), false, S(""), true);
    db_changes_set(&cs, 1, 1, S("x"), false, S("o'brien"), false);
    CHECK(!changes_sql(a, &cs, S("s"), S("t"), names, 3, &key, 1, &sql, &error));
    CHECK(str_find(error, S("not in the grid")) != STR_NPOS);
    db_changes_clear(&cs);
    db_changes_set(&cs, 0, 1, S("x"), false, S("ada"), false);
    db_changes_set(&cs, 0, 9, S("x"), false, S(""), true);
    CHECK(!changes_sql(a, &cs, S("s"), S("t"), names, 3, &key, 1, &sql, &error));
    CHECK(str_find(error, S("not in the grid")) != STR_NPOS);
    CHECK_EQ(sql.len, 0);
    // What is submitted is a write, as the console's safety rules see it.
    db_changes_clear(&cs);
    db_changes_set(&cs, 0, 1, S("x"), false, S("ada"), false);
    CHECK(changes_sql(a, &cs, S("s"), S("t"), names, 3, &key, 1, &sql, &error));
    SqlInfo info = sql_classify(SQL_POSTGRES, sql);
    CHECK_EQ(info.kind, SQL_WRITE);
    CHECK(!info.dangerous); // it has a WHERE
    db_changes_clear(&cs);
    arena_free(a);
}
