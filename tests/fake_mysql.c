// A MySQL server with scripted answers, for the tests and `make smoke-db`.
//
//   fake_mysql [--auth native|caching_sha2|switch] [--password PW] [--full-auth]
//              [--tls DIR] [--port N] [--deprecate-eof on|off]
//
// Listens on 127.0.0.1 (a free port unless --port), prints the port on stdout, and serves any
// number of connections at once, single-threaded. With --tls DIR it offers TLS with
// DIR/server.pem and DIR/server.key. "switch" names caching_sha2_password in the greeting and
// then asks for mysql_native_password; --full-auth makes caching_sha2_password always take the
// full path (the password in clear, over TLS only). The scrambles are checked for real.
//
//   SELECT n FROM numbers       1200 rows, one column
//   SELECT SLEEP(...)           nothing, until KILL QUERY from another connection (1317)
//   SELEC ...                   a syntax error, 1064
//   ... missing_table ...       1146
//   SELECT 'bye'                the connection is closed half way through the result
//   SELECT 'warn'               a row, and one warning
//   SELECT x'00ff'              a binary value
//   CALL multi()                two results, then the OK of the call
//   SELECT in_transaction       1 while a START TRANSACTION of any connection is open
//   the catalog queries         a database "app", a table "users" (3 columns, a primary key,
//                               an index), a view and a function, as src/db/catalog.c asks
//   SELECT * FROM `app`.`users` ...   1000 users, LIMIT, OFFSET, a keyset (`id`) > ('N')
//                               and a WHERE "id > N" honoured; SELECT count(*) of them
//   SHOW CREATE TABLE / VIEW    their statement
//   UPDATE, DELETE, INSERT      their rows; refused (1792) once the session is read-only;
//                               an INSERT of 'duplicate' is a unique violation (1062)
//   anything else               one row "1"
#include "base/arena.h"
#include "base/array.h"
#include "base/sha1.h"
#include "base/sha256.h"
#include "base/str.h"
#include "db/mysql.h"
#include "platform/socket.h"
#include "platform/tls.h"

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

typedef enum Phase { WAIT_RESPONSE, WAIT_SWITCH, WAIT_FULL, READY } Phase;

typedef struct Conn {
    int fd;
    Tls *tls;
    bool handshaking, closing, sleeping, read_only, deprecate_eof;
    ByteBuf in, out;
    u8 seq;
    u32 id;
    u8 nonce[20];
    Phase phase;
} Conn;

static Conn *g_conns[MAX_CONNS];
static const char *g_auth = "native";
static const char *g_password = "";
static bool g_full_auth, g_deprecate_eof = true, g_in_tx;
static char g_tls_dir[512];
static u32 g_next_id = 7;

// --- writing ---------------------------------------------------------------------------

static void packet(Conn *c, const ByteBuf *b) {
    my_frames_write(&c->out, &c->seq, (Str){(const char *)b->items, b->len});
}

static void put_u16(ByteBuf *b, u16 v) {
    array_push(b, (u8)v);
    array_push(b, (u8)(v >> 8));
}

static void put_u32(ByteBuf *b, u32 v) {
    put_u16(b, (u16)v);
    put_u16(b, (u16)(v >> 16));
}

static void send_ok(Conn *c, u8 head, u64 affected, u16 status, u16 warnings) {
    ByteBuf b = {0};
    array_push(&b, head);
    my_put_lenenc(&b, affected);
    my_put_lenenc(&b, 0);
    put_u16(&b, status | 2); // autocommit
    put_u16(&b, warnings);
    packet(c, &b);
    array_free(&b);
}

static void send_err(Conn *c, u16 code, const char *state, const char *message) {
    ByteBuf b = {0};
    array_push(&b, 0xff);
    put_u16(&b, code);
    array_push(&b, '#');
    array_append(&b, (const u8 *)state, 5);
    array_append(&b, (const u8 *)message, strlen(message));
    packet(c, &b);
    array_free(&b);
}

