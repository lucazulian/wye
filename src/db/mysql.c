#include "db/mysql.h"

#include "base/secret.h"
#include "base/sha1.h"
#include "base/sha256.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- frames ----------------------------------------------------------------------------

void my_frames_write(ByteBuf *out, u8 *seq, Str payload) {
    usize at = 0;
    for (;;) {
        usize n = MIN(payload.len - at, (usize)MY_MAX_FRAME);
        u8 head[4] = {(u8)n, (u8)(n >> 8), (u8)(n >> 16), (*seq)++};
        array_append(out, head, 4);
        if (n) array_append(out, (const u8 *)payload.ptr + at, n);
        at += n;
        // A full frame says another follows, even an empty one.
        if (n < MY_MAX_FRAME) return;
    }
}

int my_frames_read(Str in, u8 *seq, ByteBuf *payload, usize *used) {
    usize at = 0;
    u8 s = *seq;
    // Frames are looked at before any is taken, so a partial packet leaves nothing behind.
    for (;;) {
        if (in.len - at < 4) return 0;
        const u8 *h = (const u8 *)in.ptr + at;
        usize n = (usize)h[0] | (usize)h[1] << 8 | (usize)h[2] << 16;
        if (h[3] != s) return -1;
        if (in.len - at - 4 < n) return 0;
        at += 4 + n;
        s++;
        if (n < MY_MAX_FRAME) break;
    }
    array_clear(payload);
    for (usize p = 0; p < at;) {
        const u8 *h = (const u8 *)in.ptr + p;
        usize n = (usize)h[0] | (usize)h[1] << 8 | (usize)h[2] << 16;
        if (n) array_append(payload, h + 4, n);
        p += 4 + n;
    }
    *seq = s;
    *used = at;
    return 1;
}

// --- encodings -------------------------------------------------------------------------

void my_put_lenenc(ByteBuf *b, u64 v) {
    u8 x[9];
    usize n;
    if (v < 251) {
        x[0] = (u8)v;
        n = 1;
    } else if (v < 0x10000) {
        x[0] = 0xfc;
        n = 3;
    } else if (v < 0x1000000) {
        x[0] = 0xfd;
        n = 4;
    } else {
        x[0] = 0xfe;
        n = 9;
    }
    for (usize i = 1; i < n; i++) x[i] = (u8)(v >> (8 * (i - 1)));
    array_append(b, x, n);
}

void my_put_lenenc_str(ByteBuf *b, Str s) {
    my_put_lenenc(b, s.len);
    if (s.len) array_append(b, (const u8 *)s.ptr, s.len);
}

static u64 le(const u8 *p, usize n) {
    u64 v = 0;
    for (usize i = 0; i < n; i++) v |= (u64)p[i] << (8 * i);
    return v;
}

bool my_lenenc(Str p, usize *at, u64 *v, bool *null) {
    *null = false;
    if (*at >= p.len) return false;
    u8 first = (u8)p.ptr[*at];
    usize n = first == 0xfc ? 2 : first == 0xfd ? 3 : first == 0xfe ? 8 : 0;
    if (first == 0xfb) {
        *null = true;
        *v = 0;
        (*at)++;
        return true;
    }
    if (first == 0xff) return false;
    if (p.len - *at - 1 < n) return false;
    *v = n ? le((const u8 *)p.ptr + *at + 1, n) : first;
    *at += 1 + n;
    return true;
}

bool my_lenenc_str(Str p, usize *at, Str *out, bool *null) {
    u64 n;
    *out = (Str){0};
    if (!my_lenenc(p, at, &n, null)) return false;
    if (*null) return true;
    if (n > p.len - *at) return false;
    *out = (Str){p.ptr + *at, (usize)n};
    *at += (usize)n;
    return true;
}

// A NUL-terminated string at *at; without its NUL it runs to the end when `to_end`.
static bool cstr_at(Str p, usize *at, Str *out, bool to_end) {
    if (*at > p.len) return false;
    const char *start = p.ptr + *at;
    const char *nul = memchr(start, 0, p.len - *at);
    if (!nul && !to_end) return false;
    usize n = nul ? (usize)(nul - start) : p.len - *at;
    *out = (Str){start, n};
    *at += n + (nul ? 1 : 0);
    return true;
}

// --- packets ---------------------------------------------------------------------------

bool my_decode_handshake(Str p, MyHandshake *out) {
    memset(out, 0, sizeof *out);
    usize at = 0;
    if (p.len < 1 || (u8)p.ptr[0] != 10) return false; // only protocol 10 is spoken since 3.21
    at = 1;
    if (!cstr_at(p, &at, &out->version, false)) return false;
    if (p.len - at < 4 + 8 + 1 + 2) return false;
    const u8 *b = (const u8 *)p.ptr;
    out->connection_id = (u32)le(b + at, 4);
    at += 4;
    memcpy(out->nonce, b + at, 8);
    at += 8 + 1; // and a filler
    out->capabilities = (u32)le(b + at, 2);
    at += 2;
    if (at == p.len) return false; // a server without 4.1 authentication
    if (p.len - at < 1 + 2 + 2 + 1 + 10) return false;
    out->charset = b[at];
    out->status = (u16)le(b + at + 1, 2);
    out->capabilities |= (u32)le(b + at + 3, 2) << 16;
    u8 auth_len = b[at + 5];
    at += 6 + 10;
    if (!(out->capabilities & MY_CLIENT_SECURE_CONNECTION) ||
        !(out->capabilities & MY_CLIENT_PROTOCOL_41))
        return false;
    // The rest of the nonce: max(13, auth_len - 8) bytes, the last of them a NUL.
    usize rest = auth_len > 21 ? (usize)auth_len - 8 : 13;
    if (p.len - at < rest || rest < 13) return false;
    memcpy(out->nonce + 8, b + at, 12);
    at += rest;
    out->plugin = S("");
    if (out->capabilities & MY_CLIENT_PLUGIN_AUTH) {
        if (!cstr_at(p, &at, &out->plugin, true)) return false;
    }
    return true;
}

