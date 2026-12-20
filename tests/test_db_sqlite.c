// SQLite through the sqlite3 program: the values of quote mode, the session driven with the
// program's output written by hand, and connections to tests/fake_sqlite3.c.
#include "test.h"

#include "db/db.h"
#include "db/sqlite.h"
#include "platform/os.h"

#include <stdio.h>
#include <string.h>

// --- values ------------------------------------------------------------------------------

TEST(sqlite_row_values) {
    ArenaMark s = scratch_begin(NULL);
    Str cells[8];
    bool nulls[8];
    SqliteKind kinds[8];
    u32 n;
    CHECK(sqlite_parse_row(S("1,NULL,-2.5,'it''s',X'00FF',Inf"), s.arena, cells, nulls, kinds, 8,
                           &n));
    CHECK_EQ(n, 6);
    CHECK_STR(cells[0], S("1"));
    CHECK_EQ(kinds[0], SQLITE_INTEGER);
    CHECK(nulls[1]);
    CHECK_EQ(kinds[1], SQLITE_NULL);
    CHECK_STR(cells[2], S("-2.5"));
    CHECK_EQ(kinds[2], SQLITE_REAL);
    CHECK_STR(cells[3], S("it's"));
    CHECK_EQ(kinds[3], SQLITE_TEXT);
    CHECK_STR(cells[4], S("\\x00ff"));
    CHECK_EQ(kinds[4], SQLITE_BLOB);
    CHECK_STR(cells[5], S("Infinity"));
    // Control characters, as 3.50 and later write them, and as older versions did.
    CHECK(sqlite_parse_row(S("unistr('a\\u0009b\\\\c\\U0001F600\\+00263a\\00e9\\q')"), s.arena,
                           cells, nulls, kinds, 8, &n));
    CHECK_STR(cells[0], S("a\tb\\c\xF0\x9F\x98\x80\xE2\x98\xBA\xC3\xA9\\q"));
    CHECK(sqlite_parse_row(S("replace(replace('a\\nb\\r','\\n',char(10)),'\\r',char(13, 65))"),
                           s.arena, cells, nulls, kinds, 8, &n));
    CHECK_STR(cells[0], S("a\nb\rA"));
    // A first digit that is not 0; code points that are no characters; escapes cut short.
    CHECK(sqlite_parse_row(S("unistr('\\u4e2d\\U00010348\\u12'),unistr('a\\')"), s.arena, cells,
                           nulls, kinds, 8, &n));
    CHECK_STR(cells[0], S("\xE4\xB8\xAD\xF0\x90\x8D\x88\\u12"));
    CHECK_STR(cells[1], S("a\\"));
    CHECK(sqlite_parse_row(S("unistr('\\u00g1')"), s.arena, cells, nulls, kinds, 8, &n));
    CHECK_STR(cells[0], S("\\u00g1"));
    CHECK(sqlite_parse_row(S("char(1114112, 55296, 57343, 57344, 65533)"), s.arena, cells, nulls,
                           kinds, 8, &n));
    CHECK_STR(cells[0], S("\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\xEE\x80\x80\xEF\xBF\xBD"));
    CHECK(sqlite_parse_row(S("'two\nlines'"), s.arena, cells, nulls, kinds, 8, &n));
    CHECK_STR(cells[0], S("two\nlines"));
    CHECK(sqlite_parse_row(S("1e-7,+3"), s.arena, cells, nulls, kinds, 8, &n));
    CHECK_STR(cells[0], S("1e-07"));
    CHECK_EQ(kinds[1], SQLITE_INTEGER);
    CHECK(sqlite_parse_row(S("''"), s.arena, cells, nulls, kinds, 8, &n));
    CHECK_EQ(cells[0].len, 0);
    CHECK(!nulls[0]);
    // What is not a row of values.
    const char *bad[] = {"",
                         "1,",
                         "'open",
                         "X'0'",
                         "X'zz'",
                         "unistr('a'",
                         "char(x)",
                         "replace('a')",
                         "abc",
                         "1 2",
                         "char(99999999)",
                         "unistr()",
                         "',1",
                         "unistr('a'x",
                         "char(00000000,1",
                         "-",
                         "1,2,3,4,5,6,7,8,9",
                         "nul"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        if (sqlite_parse_row(str_from_cstr(bad[i]), s.arena, cells, nulls, kinds, 8, &n))
            test_fail(__FILE__, __LINE__, "\"%s\" was read as a row", bad[i]);
    }
    scratch_end(s);
}