static void send_eof(Conn *c, u16 warnings, u16 status) {
    if (c->deprecate_eof) {
        send_ok(c, 0xfe, 0, status, warnings);
        return;
    }
    ByteBuf b = {0};
    array_push(&b, 0xfe);
    put_u16(&b, warnings);
    put_u16(&b, status | 2);
    packet(c, &b);
    array_free(&b);
}

typedef struct Col {
    const char *name;
    u8 type;
    u16 charset;
} Col;

static void send_columns(Conn *c, const Col *cols, u32 n) {
    ByteBuf b = {0};
    my_put_lenenc(&b, n);
    packet(c, &b);
    for (u32 i = 0; i < n; i++) {
        array_clear(&b);
        my_put_lenenc_str(&b, S("def"));
        my_put_lenenc_str(&b, S("app"));
        my_put_lenenc_str(&b, S("t"));
        my_put_lenenc_str(&b, S("t"));
        my_put_lenenc_str(&b, str_from_cstr(cols[i].name));
        my_put_lenenc_str(&b, str_from_cstr(cols[i].name));
        my_put_lenenc(&b, 12);
        put_u16(&b, cols[i].charset ? cols[i].charset : 255);
        put_u32(&b, 255);
        array_push(&b, cols[i].type);
        put_u16(&b, 0);
        array_push(&b, 0);
        put_u16(&b, 0);
        packet(c, &b);
    }
    array_free(&b);
    if (!c->deprecate_eof) send_eof(c, 0, 0);
}

// A row of text values; NULL pointers are SQL NULL. len < 0: strlen.
static void send_row(Conn *c, const char *const *v, u32 n) {
    ByteBuf b = {0};
    for (u32 i = 0; i < n; i++) {
        if (!v[i])
            array_push(&b, 0xfb);
        else
            my_put_lenenc_str(&b, str_from_cstr(v[i]));
    }
    packet(c, &b);
    array_free(&b);
}

// A whole result of text columns.
static void send_table(Conn *c, const char *const *names, u32 ncols, const char *const *cells,
                       u32 nrows) {
    Col cols[16];
    for (u32 i = 0; i < ncols; i++) cols[i] = (Col){names[i], 253, 0};
    send_columns(c, cols, ncols);
    for (u32 r = 0; r < nrows; r++) send_row(c, cells + (usize)r * ncols, ncols);
    send_eof(c, 0, 0);
}

// --- the greeting and authentication ---------------------------------------------------

static const char *greeting_plugin(void) {
    return strcmp(g_auth, "native") ? "caching_sha2_password" : "mysql_native_password";
}

static void send_greeting(Conn *c) {
    for (int i = 0; i < 20; i++) c->nonce[i] = (u8)(33 + rand() % 90);
    u32 caps = MY_CLIENT_LONG_PASSWORD | MY_CLIENT_LONG_FLAG | MY_CLIENT_CONNECT_WITH_DB |
               MY_CLIENT_PROTOCOL_41 | MY_CLIENT_TRANSACTIONS | MY_CLIENT_SECURE_CONNECTION |
               MY_CLIENT_MULTI_RESULTS | MY_CLIENT_PS_MULTI_RESULTS | MY_CLIENT_PLUGIN_AUTH |
               MY_CLIENT_PLUGIN_AUTH_LENENC_DATA;
    if (g_tls_dir[0]) caps |= MY_CLIENT_SSL;
    if (g_deprecate_eof) caps |= MY_CLIENT_DEPRECATE_EOF;
    ByteBuf b = {0};
    array_push(&b, 10);
    const char *version = "8.0.36-fake";
    array_append(&b, (const u8 *)version, strlen(version) + 1);
    put_u32(&b, c->id);
    array_append(&b, c->nonce, 8);
    array_push(&b, 0);
    put_u16(&b, (u16)caps);
    array_push(&b, 255);
    put_u16(&b, 2);
    put_u16(&b, (u16)(caps >> 16));
    array_push(&b, 21);
    for (int i = 0; i < 10; i++) array_push(&b, 0);
    array_append(&b, c->nonce + 8, 12);
    array_push(&b, 0);
    const char *plugin = greeting_plugin();
    array_append(&b, (const u8 *)plugin, strlen(plugin) + 1);
    c->seq = 0;
    packet(c, &b);
    array_free(&b);
}

