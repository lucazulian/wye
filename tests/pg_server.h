// What a PostgreSQL server sends, built by hand for the tests and tests/fake_pg.c: backend
// messages, and the server's side of SCRAM-SHA-256 (RFC 5802) so a client's proof can be
// checked for real. Not part of Wye: a client never needs to say these things.
#ifndef WYE_TEST_PG_SERVER_H
#define WYE_TEST_PG_SERVER_H

#include "base/array.h"
#include "base/base64.h"
#include "base/secret.h"
#include "base/sha256.h"
#include "base/str.h"

#include <stdio.h>
#include <string.h>

static inline void be_u32(ByteBuf *b, u32 v) {
    u8 x[4] = {(u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v};
    array_append(b, x, 4);
}

static inline void be_u16(ByteBuf *b, u16 v) {
    u8 x[2] = {(u8)(v >> 8), (u8)v};
    array_append(b, x, 2);
}

static inline void be_cstr(ByteBuf *b, const char *s) {
    array_append(b, (const u8 *)s, strlen(s) + 1);
}

// Starts a message; be_end fills in its length.
static inline usize be_begin(ByteBuf *b, char type) {
    array_push(b, (u8)type);
    usize at = b->len;
    be_u32(b, 0);
    return at;
}

static inline void be_end(ByteBuf *b, usize at) {
    u32 len = (u32)(b->len - at);
    b->items[at] = (u8)(len >> 24);
    b->items[at + 1] = (u8)(len >> 16);
    b->items[at + 2] = (u8)(len >> 8);
    b->items[at + 3] = (u8)len;
}

// A message with no body: '1' ParseComplete, '2' BindComplete, '3' CloseComplete,
// 'n' NoData, 's' PortalSuspended, 'I' EmptyQueryResponse, 'c' CopyDone.
static inline void be_empty(ByteBuf *b, char type) {
    be_end(b, be_begin(b, type));
}

static inline void be_auth(ByteBuf *b, u32 code, const void *data, usize len) {
    usize at = be_begin(b, 'R');
    be_u32(b, code);
    if (len) array_append(b, (const u8 *)data, len);
    be_end(b, at);
}

static inline void be_param(ByteBuf *b, const char *name, const char *value) {
    usize at = be_begin(b, 'S');
    be_cstr(b, name);
    be_cstr(b, value);
    be_end(b, at);
}

static inline void be_key(ByteBuf *b, u32 pid, u32 secret) {
    usize at = be_begin(b, 'K');
    be_u32(b, pid);
    be_u32(b, secret);
    be_end(b, at);
}

static inline void be_ready(ByteBuf *b, char status) {
    usize at = be_begin(b, 'Z');
    array_push(b, (u8)status);
    be_end(b, at);
}

// Columns all of type text (25), as from no table.
static inline void be_columns(ByteBuf *b, const char *const *names, u32 n) {
    usize at = be_begin(b, 'T');
    be_u16(b, (u16)n);
    for (u32 i = 0; i < n; i++) {
        be_cstr(b, names[i]);
        be_u32(b, 0);
        be_u16(b, 0);
        be_u32(b, 25);
        be_u16(b, 0xffff);
        be_u32(b, 0xffffffffu);
        be_u16(b, 0);
    }
    be_end(b, at);
}

// NULL cells are SQL NULL.
static inline void be_row(ByteBuf *b, const char *const *cells, u32 n) {
    usize at = be_begin(b, 'D');
    be_u16(b, (u16)n);
    for (u32 i = 0; i < n; i++) {
        if (!cells[i]) {
            be_u32(b, 0xffffffffu);
            continue;
        }
        u32 len = (u32)strlen(cells[i]);
        be_u32(b, len);
        array_append(b, (const u8 *)cells[i], len);
    }
    be_end(b, at);
}

static inline void be_complete(ByteBuf *b, const char *tag) {
    usize at = be_begin(b, 'C');
    be_cstr(b, tag);
    be_end(b, at);
}

// 'E' or 'N'. position 0: none.
static inline void be_notice(ByteBuf *b, char type, const char *severity, const char *code,
                             const char *message, u32 position) {
    usize at = be_begin(b, type);
    array_push(b, 'S');
    be_cstr(b, severity);
    array_push(b, 'V');
    be_cstr(b, severity);
    array_push(b, 'C');
    be_cstr(b, code);
    array_push(b, 'M');
    be_cstr(b, message);
    if (position) {
        char p[16];
        snprintf(p, sizeof p, "%u", position);
        array_push(b, 'P');
        be_cstr(b, p);
    }
    array_push(b, 0);
    be_end(b, at);
}

// --- the server's side of SCRAM-SHA-256 --------------------------------------------------

typedef struct ScramServer {
    char salt64[64];
    u32 iterations;
    u8 stored_key[32], server_key[32];
    char client_first_bare[256], server_first[512];
    char nonce[160];
} ScramServer;

// What the server stores for a password (salt is raw bytes).
static inline void scram_server_init(ScramServer *s, const char *password, const u8 *salt,
                                     usize salt_len, u32 iterations) {
    memset(s, 0, sizeof *s);
    u8 salted[32], client_key[32];
    pbkdf2_sha256(salted, password, strlen(password), salt, salt_len, iterations);
    hmac_sha256(client_key, salted, 32, "Client Key", 10);
    Sha256 h;
    sha256_init(&h);
    sha256_update(&h, client_key, 32);
    sha256_final(&h, s->stored_key);
    hmac_sha256(s->server_key, salted, 32, "Server Key", 10);
    ArenaMark scratch = scratch_begin(NULL);
    Str enc = base64_encode(scratch.arena, (Str){(const char *)salt, salt_len});
    snprintf(s->salt64, sizeof s->salt64, "%.*s", STR_ARG(enc));
    scratch_end(scratch);
    s->iterations = iterations;
}

static inline bool scram_attr_of(Str msg, char key, Str *value) {
    usize i = 0;
    while (i < msg.len) {
        usize end = i;
        while (end < msg.len && msg.ptr[end] != ',') end++;
        if (end - i >= 2 && msg.ptr[i] == key && msg.ptr[i + 1] == '=') {
            *value = (Str){msg.ptr + i + 2, end - i - 2};
            return true;
        }
        i = end + 1;
    }
    return false;
}

// The client-first-message (with its "n,," header) -> the server-first-message.
static inline bool scram_server_first(ScramServer *s, Str client_first, char *out, usize cap) {
    if (!str_starts_with(client_first, S("n,,"))) return false;
    Str bare = str_sub(client_first, 3, client_first.len);
    Str nonce;
    if (!scram_attr_of(bare, 'r', &nonce) || bare.len >= sizeof s->client_first_bare) return false;
    snprintf(s->client_first_bare, sizeof s->client_first_bare, "%.*s", STR_ARG(bare));
    snprintf(s->nonce, sizeof s->nonce, "%.*sSERVERPART", STR_ARG(nonce));
    snprintf(s->server_first, sizeof s->server_first, "r=%s,s=%s,i=%u", s->nonce, s->salt64,
             s->iterations);
    snprintf(out, cap, "%s", s->server_first);
    return true;
}

// The client-final-message -> the server-final-message, or false when the proof is wrong.
static inline bool scram_server_final(ScramServer *s, Str client_final, char *out, usize cap) {
    Str proof64, nonce;
    if (!scram_attr_of(client_final, 'p', &proof64) || !scram_attr_of(client_final, 'r', &nonce))
        return false;
    if (!str_eq(nonce, str_from_cstr(s->nonce))) return false;
    usize without = (usize)(proof64.ptr - client_final.ptr);
    if (without < 3) return false;
    Str final_without_proof = {client_final.ptr, without - 3}; // drop ",p="
    ArenaMark scratch = scratch_begin(NULL);
    Str auth = str_fmt(scratch.arena, "%s,%s,%.*s", s->client_first_bare, s->server_first,
                       STR_ARG(final_without_proof));
    u8 signature[32], client_key[32], check[32];
    hmac_sha256(signature, s->stored_key, 32, auth.ptr, auth.len);
    Str proof;
    bool ok = base64_decode(scratch.arena, proof64, &proof) && proof.len == 32;
    if (ok) {
        for (int i = 0; i < 32; i++) client_key[i] = (u8)proof.ptr[i] ^ signature[i];
        Sha256 h;
        sha256_init(&h);
        sha256_update(&h, client_key, 32);
        sha256_final(&h, check);
        ok = crypto_equal(check, s->stored_key, 32);
    }
    if (ok) {
        u8 server_sig[32];
        hmac_sha256(server_sig, s->server_key, 32, auth.ptr, auth.len);
        Str enc = base64_encode(scratch.arena, (Str){(const char *)server_sig, 32});
        snprintf(out, cap, "v=%.*s", STR_ARG(enc));
    }
    scratch_end(scratch);
    return ok;
}

#endif
