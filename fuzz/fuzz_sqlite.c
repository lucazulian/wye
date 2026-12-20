// What the sqlite3 program writes, as arbitrary bytes: the reader of quote mode's values never
// crashes, and the session, fed stdout and stderr in pieces between requests, ends in a state
// it can explain. A marker carries a nonce the input cannot know, so byte 0x01 stands for the
// next marker the session waits for; 0x02 switches between stdout and stderr; 0x03 sends a
// request.
#include "base/arena.h"
#include "db/sqlite.h"

#include <stdio.h>
#include <string.h>

static void drain(void *s) {
    PgEvent e;
    while (k_sqlite_session.next_event(s, &e)) {
        ASSERT(e.kind <= PG_EV_DONE);
        if (e.page) ASSERT(e.page->rows && e.page->cells);
        pg_event_free(&e);
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, size_t size);
int LLVMFuzzerTestOneInput(const u8 *data, size_t size) {
    Arena *arena = arena_new(KB(64));
    Str cells[16];
    bool nulls[16];
    SqliteKind kinds[16];
    u32 n;
    if (sqlite_parse_row((Str){(const char *)data, size}, arena, cells, nulls, kinds, 16, &n)) {
        ASSERT(n >= 1 && n <= 16);
        for (u32 i = 0; i < n; i++) ASSERT(nulls[i] == (kinds[i] == SQLITE_NULL));
    }
    sqlite_real_text(arena, (Str){(const char *)data, MIN(size, 80)});
    arena_free(arena);

    char pw[] = "x";
    void *s = k_sqlite_session.open(&(DbSessionOptions){.max_result_bytes = KB(4)}, pw, 1);
    k_sqlite_session.start(s);
    char nonce[17] = "";
    Str o = k_sqlite_session.out(s);
    const char *m = memmem(o.ptr, o.len, "@@wye-", 6);
    if (m) snprintf(nonce, sizeof nonce, "%.16s", m + 6);
    static const char *const k_queries[] = {"select 1", "insert into t values (1); select 2",
                                            "select 'a'; -- c\n.tables", "update t set a = 1"};
    u32 seq = 0, query = 0;
    bool to_err = false;
    usize at = 0;
    while (at < size) {
        u8 b = data[at];
        if (b == 1) {
            char marker[64];
            int len = snprintf(marker, sizeof marker, "@@wye-%s-%u\n", nonce, ++seq);
            k_sqlite_session.feed(s, marker, (usize)len);
            at++;
        } else if (b == 2) {
            to_err = !to_err;
            at++;
        } else if (b == 3) {
            PgQuery q = {.sql = str_from_cstr(k_queries[query % 4]), .atomic = query % 3 == 0};
            k_sqlite_session.run(s, ++query, &q);
            at++;
        } else {
            usize end = at + 1;
            while (end < size && (data[end] == 0 || data[end] > 3) && end - at < 64) end++;
            if (to_err)
                k_sqlite_session.feed_err(s, data + at, end - at);
            else
                k_sqlite_session.feed(s, data + at, end - at);
            at = end;
        }
        drain(s);
        k_sqlite_session.sent(s, k_sqlite_session.out(s).len);
    }
    k_sqlite_session.eof(s, "the end of the input");
    drain(s);
    PgState st = k_sqlite_session.state(s);
    ASSERT(st == PG_FAILED || st == PG_CLOSED);
    k_sqlite_session.free(s);
    return 0;
}