static bool native_ok(const Conn *c, Str answer) {
    if (!g_password[0]) return answer.len == 0;
    u8 want[20];
    my_scramble_native(want, str_from_cstr(g_password), c->nonce, 20);
    return answer.len == 20 && !memcmp(want, answer.ptr, 20);
}

static bool sha2_ok(const Conn *c, Str answer) {
    if (!g_password[0]) return answer.len == 0;
    u8 want[32];
    my_scramble_sha2(want, str_from_cstr(g_password), c->nonce, 20);
    return answer.len == 32 && !memcmp(want, answer.ptr, 32);
}

static void denied(Conn *c) {
    send_err(c, 1045, "28000", "Access denied for user 'me'@'localhost' (using password: YES)");
    c->closing = true;
}

static void authenticated(Conn *c) {
    send_ok(c, 0, 0, 0, 0);
    c->phase = READY;
}

static void on_response(Conn *c, Str p) {
    if (p.len < 32) {
        c->closing = true;
        return;
    }
    u32 caps = (u32)(u8)p.ptr[0] | (u32)(u8)p.ptr[1] << 8 | (u32)(u8)p.ptr[2] << 16 |
               (u32)(u8)p.ptr[3] << 24;
    c->deprecate_eof = g_deprecate_eof && (caps & MY_CLIENT_DEPRECATE_EOF);
    if (p.len == 32 && (caps & MY_CLIENT_SSL)) {
        char cert[600], key[600], error[256];
        snprintf(cert, sizeof cert, "%s/server.pem", g_tls_dir);
        snprintf(key, sizeof key, "%s/server.key", g_tls_dir);
        c->tls = tls_server(c->fd, cert, key, error, sizeof error);
        if (!c->tls) {
            c->closing = true;
            return;
        }
        c->handshaking = true;
        return;
    }
    usize at = 32;
    const char *nul = memchr(p.ptr + at, 0, p.len - at);
    if (!nul) {
        c->closing = true;
        return;
    }
    at = (usize)(nul - p.ptr) + 1;
    Str answer;
    bool null;
    if (!my_lenenc_str(p, &at, &answer, &null)) {
        c->closing = true;
        return;
    }
    if (!strcmp(g_auth, "native")) {
        if (native_ok(c, answer))
            authenticated(c);
        else
            denied(c);
    } else if (!strcmp(g_auth, "switch")) {
        for (int i = 0; i < 20; i++) c->nonce[i] = (u8)(33 + rand() % 90);
        ByteBuf b = {0};
        array_push(&b, 0xfe);
        const char *plugin = "mysql_native_password";
        array_append(&b, (const u8 *)plugin, strlen(plugin) + 1);
        array_append(&b, c->nonce, 20);
        array_push(&b, 0);
        packet(c, &b);
        array_free(&b);
        c->phase = WAIT_SWITCH;
    } else if (!sha2_ok(c, answer)) {
        denied(c);
    } else if (g_full_auth) {
        ByteBuf b = {0};
        array_push(&b, 0x01);
        array_push(&b, 0x04);
        packet(c, &b);
        array_free(&b);
        c->phase = WAIT_FULL;
    } else {
        ByteBuf b = {0};
        array_push(&b, 0x01);
        array_push(&b, 0x03);
        packet(c, &b);
        array_free(&b);
        authenticated(c);
    }
}

// --- queries ---------------------------------------------------------------------------

static bool has(const char *sql, const char *part) {
    return strstr(sql, part) != NULL;
}

static bool starts(const char *sql, const char *word) {
    return !strncasecmp(sql, word, strlen(word));
}

