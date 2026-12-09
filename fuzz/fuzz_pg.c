// The PostgreSQL protocol on arbitrary bytes from the server: the parser and every decoder
// never crash and stay inside the message, SCRAM refuses what is not SCRAM, and the session
// state machine, fed the bytes in pieces between requests, ends in a state it can explain.
#include "base/arena.h"
#include "base/array.h"
#include "db/pg.h"
#include "db/pg_proto.h"

#include <string.h>

static bool inside(Str part, Str whole) {
    return !part.len || (part.ptr >= whole.ptr && part.ptr + part.len <= whole.ptr + whole.len);
}

static void decode_all(PgMsg m, Arena *arena) {
    PgAuth auth;
    if (pg_decode_auth(m.body, &auth)) ASSERT(inside(auth.data, m.body));
    Str name, value, secret;
    if (pg_decode_parameter(m.body, &name, &value))
        ASSERT(inside(name, m.body) && inside(value, m.body));
    u32 pid;
    if (pg_decode_backend_key(m.body, &pid, &secret)) ASSERT(secret.len <= 256);
    char status;
    pg_decode_ready(m.body, &status);
    PgColumn *columns = NULL;
    u32 count = 0;
    if (pg_decode_row_description(m.body, arena, &columns, &count)) {
        ASSERT(count <= PG_MAX_COLUMNS);
        u32 n = count ? count : 1;
        Str *cells = arena_alloc_n(arena, Str, n);
        bool *nulls = arena_alloc_n(arena, bool, n);
        if (pg_decode_data_row(m.body, count, cells, nulls))
            for (u32 i = 0; i < count; i++) ASSERT(nulls[i] || inside(cells[i], m.body));
    }
    Str cells[8];
    bool nulls[8];
    for (u32 n = 0; n < 8; n++)
        if (pg_decode_data_row(m.body, n, cells, nulls))
            for (u32 i = 0; i < n; i++) ASSERT(nulls[i] || inside(cells[i], m.body));
    Str tag;
    u64 rows;
    if (pg_decode_command_complete(m.body, &tag)) pg_tag_rows(tag, &rows);
    PgNotice notice;
    if (pg_decode_notice(m.body, &notice))
        ASSERT(inside(notice.message, m.body) && inside(notice.code, m.body));
    u32 minor, unrecognised;
    pg_decode_negotiate(m.body, &minor, &unrecognised);
}

static void parse(const u8 *data, usize size) {
    PgParser p;
    pg_parser_init(&p);
    Arena *arena = arena_new(KB(64));
    // Pieces whose sizes come from the bytes themselves.
    usize at = 0, step = size ? (usize)data[0] % 17 + 1 : 1;
    while (at < size) {
        usize n = MIN(step, size - at);
        pg_parser_feed(&p, data + at, n);
        at += n;
        PgMsg m;
        int r;
        while ((r = pg_parser_next(&p, &m)) == 1) {
            ASSERT(m.body.len <= PG_MAX_MESSAGE);
            ArenaMark mark = arena_mark(arena);
            decode_all(m, arena);
            arena_reset_to(mark);
        }
        if (r < 0) break;
    }
    pg_parser_free(&p);
    arena_free(arena);
}

static void scram(const u8 *data, usize size) {
    Arena *arena = arena_new(KB(16));
    PgScram s = {0};
    pg_scram_first(&s, arena, S("me"), "rOprNGfwEbeRWgbNEkqO");
    Str server_first = {(const char *)data, size}, final;
    char error[160];
    if (pg_scram_final(&s, arena, server_first, S("pencil"), &final, error, sizeof error))
        pg_scram_verify(&s, server_first, error, sizeof error);
    pg_scram_wipe(&s);
    arena_free(arena);
}

static void session(const u8 *data, usize size) {
    if (!size) return;
    u8 flags = data[0];
    char password[] = "pencil";
    PgOptions o = {.user = "me",
                   .database = "app",
                   .encrypted = flags & 1,
                   .read_only = flags & 2,
                   .max_result_bytes = (flags & 4) ? 4096 : 0};
    PgConn *c = pg_conn_new(&o, (flags & 8) ? password : NULL, (flags & 8) ? 6 : 0);
    pg_conn_start(c);
    u64 id = 0, now = 1;
    usize at = 1;
    while (at < size) {
        usize n = MIN((usize)(data[at] % 64) + 1, size - at);
        pg_conn_feed(c, data + at, n);
        at += n;
        Str out = pg_conn_out(c);
        pg_conn_sent(c, out.len);
        PgEvent e;
        while (pg_conn_next_event(c, &e)) {
            ASSERT(e.kind <= PG_EV_DONE);
            if (e.kind == PG_EV_ROWS) ASSERT(e.page && e.page->rows * e.page->cols <= MB(64));
            if (e.kind == PG_EV_SUSPENDED) {
                if (n & 1)
                    pg_conn_fetch(c, e.request);
                else
                    pg_conn_finish(c, e.request);
            }
            pg_event_free(&e);
        }
        PgState st = pg_conn_state(c);
        if (st == PG_FAILED || st == PG_CLOSED) break;
        if (st == PG_IDLE || (n % 5) == 0) {
            PgQuery q = {.sql = S("SELECT 1; SELECT 2"),
                         .page_rows = (u32)(n % 3) * 7,
                         .simple = n % 7 == 0};
            pg_conn_run(c, ++id, &q);
        }
        now += (u64)n * 7000000000ull;
        pg_conn_tick(c, now);
    }
    pg_conn_eof(c, "the end of the input");
    PgEvent e;
    while (pg_conn_next_event(c, &e)) pg_event_free(&e);
    PgState st = pg_conn_state(c);
    ASSERT(st == PG_FAILED || st == PG_CLOSED);
    pg_conn_free(c);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    parse(data, size);
    scram(data, size);
    session(data, size);
    return 0;
}