bool my_decode_ok(Str p, MyOk *out) {
    memset(out, 0, sizeof *out);
    if (p.len < 7 || ((u8)p.ptr[0] != 0x00 && (u8)p.ptr[0] != 0xfe)) return false;
    usize at = 1;
    bool null;
    if (!my_lenenc(p, &at, &out->affected, &null) || null) return false;
    if (!my_lenenc(p, &at, &out->insert_id, &null) || null) return false;
    if (p.len - at < 4) return false;
    out->status = (u16)le((const u8 *)p.ptr + at, 2);
    out->warnings = (u16)le((const u8 *)p.ptr + at + 2, 2);
    at += 4;
    out->info = str_sub(p, at, p.len);
    return true;
}

// Five ASCII letters or digits, as every SQLSTATE is.
static bool is_sqlstate(const char *s) {
    for (int i = 0; i < 5; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'A' && s[i] <= 'Z'))) return false;
    return true;
}

bool my_decode_err(Str p, MyErr *out) {
    memset(out, 0, sizeof *out);
    if (p.len < 3 || (u8)p.ptr[0] != 0xff) return false;
    out->code = (u16)le((const u8 *)p.ptr + 1, 2);
    usize at = 3;
    snprintf(out->state, sizeof out->state, "HY000");
    if (p.len - at >= 6 && p.ptr[at] == '#' && is_sqlstate(p.ptr + at + 1)) {
        memcpy(out->state, p.ptr + at + 1, 5);
        out->state[5] = 0;
        at += 6;
    }
    out->message = str_sub(p, at, p.len);
    return true;
}

bool my_decode_eof(Str p, u16 *warnings, u16 *status) {
    if (p.len < 1 || p.len >= 9 || (u8)p.ptr[0] != 0xfe) return false;
    *warnings = p.len >= 5 ? (u16)le((const u8 *)p.ptr + 1, 2) : 0;
    *status = p.len >= 5 ? (u16)le((const u8 *)p.ptr + 3, 2) : 0;
    return true;
}

bool my_is_eof(Str p, bool deprecate_eof) {
    if (p.len < 1 || (u8)p.ptr[0] != 0xfe) return false;
    // A row starting with 0xfe holds a value of 16 MB or more: its payload is longer.
    return deprecate_eof ? p.len < MY_MAX_FRAME : p.len < 9;
}

bool my_decode_column(Str p, MyColumn *out) {
    memset(out, 0, sizeof *out);
    usize at = 0;
    Str catalog, org_table, org_name;
    bool null;
    if (!my_lenenc_str(p, &at, &catalog, &null) || null) return false;
    if (!my_lenenc_str(p, &at, &out->schema, &null) || null) return false;
    if (!my_lenenc_str(p, &at, &out->table, &null) || null) return false;
    if (!my_lenenc_str(p, &at, &org_table, &null) || null) return false;
    if (!my_lenenc_str(p, &at, &out->name, &null) || null) return false;
    if (!my_lenenc_str(p, &at, &org_name, &null) || null) return false;
    u64 fixed;
    if (!my_lenenc(p, &at, &fixed, &null) || null || fixed < 12) return false;
    if (p.len - at < 12) return false;
    const u8 *b = (const u8 *)p.ptr + at;
    out->charset = (u16)le(b, 2);
    out->length = (u32)le(b + 2, 4);
    out->type = b[6];
    out->flags = (u16)le(b + 7, 2);
    out->decimals = b[9];
    return true;
}

bool my_decode_row(Str p, u32 count, Str *cells, bool *nulls) {
    usize at = 0;
    for (u32 i = 0; i < count; i++)
        if (!my_lenenc_str(p, &at, &cells[i], &nulls[i])) return false;
    return at == p.len;
}

bool my_decode_auth_switch(Str p, Str *plugin, Str *data) {
    if (p.len < 1 || (u8)p.ptr[0] != 0xfe) return false;
    usize at = 1;
    if (!cstr_at(p, &at, plugin, false)) return false;
    *data = str_sub(p, at, p.len);
    // The nonce is sent with a NUL after it.
    if (data->len && data->ptr[data->len - 1] == 0) data->len--;
    return true;
}

u32 my_type_oid(u8 type, u16 charset) {
    bool binary = charset == 63;
    switch (type) {
    case 1:  // TINY
    case 2:  // SHORT
    case 13: // YEAR
        return DB_OID_INT2;
    case 3: // LONG
    case 9: // INT24
        return DB_OID_INT4;
    case 8:
        return DB_OID_INT8;
    case 4:
        return DB_OID_FLOAT4;
    case 5:
        return DB_OID_FLOAT8;
    case 0:
    case 246:
        return DB_OID_NUMERIC;
    case 7:  // TIMESTAMP
    case 12: // DATETIME
        return DB_OID_TIMESTAMP;
    case 10:
    case 14:
        return DB_OID_DATE;
    case 11:
        return DB_OID_TIME;
    case 245:
        return DB_OID_JSON;
    case 16:  // BIT
    case 255: // GEOMETRY
        return DB_OID_BYTEA;
    case 15:
    case 249:
    case 250:
    case 251:
    case 252:
    case 253:
    case 254:
        return binary ? DB_OID_BYTEA : DB_OID_TEXT;
    default:
        return DB_OID_TEXT;
    }
}