static void users(Conn *c, const char *sql) {
    long after = 0, above = 0, limit = 1000, offset = 0;
    const char *k = strstr(sql, "(`id`) > ('");
    if (k) after = atol(k + 11);
    const char *w = strstr(sql, "id > ");
    if (w && (w == sql || w[-1] != '`')) above = atol(w + 5);
    const char *l = strstr(sql, " LIMIT ");
    if (l) limit = atol(l + 7);
    const char *o = strstr(sql, " OFFSET ");
    if (o) offset = atol(o + 8);
    Col cols[] = {{"id", 3, 63}, {"email", 253, 255}, {"created_at", 12, 63}};
    send_columns(c, cols, 3);
    long sent = 0, skipped = 0;
    for (long i = 1; i <= 1000 && sent < limit; i++) {
        if (i <= after || i <= above) continue;
        if (skipped++ < offset) continue;
        char id[16], email[64];
        snprintf(id, sizeof id, "%ld", i);
        snprintf(email, sizeof email, "user%ld@example.com", i);
        const char *v[] = {id, i % 7 == 0 ? NULL : email, "2026-11-02 09:14:03"};
        send_row(c, v, 3);
        sent++;
    }
    send_eof(c, 0, 0);
}

static bool catalog(Conn *c, const char *sql) {
    if (has(sql, "COALESCE(DATABASE()")) {
        const char *n[] = {"db", "current"}, *v[] = {"app", "t"};
        send_table(c, n, 2, v, 1);
    } else if (has(sql, "information_schema.SCHEMATA")) {
        const char *n[] = {"0", "SCHEMA_NAME"}, *v[] = {"0", "app"};
        send_table(c, n, 2, v, 1);
    } else if (has(sql, "information_schema.TABLES")) {
        const char *n[] = {"0", "TABLE_NAME", "kind", "TABLE_ROWS", "comment"};
        const char *v[] = {"0", "users",        "r", "1000", "the people",
                           "0", "active_users", "v", NULL,   NULL};
        send_table(c, n, 5, v, 2);
    } else if (has(sql, "information_schema.ROUTINES")) {
        const char *n[] = {"0", "ROUTINE_NAME", "args", "kind"};
        const char *v[] = {"0", "add_one", "x int", "f"};
        send_table(c, n, 4, v, 1);
    } else if (has(sql, "information_schema.TABLE_CONSTRAINTS")) {
        const char *n[] = {"name", "type", "def", "keys", "ref"};
        const char *v[] = {"PRIMARY", "p", "PRIMARY KEY (id)", "{1}", NULL};
        send_table(c, n, 5, v, 1);
    } else if (has(sql, "information_schema.STATISTICS")) {
        const char *n[] = {"INDEX_NAME", "def", "unique", "primary"};
        const char *v[] = {
            "PRIMARY",         "UNIQUE INDEX PRIMARY (id) USING BTREE",     "t", "t",
            "users_email_idx", "INDEX users_email_idx (email) USING BTREE", "f", "f"};
        send_table(c, n, 4, v, 2);
    } else if (has(sql, "TABLE_SCHEMA, TABLE_NAME, COLUMN_NAME, COLUMN_TYPE")) {
        const char *n[] = {"TABLE_SCHEMA", "TABLE_NAME", "COLUMN_NAME", "COLUMN_TYPE"};
        const char *v[] = {"app",   "users",        "id",  "int",   "app",        "users",
                           "email", "varchar(255)", "app", "users", "created_at", "datetime"};
        send_table(c, n, 4, v, 3);
    } else if (has(sql, "information_schema.COLUMNS")) {
        const char *n[] = {"ORDINAL_POSITION", "COLUMN_NAME", "COLUMN_TYPE",
                           "notnull",          "default",     "comment"};
        const char *v[] = {"1",
                           "id",
                           "int",
                           "t",
                           NULL,
                           NULL,
                           "2",
                           "email",
                           "varchar(255)",
                           "f",
                           NULL,
                           "where to write",
                           "3",
                           "created_at",
                           "datetime",
                           "t",
                           "CURRENT_TIMESTAMP",
                           NULL};
        send_table(c, n, 6, v, 3);
    } else if (starts(sql, "SHOW CREATE TABLE")) {
        const char *n[] = {"Table", "Create Table"};
        const char *v[] = {"users", "CREATE TABLE `users` (\n  `id` int NOT NULL,\n  `email` "
                                    "varchar(255) DEFAULT NULL,\n  PRIMARY KEY (`id`)\n) "
                                    "ENGINE=InnoDB"};
        send_table(c, n, 2, v, 1);
    } else if (starts(sql, "SHOW CREATE VIEW")) {
        const char *n[] = {"View", "Create View", "character_set_client", "collation_connection"};
        const char *v[] = {"active_users", "CREATE VIEW `active_users` AS select `id` from `users`",
                           "utf8mb4", "utf8mb4_0900_ai_ci"};
        send_table(c, n, 4, v, 1);
    } else {
        return false;
    }
    return true;
}