TEST(sqlite_reals_in_their_shortest_form) {
    ArenaMark s = scratch_begin(NULL);
    CHECK_STR(sqlite_real_text(s.arena, S("0.1000000000000000055")), S("0.1"));
    CHECK_STR(sqlite_real_text(s.arena, S("1.00000000000000005e+300")), S("1e+300"));
    CHECK_STR(sqlite_real_text(s.arena, S("1e-07")), S("1e-07"));
    CHECK_STR(sqlite_real_text(s.arena, S("123456.5")), S("123456.5"));
    CHECK_STR(sqlite_real_text(s.arena, S("10.0")), S("10"));
    CHECK_STR(sqlite_real_text(s.arena, S("1.5")), S("1.5"));
    CHECK_STR(sqlite_real_text(s.arena, S("12345678901234.5")), S("12345678901234.5"));
    CHECK_STR(sqlite_real_text(s.arena, S("123456789012345.0")), S("123456789012345"));
    CHECK_STR(sqlite_real_text(s.arena, S("1e14")), S("100000000000000"));
    CHECK_STR(sqlite_real_text(s.arena, S("1e15")), S("1e+15"));
    CHECK_STR(sqlite_real_text(s.arena, S("0.0001")), S("0.0001"));
    CHECK_STR(sqlite_real_text(s.arena, S("-0.0")), S("-0"));
    CHECK_STR(sqlite_real_text(s.arena, S("0.0")), S("0"));
    CHECK_STR(sqlite_real_text(s.arena, S("100.0")), S("100"));
    CHECK_STR(sqlite_real_text(s.arena, S("0.3000000000000000445")), S("0.30000000000000004"));
    CHECK_STR(sqlite_real_text(s.arena, S("-1e999")), S("-Infinity"));
    CHECK_STR(sqlite_real_text(s.arena, S("abc")), S("abc"));
    CHECK_STR(sqlite_real_text(s.arena, S("")), S(""));
    scratch_end(s);
}

// --- the session, driven by hand --------------------------------------------------------

typedef struct Drive {
    void *s;
    char kinds[64];
    usize n;
    char text[256];
    char detail[256];
    char code[16];
    u32 rows, cols, statement;
    u64 counted;
    u32 types[8];
    char cell[256];
    bool truncated;
} Drive;

static void drive_events(Drive *d) {
    static const char k_letters[] = "cPFLTRSKNED";
    PgEvent e;
    while (k_sqlite_session.next_event(d->s, &e)) {
        if (d->n + 1 < sizeof d->kinds) d->kinds[d->n++] = k_letters[e.kind];
        d->kinds[d->n] = 0;
        if (e.text.len) snprintf(d->text, sizeof d->text, "%.*s", STR_ARG(e.text));
        if (e.has_notice) {
            snprintf(d->code, sizeof d->code, "%.*s", STR_ARG(e.notice.code));
            snprintf(d->detail, sizeof d->detail, "%.*s", STR_ARG(e.notice.detail));
        }
        if (e.kind == PG_EV_COLUMNS) {
            d->cols = e.column_count;
            for (u32 i = 0; i < e.column_count && i < 8; i++) d->types[i] = e.columns[i].type_oid;
        }
        if (e.kind == PG_EV_ROWS) {
            if (!d->rows && e.page->cols > 1)
                snprintf(d->cell, sizeof d->cell, "%.*s", STR_ARG(e.page->cells[1]));
            d->rows += e.page->rows;
        }
        if (e.kind == PG_EV_COMPLETE || e.kind == PG_EV_ERROR) d->statement = e.statement;
        if (e.kind == PG_EV_COMPLETE) {
            d->counted = e.rows;
            d->truncated = e.truncated;
        }
        pg_event_free(&e);
    }
}