// --- authentication ----------------------------------------------------------------------

void my_scramble_native(u8 out[20], Str password, const u8 *nonce, usize nonce_len) {
    u8 h1[20], h2[20], h3[20];
    sha1(h1, password.ptr, password.len);
    sha1(h2, h1, 20);
    Sha1 s;
    sha1_init(&s);
    sha1_update(&s, nonce, nonce_len);
    sha1_update(&s, h2, 20);
    sha1_final(&s, h3);
    for (int i = 0; i < 20; i++) out[i] = h1[i] ^ h3[i];
    crypto_wipe(h1, sizeof h1);
    crypto_wipe(h2, sizeof h2);
}

void my_scramble_sha2(u8 out[32], Str password, const u8 *nonce, usize nonce_len) {
    u8 h1[32], h2[32], h3[32];
    Sha256 s;
    sha256_init(&s);
    sha256_update(&s, password.ptr, password.len);
    sha256_final(&s, h1);
    sha256_init(&s);
    sha256_update(&s, h1, 32);
    sha256_final(&s, h2);
    sha256_init(&s);
    sha256_update(&s, h2, 32);
    sha256_update(&s, nonce, nonce_len);
    sha256_final(&s, h3);
    for (int i = 0; i < 32; i++) out[i] = h1[i] ^ h3[i];
    crypto_wipe(h1, sizeof h1);
    crypto_wipe(h2, sizeof h2);
}

// --- the session -----------------------------------------------------------------------

typedef enum MyPhase {
    PH_GREETING, // waiting for the server's handshake
    PH_TLS,      // the SSLRequest is out: db.c runs the handshake
    PH_AUTH,     // the response is out: OK, ERR, a switch or more data comes
    PH_SETUP,    // the read-only setting is out
    PH_READY,
} MyPhase;

typedef enum MyReading {
    RD_FIRST, // the first packet of a statement's answer (or of its next result)
    RD_COLUMNS,
    RD_COLUMNS_EOF, // the EOF after the definitions (without CLIENT_DEPRECATE_EOF)
    RD_ROWS,
} MyReading;

typedef struct MyReq {
    u64 id;
    Arena *arena; // the query, copied
    PgQuery q;
} MyReq;

typedef struct MySession {
    DbSessionOptions opt;
    char user[128], database[1024];
    char *password;
    usize password_len;
    PgState state;
    MyPhase phase;
    DbTlsWant tls_want;
    bool tls;
    ByteBuf in, out, payload;
    u8 seq;
    u32 caps; // agreed
    u8 nonce[20];
    char version[128], connection_id[24];
    char plugin[64]; // the greeting's method, kept while TLS is set up
    bool quitting;
    DbResults results;
    Array(MyReq) queue;

    // The request running.
    bool has_cur;
    u64 cur_id;
    Arena *cur_arena; // the query's copy, which unbound steps point into
    DbScript script;
    u32 step;
    bool failed;       // a statement failed: what is left is skipped
    bool rolling_back; // the ROLLBACK of an atomic request that failed is running
    u64 started_ns;
    MyReading reading;
    u32 ncols, cols_seen;
    Arena *cols_arena;
    Str *col_names;
    u32 *col_types;
    bool *col_binary;
    Str *cells;
    bool *nulls;
} MySession;

static void forget_password(MySession *m) {
    if (!m->password) return;
    crypto_wipe(m->password, m->password_len);
    free(m->password);
    m->password = NULL;
    m->password_len = 0;
}

static Str password_of(const MySession *m) {
    return (Str){m->password ? m->password : "", m->password_len};
}

static void send_packet(MySession *m, Str payload) {
    my_frames_write(&m->out, &m->seq, payload);
}

static void free_cols(MySession *m) {
    if (m->cols_arena) arena_free(m->cols_arena);
    m->cols_arena = NULL;
    m->ncols = m->cols_seen = 0;
}

static void end_request(MySession *m) {
    if (!m->has_cur) return;
    db_results_done(&m->results, m->cur_id, os_now_ns() - m->started_ns);
    db_script_free(&m->script);
    arena_free(m->cur_arena);
    m->cur_arena = NULL;
    free_cols(m);
    m->has_cur = false;
}

static void fail_requests(MySession *m, const char *why) {
    if (m->has_cur) {
        PgEvent *e = db_results_push(&m->results, PG_EV_ERROR, m->cur_id);
        e->text = str_dup(e->arena, str_from_cstr(why));
        end_request(m);
    }
    for (usize i = 0; i < m->queue.len; i++) {
        PgEvent *e = db_results_push(&m->results, PG_EV_ERROR, m->queue.items[i].id);
        e->text = str_dup(e->arena, str_from_cstr(why));
        db_results_push(&m->results, PG_EV_DONE, m->queue.items[i].id);
        arena_free(m->queue.items[i].arena);
    }
    array_clear(&m->queue);
}