static u64 tuples(const char *sql) {
    const char *v = strstr(sql, "VALUES");
    if (!v) return 1;
    u64 n = 1;
    for (const char *p = v; (p = strstr(p, "), (")) != NULL; p += 4) n++;
    return n;
}

static void query(Conn *c, int slot, const char *sql) {
    UNUSED(slot);
    while (*sql == ' ' || *sql == '\n') sql++;
    if (starts(sql, "SET SESSION TRANSACTION READ ONLY")) {
        c->read_only = true;
        send_ok(c, 0, 0, 0, 0);
    } else if (starts(sql, "KILL QUERY ")) {
        u32 id = (u32)atol(sql + 11);
        for (int i = 0; i < MAX_CONNS; i++) {
            Conn *o = g_conns[i];
            if (!o || o->id != id || !o->sleeping) continue;
            o->sleeping = false;
            send_err(o, 1317, "70100", "Query execution was interrupted");
        }
        send_ok(c, 0, 0, 0, 0);
    } else if (has(sql, "SLEEP(")) {
        c->sleeping = true;
    } else if (starts(sql, "SELEC ")) {
        send_err(c, 1064, "42000",
                 "You have an error in your SQL syntax; check the manual near 'SELEC' at line 1");
    } else if (has(sql, "missing_table")) {
        send_err(c, 1146, "42S02", "Table 'app.missing_table' doesn't exist");
    } else if (has(sql, "FROM numbers")) {
        Col cols[] = {{"n", 8, 63}};
        send_columns(c, cols, 1);
        for (int i = 1; i <= 1200; i++) {
            char n[16];
            snprintf(n, sizeof n, "%d", i);
            const char *v[] = {n};
            send_row(c, v, 1);
        }
        send_eof(c, 0, 0);
    } else if (has(sql, "SELECT 'bye'")) {
        Col cols[] = {{"bye", 253, 255}};
        send_columns(c, cols, 1);
        c->closing = true;
    } else if (has(sql, "SELECT 'warn'")) {
        Col cols[] = {{"warn", 253, 255}};
        send_columns(c, cols, 1);
        const char *v[] = {"warn"};
        send_row(c, v, 1);
        send_eof(c, 1, 0);
    } else if (has(sql, "x'00ff'")) {
        Col cols[] = {{"b", 253, 63}};
        send_columns(c, cols, 1);
        ByteBuf b = {0};
        my_put_lenenc_str(&b, (Str){"\x00\xff", 2});
        packet(c, &b);
        array_free(&b);
        send_eof(c, 0, 0);
    } else if (starts(sql, "CALL multi")) {
        for (int r = 0; r < 2; r++) {
            Col cols[] = {{r ? "second" : "first", 253, 255}};
            send_columns(c, cols, 1);
            const char *v[] = {r ? "b" : "a"};
            send_row(c, v, 1);
            send_eof(c, 0, MY_SERVER_MORE_RESULTS_EXISTS);
        }
        send_ok(c, 0, 0, 0, 0);
    } else if (has(sql, "in_transaction")) {
        const char *n[] = {"in_transaction"}, *v[] = {g_in_tx ? "1" : "0"};
        send_table(c, n, 1, v, 1);
    } else if (starts(sql, "START TRANSACTION") || starts(sql, "BEGIN")) {
        g_in_tx = true;
        send_ok(c, 0, 0, 0, 0);
    } else if (starts(sql, "COMMIT") || starts(sql, "ROLLBACK")) {
        g_in_tx = false;
        send_ok(c, 0, 0, 0, 0);
    } else if (starts(sql, "USE ")) {
        send_ok(c, 0, 0, 0, 0);
    } else if (has(sql, "count(*)") && has(sql, "`users`")) {
        const char *w = strstr(sql, "id > ");
        char n[16];
        snprintf(n, sizeof n, "%ld", w ? 1000 - atol(w + 5) : 1000);
        const char *names[] = {"count(*)"}, *v[] = {n};
        send_table(c, names, 1, v, 1);
    } else if (catalog(c, sql)) {
    } else if (starts(sql, "UPDATE") || starts(sql, "DELETE") || starts(sql, "INSERT")) {
        if (c->read_only)
            send_err(c, 1792, "25006", "Cannot execute statement in a READ ONLY transaction.");
        else if (starts(sql, "INSERT") && has(sql, "duplicate"))
            send_err(c, 1062, "23000", "Duplicate entry 'duplicate' for key 'users.PRIMARY'");
        else if (starts(sql, "INSERT"))
            send_ok(c, 0, tuples(sql), 0, 0);
        else
            send_ok(c, 0, has(sql, "`id` =") ? 1 : 0, 0, 0);
    } else if (has(sql, "FROM `app`.`users`")) {
        users(c, sql);
    } else {
        const char *n[] = {"1"}, *v[] = {"1"};
        send_table(c, n, 1, v, 1);
    }
}

