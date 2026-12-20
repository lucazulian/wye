// A SQL Server with scripted answers, for the tests and `make smoke-db`.
//
//   fake_mssql [--password PW] [--tls DIR] [--encrypt off|on|req|notsup] [--port N]
//
// Listens on 127.0.0.1 (a free port unless --port), prints the port on stdout, and serves any
// number of connections at once, single-threaded. It speaks the parts of TDS 7.4 Wye uses:
// PRELOGIN, whose ENCRYPTION answer --encrypt chooses (default "on" with --tls, else
// "notsup"), with the TLS handshake inside PRELOGIN packets (DIR/server.pem and server.key);
// LOGIN7, whose scrambled password must be PW (default "secret"; error 18456 otherwise);
// SQLBatch and attention. What a batch gets depends on its text:
//
//   SELECT n FROM numbers      1200 rows of an int
//   ... all_types ...          one row of every type Wye decodes, then a row of NULLs (NBCROW)
//   ... multi ...              two results, then RETURNSTATUS and DONEPROC, as a procedure
//   SELEC ...                  error 102, Incorrect syntax
//   ... missing_table ...      error 208, Invalid object name
//   ... duplicate ...          error 2627, a unique key
//   PRINT '...'                an INFO message with the text
//   WAITFOR DELAY ...          nothing, until an attention comes
//   SELECT 'bye'               the connection is closed half way through the result
//   the catalog queries        a database "app" with the schema "dbo", a table "users"
//                              (3 columns, a primary key, an index), a view and a procedure
//   SELECT * FROM [dbo].[users] ...   1000 users, with OFFSET ... FETCH, the keyset
//                              "[id] > N'k'" and a WHERE "id > N" honoured; count(*) too
//   BEGIN TRANSACTION, COMMIT, ROLLBACK   with their ENVCHANGE tokens
//   UPDATE / DELETE ... WHERE  1 row; INSERT: a row per "(" group of VALUES
//   anything else              one row "1"
#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"
#include "db/tds.h"
#include "platform/socket.h"
#include "platform/tls.h"
#include "tds_server.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_CONNS 64

typedef struct Conn {
    int fd;
    Tls *tls;
    bool handshaking; // the TLS handshake, in PRELOGIN packets
    bool sleeping;    // a WAITFOR waits for an attention
    bool closing;
    TdsParser in;
    ByteBuf message; // a client message being gathered
    ByteBuf out;
    u64 transaction;
} Conn;

static Conn *g_conns[MAX_CONNS];
static const char *g_password = "secret";
static char g_tls_dir[1024];
static const char *g_encrypt;
static u64 g_next_transaction = 0x100;

static bool has(const char *s, const char *part) {
    return strstr(s, part) != NULL;
}

static void reply(Conn *c, const ByteBuf *tokens) {
    tds_packets(&c->out, TDS_REPLY, tokens->items, tokens->len, 4096);
}

static void error_reply(Conn *c, u32 number, u8 severity, const char *message) {
    ByteBuf t = {0};
    tw_message(&t, TDS_TOKEN_ERROR, number, 1, severity, message, "", 1);
    tw_done(&t, TDS_TOKEN_DONE, TDS_DONE_ERROR, 0);
    reply(c, &t);
    array_free(&t);
}

// A result of text columns.
static void text_result(ByteBuf *t, const char *const *names, u32 ncols, const char *const *cells,
                        u32 rows) {
    TwColumn cols[16];
    for (u32 i = 0; i < ncols; i++) cols[i] = (TwColumn){0xE7, 8000, 0, 0, names[i]};
    tw_metadata(t, cols, ncols);
    for (u32 r = 0; r < rows; r++) {
        array_push(t, TDS_TOKEN_ROW);
        for (u32 i = 0; i < ncols; i++) tw_nvarchar(t, cells[r * ncols + i]);
    }
    tw_done(t, TDS_TOKEN_DONE, TDS_DONE_COUNT, rows);
}