// The marker the session last asked for, as the program prints it.
static void drive_marker(Drive *d, char *out, usize cap) {
    Str o = k_sqlite_session.out(d->s);
    out[0] = 0;
    for (usize at = 0; at + 7 <= o.len; at++) {
        if (memcmp(o.ptr + at, ".print ", 7)) continue;
        Str rest = str_sub(o, at + 7, o.len);
        usize nl = str_find(rest, S("\n"));
        if (nl == STR_NPOS) nl = rest.len;
        snprintf(out, cap, "%.*s\n", (int)nl, rest.ptr);
    }
}

static void drive_feed(Drive *d, const char *text) {
    k_sqlite_session.feed(d->s, text, strlen(text));
    drive_events(d);
}

// Answers what was sent with `output` then the marker, and forgets what was sent.
static void drive_answer(Drive *d, const char *err, const char *output) {
    char marker[96] = "";
    drive_marker(d, marker, sizeof marker);
    Str o = k_sqlite_session.out(d->s);
    k_sqlite_session.sent(d->s, o.len);
    if (err) k_sqlite_session.feed_err(d->s, err, strlen(err));
    if (output) drive_feed(d, output);
    drive_feed(d, marker);
}

static Drive drive_open(bool read_only, usize max_bytes) {
    Drive d = {0};
    char pw[] = "unused";
    d.s = k_sqlite_session.open(
        &(DbSessionOptions){.read_only = read_only, .max_result_bytes = max_bytes}, pw, 6);
    CHECK(!pw[0]); // there is no password, and what came is wiped
    k_sqlite_session.start(d.s);
    return d;
}