// --- connections -----------------------------------------------------------------------

static void conn_close(int slot) {
    Conn *c = g_conns[slot];
    if (!c) return;
    if (c->tls) tls_free(c->tls);
    close(c->fd);
    array_free(&c->in);
    array_free(&c->out);
    free(c);
    g_conns[slot] = NULL;
}

static bool process(Conn *c, int slot) {
    usize at = 0;
    ByteBuf payload = {0};
    bool alive = true;
    while (alive && !c->handshaking && !c->closing) {
        usize used;
        u8 seq = c->phase == READY ? 0 : c->seq; // every command starts again at 0
        int r = my_frames_read((Str){(const char *)c->in.items + at, c->in.len - at}, &seq,
                               &payload, &used);
        if (r == 0) break;
        if (r < 0) {
            alive = false;
            break;
        }
        at += used;
        c->seq = seq;
        Str p = {(const char *)payload.items, payload.len};
        switch (c->phase) {
        case WAIT_RESPONSE:
            on_response(c, p);
            break;
        case WAIT_SWITCH:
            if (native_ok(c, p))
                authenticated(c);
            else
                denied(c);
            break;
        case WAIT_FULL:
            if (c->tls && p.len == strlen(g_password) + 1 && !memcmp(p.ptr, g_password, p.len))
                authenticated(c);
            else
                denied(c);
            break;
        case READY: {
            if (!p.len) {
                alive = false;
                break;
            }
            c->seq = 1;
            u8 cmd = (u8)p.ptr[0];
            if (cmd == 0x01) {
                alive = false;
            } else if (cmd == 0x0e) {
                send_ok(c, 0, 0, 0, 0);
            } else if (cmd == 0x03) {
                char *sql = calloc(1, p.len);
                memcpy(sql, p.ptr + 1, p.len - 1);
                query(c, slot, sql);
                free(sql);
            } else {
                send_err(c, 1047, "08S01", "Unknown command");
            }
            break;
        }
        }
    }
    array_free(&payload);
    memmove(c->in.items, c->in.items + at, c->in.len - at);
    c->in.len -= at;
    return alive;
}

