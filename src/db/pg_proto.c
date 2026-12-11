#include "db/pg_proto.h"

#include "base/base64.h"
#include "base/md5.h"
#include "base/secret.h"
#include "base/sha256.h"
#include "platform/os.h"

#include <stdio.h>
#include <string.h>

// --- building --------------------------------------------------------------------------

static void put_u8(ByteBuf *out, u8 v) {
    array_push(out, v);
}

static void put_u16(ByteBuf *out, u16 v) {
    u8 b[2] = {(u8)(v >> 8), (u8)v};
    array_append(out, b, 2);
}

static void put_u32(ByteBuf *out, u32 v) {
    u8 b[4] = {(u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v};
    array_append(out, b, 4);
}

static void put_bytes(ByteBuf *out, Str s) {
    array_append(out, (const u8 *)s.ptr, s.len);
}

// A string as the protocol writes it: its bytes and a NUL. A NUL inside would end it early on
// the server's side, so it ends here too.
static void put_cstr(ByteBuf *out, Str s) {
    usize n = 0;
    while (n < s.len && s.ptr[n]) n++;
    array_append(out, (const u8 *)s.ptr, n);
    put_u8(out, 0);
}

// Starts a message: its type, and room for the length, filled in by end().
static usize begin(ByteBuf *out, char type) {
    if (type) put_u8(out, (u8)type);
    usize at = out->len;
    put_u32(out, 0);
    return at;
}

static void end(ByteBuf *out, usize at) {
    u32 len = (u32)(out->len - at);
    out->items[at] = (u8)(len >> 24);
    out->items[at + 1] = (u8)(len >> 16);
    out->items[at + 2] = (u8)(len >> 8);
    out->items[at + 3] = (u8)len;
}

void pg_msg_ssl_request(ByteBuf *out) {
    usize at = begin(out, 0);
    put_u32(out, 80877103);
    end(out, at);
}

void pg_msg_startup(ByteBuf *out, const char *const *params) {
    usize at = begin(out, 0);
    put_u32(out, 3u << 16); // 3.0
    for (usize i = 0; params[i] && params[i + 1]; i += 2) {
        put_cstr(out, str_from_cstr(params[i]));
        put_cstr(out, str_from_cstr(params[i + 1]));
    }
    put_u8(out, 0);
    end(out, at);
}

void pg_msg_password(ByteBuf *out, Str password) {
    usize at = begin(out, 'p');
    put_cstr(out, password);
    end(out, at);
}

void pg_msg_sasl_initial(ByteBuf *out, Str mechanism, Str data) {
    usize at = begin(out, 'p');
    put_cstr(out, mechanism);
    put_u32(out, (u32)data.len);
    put_bytes(out, data);
    end(out, at);
}

void pg_msg_sasl_response(ByteBuf *out, Str data) {
    usize at = begin(out, 'p');
    put_bytes(out, data);
    end(out, at);
}

void pg_msg_query(ByteBuf *out, Str sql) {
    usize at = begin(out, 'Q');
    put_cstr(out, sql);
    end(out, at);
}

void pg_msg_parse(ByteBuf *out, Str statement, Str sql) {
    usize at = begin(out, 'P');
    put_cstr(out, statement);
    put_cstr(out, sql);
    put_u16(out, 0); // no types given: the server infers them
    end(out, at);
}

void pg_msg_bind(ByteBuf *out, Str portal, Str statement, const Str *values, const bool *nulls,
                 u32 count) {
    count = MIN(count, PG_MAX_PARAMS);
    usize at = begin(out, 'B');
    put_cstr(out, portal);
    put_cstr(out, statement);
    put_u16(out, 0); // every parameter in text
    put_u16(out, (u16)count);
    for (u32 i = 0; i < count; i++) {
        if (nulls && nulls[i]) {
            put_u32(out, 0xffffffffu);
            continue;
        }
        put_u32(out, (u32)values[i].len);
        put_bytes(out, values[i]);
    }
    put_u16(out, 0); // every result column in text
    end(out, at);
}

void pg_msg_describe(ByteBuf *out, char kind, Str name) {
    usize at = begin(out, 'D');
    put_u8(out, (u8)kind);
    put_cstr(out, name);
    end(out, at);
}

void pg_msg_execute(ByteBuf *out, Str portal, u32 max_rows) {
    usize at = begin(out, 'E');
    put_cstr(out, portal);
    put_u32(out, max_rows);
    end(out, at);
}

void pg_msg_flush(ByteBuf *out) {
    end(out, begin(out, 'H'));
}

void pg_msg_sync(ByteBuf *out) {
    end(out, begin(out, 'S'));
}

void pg_msg_close(ByteBuf *out, char kind, Str name) {
    usize at = begin(out, 'C');
    put_u8(out, (u8)kind);
    put_cstr(out, name);
    end(out, at);
}

void pg_msg_copy_fail(ByteBuf *out, Str reason) {
    usize at = begin(out, 'f');
    put_cstr(out, reason);
    end(out, at);
}

void pg_msg_terminate(ByteBuf *out) {
    end(out, begin(out, 'X'));
}

void pg_msg_cancel(ByteBuf *out, u32 pid, Str secret) {
    usize at = begin(out, 0);
    put_u32(out, 80877102);
    put_u32(out, pid);
    put_bytes(out, str_sub(secret, 0, 256));
    end(out, at);
}

// --- parsing ---------------------------------------------------------------------------

static u32 get_u32(const u8 *p) {
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

void pg_parser_init(PgParser *p) {
    memset(p, 0, sizeof *p);
}

void pg_parser_free(PgParser *p) {
    array_free(&p->buf);
    p->start = 0;
}

void pg_parser_feed(PgParser *p, const void *data, usize len) {
    if (p->failed || !len) return;
    // What was handed out is dropped once it is most of the buffer, so the buffer does not
    // grow with the length of the session.
    if (p->start && p->start >= p->buf.len / 2) {
        memmove(p->buf.items, p->buf.items + p->start, p->buf.len - p->start);
        p->buf.len -= p->start;
        p->start = 0;
    }
    array_append(&p->buf, (const u8 *)data, len);
}

usize pg_parser_pending(const PgParser *p) {
    return p->buf.len - p->start;
}

static int parser_fail(PgParser *p, const char *why) {
    p->failed = true;
    snprintf(p->error, sizeof p->error, "%s", why);
    return -1;
}

int pg_parser_next(PgParser *p, PgMsg *out) {
    if (p->failed) return -1;
    usize have = p->buf.len - p->start;
    if (have < 5) return 0;
    const u8 *m = p->buf.items + p->start;
    char type = (char)m[0];
    u32 len = get_u32(m + 1);
    // Every backend message type is a printable letter or digit.
    if (!((type >= 'A' && type <= 'Z') || (type >= 'a' && type <= 'z') ||
          (type >= '0' && type <= '9')))
        return parser_fail(p, "the server sent something that is not a protocol message");
    if (len < 4) return parser_fail(p, "the server sent a message with an impossible length");
    if (len > PG_MAX_MESSAGE)
        return parser_fail(p, "the server sent a message larger than 64 MB (a row that large is "
                              "not shown)");
    if (have < (usize)len + 1) return 0;
    out->type = type;
    out->body = (Str){(const char *)m + 5, len - 4};
    p->start += (usize)len + 1;
    return 1;
}

// Reading a body: every read checks what is left.
typedef struct Reader {
    const u8 *p;
    usize len, at;
    bool bad;
} Reader;

static Reader reader(Str body) {
    return (Reader){(const u8 *)body.ptr, body.len, 0, false};
}

static u32 read_u32(Reader *r) {
    if (r->bad || r->len - r->at < 4) {
        r->bad = true;
        return 0;
    }
    u32 v = get_u32(r->p + r->at);
    r->at += 4;
    return v;
}

static u16 read_u16(Reader *r) {
    if (r->bad || r->len - r->at < 2) {
        r->bad = true;
        return 0;
    }
    u16 v = (u16)(r->p[r->at] << 8 | r->p[r->at + 1]);
    r->at += 2;
    return v;
}

static u8 read_u8(Reader *r) {
    if (r->bad || r->at >= r->len) {
        r->bad = true;
        return 0;
    }
    return r->p[r->at++];
}

static Str read_cstr(Reader *r) {
    if (r->bad) return (Str){0};
    const u8 *nul = memchr(r->p + r->at, 0, r->len - r->at);
    if (!nul) {
        r->bad = true;
        return (Str){0};
    }
    Str s = {(const char *)r->p + r->at, (usize)(nul - (r->p + r->at))};
    r->at += s.len + 1;
    return s;
}

static Str read_rest(Reader *r) {
    Str s = {(const char *)r->p + r->at, r->len - r->at};
    r->at = r->len;
    return s;
}

bool pg_decode_auth(Str body, PgAuth *out) {
    Reader r = reader(body);
    out->code = read_u32(&r);
    out->data = read_rest(&r);
    return !r.bad;
}

bool pg_decode_parameter(Str body, Str *name, Str *value) {
    Reader r = reader(body);
    *name = read_cstr(&r);
    *value = read_cstr(&r);
    return !r.bad;
}

bool pg_decode_backend_key(Str body, u32 *pid, Str *secret) {
    Reader r = reader(body);
    *pid = read_u32(&r);
    *secret = read_rest(&r);
    return !r.bad && secret->len >= 4 && secret->len <= 256;
}

bool pg_decode_ready(Str body, char *status) {
    if (body.len != 1) return false;
    *status = body.ptr[0];
    return *status == 'I' || *status == 'T' || *status == 'E';
}

bool pg_decode_row_description(Str body, Arena *arena, PgColumn **columns, u32 *count) {
    Reader r = reader(body);
    u32 n = read_u16(&r);
    if (r.bad || n > PG_MAX_COLUMNS) return false;
    // Each column takes at least 19 bytes: a NUL and 18 of numbers.
    if ((usize)n * 19 > r.len - r.at) return false;
    PgColumn *cols = arena_alloc_n(arena, PgColumn, n ? n : 1);
    for (u32 i = 0; i < n; i++) {
        Str name = read_cstr(&r);
        cols[i].name = str_dup(arena, name);
        cols[i].table_oid = read_u32(&r);
        cols[i].attnum = read_u16(&r);
        cols[i].type_oid = read_u32(&r);
        cols[i].type_size = (i16)read_u16(&r);
        cols[i].type_mod = (i32)read_u32(&r);
        cols[i].format = read_u16(&r);
        if (r.bad) return false;
    }
    *columns = cols;
    *count = n;
    return r.at == r.len;
}

bool pg_decode_data_row(Str body, u32 count, Str *cells, bool *nulls) {
    Reader r = reader(body);
    u32 n = read_u16(&r);
    if (r.bad || n != count) return false;
    for (u32 i = 0; i < n; i++) {
        u32 len = read_u32(&r);
        if (r.bad) return false;
        if (len == 0xffffffffu) {
            nulls[i] = true;
            cells[i] = (Str){0};
            continue;
        }
        if (len > r.len - r.at) return false;
        nulls[i] = false;
        cells[i] = (Str){(const char *)r.p + r.at, len};
        r.at += len;
    }
    return r.at == r.len;
}

bool pg_decode_command_complete(Str body, Str *tag) {
    Reader r = reader(body);
    *tag = read_cstr(&r);
    return !r.bad;
}

bool pg_tag_rows(Str tag, u64 *rows) {
    usize i = tag.len;
    while (i > 0 && tag.ptr[i - 1] >= '0' && tag.ptr[i - 1] <= '9') i--;
    if (i == tag.len || i == 0 || tag.ptr[i - 1] != ' ' || tag.len - i > 19) return false;
    u64 v = 0;
    for (usize k = i; k < tag.len; k++) v = v * 10 + (u64)(tag.ptr[k] - '0');
    *rows = v;
    return true;
}

bool pg_decode_notice(Str body, PgNotice *out) {
    memset(out, 0, sizeof *out);
    Reader r = reader(body);
    Str localized = {0};
    for (;;) {
        u8 code = read_u8(&r);
        if (r.bad) return false;
        if (code == 0) break;
        Str value = read_cstr(&r);
        if (r.bad) return false;
        switch (code) {
        case 'S':
            localized = value;
            break;
        case 'V':
            out->severity = value;
            break;
        case 'C':
            out->code = value;
            break;
        case 'M':
            out->message = value;
            break;
        case 'D':
            out->detail = value;
            break;
        case 'H':
            out->hint = value;
            break;
        case 'W':
            out->where = value;
            break;
        case 's':
            out->schema = value;
            break;
        case 't':
            out->table = value;
            break;
        case 'c':
            out->column = value;
            break;
        case 'n':
            out->constraint = value;
            break;
        case 'P': {
            u32 v = 0;
            for (usize i = 0; i < value.len && i < 9; i++) {
                if (value.ptr[i] < '0' || value.ptr[i] > '9') {
                    v = 0;
                    break;
                }
                v = v * 10 + (u32)(value.ptr[i] - '0');
            }
            out->position = v;
            break;
        }
        default:
            break; // fields added in later versions are skipped
        }
    }
    if (!out->severity.len) out->severity = localized;
    return r.at == r.len;
}

bool pg_decode_negotiate(Str body, u32 *minor, u32 *unrecognised) {
    Reader r = reader(body);
    *minor = read_u32(&r);
    *unrecognised = read_u32(&r);
    if (r.bad || *unrecognised > 1000) return false;
    for (u32 i = 0; i < *unrecognised; i++) read_cstr(&r);
    return !r.bad && r.at == r.len;
}

// --- authentication ----------------------------------------------------------------------

void pg_md5_password(char out[36], Str user, Str password, const u8 salt[4]) {
    // "md5" || md5(md5(password || user) || salt), in hexadecimal at each step.
    Md5 m;
    u8 digest[16];
    char hex[33];
    md5_init(&m);
    md5_update(&m, password.ptr, password.len);
    md5_update(&m, user.ptr, user.len);
    md5_final(&m, digest);
    md5_hex(digest, hex);
    md5_init(&m);
    md5_update(&m, hex, 32);
    md5_update(&m, salt, 4);
    md5_final(&m, digest);
    memcpy(out, "md5", 3);
    md5_hex(digest, out + 3);
    crypto_wipe(&m, sizeof m);
    crypto_wipe(hex, sizeof hex);
    crypto_wipe(digest, sizeof digest);
}

Str pg_scram_first(PgScram *s, Arena *arena, Str user, const char *nonce) {
    memset(s, 0, sizeof *s);
    if (nonce) {
        snprintf(s->nonce, sizeof s->nonce, "%s", nonce);
    } else {
        u8 raw[18];
        os_random(raw, sizeof raw);
        ArenaMark scratch = scratch_begin(arena);
        Str enc = base64_encode(scratch.arena, (Str){(const char *)raw, sizeof raw});
        snprintf(s->nonce, sizeof s->nonce, "%.*s", STR_ARG(enc));
        scratch_end(scratch);
    }
    // A user name with ',' or '=' would need escaping; PostgreSQL ignores it anyway, so such a
    // name is simply left out.
    bool plain = str_find_char(user, ',') == STR_NPOS && str_find_char(user, '=') == STR_NPOS &&
                 user.len < 64;
    snprintf(s->first_bare, sizeof s->first_bare, "n=%.*s,r=%s", plain ? (int)user.len : 0,
             user.ptr ? user.ptr : "", s->nonce);
    s->step = 1;
    return str_fmt(arena, "n,,%s", s->first_bare);
}

// The value of "x=" in a SCRAM message, or false.
static bool scram_attr(Str msg, char key, Str *value) {
    usize i = 0;
    while (i < msg.len) {
        usize end_at = i;
        while (end_at < msg.len && msg.ptr[end_at] != ',') end_at++;
        if (end_at - i >= 2 && msg.ptr[i] == key && msg.ptr[i + 1] == '=') {
            *value = (Str){msg.ptr + i + 2, end_at - i - 2};
            return true;
        }
        i = end_at + 1;
    }
    return false;
}

static bool scram_fail(char *error, usize cap, const char *why) {
    snprintf(error, cap, "%s", why);
    return false;
}

bool pg_scram_final(PgScram *s, Arena *arena, Str server_first, Str password, Str *client_final,
                    char *error, usize error_cap) {
    if (s->step != 1) return scram_fail(error, error_cap, "SCRAM messages out of order");
    Str nonce, salt64, iter_text;
    if (!scram_attr(server_first, 'r', &nonce) || !scram_attr(server_first, 's', &salt64) ||
        !scram_attr(server_first, 'i', &iter_text))
        return scram_fail(error, error_cap, "the server's SCRAM message is malformed");
    Str ours = str_from_cstr(s->nonce);
    if (nonce.len <= ours.len || !str_starts_with(nonce, ours))
        return scram_fail(error, error_cap, "the server's SCRAM nonce does not extend ours");
    u32 iterations = 0;
    for (usize i = 0; i < iter_text.len; i++) {
        if (iter_text.ptr[i] < '0' || iter_text.ptr[i] > '9' || i >= 8)
            return scram_fail(error, error_cap, "the server's SCRAM iteration count is invalid");
        iterations = iterations * 10 + (u32)(iter_text.ptr[i] - '0');
    }
    if (iterations < 1 || iterations > 1000000)
        return scram_fail(error, error_cap, "the server's SCRAM iteration count is out of range");
    ArenaMark scratch = scratch_begin(arena);
    Str salt;
    if (!base64_decode(scratch.arena, salt64, &salt) || !salt.len) {
        scratch_end(scratch);
        return scram_fail(error, error_cap, "the server's SCRAM salt is not base64");
    }
    // RFC 5802: SaltedPassword = Hi(password, salt, i), ClientKey = HMAC(SaltedPassword,
    // "Client Key"), StoredKey = H(ClientKey), AuthMessage = client-first-bare + "," +
    // server-first + "," + client-final-without-proof, ClientProof = ClientKey XOR
    // HMAC(StoredKey, AuthMessage), ServerSignature = HMAC(HMAC(SaltedPassword, "Server Key"),
    // AuthMessage). "biws" is the base64 of the gs2 header "n,,": no channel binding.
    u8 salted[32], client_key[32], stored_key[32], server_key[32], signature[32], proof[32];
    pbkdf2_sha256(salted, password.ptr, password.len, salt.ptr, salt.len, iterations);
    hmac_sha256(client_key, salted, 32, "Client Key", 10);
    Sha256 h;
    sha256_init(&h);
    sha256_update(&h, client_key, 32);
    sha256_final(&h, stored_key);
    crypto_wipe(&h, sizeof h); // it took the client key in
    hmac_sha256(server_key, salted, 32, "Server Key", 10);
    Str without_proof = str_fmt(scratch.arena, "c=biws,r=%.*s", STR_ARG(nonce));
    Str auth = str_fmt(scratch.arena, "%s,%.*s,%.*s", s->first_bare, STR_ARG(server_first),
                       STR_ARG(without_proof));
    hmac_sha256(signature, stored_key, 32, auth.ptr, auth.len);
    for (int i = 0; i < 32; i++) proof[i] = client_key[i] ^ signature[i];
    hmac_sha256(s->server_signature, server_key, 32, auth.ptr, auth.len);
    Str proof64 = base64_encode(scratch.arena, (Str){(const char *)proof, 32});
    *client_final = str_fmt(arena, "%.*s,p=%.*s", STR_ARG(without_proof), STR_ARG(proof64));
    crypto_wipe(salted, 32);
    crypto_wipe(client_key, 32);
    crypto_wipe(stored_key, 32);
    crypto_wipe(server_key, 32);
    crypto_wipe(signature, 32);
    crypto_wipe(proof, 32);
    scratch_end(scratch);
    s->step = 2;
    return true;
}

bool pg_scram_verify(PgScram *s, Str server_final, char *error, usize error_cap) {
    if (s->step != 2) return scram_fail(error, error_cap, "SCRAM messages out of order");
    Str e, v;
    if (scram_attr(server_final, 'e', &e)) {
        snprintf(error, error_cap, "the server refused SCRAM authentication: %.*s",
                 (int)MIN(e.len, 80), e.ptr);
        return false;
    }
    if (!scram_attr(server_final, 'v', &v))
        return scram_fail(error, error_cap, "the server's final SCRAM message is malformed");
    ArenaMark scratch = scratch_begin(NULL);
    Str sig;
    bool ok = base64_decode(scratch.arena, v, &sig) && sig.len == 32 &&
              crypto_equal(sig.ptr, s->server_signature, 32);
    scratch_end(scratch);
    if (!ok)
        return scram_fail(error, error_cap,
                          "the server could not prove it knows the password (SCRAM signature)");
    s->step = 3;
    return true;
}

void pg_scram_wipe(PgScram *s) {
    crypto_wipe(s, sizeof *s);
}