TEST(sqlite_session_connects_and_runs) {
    Drive d = drive_open(true, 0);
    Str o = k_sqlite_session.out(d.s);
    CHECK(str_find(o, S(".mode quote\n")) != STR_NPOS);
    CHECK(str_find(o, S(".headers on\n")) != STR_NPOS);
    CHECK(str_find(o, S(".changes on\n")) != STR_NPOS);
    CHECK_EQ(k_sqlite_session.state(d.s), PG_STARTING);
    drive_answer(&d, NULL, "'sqlite_version()'\n'3.51.0'\nchanges: 0   total_changes: 0\n");
    CHECK_STR(str_from_cstr(d.kinds), S("c"));
    CHECK_STR(str_from_cstr(d.text), S("SQLite 3.51.0"));
    CHECK_STR(k_sqlite_session.parameter(d.s, "server_version"), S("3.51.0"));
    CHECK_STR(k_sqlite_session.parameter(d.s, "default_transaction_read_only"), S("on"));
    CHECK_STR(k_sqlite_session.parameter(d.s, "TimeZone"), S(""));
    CHECK_EQ(k_sqlite_session.state(d.s), PG_IDLE);

    // Two statements, one at a time: the second is sent once the first is over.
    PgQuery q = {.sql = S("select * from t; update t set a = 1 -- all")};
    k_sqlite_session.run(d.s, 7, &q);
    CHECK_EQ(k_sqlite_session.state(d.s), PG_BUSY);
    o = k_sqlite_session.out(d.s);
    CHECK(str_starts_with(o, S("select * from t\n;\n.print @@wye-")));
    CHECK(str_find(o, S("update")) == STR_NPOS);
    d.n = 0;
    drive_answer(
        &d, NULL,
        "'id','name'\n1,'a\n@@wye-x-1\nb'\n2,NULL\n3,'c'\nchanges: 9   total_changes: 9\n");
    CHECK_STR(str_from_cstr(d.kinds), S("TRK"));
    CHECK_EQ(d.cols, 2);
    CHECK_EQ(d.types[0], DB_OID_INT8);
    CHECK_EQ(d.types[1], DB_OID_TEXT);
    CHECK_EQ(d.rows, 3);
    CHECK_STR(str_from_cstr(d.cell), S("a\n@@wye-x-1\nb"));
    CHECK_STR(str_from_cstr(d.text), S("SELECT 3")); // not the stale count of changes
    CHECK_EQ(d.counted, 3);
    o = k_sqlite_session.out(d.s);
    CHECK(str_starts_with(o, S("update t set a = 1")));
    CHECK(str_find(o, S("\n;\n.print @@wye-")) != STR_NPOS);
    drive_answer(&d, NULL, "changes: 4   total_changes: 13\n");
    CHECK_STR(str_from_cstr(d.kinds), S("TRKKD"));
    CHECK_STR(str_from_cstr(d.text), S("UPDATE 4"));
    CHECK_EQ(d.counted, 4);
    CHECK_EQ(d.statement, 1);
    CHECK_EQ(k_sqlite_session.state(d.s), PG_IDLE);

    // An insert counts as PostgreSQL's does; other statements have no count.
    d.n = 0;
    k_sqlite_session.run(d.s, 8, &(PgQuery){.sql = S("insert into t values (1)")});
    drive_answer(&d, NULL, "changes: 1   total_changes: 14\n");
    CHECK_STR(str_from_cstr(d.text), S("INSERT 0 1"));
    k_sqlite_session.run(d.s, 9, &(PgQuery){.sql = S("create table u(a)")});
    drive_answer(&d, NULL, "changes: 1   total_changes: 14\n");
    CHECK_STR(str_from_cstr(d.text), S("CREATE"));
    CHECK_EQ(d.counted, 0);
    k_sqlite_session.run(d.s, 10, &(PgQuery){.sql = S("select 1 where 0")});
    drive_answer(&d, NULL, "changes: 1   total_changes: 14\n");
    CHECK_STR(str_from_cstr(d.text), S("SELECT 0"));
    k_sqlite_session.run(d.s, 11, &(PgQuery){.sql = S("delete from u")});
    drive_answer(&d, NULL, NULL);
    CHECK_STR(str_from_cstr(d.text), S("DELETE 0")); // no count line: none
    CHECK_STR(str_from_cstr(d.kinds), S("KDKDKDKD"));
    // An empty query is over at once.
    d.n = 0;
    k_sqlite_session.run(d.s, 12, &(PgQuery){.sql = S("  -- nothing\n")});
    drive_events(&d);
    CHECK_STR(str_from_cstr(d.kinds), S("D"));
    k_sqlite_session.terminate(d.s);
    CHECK(str_find(k_sqlite_session.out(d.s), S(".quit\n")) != STR_NPOS);
    k_sqlite_session.free(d.s);
}