// Before it was ready (FAILED) or after (LOST).
static void end_session(MySession *m, const char *why, const PgNotice *notice) {
    if (m->state == PG_FAILED || m->state == PG_CLOSED) return;
    bool started = m->state != PG_STARTING;
    forget_password(m);
    fail_requests(m, why);
    PgEvent *e = db_results_push(&m->results, started ? PG_EV_LOST : PG_EV_FAILED, 0);
    e->text = str_dup(e->arena, str_from_cstr(why));
    if (notice) {
        e->notice = *notice;
        e->notice.message = str_dup(e->arena, str_sub(notice->message, 0, 4096));
        e->notice.code = str_dup(e->arena, notice->code);
        e->notice.severity = S("FATAL");
        e->has_notice = true;
    }
    m->state = started ? PG_CLOSED : PG_FAILED;
    m->tls_want = DB_TLS_NONE;
}

static void protocol_error(MySession *m, const char *what) {
    char why[200];
    snprintf(why, sizeof why, "the server broke the protocol: %s", what);
    end_session(m, why, NULL);
}

static PgNotice notice_of(const MyErr *err, char *detail, usize cap) {
    snprintf(detail, cap, "MySQL error %u", (unsigned)err->code);
    return (PgNotice){.severity = S("ERROR"),
                      .code = str_from_cstr(err->state),
                      .message = err->message,
                      .detail = str_from_cstr(detail)};
}

// --- connecting ------------------------------------------------------------------------

static void *session_open(const DbSessionOptions *o, char *password, usize password_len) {
    MySession *m = calloc(1, sizeof *m);
    ASSERT(m);
    m->opt = *o;
    snprintf(m->user, sizeof m->user, "%s", o->user ? o->user : "");
    snprintf(m->database, sizeof m->database, "%s", o->database ? o->database : "");
    if (password && password_len) {
        m->password = malloc(password_len + 1);
        ASSERT(m->password);
        memcpy(m->password, password, password_len);
        m->password[password_len] = 0;
        m->password_len = password_len;
    }
    if (password) crypto_wipe(password, password_len);
    m->state = PG_STARTING;
    db_results_init(&m->results, o->max_result_bytes);
    return m;
}

static void session_free(void *s) {
    MySession *m = s;
    forget_password(m);
    fail_requests(m, "closed");
    db_script_free(&m->script);
    free_cols(m);
    db_results_free(&m->results);
    crypto_wipe(m->out.items, m->out.len);
    array_free(&m->in);
    array_free(&m->out);
    array_free(&m->payload);
    array_free(&m->queue);
    free(m);
}

static void session_start(void *s) {
    UNUSED(s); // the server speaks first
}

static u32 client_caps(const MySession *m, u32 server) {
    u32 want = MY_CLIENT_LONG_PASSWORD | MY_CLIENT_LONG_FLAG | MY_CLIENT_PROTOCOL_41 |
               MY_CLIENT_TRANSACTIONS | MY_CLIENT_SECURE_CONNECTION | MY_CLIENT_MULTI_RESULTS |
               MY_CLIENT_PS_MULTI_RESULTS | MY_CLIENT_PLUGIN_AUTH |
               MY_CLIENT_PLUGIN_AUTH_LENENC_DATA | MY_CLIENT_DEPRECATE_EOF;
    if (m->database[0]) want |= MY_CLIENT_CONNECT_WITH_DB;
    return want & server;
}

// The caps, the largest packet, utf8mb4 (45: known to MySQL and MariaDB), 23 zeros.
static void put_head(ByteBuf *b, u32 caps) {
    u8 head[32] = {0};
    for (int i = 0; i < 4; i++) head[i] = (u8)(caps >> (8 * i));
    head[7] = 1; // 1 << 24
    head[8] = 45;
    array_append(b, head, sizeof head);
}

// What a method answers to a nonce. False for a method Wye does not speak.
static bool auth_answer(MySession *m, Str plugin, const u8 *nonce, usize nonce_len, ByteBuf *out) {
    Str pw = password_of(m);
    if (str_eq(plugin, S("mysql_native_password"))) {
        if (!pw.len) return true; // an empty password is an empty answer
        u8 r[20];
        my_scramble_native(r, pw, nonce, nonce_len);
        array_append(out, r, 20);
        crypto_wipe(r, sizeof r);
        return true;
    }
    if (str_eq(plugin, S("caching_sha2_password"))) {
        if (!pw.len) return true;
        u8 r[32];
        my_scramble_sha2(r, pw, nonce, nonce_len);
        array_append(out, r, 32);
        crypto_wipe(r, sizeof r);
        return true;
    }
    if (str_eq(plugin, S("mysql_clear_password")) && (m->tls || m->opt.encrypted)) {
        array_append(out, (const u8 *)pw.ptr, pw.len);
        array_push(out, 0);
        return true;
    }
    return false;
}

static void send_response(MySession *m, Str plugin) {
    ByteBuf b = {0};
    put_head(&b, m->caps);
    array_append(&b, (const u8 *)m->user, strlen(m->user) + 1);
    ByteBuf answer = {0};
    // A method Wye does not speak is answered as mysql_native_password: the server then asks
    // for the one it wants, which may be one Wye speaks.
    if (!auth_answer(m, plugin, m->nonce, 20, &answer)) {
        plugin = S("mysql_native_password");
        auth_answer(m, plugin, m->nonce, 20, &answer);
    }
    my_put_lenenc_str(&b, (Str){(const char *)answer.items, answer.len});
    if (m->caps & MY_CLIENT_CONNECT_WITH_DB)
        array_append(&b, (const u8 *)m->database, strlen(m->database) + 1);
    array_append(&b, (const u8 *)plugin.ptr, plugin.len);
    array_push(&b, 0);
    send_packet(m, (Str){(const char *)b.items, b.len});
    crypto_wipe(answer.items, answer.len);
    crypto_wipe(b.items, b.len);
    array_free(&answer);
    array_free(&b);
    m->phase = PH_AUTH;
}