static void catalog(Conn *c, const char *sql) {
    ByteBuf t = {0};
    if (has(sql, "FROM sys.databases")) {
        const char *n[] = {"name", "current"}, *v[] = {"app", "t", "master", "f"};
        text_result(&t, n, 2, v, 2);
    } else if (has(sql, "FROM sys.schemas")) {
        const char *n[] = {"schema_id", "name"}, *v[] = {"1", "dbo"};
        text_result(&t, n, 2, v, 1);
    } else if (has(sql, "('U', 'V', 'SO')")) {
        const char *n[] = {"object_id", "name", "kind", "rows", "comment"};
        const char *v[] = {"581577110", "users",        "r", "1000", "the people",
                           "613577224", "active_users", "v", NULL,   NULL};
        text_result(&t, n, 5, v, 2);
    } else if (has(sql, "sys.parameters")) {
        const char *n[] = {"object_id", "name", "args", "kind"};
        const char *v[] = {"645577338", "refresh_users", "@days int", "p"};
        text_result(&t, n, 4, v, 1);
    } else if (has(sql, "FROM sys.columns c LEFT JOIN")) {
        const char *n[] = {"column_id", "name", "type", "not_null", "default", "comment"};
        const char *v[] = {"1",
                           "id",
                           "int",
                           "t",
                           NULL,
                           NULL,
                           "2",
                           "email",
                           "nvarchar(200)",
                           "f",
                           NULL,
                           "where to write",
                           "3",
                           "created_at",
                           "datetime2(7)",
                           "t",
                           "(sysdatetime())",
                           NULL};
        text_result(&t, n, 6, v, 3);
    } else if (has(sql, "sys.key_constraints")) {
        const char *n[] = {"name", "type", "definition", "keys", "referenced"};
        const char *v[] = {"PK_users", "p", "PRIMARY KEY ([id])", "{1}", NULL};
        text_result(&t, n, 5, v, 1);
    } else if (has(sql, "FROM sys.indexes i")) {
        const char *n[] = {"name", "definition", "unique", "primary"};
        const char *v[] = {"IX_users_email",
                           "CREATE NONCLUSTERED INDEX [IX_users_email] ON [dbo].[users] ([email])",
                           "f",
                           "f",
                           "PK_users",
                           "CREATE UNIQUE CLUSTERED INDEX [PK_users] ON [dbo].[users] ([id])",
                           "t",
                           "t"};
        text_result(&t, n, 4, v, 2);
    } else if (has(sql, "SELECT TOP 200000 s.name")) {
        const char *n[] = {"schema", "table", "column", "type"};
        const char *v[] = {"dbo",   "users",    "id",  "int",   "dbo",        "users",
                           "email", "nvarchar", "dbo", "users", "created_at", "datetime2"};
        text_result(&t, n, 4, v, 3);
    } else { // OBJECT_DEFINITION
        const char *n[] = {""};
        const char *v[] = {"CREATE VIEW dbo.active_users AS SELECT id, email FROM dbo.users"};
        text_result(&t, n, 1, v, 1);
    }
    reply(c, &t);
    array_free(&t);
}

// A number after `key` in the text, or `otherwise`.
static long number_after(const char *sql, const char *key, long otherwise) {
    const char *p = strstr(sql, key);
    if (!p) return otherwise;
    p += strlen(key);
    while (*p == ' ' || *p == '\n' || *p == '(' || *p == 'N' || *p == '\'') p++;
    return strtol(p, NULL, 10);
}

static void users(Conn *c, const char *sql) {
    long offset = number_after(sql, "OFFSET", 0);
    long fetch = number_after(sql, "FETCH NEXT", 1000);
    long after = number_after(sql, "[id] >", 0);
    long above = number_after(sql, "id >", 0);
    if (above > after) after = above;
    ByteBuf t = {0};
    if (has(sql, "count(*)")) {
        TwColumn col = {0x26, 4, 0, 0, ""};
        tw_metadata(&t, &col, 1);
        array_push(&t, TDS_TOKEN_ROW);
        tw_intn(&t, 1000 - after, 4);
        tw_done(&t, TDS_TOKEN_DONE, TDS_DONE_COUNT, 1);
        reply(c, &t);
        array_free(&t);
        return;
    }
    TwColumn cols[] = {
        {0x26, 4, 0, 0, "id"}, {0xE7, 400, 0, 0, "email"}, {0x2A, 0, 0, 7, "created_at"}};
    tw_metadata(&t, cols, 3);
    long sent = 0;
    for (long i = after + 1 + offset; i <= 1000 && sent < fetch; i++, sent++) {
        array_push(&t, TDS_TOKEN_ROW);
        tw_intn(&t, i, 4);
        char email[64];
        snprintf(email, sizeof email, "user%ld@example.com", i);
        tw_nvarchar(&t, i % 7 == 0 ? NULL : email);
        tw_datetime2(&t, 739191, 333430000000ull, 7); // 2024-11-02 09:15:43
    }
    tw_done(&t, TDS_TOKEN_DONE, TDS_DONE_COUNT, (u64)sent);
    reply(c, &t);
    array_free(&t);
}