TEST(sqlite_session_errors) {
    Drive d = drive_open(false, 0);
    drive_answer(&d, NULL, "'sqlite_version()'\n'3.45.1'\n");
    CHECK_STR(k_sqlite_session.parameter(d.s, "default_transaction_read_only"), S("off"));
    // The first error stops the request.
    d.n = 0;
    k_sqlite_session.run(d.s, 1, &(PgQuery){.sql = S("SELEC 1; select 2")});
    drive_answer(&d,
                 "Parse error near line 9: near \"SELEC\": syntax error\n  SELEC 1\n  ^--- error "
                 "here\n",
                 NULL);
    CHECK_STR(str_from_cstr(d.kinds), S("ED"));
    CHECK_STR(str_from_cstr(d.text), S("near \"SELEC\": syntax error"));
    CHECK_STR(str_from_cstr(d.detail), S("SELEC 1\n  ^--- error here"));
    CHECK_EQ(k_sqlite_session.out(d.s).len, 0);
    d.n = 0;
    k_sqlite_session.run(d.s, 2, &(PgQuery){.sql = S("insert into t values (1)")});
    drive_answer(&d, "Runtime error near line 12: UNIQUE constraint failed: t.a (19)\n", NULL);
    CHECK_STR(str_from_cstr(d.text), S("UNIQUE constraint failed: t.a"));
    CHECK_STR(str_from_cstr(d.code), S("19"));
    d.n = 0;
    k_sqlite_session.run(d.s, 3, &(PgQuery){.sql = S("select 1")});
    drive_answer(&d, "Error: something (x)\nmore\n", NULL);
    CHECK_STR(str_from_cstr(d.text), S("something (x)"));
    CHECK_STR(str_from_cstr(d.detail), S("more"));
    d.n = 0;
    k_sqlite_session.run(d.s, 3, &(PgQuery){.sql = S("select 1")});
    drive_answer(&d, "\n", NULL);
    CHECK_STR(str_from_cstr(d.text), S("the statement failed"));
    CHECK_STR(str_from_cstr(d.kinds), S("ED"));
    // Dot-commands, even after a comment, and statements left open are not sent.
    d.n = 0;
    k_sqlite_session.run(d.s, 4, &(PgQuery){.sql = S("-- a\n.shell rm -rf /")});
    drive_events(&d);
    CHECK_STR(str_from_cstr(d.kinds), S("ED"));
    CHECK(strstr(d.text, "dot-commands") != NULL);
    k_sqlite_session.run(d.s, 5, &(PgQuery){.sql = S("#x")});
    k_sqlite_session.run(d.s, 6, &(PgQuery){.sql = S("select 'open")});
    drive_events(&d);
    CHECK_STR(str_from_cstr(d.kinds), S("EDEDED"));
    CHECK(strstr(d.text, "not complete") != NULL);
    CHECK_EQ(k_sqlite_session.out(d.s).len, 0);
    k_sqlite_session.free(d.s);
}

TEST(sqlite_session_atomic) {
    Drive d = drive_open(false, 0);
    drive_answer(&d, NULL, "'sqlite_version()'\n'3.51.0'\n");
    d.n = 0;
    k_sqlite_session.run(d.s, 1,
                         &(PgQuery){.sql = S("update t set a = $1; update u set b = 2"),
                                    .atomic = true,
                                    .params = (Str[]){S("x'y")},
                                    .param_count = 1});
    CHECK(str_starts_with(k_sqlite_session.out(d.s), S("BEGIN\n;\n")));
    drive_answer(&d, NULL, "changes: 0   total_changes: 0\n");
    CHECK(str_starts_with(k_sqlite_session.out(d.s), S("update t set a = 'x''y'\n;\n")));
    drive_answer(&d, NULL, "changes: 1   total_changes: 1\n");
    drive_answer(&d, "Runtime error near line 3: no such table: u\n", NULL);
    // The error, then a ROLLBACK that says nothing, then the end.
    CHECK_STR(str_from_cstr(d.kinds), S("KE"));
    CHECK_EQ(d.statement, 1);
    CHECK(str_starts_with(k_sqlite_session.out(d.s), S("ROLLBACK\n;\n")));
    drive_answer(&d, NULL, "'x'\n1\nchanges: 1   total_changes: 1\n");
    CHECK_STR(str_from_cstr(d.kinds), S("KED"));
    // A failed BEGIN has nothing to roll back; a good script ends with COMMIT.
    d.n = 0;
    k_sqlite_session.run(d.s, 2, &(PgQuery){.sql = S("delete from t"), .atomic = true});
    drive_answer(&d,
                 "Runtime error near line 1: cannot start a transaction within a "
                 "transaction\n",
                 NULL);
    CHECK_STR(str_from_cstr(d.kinds), S("ED"));
    CHECK_EQ(k_sqlite_session.out(d.s).len, 0);
    d.n = 0;
    k_sqlite_session.run(d.s, 3, &(PgQuery){.sql = S("delete from t"), .atomic = true});
    drive_answer(&d, NULL, NULL);
    drive_answer(&d, NULL, "changes: 5   total_changes: 5\n");
    CHECK(str_starts_with(k_sqlite_session.out(d.s), S("COMMIT\n;\n")));
    drive_answer(&d, NULL, NULL);
    CHECK_STR(str_from_cstr(d.kinds), S("KD"));
    CHECK_STR(str_from_cstr(d.text), S("DELETE 5"));
    k_sqlite_session.free(d.s);
}

