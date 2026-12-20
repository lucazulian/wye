// SQL Server's TDS on arbitrary bytes from the server: the packet parser, PRELOGIN, the token
// reader with and without columns and the value decoders never crash and stay inside their
// input, and the session, fed the bytes in pieces between requests, ends in a state it can
// explain.
#include "base/arena.h"
#include "base/array.h"
#include "db/tds.h"

#include <string.h>

static void packets(const u8 *data, usize size) {
    TdsParser p = {0};
    usize at = 0, step = size ? (usize)data[0] % 23 + 1 : 1;
    while (at < size) {
        usize n = MIN(step, size - at);
        tds_parser_feed(&p, data + at, n);
        at += n;
        TdsPacket packet;
        int r;
        while ((r = tds_parser_next(&p, &packet)) == 1) {
            ASSERT(packet.payload.len <= TDS_MAX_PACKET_SIZE);
            u8 encryption;
            u32 version;
            tds_decode_prelogin(packet.payload, &encryption, &version);
        }
        if (r < 0) break;
    }
    tds_parser_free(&p);
}

// Columns made from the first bytes, so rows are read with every kind of type.
static u32 columns_from(const u8 *data, usize size, TdsColumn *columns, u32 cap) {
    u32 n = 0;
    for (usize i = 0; i + 4 <= size && n < cap; i += 4, n++) {
        columns[n] = (TdsColumn){.type = data[i],
                                 .max_len = data[i + 1] == 0xFF ? 0xFFFF : data[i + 1],
                                 .precision = data[i + 2] % 40,
                                 .scale = data[i + 3] % 40,
                                 .collation = {0x09, 0x04, data[i + 3] & 0x04 ? 0xD0 : 0x00, 0,
                                               data[i + 2] & 1 ? 0x34 : 0}};
    }
    return n;
}

static void tokens(Str data, const TdsColumn *columns, u32 count, Arena *arena) {
    usize at = 0;
    while (at < data.len) {
        ArenaMark mark = arena_mark(arena);
        TdsToken t;
        usize used = 0;
        Str rest = str_sub(data, at, data.len);
        int r = tds_token(rest, columns, count, arena, &t, &used);
        if (r <= 0) {
            arena_reset_to(mark);
            break;
        }
        ASSERT(used > 0 && used <= rest.len);
        if (t.type == TDS_TOKEN_COLMETADATA) ASSERT(t.column_count <= TDS_MAX_COLUMNS);
        if ((t.type == TDS_TOKEN_ROW || t.type == TDS_TOKEN_NBCROW) && t.cells)
            for (u32 i = 0; i < count; i++) ASSERT(t.nulls[i] || t.cells[i].ptr);
        at += used;
        arena_reset_to(mark);
    }
}

static void values(const u8 *data, usize size, Arena *arena) {
    if (size < 4) return;
    TdsColumn c;
    columns_from(data, 4, &c, 1);
    Str raw = {(const char *)data + 4, size - 4};
    Str text;
    ArenaMark mark = arena_mark(arena);
    if (tds_value_text(&c, raw, arena, &text)) ASSERT(text.len == 0 || text.ptr);
    tds_type_oid(&c);
    arena_reset_to(mark);
}

static void session(const u8 *data, usize size) {
    if (!size) return;
    u8 flags = data[0];
    char password[] = "pencil";
    DbSessionOptions o = {.host = "db",
                          .user = "me",
                          .database = "app",
                          .sslmode = (flags & 1) ? DB_SSL_PREFER : DB_SSL_DISABLE,
                          .max_result_bytes = (flags & 4) ? 4096 : 0};
    void *s = k_tds_session.open(&o, (flags & 8) ? password : NULL, (flags & 8) ? 6 : 0);
    k_tds_session.start(s);
    ByteBuf wrapped = {0};
    u64 id = 0;
    usize at = 1;
    while (at < size) {
        usize n = MIN((usize)(data[at] % 64) + 1, size - at);
        Str out = k_tds_session.out(s);
        k_tds_session.sent(s, out.len);
        if (k_tds_session.tls_wanted(s) == DB_TLS_WRAPPED) {
            // Handshake bytes both ways, then a handshake that fails or succeeds.
            k_tds_session.tls_out(s, data + at, n);
            u8 buf[256];
            while (k_tds_session.tls_in(s, buf, sizeof buf)) {
            }
            k_tds_session.tls_done(s, n & 1, "the handshake failed");
        }
        // Raw bytes, or the bytes as the payload of well-formed reply packets, which reach
        // the token reader.
        if (flags & 2) {
            array_clear(&wrapped);
            tds_packets(&wrapped, TDS_REPLY, data + at, n, 512);
            k_tds_session.feed(s, wrapped.items, wrapped.len);
        } else {
            k_tds_session.feed(s, data + at, n);
        }
        at += n;
        PgEvent e;
        while (k_tds_session.next_event(s, &e)) {
            ASSERT(e.kind <= PG_EV_DONE);
            if (e.kind == PG_EV_ROWS) ASSERT(e.page && e.page->rows * e.page->cols <= MB(64));
            pg_event_free(&e);
        }
        PgState st = k_tds_session.state(s);
        if (st == PG_FAILED || st == PG_CLOSED) break;
        if (st == PG_IDLE || n % 5 == 0) {
            PgQuery q = {.sql = S("SELECT 1\nGO\nSELECT 2"), .atomic = n % 3 == 0};
            k_tds_session.run(s, ++id, &q);
        }
        if (n % 11 == 0) k_tds_session.cancel(s);
    }
    k_tds_session.eof(s, "the end of the input");
    PgEvent e;
    while (k_tds_session.next_event(s, &e)) pg_event_free(&e);
    PgState st = k_tds_session.state(s);
    ASSERT(st == PG_FAILED || st == PG_CLOSED);
    k_tds_session.free(s);
    array_free(&wrapped);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    packets(data, size);
    Arena *arena = arena_new(KB(64));
    Str whole = {(const char *)data, size};
    tokens(whole, NULL, 0, arena);
    TdsColumn columns[8];
    usize head = size ? MIN((usize)(data[0] % 9) * 4, size) : 0;
    u32 count = columns_from(data, head, columns, ARRAY_LEN(columns));
    tokens(str_sub(whole, head, size), columns, count, arena);
    values(data, size, arena);
    arena_free(arena);
    session(data, size);
    return 0;
}