static void on_greeting(MySession *m, Str p) {
    if (p.len && (u8)p.ptr[0] == 0xff) {
        MyErr err;
        if (!my_decode_err(p, &err)) {
            protocol_error(m, "an error at the greeting is malformed");
            return;
        }
        char why[300], detail[32];
        snprintf(why, sizeof why, "%.*s", (int)MIN(err.message.len, 250), err.message.ptr);
        PgNotice n = notice_of(&err, detail, sizeof detail);
        end_session(m, why, &n);
        return;
    }
    MyHandshake h;
    if (!my_decode_handshake(p, &h)) {
        protocol_error(m, "the greeting is not one of MySQL 4.1 or later");
        return;
    }
    snprintf(m->version, sizeof m->version, "%.*s", (int)MIN(h.version.len, 127), h.version.ptr);
    snprintf(m->connection_id, sizeof m->connection_id, "%u", (unsigned)h.connection_id);
    memcpy(m->nonce, h.nonce, 20);
    m->caps = client_caps(m, h.capabilities);
    bool offered = (h.capabilities & MY_CLIENT_SSL) != 0;
    DbSslMode mode = m->opt.sslmode;
    if (mode >= DB_SSL_REQUIRE && !offered) {
        char why[200];
        snprintf(why, sizeof why, "the server does not accept TLS, and sslmode is \"%s\"",
                 db_ssl_mode_name(mode));
        end_session(m, why, NULL);
        return;
    }
    // Over a Unix socket the server would not offer TLS anyway; nothing to gain there.
    if (mode != DB_SSL_DISABLE && offered && !m->opt.encrypted) {
        m->caps |= MY_CLIENT_SSL;
        ByteBuf b = {0};
        put_head(&b, m->caps);
        send_packet(m, (Str){(const char *)b.items, b.len});
        array_free(&b);
        m->phase = PH_TLS;
        m->tls_want = DB_TLS_DIRECT;
        snprintf(m->plugin, sizeof m->plugin, "%.*s", (int)MIN(h.plugin.len, 63), h.plugin.ptr);
        return;
    }
    send_response(m, h.plugin);
}

static DbTlsWant session_tls_wanted(const void *s) {
    return ((const MySession *)s)->tls_want;
}

static void session_tls_done(void *s, bool ok, const char *why) {
    MySession *m = s;
    m->tls_want = DB_TLS_NONE;
    if (!ok) {
        end_session(m, why && *why ? why : "TLS failed", NULL);
        return;
    }
    m->tls = true;
    send_response(m, str_from_cstr(m->plugin));
}

static void auth_ok(MySession *m) {
    forget_password(m);
    if (m->opt.read_only) {
        // Enforced by the server for tables, whatever Wye thinks a statement does.
        m->seq = 0;
        ByteBuf b = {0};
        array_push(&b, 0x03);
        Str q = S("SET SESSION TRANSACTION READ ONLY");
        array_append(&b, (const u8 *)q.ptr, q.len);
        send_packet(m, (Str){(const char *)b.items, b.len});
        array_free(&b);
        m->phase = PH_SETUP;
        return;
    }
    m->phase = PH_READY;
}

static void start_next(MySession *m);

static void connected(MySession *m) {
    m->phase = PH_READY;
    m->state = PG_IDLE;
    PgEvent *e = db_results_push(&m->results, PG_EV_CONNECTED, 0);
    e->text = str_dup(e->arena, str_from_cstr(m->version));
    start_next(m);
}

static void auth_failed(MySession *m, Str p) {
    MyErr err;
    if (!my_decode_err(p, &err)) {
        protocol_error(m, "an authentication error is malformed");
        return;
    }
    // Access denied without a password: the person is asked for one.
    if (err.code == 1045 && !m->password_len) db_results_push(&m->results, PG_EV_NEED_PASSWORD, 0);
    char why[300], detail[32];
    snprintf(why, sizeof why, "%.*s", (int)MIN(err.message.len, 250), err.message.ptr);
    PgNotice n = notice_of(&err, detail, sizeof detail);
    end_session(m, why, &n);
}

static void on_auth(MySession *m, Str p) {
    u8 first = p.len ? (u8)p.ptr[0] : 0xff;
    if (p.len && first == 0x00) {
        auth_ok(m);
        if (m->phase == PH_READY) connected(m);
        return;
    }
    if (first == 0xff) {
        auth_failed(m, p);
        return;
    }
    if (first == 0xfe) {
        Str plugin, data;
        if (!my_decode_auth_switch(p, &plugin, &data)) {
            protocol_error(m, "a change of authentication method is malformed");
            return;
        }
        if (data.len >= 20) memcpy(m->nonce, data.ptr, 20);
        ByteBuf answer = {0};
        if (!auth_answer(m, plugin, m->nonce, 20, &answer)) {
            char why[200];
            if (str_eq(plugin, S("mysql_clear_password")))
                snprintf(why, sizeof why,
                         "the server wants the password in clear text, which Wye sends only "
                         "over TLS: set \"sslmode\": \"require\"");
            else
                snprintf(why, sizeof why, "the authentication method \"%.*s\" is not supported",
                         (int)MIN(plugin.len, 60), plugin.ptr);
            array_free(&answer);
            end_session(m, why, NULL);
            return;
        }
        send_packet(m, (Str){(const char *)answer.items, answer.len});
        crypto_wipe(answer.items, answer.len);
        array_free(&answer);
        return;
    }
    if (first == 0x01 && p.len >= 2) {
        u8 what = (u8)p.ptr[1];
        if (what == 0x03) return; // the fast path worked: OK follows
        if (what == 0x04) {
            if (!m->tls && !m->opt.encrypted) {
                end_session(m,
                            "the server wants the whole password (caching_sha2_password's full "
                            "authentication), which Wye sends only over TLS: set \"sslmode\": "
                            "\"require\", or give the user mysql_native_password",
                            NULL);
                return;
            }
            Str pw = password_of(m);
            ByteBuf b = {0};
            array_append(&b, (const u8 *)pw.ptr, pw.len);
            array_push(&b, 0);
            send_packet(m, (Str){(const char *)b.items, b.len});
            crypto_wipe(b.items, b.len);
            array_free(&b);
            return;
        }
    }
    protocol_error(m, "an unexpected answer during authentication");
}

