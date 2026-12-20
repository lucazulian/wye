// The MySQL protocol on arbitrary bytes from the server: frames join or are refused, every
// decoder stays inside its packet, and the session, fed the bytes in pieces between requests,
// ends in a state it can explain without asserting.
#include "base/arena.h"
#include "base/array.h"
#include "db/mysql.h"

#include <string.h>

static bool inside(Str part, Str whole) {
    return !part.len || (part.ptr >= whole.ptr && part.ptr + part.len <= whole.ptr + whole.len);
}

static void decode_all(Str p) {
    MyHandshake h;
    if (my_decode_handshake(p, &h)) ASSERT(inside(h.version, p) && inside(h.plugin, p));
    MyOk ok;
    if (my_decode_ok(p, &ok)) ASSERT(inside(ok.info, p));
    MyErr err;
    if (my_decode_err(p, &err)) ASSERT(inside(err.message, p) && strlen(err.state) == 5);
    u16 w, st;
    my_decode_eof(p, &w, &st);
    my_is_eof(p, true);
    my_is_eof(p, false);
    MyColumn col;
    if (my_decode_column(p, &col))
        ASSERT(inside(col.name, p) && inside(col.schema, p) && inside(col.table, p));
    Str cells[8];
    bool nulls[8];
    for (u32 n = 0; n < 8; n++)
        if (my_decode_row(p, n, cells, nulls))
            for (u32 i = 0; i < n; i++) ASSERT(nulls[i] || inside(cells[i], p));
    Str plugin, data;
    if (my_decode_auth_switch(p, &plugin, &data)) ASSERT(inside(plugin, p) && inside(data, p));
    usize at = 0;
    u64 v;
    bool null;
    while (at < p.len && my_lenenc(p, &at, &v, &null)) ASSERT(at <= p.len);
}

static void frames(const u8 *data, usize size) {
    ByteBuf payload = {0};
    usize at = 0;
    u8 seq = size ? data[0] : 0;
    while (at < size) {
        usize used = 0;
        int r = my_frames_read((Str){(const char *)data + at, size - at}, &seq, &payload, &used);
        if (r <= 0) break;
        ASSERT(used >= 4 && used <= size - at);
        decode_all((Str){(const char *)payload.items, payload.len});
        at += used;
    }
    array_free(&payload);
}

// A greeting and an OK: what puts a session in the state where results are read.
static void connect_prefix(void *s) {
    static const u8 greeting[] = {10,   '8', '.', '0', 0,   1,   0,    0,    0,   'a', 'b', 'c',
                                  'd',  'e', 'f', 'g', 'h', 0,   0x00, 0xa2, 45,  2,   0,   0x2b,
                                  0x01, 21,  0,   0,   0,   0,   0,    0,    0,   0,   0,   0,
                                  'i',  'j', 'k', 'l', 'm', 'n', 'o',  'p',  'q', 'r', 's', 't',
                                  0,    'm', 'y', 's', 'q', 'l', '_',  'n',  'a', 't', 'i', 'v',
                                  'e',  '_', 'p', 'a', 's', 's', 'w',  'o',  'r', 'd', 0};
    static const u8 ok[] = {0, 0, 0, 2, 0, 0, 0};
    ByteBuf b = {0};
    u8 seq = 0;
    my_frames_write(&b, &seq, (Str){(const char *)greeting, sizeof greeting});
    seq = 2;
    my_frames_write(&b, &seq, (Str){(const char *)ok, sizeof ok});
    k_mysql_session.feed(s, b.items, b.len);
    array_free(&b);
    Str out = k_mysql_session.out(s);
    k_mysql_session.sent(s, out.len);
    ASSERT(k_mysql_session.state(s) == PG_IDLE);
}

// A session fed the bytes as a server's, with requests between the pieces: from the start,
// and once connected (mode 2), where the bytes are answers to the requests.
static void session(const u8 *data, usize size) {
    for (int mode = 0; mode < 3; mode++) {
        DbSessionOptions o = {.user = "me",
                              .database = mode ? "app" : "",
                              .sslmode = mode == 1 ? DB_SSL_PREFER : DB_SSL_DISABLE,
                              .read_only = mode == 1,
                              .max_result_bytes = KB(64)};
        char password[] = "pw";
        void *s = k_mysql_session.open(&o, mode ? password : NULL, mode ? 2 : 0);
        k_mysql_session.start(s);
        if (mode == 2) {
            connect_prefix(s);
            k_mysql_session.run(s, 1000, &(PgQuery){.sql = S("SELECT 1; CALL p()")});
        }
        usize at = 0, step = size ? (usize)data[0] % 23 + 1 : 1;
        u64 id = 0;
        while (at < size) {
            usize n = MIN(step, size - at);
            k_mysql_session.feed(s, data + at, n);
            at += n;
            Str out = k_mysql_session.out(s);
            k_mysql_session.sent(s, out.len);
            if (k_mysql_session.tls_wanted(s) == DB_TLS_DIRECT)
                k_mysql_session.tls_done(s, (data[at % size] & 1) != 0, "no");
            if ((at & 3) == 0) {
                PgQuery q = {.sql = S("SELECT 1; SELECT $1"),
                             .params = (Str[]){S("x'y")},
                             .param_count = 1,
                             .atomic = (at & 4) != 0};
                k_mysql_session.run(s, ++id, &q);
            }
            PgEvent e;
            while (k_mysql_session.next_event(s, &e)) pg_event_free(&e);
        }
        k_mysql_session.parameter(s, "connection_id");
        k_mysql_session.terminate(s);
        k_mysql_session.eof(s, "end");
        PgState st = k_mysql_session.state(s);
        ASSERT(st == PG_FAILED || st == PG_CLOSED);
        PgEvent e;
        while (k_mysql_session.next_event(s, &e)) pg_event_free(&e);
        k_mysql_session.free(s);
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    decode_all((Str){(const char *)data, size});
    frames(data, size);
    session(data, size);
    return 0;
}