static void all_types(Conn *c) {
    ByteBuf t = {0};
    TwColumn cols[] = {
        {0x26, 1, 0, 0, "tiny"},          {0x26, 2, 0, 0, "small"},
        {0x26, 4, 0, 0, "int"},           {0x26, 8, 0, 0, "big"},
        {0x68, 1, 0, 0, "bit"},           {0x6A, 9, 10, 2, "dec"},
        {0x6E, 8, 0, 0, "money"},         {0x6E, 4, 0, 0, "smallmoney"},
        {0x6D, 8, 0, 0, "float"},         {0x6D, 4, 0, 0, "real"},
        {0xEF, 10, 0, 0, "nchar"},        {0xA7, 50, 0, 0, "varchar"},
        {0xE7, 0xFFFF, 0, 0, "nvarmax"},  {0x28, 3, 0, 0, "date"},
        {0x29, 0, 0, 3, "time"},          {0x6F, 8, 0, 0, "datetime"},
        {0x6F, 4, 0, 0, "smalldatetime"}, {0x2A, 0, 0, 7, "datetime2"},
        {0x2B, 0, 0, 0, "dto"},           {0x24, 16, 0, 0, "guid"},
        {0xA5, 100, 0, 0, "varbinary"},   {0xF1, 0xFFFF, 0, 0, "xml"},
    };
    u32 n = ARRAY_LEN(cols);
    tw_metadata(&t, cols, n);
    array_push(&t, TDS_TOKEN_ROW);
    tw_intn(&t, 255, 1);
    tw_intn(&t, -2, 2);
    tw_intn(&t, -2147483647 - 1, 4);
    tw_intn(&t, 9007199254740993ll, 8);
    tw_intn(&t, 1, 1);
    tw_decimal(&t, true, 12345, 0, 8); // -123.45
    tw_money8(&t, -12345678);          // -1234.5678
    tw_money4(&t, 10000);              // 1.0000
    tw_float8(&t, 0.1);
    tw_float4(&t, 1.5f);
    tw_nvarchar(&t, "ab        ");
    const char latin[] = "caf\xe9 \x80"; // café €, in code page 1252
    tw_short_bytes(&t, latin, (u16)strlen(latin));
    ByteBuf u = {0};
    tds_utf8_to_utf16(&u, S("long text: \xe2\x9c\x93"));
    tw_plp(&t, u.items, u.len, 7);
    array_free(&u);
    tw_date(&t, 739191);                                        // 2024-11-02
    tw_time(&t, 33343123, 3);                                   // 09:15:43.123
    tw_datetime(&t, 45596, 300 * 3600 * 9 + 1);                 // 2024-11-02 09:00:00.003
    tw_smalldatetime(&t, 45596, 9 * 60 + 15);                   // 2024-11-02 09:15:00
    tw_datetime2(&t, 739191, 333431234567ull, 7);               // 09:15:43.1234567
    tw_datetimeoffset(&t, 739191, 23 * 3600 + 30 * 60, 0, 120); // 23:30 UTC at +02:00
    u8 guid[16] = {0x78, 0x56, 0x34, 0x12, 0x34, 0x12, 0x78, 0x56,
                   0x9A, 0xBC, 0xDE, 0xF0, 0x12, 0x34, 0x56, 0x78};
    tw_bytes_n(&t, guid, 16);
    u8 bin[3] = {0xDE, 0xAD, 0x01};
    tw_short_bytes(&t, bin, 3);
    ByteBuf x = {0};
    tds_utf8_to_utf16(&x, S("<a/>"));
    tw_plp(&t, x.items, x.len, 4096);
    array_free(&x);
    // Every column NULL: a bitmap and no values.
    array_push(&t, TDS_TOKEN_NBCROW);
    for (u32 i = 0; i < (n + 7) / 8; i++) array_push(&t, 0xFF);
    tw_done(&t, TDS_TOKEN_DONE, TDS_DONE_COUNT, 2);
    reply(c, &t);
    array_free(&t);
}