static void on_setup(MySession *m, Str p) {
    if (p.len && (u8)p.ptr[0] == 0x00) {
        connected(m);
        return;
    }
    MyErr err;
    if (!my_decode_err(p, &err)) {
        protocol_error(m, "the answer to the read-only setting is malformed");
        return;
    }
    char why[300];
    snprintf(why, sizeof why, "the session could not be made read-only: %.*s",
             (int)MIN(err.message.len, 200), err.message.ptr);
    end_session(m, why, NULL);
}

// --- requests --------------------------------------------------------------------------

static void send_step(MySession *m) {
    m->seq = 0;
    m->reading = RD_FIRST;
    Str sql = m->rolling_back ? S(DB_SCRIPT_ROLLBACK) : m->script.steps[m->step].sql;
    ByteBuf b = {0};
    array_push(&b, 0x03);
    array_append(&b, (const u8 *)sql.ptr, sql.len);
    send_packet(m, (Str){(const char *)b.items, b.len});
    array_free(&b);
}

static void start_next(MySession *m) {
    while (!m->has_cur && m->state == PG_IDLE && m->queue.len) {
        MyReq r = m->queue.items[0];
        array_remove(&m->queue, 0);
        const char *why = NULL;
        m->has_cur = true;
        m->cur_id = r.id;
        m->cur_arena = r.arena;
        m->started_ns = os_now_ns();
        m->step = 0;
        m->failed = m->rolling_back = false;
        bool made =
            db_script_make(&m->script, SQL_MYSQL, &r.q, "START TRANSACTION", "COMMIT", &why);
        if (!made) {
            PgEvent *e = db_results_push(&m->results, PG_EV_ERROR, m->cur_id);
            e->text = str_dup(e->arena, str_from_cstr(why));
            end_request(m);
            continue;
        }
        if (!m->script.count) {
            end_request(m);
            continue;
        }
        m->state = PG_BUSY;
        send_step(m);
    }
}

static void session_run(void *s, u64 id, const PgQuery *q) {
    MySession *m = s;
    if (m->state == PG_FAILED || m->state == PG_CLOSED) {
        PgEvent *e = db_results_push(&m->results, PG_EV_ERROR, id);
        e->text = str_dup(e->arena, S("not connected"));
        db_results_push(&m->results, PG_EV_DONE, id);
        return;
    }
    // A copy, kept until the request ends: the steps of its script may point into it.
    MyReq r = {id, arena_new(0), *q};
    r.q.sql = str_dup(r.arena, q->sql);
    if (q->param_count) {
        Str *values = arena_alloc_n(r.arena, Str, q->param_count);
        bool *nulls = arena_alloc_n(r.arena, bool, q->param_count);
        for (u32 i = 0; i < q->param_count; i++) {
            nulls[i] = q->nulls ? q->nulls[i] : false;
            values[i] = nulls[i] ? (Str){0} : str_dup(r.arena, q->params[i]);
        }
        r.q.params = values;
        r.q.nulls = nulls;
    }
    array_push(&m->queue, r);
    start_next(m);
}

static void session_fetch(void *s, u64 id) {
    UNUSED(s); // results are read whole
    UNUSED(id);
}

static void session_finish(void *s, u64 id) {
    UNUSED(s);
    UNUSED(id);
}

static bool step_is_control(const MySession *m) {
    return m->rolling_back || m->script.steps[m->step].control;
}

static u32 step_statement(const MySession *m) {
    return m->rolling_back ? 0 : m->script.steps[m->step].statement;
}

// The statement's answer is over (every result of it): the next step, or the end.
static void step_over(MySession *m) {
    free_cols(m);
    if (m->rolling_back) {
        end_request(m);
    } else if (m->failed) {
        if (m->script.atomic && m->step > 0) {
            m->rolling_back = true;
            send_step(m);
            return;
        }
        end_request(m);
    } else if (++m->step < m->script.count) {
        send_step(m);
        return;
    } else {
        end_request(m);
    }
    m->state = PG_IDLE;
    start_next(m);
}

static void statement_error(MySession *m, Str p) {
    MyErr err;
    if (!my_decode_err(p, &err)) {
        protocol_error(m, "an error message is malformed");
        return;
    }
    if (!m->rolling_back) {
        char detail[32];
        PgNotice n = notice_of(&err, detail, sizeof detail);
        db_results_error(&m->results, m->cur_id, step_statement(m), &n);
        m->failed = true;
    }
    step_over(m);
}