TEST(sqlite_session_queue_and_failures) {
    // A database that cannot be opened fails the session, with the program's words.
    Drive d = drive_open(true, 0);
    drive_answer(&d, "Error: unable to open database \"x\": unable to open database file\n", NULL);
    CHECK_STR(str_from_cstr(d.kinds), S("F"));
    CHECK(strstr(d.text, "cannot open the database: unable to open database") != NULL);
    CHECK_EQ(k_sqlite_session.state(d.s), PG_FAILED);
    k_sqlite_session.run(d.s, 1, &(PgQuery){.sql = S("select 1")});
    drive_events(&d);
    CHECK_STR(str_from_cstr(d.kinds), S("FED"));
    k_sqlite_session.free(d.s);

    // Requests wait their turn; the program's end fails every one, with what it wrote.
    d = drive_open(false, 0);
    k_sqlite_session.run(d.s, 1, &(PgQuery){.sql = S("select 1")});
    k_sqlite_session.run(d.s, 2, &(PgQuery){.sql = S("select 2")});
    drive_answer(&d, NULL, "'sqlite_version()'\n'3.51.0'\n");
    CHECK_STR(str_from_cstr(d.kinds), S("c"));
    CHECK(str_starts_with(k_sqlite_session.out(d.s), S("select 1\n")));
    k_sqlite_session.feed_err(d.s, "Program interrupted.\n", 21);
    k_sqlite_session.eof(d.s, "the sqlite3 program ended");
    drive_events(&d);
    CHECK_STR(str_from_cstr(d.kinds), S("cEDEDL"));
    CHECK_STR(str_from_cstr(d.text), S("the sqlite3 program ended: Program interrupted."));
    CHECK_EQ(k_sqlite_session.state(d.s), PG_CLOSED);
    drive_feed(&d, "1\n");
    CHECK_STR(str_from_cstr(d.kinds), S("cEDEDL"));
    k_sqlite_session.free(d.s);

    // Output that is not the program's ends the session.
    const char *bad[] = {"garbage\n", "@@wye-0-1\n", "changes: x\n"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        d = drive_open(false, 0);
        drive_answer(&d, NULL, "'v'\n'1'\n");
        d.n = 0;
        drive_feed(&d, bad[i]);
        CHECK_STR(str_from_cstr(d.kinds), S("L"));
        k_sqlite_session.free(d.s);
    }
    // A row with another number of values than its header.
    d = drive_open(false, 0);
    drive_answer(&d, NULL, "'v'\n'1'\n");
    k_sqlite_session.run(d.s, 1, &(PgQuery){.sql = S("select 1")});
    d.n = 0;
    drive_feed(&d, "'a','b'\n1\n");
    CHECK_STR(str_from_cstr(d.kinds), S("EDL"));
    k_sqlite_session.free(d.s);
    // A row before the session is ready has a header to go by, but not one with no statement.
    d = drive_open(false, 0);
    drive_answer(&d, NULL, "'v'\n'1'\n");
    d.n = 0;
    drive_feed(&d, "1\n");
    CHECK_STR(str_from_cstr(d.kinds), S("L"));
    k_sqlite_session.free(d.s);
}