static void transaction(Conn *c, const char *sql) {
    ByteBuf t = {0};
    u8 d[8];
    if (has(sql, "BEGIN")) {
        c->transaction = g_next_transaction++;
        for (int i = 0; i < 8; i++) d[i] = (u8)(c->transaction >> (8 * i));
        tw_env_bytes(&t, TDS_ENV_BEGIN_TRAN, d, 8, NULL, 0);
    } else if (c->transaction) {
        for (int i = 0; i < 8; i++) d[i] = (u8)(c->transaction >> (8 * i));
        tw_env_bytes(&t, has(sql, "COMMIT") ? TDS_ENV_COMMIT_TRAN : TDS_ENV_ROLLBACK_TRAN, NULL, 0,
                     d, 8);
        c->transaction = 0;
    } else {
        error_reply(c, 3902, 16,
                    "The COMMIT TRANSACTION request has no corresponding BEGIN TRANSACTION.");
        array_free(&t);
        return;
    }
    tw_done(&t, TDS_TOKEN_DONE, 0, 0);
    reply(c, &t);
    array_free(&t);
}

static void batch(Conn *c, const char *sql) {
    while (*sql == ' ' || *sql == '\n') sql++;
    ByteBuf t = {0};
    if (has(sql, "WAITFOR DELAY")) {
        c->sleeping = true;
    } else if (!strncmp(sql, "SELEC ", 6)) {
        error_reply(c, 102, 15, "Incorrect syntax near 'SELEC'.");
    } else if (has(sql, "missing_table")) {
        error_reply(c, 208, 16, "Invalid object name 'missing_table'.");
    } else if (has(sql, "duplicate")) {
        error_reply(c, 2627, 14, "Violation of PRIMARY KEY constraint 'PK_users'.");
    } else if (!strncmp(sql, "PRINT", 5)) {
        tw_message(&t, TDS_TOKEN_INFO, 0, 1, 0, "a message from the server", "", 1);
        tw_done(&t, TDS_TOKEN_DONE, 0, 0);
        reply(c, &t);
    } else if (has(sql, "SELECT 'bye'")) {
        TwColumn col = {0xE7, 20, 0, 0, "bye"};
        tw_metadata(&t, &col, 1);
        reply(c, &t);
        c->out.items[1] = 0; // not the end of the message: the connection ends first
        c->closing = true;
    } else if (has(sql, "SELECT n FROM numbers")) {
        TwColumn col = {0x26, 4, 0, 0, "n"};
        tw_metadata(&t, &col, 1);
        for (int i = 1; i <= 1200; i++) {
            array_push(&t, TDS_TOKEN_ROW);
            tw_intn(&t, i, 4);
        }
        tw_done(&t, TDS_TOKEN_DONE, TDS_DONE_COUNT, 1200);
        reply(c, &t);
    } else if (has(sql, "all_types")) {
        all_types(c);
    } else if (has(sql, "multi")) {
        TwColumn a = {0x26, 4, 0, 0, "a"}, b = {0xE7, 20, 0, 0, "b"};
        tw_metadata(&t, &a, 1);
        array_push(&t, TDS_TOKEN_ROW);
        tw_intn(&t, 1, 4);
        tw_done(&t, TDS_TOKEN_DONEINPROC, TDS_DONE_MORE | TDS_DONE_COUNT, 1);
        tw_metadata(&t, &b, 1);
        array_push(&t, TDS_TOKEN_ROW);
        tw_nvarchar(&t, "x");
        array_push(&t, TDS_TOKEN_ROW);
        tw_nvarchar(&t, "y");
        tw_done(&t, TDS_TOKEN_DONEINPROC, TDS_DONE_MORE | TDS_DONE_COUNT, 2);
        array_push(&t, TDS_TOKEN_RETURNSTATUS);
        tw_le(&t, 0, 4);
        tw_done(&t, TDS_TOKEN_DONEPROC, 0, 0);
        reply(c, &t);
    } else if (!strncmp(sql, "BEGIN TRAN", 10) || !strncmp(sql, "COMMIT", 6) ||
               !strncmp(sql, "ROLLBACK", 8)) {
        transaction(c, sql);
    } else if (has(sql, "sys.") || has(sql, "OBJECT_DEFINITION")) {
        catalog(c, sql);
    } else if (has(sql, "FROM [dbo].[users]") && strncmp(sql, "DELETE", 6) &&
               strncmp(sql, "UPDATE", 6)) {
        users(c, sql);
    } else if (!strncmp(sql, "UPDATE", 6) || !strncmp(sql, "DELETE", 6) ||
               !strncmp(sql, "INSERT", 6)) {
        u64 rows = 1;
        if (!strncmp(sql, "INSERT", 6))
            for (const char *p = strstr(sql, "),"); p; p = strstr(p + 2, "),")) rows++;
        tw_done(&t, TDS_TOKEN_DONE, TDS_DONE_COUNT, rows);
        reply(c, &t);
    } else if (!strncmp(sql, "CREATE", 6) || !strncmp(sql, "SET", 3)) {
        tw_done(&t, TDS_TOKEN_DONE, 0, 0);
        reply(c, &t);
    } else {
        TwColumn col = {0x26, 4, 0, 0, ""};
        tw_metadata(&t, &col, 1);
        array_push(&t, TDS_TOKEN_ROW);
        tw_intn(&t, 1, 4);
        tw_done(&t, TDS_TOKEN_DONE, TDS_DONE_COUNT, 1);
        reply(c, &t);
    }
    array_free(&t);
}

