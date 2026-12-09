// FIPS 180-4; HMAC (RFC 2104), HKDF (RFC 5869) and PBKDF2 (RFC 8018) on top of it.
#include "base/sha256.h"

#include "base/secret.h"

#include <string.h>

static const u32 K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static u32 ror(u32 x, u32 n) {
    return x >> n | x << (32 - n);
}

static void compress(u32 h[8], const u8 *p) {
    u32 w[64];
    for (int i = 0; i < 16; i++)
        w[i] =
            (u32)p[i * 4] << 24 | (u32)p[i * 4 + 1] << 16 | (u32)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        u32 a = w[i - 15], b = w[i - 2];
        w[i] = w[i - 16] + (ror(a, 7) ^ ror(a, 18) ^ a >> 3) + w[i - 7] +
               (ror(b, 17) ^ ror(b, 19) ^ b >> 10);
    }
    u32 v[8];
    memcpy(v, h, sizeof v);
    for (int i = 0; i < 64; i++) {
        u32 t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) +
                 ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
        u32 t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) +
                 ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 7 * sizeof *v);
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
}

void sha256_init(Sha256 *s) {
    static const u32 start[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->state, start, sizeof start);
    s->length = 0;
}

void sha256_update(Sha256 *s, const void *data, usize len) {
    const u8 *p = data;
    while (len) {
        usize used = s->length % 64, n = MIN(len, 64 - used);
        memcpy(s->block + used, p, n);
        s->length += n;
        p += n;
        len -= n;
        if (used + n == 64) compress(s->state, s->block);
    }
}

static void sha256_pad(Sha256 *s) {
    u64 bits = s->length * 8;
    u8 one = 0x80, zero = 0, size[8];
    for (int i = 0; i < 8; i++) size[i] = (u8)(bits >> (56 - i * 8));
    sha256_update(s, &one, 1);
    while (s->length % 64 != 56) sha256_update(s, &zero, 1);
    sha256_update(s, size, 8);
}

void sha256_final(Sha256 *s, u8 out[32]) {
    sha256_pad(s);
    for (int i = 0; i < 32; i++) out[i] = (u8)(s->state[i / 4] >> (24 - i % 4 * 8));
}

void sha256_finish(Sha256 *s, char hex[65]) {
    sha256_pad(s);
    for (int i = 0; i < 64; i++)
        hex[i] = "0123456789abcdef"[s->state[i / 8] >> (28 - i % 8 * 4) & 15];
    hex[64] = 0;
}

// --- HMAC, HKDF and PBKDF2 ------------------------------------------------------

typedef struct Hmac {
    Sha256 inner, outer;
} Hmac;

static void hmac_init(Hmac *h, const void *key, usize key_len) {
    u8 block[64] = {0}, pad[64];
    if (key_len > 64) {
        Sha256 s;
        sha256_init(&s);
        sha256_update(&s, key, key_len);
        sha256_final(&s, block);
    } else if (key_len) {
        memcpy(block, key, key_len);
    }
    for (int i = 0; i < 64; i++) pad[i] = block[i] ^ 0x36;
    sha256_init(&h->inner);
    sha256_update(&h->inner, pad, 64);
    for (int i = 0; i < 64; i++) pad[i] = block[i] ^ 0x5c;
    sha256_init(&h->outer);
    sha256_update(&h->outer, pad, 64);
    crypto_wipe(block, sizeof block);
    crypto_wipe(pad, sizeof pad);
}

static void hmac_final(Hmac *h, u8 out[32]) {
    u8 digest[32];
    sha256_final(&h->inner, digest);
    sha256_update(&h->outer, digest, 32);
    sha256_final(&h->outer, out);
}

void hmac_sha256(u8 out[32], const void *key, usize key_len, const void *data, usize len) {
    Hmac h;
    hmac_init(&h, key, key_len);
    if (len) sha256_update(&h.inner, data, len);
    hmac_final(&h, out);
}

void hkdf_sha256(u8 *out, usize out_len, const void *salt, usize salt_len, const void *ikm,
                 usize ikm_len, const void *info, usize info_len) {
    ASSERT(out_len <= 255 * 32);
    u8 prk[32], block[32];
    hmac_sha256(prk, salt, salt_len, ikm, ikm_len);
    usize done = 0;
    for (u8 n = 1; done < out_len; n++) {
        Hmac h;
        hmac_init(&h, prk, 32);
        if (n > 1) sha256_update(&h.inner, block, 32);
        if (info_len) sha256_update(&h.inner, info, info_len);
        sha256_update(&h.inner, &n, 1);
        hmac_final(&h, block);
        usize take = MIN(out_len - done, 32);
        memcpy(out + done, block, take);
        done += take;
    }
    crypto_wipe(prk, sizeof prk);
    crypto_wipe(block, sizeof block);
}

void pbkdf2_sha256(u8 out[32], const void *password, usize password_len, const void *salt,
                   usize salt_len, u32 iterations) {
    // One block of output is all SCRAM-SHA-256 needs: U1 = HMAC(P, S || INT(1)), then each
    // U(i) = HMAC(P, U(i-1)), and the result is their exclusive or. The keyed state is
    // computed once and copied for every round, which is most of the time saved.
    Hmac keyed, h;
    hmac_init(&keyed, password, password_len);
    u8 u[32];
    static const u8 one[4] = {0, 0, 0, 1};
    h = keyed;
    if (salt_len) sha256_update(&h.inner, salt, salt_len);
    sha256_update(&h.inner, one, 4);
    hmac_final(&h, u);
    memcpy(out, u, 32);
    for (u32 i = 1; i < iterations; i++) {
        h = keyed;
        sha256_update(&h.inner, u, 32);
        hmac_final(&h, u);
        for (int k = 0; k < 32; k++) out[k] ^= u[k];
    }
    crypto_wipe(&keyed, sizeof keyed);
    crypto_wipe(&h, sizeof h);
    crypto_wipe(u, sizeof u);
}