TEST(sqlite_session_caps) {
    // Past max_result_bytes rows are counted and let go.
    Drive d = drive_open(false, 2000);
    drive_answer(&d, NULL, "'v'\n'1'\n");
    k_sqlite_session.run(d.s, 1, &(PgQuery){.sql = S("select n from numbers")});
    char out[KB(16)];
    usize n = (usize)snprintf(out, sizeof out, "'n'\n");
    for (int i = 0; i < 200; i++) n += (usize)snprintf(out + n, sizeof out - n, "%d\n", i);
    d.n = 0;
    drive_answer(&d, NULL, out);
    CHECK_STR(str_from_cstr(d.kinds), S("TRKD"));
    CHECK(d.truncated);
    CHECK(d.rows < 200);
    CHECK_EQ(d.counted, 200);
    // A row larger than the cap, and 1 MB more, ends the session.
    k_sqlite_session.run(d.s, 2, &(PgQuery){.sql = S("select big")});
    d.n = 0;
    drive_feed(&d, "'big'\n'");
    static char chunk[KB(64)];
    memset(chunk, 'x', sizeof chunk);
    for (int i = 0; i < 20 && k_sqlite_session.state(d.s) == PG_BUSY; i++)
        k_sqlite_session.feed(d.s, chunk, sizeof chunk);
    drive_events(&d);
    CHECK_STR(str_from_cstr(d.kinds), S("EDL"));
    k_sqlite_session.free(d.s);
    // Many small records keep the buffer small (it is compacted as they are read).
    d = drive_open(false, 0);
    drive_answer(&d, NULL, "'v'\n'1'\n");
    k_sqlite_session.run(d.s, 1, &(PgQuery){.sql = S("select n from numbers")});
    k_sqlite_session.feed(d.s, "'n'\n", 4);
    for (int i = 0; i < 40000; i++) k_sqlite_session.feed(d.s, "12345\n", 6);
    d.n = 0;
    drive_answer(&d, NULL, NULL);
    CHECK_EQ(d.rows, 40000);
    CHECK_STR(str_from_cstr(d.text), S("SELECT 40000"));
    k_sqlite_session.free(d.s);
}

// --- against tests/fake_sqlite3.c ---------------------------------------------------------

typedef struct LiteSeen {
    char kinds[64];
    u32 rows, cols;
    char text[256];
    char cells[8][64];
    bool nulls[8];
    u32 types[8];
} LiteSeen;

static LiteSeen lite_wait(DbConn *c, const char *until) {
    static const char k_letters[] = "cPFLTRSKNED";
    LiteSeen s = {0};
    usize n = 0;
    u64 end = os_now_ns() + 40000000000ull; // a new executable is slow to start the first time
    while (os_now_ns() < end) {
        PgEvent e;
        if (!db_poll(c, &e)) {
            os_sleep_ms(1);
            continue;
        }
        char letter = k_letters[e.kind];
        if (n + 1 < sizeof s.kinds) s.kinds[n++] = letter;
        if (e.text.len) snprintf(s.text, sizeof s.text, "%.*s", STR_ARG(e.text));
        if (e.kind == PG_EV_COLUMNS) {
            s.cols = e.column_count;
            for (u32 i = 0; i < e.column_count && i < 8; i++) s.types[i] = e.columns[i].type_oid;
        }
        if (e.kind == PG_EV_ROWS) {
            // The cells of the second row, the one with most to read.
            if (s.rows < 2 && s.rows + e.page->rows >= 2)
                for (u32 k = 0; k < e.page->cols && k < 8; k++) {
                    Str v = e.page->cells[(usize)(1 - s.rows) * e.page->cols + k];
                    s.nulls[k] = e.page->nulls[(usize)(1 - s.rows) * e.page->cols + k];
                    snprintf(s.cells[k], sizeof s.cells[k], "%.*s", STR_ARG(v));
                }
            s.rows += e.page->rows;
        }
        pg_event_free(&e);
        if (strchr(until, letter)) break;
    }
    s.kinds[n] = 0;
    return s;
}

static DbConn *lite_open(const char *file, bool read_only) {
    DbConnect o = {.driver = SQL_SQLITE, .database = file, .read_only = read_only};
    return db_open(&o, NULL, NULL, NULL);
}

static u64 lite_run(DbConn *c, const char *sql) {
    return db_run(c, &(PgQuery){.sql = str_from_cstr(sql)});
}