// A field of LOGIN7: offset and length (in characters) at `slot`.
static Str login_field(Str p, usize slot, Arena *a, bool password) {
    if (slot + 4 > p.len) return S("");
    const u8 *b = (const u8 *)p.ptr;
    usize off = b[slot] | (usize)b[slot + 1] << 8, n = 2 * (b[slot + 2] | (usize)b[slot + 3] << 8);
    if (off > p.len || n > p.len - off) return S("");
    u8 *copy = arena_push(a, n + 1, 1);
    memcpy(copy, b + off, n);
    if (password) tds_unscramble(copy, n);
    return tds_utf16_to_utf8(a, (Str){(const char *)copy, n});
}

static void login(Conn *c, Str p) {
    Arena *a = arena_new(0);
    Str password = login_field(p, 36 + 8, a, true);
    Str database = login_field(p, 36 + 32, a, false);
    u32 version = p.len >= 8 ? (u32)((const u8 *)p.ptr)[4] | (u32)((const u8 *)p.ptr)[7] << 24 : 0;
    ByteBuf t = {0};
    if (!str_eq(password, str_from_cstr(g_password)) || version != 0x74000004u) {
        tw_message(&t, TDS_TOKEN_ERROR, 18456, 1, 14, "Login failed for user 'me'.", "", 1);
        tw_done(&t, TDS_TOKEN_DONE, TDS_DONE_ERROR, 0);
        reply(c, &t);
        c->closing = true;
    } else {
        char db[128];
        snprintf(db, sizeof db, "%.*s", (int)MIN(database.len, 127), database.ptr);
        tw_env_text(&t, TDS_ENV_DATABASE, db[0] ? db : "master", "master");
        tw_env_bytes(&t, TDS_ENV_COLLATION, k_tw_collation, 5, NULL, 0);
        tw_message(&t, TDS_TOKEN_INFO, 5701, 2, 0, "Changed database context.", "", 1);
        tw_loginack(&t);
        tw_env_text(&t, TDS_ENV_PACKET_SIZE, "4096", "4096");
        tw_done(&t, TDS_TOKEN_DONE, 0, 0);
        reply(c, &t);
    }
    array_free(&t);
    arena_free(a);
}

static u8 server_encryption(u8 client) {
    const char *mode = g_encrypt ? g_encrypt : g_tls_dir[0] ? "on" : "notsup";
    if (!strcmp(mode, "req")) return TDS_ENCRYPT_REQ;
    if (!strcmp(mode, "off"))
        return client == TDS_ENCRYPT_NOT_SUP ? TDS_ENCRYPT_NOT_SUP : TDS_ENCRYPT_OFF;
    if (!strcmp(mode, "on") && client != TDS_ENCRYPT_NOT_SUP) return TDS_ENCRYPT_ON;
    return TDS_ENCRYPT_NOT_SUP;
}