static bool flush(Conn *c) {
    while (c->out.len) {
        usize sent = 0;
        if (c->tls) {
            if (c->handshaking) return true;
            TlsStatus st = tls_write(c->tls, c->out.items, c->out.len, &sent);
            if (st == TLS_WANT_READ || st == TLS_WANT_WRITE) return true;
            if (st != TLS_OK) return false;
        } else {
            ssize_t n = send(c->fd, c->out.items, c->out.len, 0);
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) return true;
            if (n <= 0) return false;
            sent = (usize)n;
        }
        memmove(c->out.items, c->out.items + sent, c->out.len - sent);
        c->out.len -= sent;
    }
    return true;
}

static bool pump(Conn *c, int slot) {
    if (c->handshaking) {
        TlsStatus st = tls_handshake(c->tls);
        if (st == TLS_FAILED || st == TLS_CLOSED) return false;
        if (st != TLS_OK) return true;
        c->handshaking = false;
    }
    u8 buf[KB(64)];
    for (;;) {
        if (c->tls) {
            usize got = 0;
            TlsStatus st = tls_read(c->tls, buf, sizeof buf, &got);
            if (st == TLS_OK) {
                array_append(&c->in, buf, got);
                continue;
            }
            if (st == TLS_CLOSED || st == TLS_FAILED) return false;
            break;
        }
        // Before TLS, no byte past the client's first packet is read: a client sends its
        // ClientHello right behind an SSLRequest, and that belongs to TLS.
        usize want = sizeof buf;
        if (c->phase == WAIT_RESPONSE && !c->tls) {
            usize len = c->in.len >= 4 ? (usize)c->in.items[0] | (usize)c->in.items[1] << 8 |
                                             (usize)c->in.items[2] << 16
                                       : 0;
            want = c->in.len < 4 ? 4 - c->in.len : 4 + len - c->in.len;
            if (!want) break;
        }
        ssize_t n = recv(c->fd, buf, MIN(want, sizeof buf), 0);
        if (n > 0) {
            array_append(&c->in, buf, (usize)n);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) break;
        return false;
    }
    if (!process(c, slot)) return false;
    if (c->handshaking) return pump(c, slot); // TLS began in the middle
    return true;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    u16 port = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--full-auth")) {
            g_full_auth = true;
            continue;
        }
        if (i + 1 >= argc) break;
        if (!strcmp(argv[i], "--auth"))
            g_auth = argv[++i];
        else if (!strcmp(argv[i], "--password"))
            g_password = argv[++i];
        else if (!strcmp(argv[i], "--tls"))
            snprintf(g_tls_dir, sizeof g_tls_dir, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--port"))
            port = (u16)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--deprecate-eof"))
            g_deprecate_eof = !strcmp(argv[++i], "on");
    }
    u16 bound = 0;
    int lfd = socket_listen("127.0.0.1", port, &bound);
    if (lfd < 0) {
        fprintf(stderr, "fake_mysql: cannot listen: %s\n", strerror(errno));
        return 1;
    }
    printf("%u\n", (unsigned)bound);
    fflush(stdout);
    // Started by a test, stdin is a pipe whose end says the test is over; in the background of
    // `make smoke-db` it is /dev/null, and the Makefile ends it with a signal.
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
                Conn *c = calloc(1, sizeof *c);
                c->fd = fd;
                c->id = g_next_id++;
                g_conns[slot] = c;
                send_greeting(c);
            }
        }
        for (int k = 2; k < n; k++) {
            int slot = slots[k];
            Conn *c = g_conns[slot];
            if (!c) continue;
            bool ok = true;
            if (p[k].revents || (c->tls && tls_pending(c->tls))) ok = pump(c, slot);
            // A KILL may have given another connection something to say.
            for (int i = 0; i < MAX_CONNS; i++)
                if (g_conns[i] && g_conns[i]->out.len && !flush(g_conns[i])) conn_close(i);
            if (!g_conns[slot]) continue;
            if (!ok || (c->closing && !c->out.len)) conn_close(slot);
        }
        for (int i = 0; i < MAX_CONNS; i++)
            if (g_conns[i] && g_conns[i]->out.len && !flush(g_conns[i])) conn_close(i);
    }
    for (int i = 0; i < MAX_CONNS; i++) conn_close(i);
    close(lfd);
    return 0;
}