TEST(sqlite_e2e_results) {
    db_set_sqlite_program(WYE_FAKE_SQLITE3);
    DbConn *c = lite_open("/tmp/wye-test.db", true);
    LiteSeen s = lite_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("c"));
    CHECK_STR(str_from_cstr(s.text), S("SQLite 3.51.0"));
    CHECK(db_ready(c));
    ArenaMark m = scratch_begin(NULL);
    CHECK_STR(db_parameter(c, "server_version", m.arena), S("3.51.0"));
    scratch_end(m);
    // The program was opened read-only, on the file, without its settings file.
    lite_run(c, "select args");
    s = lite_wait(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("TRKD"));
    CHECK_EQ(s.rows, 6);
    CHECK_STR(str_from_cstr(s.cells[0]), S("-batch"));
    lite_run(c, "select * from things");
    s = lite_wait(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("TRKD"));
    CHECK_EQ(s.rows, 4);
    CHECK_EQ(s.types[0], DB_OID_INT8);
    CHECK_EQ(s.types[2], DB_OID_FLOAT8);
    CHECK_EQ(s.types[3], DB_OID_BYTEA);
    CHECK_STR(str_from_cstr(s.cells[1]), S("two\n@@wye-0-1\n'quoted'"));
    CHECK_STR(str_from_cstr(s.cells[2]), S("Infinity"));
    CHECK(s.nulls[3]);
    lite_run(c, "SELECT n FROM numbers");
    s = lite_wait(c, "D");
    CHECK_EQ(s.rows, 1200);
    CHECK_STR(str_from_cstr(s.text), S("SELECT 1200"));
    // The file is read-only: the program refuses the write.
    lite_run(c, "insert into t values (1)");
    s = lite_wait(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("ED"));
    CHECK_STR(str_from_cstr(s.text), S("attempt to write a readonly database"));
    lite_run(c, "select 1; SELEC 1; select 2");
    s = lite_wait(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("TRKED"));
    db_close(c);
    CHECK(db_wait_all(5000));
}

TEST(sqlite_e2e_writes_and_cancel) {
    db_set_sqlite_program(WYE_FAKE_SQLITE3);
    DbConn *c = lite_open("/tmp/wye-test.db", false);
    LiteSeen s = lite_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("c"));
    db_run(c, &(PgQuery){.sql = S("insert into t values (1); update t set a = 2"), .atomic = true});
    s = lite_wait(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("KKD"));
    CHECK_STR(str_from_cstr(s.text), S("UPDATE 1"));
    db_run(c, &(PgQuery){.sql = S("insert into t values (1); insert duplicate"), .atomic = true});
    s = lite_wait(c, "D");
    CHECK_STR(str_from_cstr(s.kinds), S("KED"));
    CHECK_STR(str_from_cstr(s.text), S("UNIQUE constraint failed: t.a"));
    // Cancelling interrupts the statement, and the program with it.
    lite_run(c, "select sleep");
    os_sleep_ms(100);
    db_cancel(c);
    s = lite_wait(c, "L");
    CHECK_STR(str_from_cstr(s.kinds), S("EDL"));
    CHECK(strstr(s.text, "sqlite3") != NULL);
    CHECK(!db_ready(c));
    db_close(c);
    // A result cut short when the program ends.
    c = lite_open("/tmp/wye-test.db", false);
    lite_run(c, "select 'bye'");
    s = lite_wait(c, "L");
    CHECK_STR(str_from_cstr(s.kinds), S("cEDL"));
    db_close(c);
    // A database the program cannot open, a relative path, a program that is not there.
    c = lite_open("/tmp/unopenable.db", false);
    s = lite_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    CHECK(strstr(s.text, "unable to open database") != NULL);
    db_close(c);
    c = lite_open("relative.db", false);
    s = lite_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    CHECK(strstr(s.text, "absolute") != NULL);
    db_close(c);
    db_set_sqlite_program("/nonexistent/sqlite3");
    c = lite_open("/tmp/wye-test.db", false);
    s = lite_wait(c, "cFL");
    CHECK_STR(str_from_cstr(s.kinds), S("F"));
    CHECK(strstr(s.text, "cannot run") != NULL);
    db_close(c);
    db_set_sqlite_program(NULL);
    CHECK(db_wait_all(5000));
}