static bool handle(Conn *c, u8 type, Str payload) {
    switch (type) {
    case TDS_PRELOGIN: {
        u8 client;
        u32 version;
        if (!tds_decode_prelogin(payload, &client, &version)) return false;
        u8 enc = server_encryption(client);
        ByteBuf p = {0};
        tds_prelogin(&p, enc);
        tds_packets(&c->out, TDS_REPLY, p.items, p.len, 4096);
        array_free(&p);
        if (enc == TDS_ENCRYPT_ON || enc == TDS_ENCRYPT_REQ) {
            char cert[1100], key[1100], err[256];
            snprintf(cert, sizeof cert, "%s/server.pem", g_tls_dir);
            snprintf(key, sizeof key, "%s/server.key", g_tls_dir);
            c->tls = tls_server_mem(cert, key, err, sizeof err);
            if (!c->tls) {
                fprintf(stderr, "fake_mssql: %s\n", err);
                return false;
            }
            c->handshaking = true;
        }
        return true;
    }
    case TDS_LOGIN7:
        login(c, payload);
        return true;
    case TDS_SQL_BATCH: {
        if (payload.len < 4) return false;
        usize headers = (u8)payload.ptr[0] | (usize)(u8)payload.ptr[1] << 8;
        if (headers > payload.len) return false;
        Arena *a = arena_new(0);
        Str sql = tds_utf16_to_utf8(a, str_sub(payload, headers, payload.len));
        batch(c, str_cstr(a, sql));
        arena_free(a);
        return true;
    }
    case TDS_ATTENTION: {
        ByteBuf t = {0};
        tw_done(&t, TDS_TOKEN_DONE, TDS_DONE_ATTN, 0);
        reply(c, &t);
        array_free(&t);
        c->sleeping = false;
        return true;
    }
    default:
        return false;
    }
}

// The handshake's bytes the client sent in a PRELOGIN packet; the answer goes back in them.
static bool handshake(Conn *c, Str payload) {
    tls_mem_put(c->tls, payload.ptr, payload.len);
    TlsStatus st = tls_handshake(c->tls);
    u8 buf[KB(16)];
    ByteBuf wrapped = {0};
    usize n;
    while ((n = tls_mem_take(c->tls, buf, sizeof buf)) > 0) array_append(&wrapped, buf, n);
    if (wrapped.len) tds_packets(&c->out, TDS_PRELOGIN, wrapped.items, wrapped.len, 4096);
    array_free(&wrapped);
    if (st == TLS_FAILED || st == TLS_CLOSED) return false;
    if (st == TLS_OK) c->handshaking = false; // attached once the answer is sent
    return true;
}

static bool flush(Conn *c) {
    while (c->out.len) {
        usize sent = 0;
        if (c->tls && !c->handshaking && c->out.len) {
            TlsStatus st = tls_write(c->tls, c->out.items, c->out.len, &sent);
            if (st == TLS_WANT_READ || st == TLS_WANT_WRITE) return true;
            if (st != TLS_OK) return false;
        } else {
            ssize_t k = send(c->fd, c->out.items, c->out.len, 0);
            if (k < 0 && (errno == EAGAIN || errno == EINTR)) return true;
            if (k <= 0) return false;
            sent = (usize)k;
        }
        memmove(c->out.items, c->out.items + sent, c->out.len - sent);
        c->out.len -= sent;
    }
    return true;
}

static bool pump(Conn *c) {
    u8 buf[KB(64)];
    for (;;) {
        if (c->tls && !c->handshaking) {
            usize got = 0;
            TlsStatus st = tls_read(c->tls, buf, sizeof buf, &got);
            if (st == TLS_OK) {
                tds_parser_feed(&c->in, buf, got);
                continue;
            }
            if (st == TLS_CLOSED || st == TLS_FAILED) return false;
            break;
        }
        // During the handshake one whole packet at a time: the client's TLS records follow
        // its last handshake packet unwrapped, and must stay in the socket for TLS to read.
        usize want = sizeof buf;
        if (c->handshaking) {
            u8 head[TDS_HEADER];
            ssize_t h = recv(c->fd, head, sizeof head, MSG_PEEK);
            if (h < 0 && (errno == EAGAIN || errno == EINTR)) break;
            if (h <= 0) return false;
            if (h < TDS_HEADER) break;
            want = (usize)head[2] << 8 | head[3];
            if (want < TDS_HEADER) return false;
            if (recv(c->fd, buf, want, MSG_PEEK) < (ssize_t)want) break;
        }
        ssize_t n = recv(c->fd, buf, want, 0);
        if (n > 0) {
            tds_parser_feed(&c->in, buf, (usize)n);
            if (c->handshaking) break;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) break;
        return false;
    }
    for (;;) {
        TdsPacket p;
        int r = tds_parser_next(&c->in, &p);
        if (r < 0) return false;
        if (r == 0) break;
        if (c->handshaking) {
            bool was = c->handshaking;
            if (!handshake(c, p.payload)) return false;
            if (was && !c->handshaking) {
                // The last handshake bytes go out in clear, then TLS is on the socket.
                bool tls_was = c->tls != NULL;
                Tls *keep = c->tls;
                c->tls = NULL;
                if (!flush(c) || c->out.len) return false;
                c->tls = keep;
                if (!tls_was || !tls_mem_attach(c->tls, c->fd)) return false;
                return pump(c); // TLS reads what follows
            }
            continue;
        }
        if (c->sleeping && p.type != TDS_ATTENTION) continue;
        array_append(&c->message, (const u8 *)p.payload.ptr, p.payload.len);
        if (p.status & TDS_STATUS_EOM) {
            bool ok = handle(c, p.type, (Str){(const char *)c->message.items, c->message.len});
            array_clear(&c->message);
            if (!ok) return false;
        }
    }
    return true;
}