static void warnings_notice(MySession *m, u16 warnings) {
    if (!warnings || step_is_control(m)) return;
    char text[96];
    snprintf(text, sizeof text, "%u warning%s (SHOW WARNINGS lists them)", (unsigned)warnings,
             warnings == 1 ? "" : "s");
    PgNotice n = {.severity = S("WARNING"), .message = str_from_cstr(text)};
    db_results_notice(&m->results, m->cur_id, &n);
}

// The statement's tag, as PostgreSQL would write it: its verb, and the rows it counts.
static Str tag_of(MySession *m, Arena *arena, u64 rows, bool result) {
    Str sql = m->script.steps[m->step].sql;
    SqlInfo info = sql_classify(SQL_MYSQL, sql);
    const char *verb = result ? "SELECT" : info.verb[0] ? info.verb : "OK";
    bool counts = result || !strcmp(verb, "UPDATE") || !strcmp(verb, "DELETE") ||
                  !strcmp(verb, "INSERT") || !strcmp(verb, "REPLACE");
    if (!counts) return str_fmt(arena, "%s", verb); // info.verb lives on this stack
    if (!strcmp(verb, "INSERT")) return str_fmt(arena, "INSERT 0 %llu", (unsigned long long)rows);
    return str_fmt(arena, "%s %llu", verb, (unsigned long long)rows);
}

static void result_over(MySession *m, u16 status, u16 warnings) {
    if (!step_is_control(m)) {
        ArenaMark scratch = scratch_begin(NULL);
        u64 rows = db_results_rows(&m->results);
        db_results_complete(&m->results, m->cur_id, step_statement(m),
                            tag_of(m, scratch.arena, rows, true), rows,
                            os_now_ns() - m->started_ns);
        scratch_end(scratch);
    }
    warnings_notice(m, warnings);
    free_cols(m);
    if (status & MY_SERVER_MORE_RESULTS_EXISTS) {
        m->reading = RD_FIRST;
        return;
    }
    step_over(m);
}

static void begin_columns(MySession *m, u64 count) {
    if (!count || count > 4096) {
        protocol_error(m, "a result has no columns, or more than 4096");
        return;
    }
    free_cols(m);
    m->cols_arena = arena_new(0);
    m->ncols = (u32)count;
    m->col_names = arena_alloc_n(m->cols_arena, Str, count);
    m->col_types = arena_alloc_n(m->cols_arena, u32, count);
    m->col_binary = arena_alloc_n(m->cols_arena, bool, count);
    m->cells = arena_alloc_n(m->cols_arena, Str, count);
    m->nulls = arena_alloc_n(m->cols_arena, bool, count);
    m->reading = RD_COLUMNS;
}

static void columns_known(MySession *m) {
    m->reading = RD_ROWS;
    if (step_is_control(m)) return;
    db_results_columns(&m->results, m->cur_id, step_statement(m), m->col_names, m->col_types,
                       m->ncols);
}

static void on_row(MySession *m, Str p) {
    if (!my_decode_row(p, m->ncols, m->cells, m->nulls)) {
        protocol_error(m, "a row does not match its columns");
        return;
    }
    if (step_is_control(m)) return;
    ArenaMark scratch = scratch_begin(NULL);
    // Binary values are shown as PostgreSQL shows bytea: \x and hexadecimal.
    for (u32 i = 0; i < m->ncols; i++) {
        if (!m->col_binary[i] || m->nulls[i]) continue;
        Str v = m->cells[i];
        char *hex = arena_alloc_n(scratch.arena, char, v.len * 2 + 2);
        hex[0] = '\\';
        hex[1] = 'x';
        for (usize k = 0; k < v.len; k++) {
            static const char digits[] = "0123456789abcdef";
            hex[2 + 2 * k] = digits[(u8)v.ptr[k] >> 4];
            hex[3 + 2 * k] = digits[(u8)v.ptr[k] & 15];
        }
        m->cells[i] = (Str){hex, v.len * 2 + 2};
    }
    db_results_row(&m->results, m->cells, m->nulls);
    scratch_end(scratch);
}