static void conn_close(int slot) {
    Conn *c = g_conns[slot];
    if (!c) return;
    if (c->tls) tls_free(c->tls);
    close(c->fd);
    tds_parser_free(&c->in);
    array_free(&c->message);
    array_free(&c->out);
    free(c);
    g_conns[slot] = NULL;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    u16 port = 0;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--password")) g_password = argv[i + 1];
        if (!strcmp(argv[i], "--tls")) snprintf(g_tls_dir, sizeof g_tls_dir, "%s", argv[i + 1]);
        if (!strcmp(argv[i], "--encrypt")) g_encrypt = argv[i + 1];
        if (!strcmp(argv[i], "--port")) port = (u16)atoi(argv[i + 1]);
    }
    u16 bound = 0;
    int lfd = socket_listen("127.0.0.1", port, &bound);
    if (lfd < 0) {
        fprintf(stderr, "fake_mssql: cannot listen: %s\n", strerror(errno));
        return 1;
    }
    printf("%u\n", (unsigned)bound);
    fflush(stdout);
    // Started by a test, stdin is a pipe whose end says the test is over; started by the
    // Makefile it is /dev/null, and a signal ends it.
    struct stat in;
    bool watch_stdin = fstat(0, &in) == 0 && S_ISFIFO(in.st_mode);
    for (;;) {
        struct pollfd p[MAX_CONNS + 2];
        int slots[MAX_CONNS + 2];
        int n = 0;
        p[n] = (struct pollfd){lfd, POLLIN, 0};
        slots[n++] = -1;
        p[n] = (struct pollfd){watch_stdin ? 0 : -1, POLLIN, 0};
        slots[n++] = -2;
        for (int i = 0; i < MAX_CONNS; i++) {
            if (!g_conns[i]) continue;
            p[n] = (struct pollfd){g_conns[i]->fd,
                                   (short)(POLLIN | (g_conns[i]->out.len ? POLLOUT : 0)), 0};
            slots[n++] = i;
        }
        if (poll(p, (nfds_t)n, 1000) < 0 && errno != EINTR) break;
        if (p[1].revents & (POLLIN | POLLHUP)) {
            char b[64];
            if (read(0, b, sizeof b) <= 0) break;
        }
        if (p[0].revents & POLLIN) {
            int fd;
            while ((fd = socket_accept(lfd)) >= 0) {
                int slot = -1;
                for (int i = 0; i < MAX_CONNS && slot < 0; i++)
                    if (!g_conns[i]) slot = i;
                if (slot < 0) {
                    close(fd);
                    continue;
                }
                g_conns[slot] = calloc(1, sizeof(Conn));
                g_conns[slot]->fd = fd;
            }
        }
        for (int k = 2; k < n; k++) {
            int slot = slots[k];
            Conn *c = g_conns[slot];
            if (!c) continue;
            bool ok = true;
            if (p[k].revents || (c->tls && !c->handshaking && tls_pending(c->tls))) ok = pump(c);
            if (ok && c->out.len) ok = flush(c);
            if (!ok || (c->closing && !c->out.len)) conn_close(slot);
        }
    }
    for (int i = 0; i < MAX_CONNS; i++) conn_close(i);
    close(lfd);
    return 0;
}