static void on_answer(MySession *m, Str p) {
    if (!m->has_cur) {
        protocol_error(m, "a packet came with no statement running");
        return;
    }
    u8 first = p.len ? (u8)p.ptr[0] : 0;
    bool deprecate_eof = (m->caps & MY_CLIENT_DEPRECATE_EOF) != 0;
    switch (m->reading) {
    case RD_FIRST: {
        if (first == 0xff) {
            statement_error(m, p);
            return;
        }
        if (first == 0x00 && p.len >= 7) {
            MyOk ok;
            if (!my_decode_ok(p, &ok)) {
                protocol_error(m, "an OK message is malformed");
                return;
            }
            if (!step_is_control(m)) {
                ArenaMark scratch = scratch_begin(NULL);
                db_results_complete(&m->results, m->cur_id, step_statement(m),
                                    tag_of(m, scratch.arena, ok.affected, false), ok.affected,
                                    os_now_ns() - m->started_ns);
                scratch_end(scratch);
            }
            warnings_notice(m, ok.warnings);
            if (ok.status & MY_SERVER_MORE_RESULTS_EXISTS) return;
            step_over(m);
            return;
        }
        if (first == 0xfb) {
            // LOAD DATA LOCAL: the server asks for a file of this machine. Never: an empty
            // packet says there is none.
            send_packet(m, S(""));
            return;
        }
        usize at = 0;
        u64 count;
        bool null;
        if (!my_lenenc(p, &at, &count, &null) || null || at != p.len) {
            protocol_error(m, "a result does not say how many columns it has");
            return;
        }
        begin_columns(m, count);
        return;
    }
    case RD_COLUMNS: {
        MyColumn col;
        if (!my_decode_column(p, &col)) {
            protocol_error(m, "a column definition is malformed");
            return;
        }
        u32 i = m->cols_seen++;
        m->col_names[i] = str_dup(m->cols_arena, str_sub(col.name, 0, 1024));
        m->col_types[i] = my_type_oid(col.type, col.charset);
        m->col_binary[i] = m->col_types[i] == DB_OID_BYTEA;
        if (m->cols_seen == m->ncols) {
            if (deprecate_eof)
                columns_known(m);
            else
                m->reading = RD_COLUMNS_EOF;
        }
        return;
    }
    case RD_COLUMNS_EOF: {
        u16 warnings, status;
        if (!my_decode_eof(p, &warnings, &status)) {
            protocol_error(m, "the columns of a result do not end with EOF");
            return;
        }
        columns_known(m);
        return;
    }
    case RD_ROWS:
        if (first == 0xff) {
            statement_error(m, p);
            return;
        }
        if (my_is_eof(p, deprecate_eof)) {
            u16 warnings = 0, status = 0;
            if (deprecate_eof) {
                MyOk ok;
                if (!my_decode_ok(p, &ok)) {
                    protocol_error(m, "the end of a result is malformed");
                    return;
                }
                warnings = ok.warnings;
                status = ok.status;
            } else if (!my_decode_eof(p, &warnings, &status)) {
                protocol_error(m, "the end of a result is malformed");
                return;
            }
            result_over(m, status, warnings);
            return;
        }
        on_row(m, p);
        return;
    }
}

static void handle(MySession *m, Str p) {
    switch (m->phase) {
    case PH_GREETING:
        on_greeting(m, p);
        break;
    case PH_TLS:
        protocol_error(m, "bytes came before the TLS handshake");
        break;
    case PH_AUTH:
        on_auth(m, p);
        break;
    case PH_SETUP:
        on_setup(m, p);
        break;
    case PH_READY:
        on_answer(m, p);
        break;
    }
}

static void session_feed(void *s, const void *data, usize len) {
    MySession *m = s;
    if (m->state == PG_FAILED || m->state == PG_CLOSED) return;
    array_append(&m->in, (const u8 *)data, len);
    usize at = 0;
    while (m->state != PG_FAILED && m->state != PG_CLOSED) {
        usize used;
        int r = my_frames_read((Str){(const char *)m->in.items + at, m->in.len - at}, &m->seq,
                               &m->payload, &used);
        if (r == 0) break;
        if (r < 0) {
            protocol_error(m, "a packet is out of sequence");
            break;
        }
        at += used;
        handle(m, (Str){(const char *)m->payload.items, m->payload.len});
        if (m->phase == PH_TLS) break; // the rest, if any, is refused when TLS is up
    }
    if (at) {
        memmove(m->in.items, m->in.items + at, m->in.len - at);
        m->in.len -= at;
    }
    if (m->phase == PH_TLS && m->in.len)
        protocol_error(m, "unexpected bytes arrived before the TLS handshake");
}

static Str session_out(void *s) {
    MySession *m = s;
    return (Str){(const char *)m->out.items, m->out.len};
}

static void session_sent(void *s, usize n) {
    MySession *m = s;
    n = MIN(n, m->out.len);
    if (!n) return;               // nothing sent, and nothing may be allocated yet
    crypto_wipe(m->out.items, n); // sent bytes may hold a password
    memmove(m->out.items, m->out.items + n, m->out.len - n);
    m->out.len -= n;
}

static void session_eof(void *s, const char *why) {
    end_session(s, why, NULL);
}

static PgState session_state(const void *s) {
    return ((const MySession *)s)->state;
}

static bool session_next_event(void *s, PgEvent *out) {
    return db_results_next(&((MySession *)s)->results, out);
}

static void session_tick(void *s, u64 now_ns) {
    UNUSED(s);
    UNUSED(now_ns);
}

static u64 session_deadline(const void *s) {
    UNUSED(s);
    return 0;
}

static Str session_parameter(const void *s, const char *name) {
    const MySession *m = s;
    if (!strcmp(name, "server_version")) return str_from_cstr(m->version);
    if (!strcmp(name, "connection_id")) return str_from_cstr(m->connection_id);
    if (!strcmp(name, "default_transaction_read_only") && m->state != PG_STARTING)
        return m->opt.read_only ? S("on") : S("off");
    return S("");
}

static void session_terminate(void *s) {
    MySession *m = s;
    if (m->state == PG_FAILED || m->state == PG_CLOSED || m->quitting) return;
    m->quitting = true;
    if (m->phase != PH_READY) return;
    m->seq = 0;
    u8 quit = 0x01;
    send_packet(m, (Str){(const char *)&quit, 1});
}

const DbSessionOps k_mysql_session = {
    .open = session_open,
    .free = session_free,
    .start = session_start,
    .feed = session_feed,
    .out = session_out,
    .sent = session_sent,
    .eof = session_eof,
    .state = session_state,
    .next_event = session_next_event,
    .run = session_run,
    .fetch = session_fetch,
    .finish = session_finish,
    .tick = session_tick,
    .deadline = session_deadline,
    .parameter = session_parameter,
    .terminate = session_terminate,
    .tls_wanted = session_tls_wanted,
    .tls_done = session_tls_done,
};
