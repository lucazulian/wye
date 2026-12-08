#include "collab/crypto.h"

#include "base/sha256.h"

#include <stdlib.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/random.h>
#endif

void crypto_random(void *out, usize len) {
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    arc4random_buf(out, len);
#else
    u8 *p = out;
    while (len) {
        usize n = MIN(len, 256);
        ASSERT(getentropy(p, n) == 0);
        p += n;
        len -= n;
    }
#endif
}

bool crypto_equal(const void *a, const void *b, usize len) {
    const volatile u8 *x = a, *y = b;
    u8 diff = 0;
    for (usize i = 0; i < len; i++) diff |= x[i] ^ y[i];
    return diff == 0;
}

void crypto_wipe(void *p, usize len) {
    volatile u8 *b = p;
    while (len--) *b++ = 0;
}

// --- X25519 ---------------------------------------------------------------------
// Field elements are five 51-bit limbs; products go through 128 bits.

typedef struct Fe {
    u64 v[5];
} Fe;

#define MASK51 ((1ull << 51) - 1)

static u64 load64(const u8 *p) {
    u64 x = 0;
    for (int i = 7; i >= 0; i--) x = x << 8 | p[i];
    return x;
}

static void fe_from_bytes(Fe *h, const u8 s[32]) {
    h->v[0] = load64(s) & MASK51;
    h->v[1] = (load64(s + 6) >> 3) & MASK51;
    h->v[2] = (load64(s + 12) >> 6) & MASK51;
    h->v[3] = (load64(s + 19) >> 1) & MASK51;
    h->v[4] = (load64(s + 24) >> 12) & MASK51; // drops the top bit, as the RFC says
}

static void fe_carry(Fe *h) {
    for (int round = 0; round < 2; round++) {
        for (int i = 0; i < 4; i++) {
            h->v[i + 1] += h->v[i] >> 51;
            h->v[i] &= MASK51;
        }
        h->v[0] += 19 * (h->v[4] >> 51);
        h->v[4] &= MASK51;
    }
}

static void fe_to_bytes(u8 s[32], const Fe *f) {
    Fe h = *f;
    fe_carry(&h);
    // h is below 2^255 + small: subtract p when h >= p, in constant time.
    u64 q = (h.v[0] + 19) >> 51;
    q = (h.v[1] + q) >> 51;
    q = (h.v[2] + q) >> 51;
    q = (h.v[3] + q) >> 51;
    q = (h.v[4] + q) >> 51;
    h.v[0] += 19 * q;
    for (int i = 0; i < 4; i++) {
        h.v[i + 1] += h.v[i] >> 51;
        h.v[i] &= MASK51;
    }
    h.v[4] &= MASK51;
    u64 w[4] = {h.v[0] | h.v[1] << 51, h.v[1] >> 13 | h.v[2] << 38, h.v[2] >> 26 | h.v[3] << 25,
                h.v[3] >> 39 | h.v[4] << 12};
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 8; k++) s[i * 8 + k] = (u8)(w[i] >> (8 * k));
}

static void fe_add(Fe *h, const Fe *f, const Fe *g) {
    for (int i = 0; i < 5; i++) h->v[i] = f->v[i] + g->v[i];
}

// f - g, with 2p added first so that no limb goes below zero.
static void fe_sub(Fe *h, const Fe *f, const Fe *g) {
    h->v[0] = f->v[0] + 0xfffffffffffdaull - g->v[0];
    for (int i = 1; i < 5; i++) h->v[i] = f->v[i] + 0xffffffffffffeull - g->v[i];
    fe_carry(h);
}

static void fe_mul(Fe *h, const Fe *f, const Fe *g) {
    u64 f0 = f->v[0], f1 = f->v[1], f2 = f->v[2], f3 = f->v[3], f4 = f->v[4];
    u64 g0 = g->v[0], g1 = g->v[1], g2 = g->v[2], g3 = g->v[3], g4 = g->v[4];
    u64 g1_19 = g1 * 19, g2_19 = g2 * 19, g3_19 = g3 * 19, g4_19 = g4 * 19;
    u128 r0 = (u128)f0 * g0 + (u128)f1 * g4_19 + (u128)f2 * g3_19 + (u128)f3 * g2_19 +
              (u128)f4 * g1_19;
    u128 r1 =
        (u128)f0 * g1 + (u128)f1 * g0 + (u128)f2 * g4_19 + (u128)f3 * g3_19 + (u128)f4 * g2_19;
    u128 r2 = (u128)f0 * g2 + (u128)f1 * g1 + (u128)f2 * g0 + (u128)f3 * g4_19 + (u128)f4 * g3_19;
    u128 r3 = (u128)f0 * g3 + (u128)f1 * g2 + (u128)f2 * g1 + (u128)f3 * g0 + (u128)f4 * g4_19;
    u128 r4 = (u128)f0 * g4 + (u128)f1 * g3 + (u128)f2 * g2 + (u128)f3 * g1 + (u128)f4 * g0;
    r1 += (u64)(r0 >> 51);
    r2 += (u64)(r1 >> 51);
    r3 += (u64)(r2 >> 51);
    r4 += (u64)(r3 >> 51);
    u64 c = (u64)(r4 >> 51);
    h->v[0] = ((u64)r0 & MASK51) + c * 19;
    h->v[1] = (u64)r1 & MASK51;
    h->v[2] = (u64)r2 & MASK51;
    h->v[3] = (u64)r3 & MASK51;
    h->v[4] = (u64)r4 & MASK51;
    h->v[1] += h->v[0] >> 51;
    h->v[0] &= MASK51;
}

static void fe_sq(Fe *h, const Fe *f) {
    fe_mul(h, f, f);
}

static void fe_mul_small(Fe *h, const Fe *f, u64 n) {
    u128 c = 0;
    for (int i = 0; i < 5; i++) {
        c += (u128)f->v[i] * n;
        h->v[i] = (u64)c & MASK51;
        c >>= 51;
    }
    h->v[0] += (u64)c * 19;
}

// Swaps when bit is 1, without a branch.
static void fe_cswap(Fe *a, Fe *b, u64 bit) {
    u64 mask = 0 - bit;
    for (int i = 0; i < 5; i++) {
        u64 t = mask & (a->v[i] ^ b->v[i]);
        a->v[i] ^= t;
        b->v[i] ^= t;
    }
}

// z^(p-2), the inverse.
static void fe_invert(Fe *out, const Fe *z) {
    Fe t0, t1, t2, t3;
    fe_sq(&t0, z);
    fe_sq(&t1, &t0);
    fe_sq(&t1, &t1);
    fe_mul(&t1, z, &t1);
    fe_mul(&t0, &t0, &t1);
    fe_sq(&t2, &t0);
    fe_mul(&t1, &t1, &t2);
    fe_sq(&t2, &t1);
    for (int i = 1; i < 5; i++) fe_sq(&t2, &t2);
    fe_mul(&t1, &t2, &t1);
    fe_sq(&t2, &t1);
    for (int i = 1; i < 10; i++) fe_sq(&t2, &t2);
    fe_mul(&t2, &t2, &t1);
    fe_sq(&t3, &t2);
    for (int i = 1; i < 20; i++) fe_sq(&t3, &t3);
    fe_mul(&t2, &t3, &t2);
    fe_sq(&t2, &t2);
    for (int i = 1; i < 10; i++) fe_sq(&t2, &t2);
    fe_mul(&t1, &t2, &t1);
    fe_sq(&t2, &t1);
    for (int i = 1; i < 50; i++) fe_sq(&t2, &t2);
    fe_mul(&t2, &t2, &t1);
    fe_sq(&t3, &t2);
    for (int i = 1; i < 100; i++) fe_sq(&t3, &t3);
    fe_mul(&t2, &t3, &t2);
    fe_sq(&t2, &t2);
    for (int i = 1; i < 50; i++) fe_sq(&t2, &t2);
    fe_mul(&t1, &t2, &t1);
    fe_sq(&t1, &t1);
    for (int i = 1; i < 5; i++) fe_sq(&t1, &t1);
    fe_mul(out, &t1, &t0);
}

// The Montgomery ladder of RFC 7748, section 5.
bool x25519(u8 out[32], const u8 scalar[32], const u8 point[32]) {
    u8 k[32];
    memcpy(k, scalar, 32);
    k[0] &= 248;
    k[31] &= 127;
    k[31] |= 64;
    Fe x1, x2 = {{1, 0, 0, 0, 0}}, z2 = {{0}}, x3, z3 = {{1, 0, 0, 0, 0}};
    fe_from_bytes(&x1, point);
    x3 = x1;
    u64 swap = 0;
    for (int t = 254; t >= 0; t--) {
        u64 bit = (k[t / 8] >> (t % 8)) & 1;
        swap ^= bit;
        fe_cswap(&x2, &x3, swap);
        fe_cswap(&z2, &z3, swap);
        swap = bit;
        Fe a, aa, b, bb, e, c, d, da, cb, t0;
        fe_add(&a, &x2, &z2);
        fe_sq(&aa, &a);
        fe_sub(&b, &x2, &z2);
        fe_sq(&bb, &b);
        fe_sub(&e, &aa, &bb);
        fe_add(&c, &x3, &z3);
        fe_sub(&d, &x3, &z3);
        fe_mul(&da, &d, &a);
        fe_mul(&cb, &c, &b);
        fe_add(&t0, &da, &cb);
        fe_sq(&x3, &t0);
        fe_sub(&t0, &da, &cb);
        fe_sq(&t0, &t0);
        fe_mul(&z3, &x1, &t0);
        fe_mul(&x2, &aa, &bb);
        fe_mul_small(&t0, &e, 121665);
        fe_add(&t0, &aa, &t0);
        fe_mul(&z2, &e, &t0);
    }
    fe_cswap(&x2, &x3, swap);
    fe_cswap(&z2, &z3, swap);
    fe_invert(&z2, &z2);
    fe_mul(&x2, &x2, &z2);
    fe_to_bytes(out, &x2);
    crypto_wipe(k, sizeof k);
    u8 zero[32] = {0};
    return !crypto_equal(out, zero, 32);
}

void x25519_public(u8 out[32], const u8 scalar[32]) {
    u8 base[32] = {9};
    x25519(out, scalar, base);
}

// --- HMAC and HKDF --------------------------------------------------------------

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

// --- ChaCha20 -------------------------------------------------------------------

static u32 load32(const u8 *p) {
    return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static u32 rotl(u32 x, int n) {
    return x << n | x >> (32 - n);
}

#define QUARTER(a, b, c, d)                                                                        \
    (a += b, d = rotl(d ^ a, 16), c += d, b = rotl(b ^ c, 12), a += b, d = rotl(d ^ a, 8), c += d, \
     b = rotl(b ^ c, 7))

static void chacha20_block(u8 out[64], const u8 key[32], const u8 nonce[12], u32 counter) {
    u32 s[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574}, x[16];
    for (int i = 0; i < 8; i++) s[4 + i] = load32(key + 4 * i);
    s[12] = counter;
    for (int i = 0; i < 3; i++) s[13 + i] = load32(nonce + 4 * i);
    memcpy(x, s, sizeof x);
    for (int i = 0; i < 10; i++) {
        QUARTER(x[0], x[4], x[8], x[12]);
        QUARTER(x[1], x[5], x[9], x[13]);
        QUARTER(x[2], x[6], x[10], x[14]);
        QUARTER(x[3], x[7], x[11], x[15]);
        QUARTER(x[0], x[5], x[10], x[15]);
        QUARTER(x[1], x[6], x[11], x[12]);
        QUARTER(x[2], x[7], x[8], x[13]);
        QUARTER(x[3], x[4], x[9], x[14]);
    }
    for (int i = 0; i < 16; i++) {
        u32 v = x[i] + s[i];
        out[4 * i] = (u8)v;
        out[4 * i + 1] = (u8)(v >> 8);
        out[4 * i + 2] = (u8)(v >> 16);
        out[4 * i + 3] = (u8)(v >> 24);
    }
}

void chacha20_xor(u8 *data, usize len, const u8 key[32], const u8 nonce[12], u32 counter) {
    u8 block[64];
    for (usize pos = 0; pos < len; pos += 64, counter++) {
        chacha20_block(block, key, nonce, counter);
        usize n = MIN(len - pos, 64);
        for (usize i = 0; i < n; i++) data[pos + i] ^= block[i];
    }
    crypto_wipe(block, sizeof block);
}

// --- Poly1305 -------------------------------------------------------------------
// The accumulator is three 44/44/42-bit limbs (after poly1305-donna).

typedef struct Poly {
    u64 r[3], h[3], pad[2];
    u8 buf[16];
    usize used;
} Poly;

static void poly_init(Poly *p, const u8 key[32]) {
    u64 t0 = load64(key), t1 = load64(key + 8);
    p->r[0] = t0 & 0xffc0fffffffull;
    p->r[1] = ((t0 >> 44) | (t1 << 20)) & 0xfffffc0ffffull;
    p->r[2] = (t1 >> 24) & 0x00ffffffc0full;
    p->h[0] = p->h[1] = p->h[2] = 0;
    p->pad[0] = load64(key + 16);
    p->pad[1] = load64(key + 24);
    p->used = 0;
}

static void poly_blocks(Poly *p, const u8 *m, usize len, u64 hibit) {
    u64 r0 = p->r[0], r1 = p->r[1], r2 = p->r[2];
    u64 h0 = p->h[0], h1 = p->h[1], h2 = p->h[2];
    u64 s1 = r1 * (5 << 2), s2 = r2 * (5 << 2);
    while (len >= 16) {
        u64 t0 = load64(m), t1 = load64(m + 8);
        h0 += t0 & 0xfffffffffffull;
        h1 += ((t0 >> 44) | (t1 << 20)) & 0xfffffffffffull;
        h2 += ((t1 >> 24) & 0x3ffffffffffull) | hibit;
        u128 d0 = (u128)h0 * r0 + (u128)h1 * s2 + (u128)h2 * s1;
        u128 d1 = (u128)h0 * r1 + (u128)h1 * r0 + (u128)h2 * s2;
        u128 d2 = (u128)h0 * r2 + (u128)h1 * r1 + (u128)h2 * r0;
        u64 c = (u64)(d0 >> 44);
        h0 = (u64)d0 & 0xfffffffffffull;
        d1 += c;
        c = (u64)(d1 >> 44);
        h1 = (u64)d1 & 0xfffffffffffull;
        d2 += c;
        c = (u64)(d2 >> 42);
        h2 = (u64)d2 & 0x3ffffffffffull;
        h0 += c * 5;
        c = h0 >> 44;
        h0 &= 0xfffffffffffull;
        h1 += c;
        m += 16;
        len -= 16;
    }
    p->h[0] = h0;
    p->h[1] = h1;
    p->h[2] = h2;
}

static void poly_update(Poly *p, const u8 *m, usize len) {
    if (!len) return;
    if (p->used) {
        usize n = MIN(16 - p->used, len);
        memcpy(p->buf + p->used, m, n);
        p->used += n;
        m += n;
        len -= n;
        if (p->used < 16) return;
        poly_blocks(p, p->buf, 16, 1ull << 40);
        p->used = 0;
    }
    usize whole = len & ~(usize)15;
    poly_blocks(p, m, whole, 1ull << 40);
    if (len - whole) memcpy(p->buf, m + whole, len - whole);
    p->used = len - whole;
}

static void poly_finish(Poly *p, u8 tag[16]) {
    if (p->used) {
        p->buf[p->used] = 1;
        for (usize i = p->used + 1; i < 16; i++) p->buf[i] = 0;
        poly_blocks(p, p->buf, 16, 0);
    }
    u64 h0 = p->h[0], h1 = p->h[1], h2 = p->h[2], c;
    c = h1 >> 44, h1 &= 0xfffffffffffull;
    h2 += c, c = h2 >> 42, h2 &= 0x3ffffffffffull;
    h0 += c * 5, c = h0 >> 44, h0 &= 0xfffffffffffull;
    h1 += c, c = h1 >> 44, h1 &= 0xfffffffffffull;
    h2 += c, c = h2 >> 42, h2 &= 0x3ffffffffffull;
    h0 += c * 5, c = h0 >> 44, h0 &= 0xfffffffffffull;
    h1 += c;
    // h - p, kept when h >= p.
    u64 g0 = h0 + 5;
    c = g0 >> 44, g0 &= 0xfffffffffffull;
    u64 g1 = h1 + c;
    c = g1 >> 44, g1 &= 0xfffffffffffull;
    u64 g2 = h2 + c - (1ull << 42);
    u64 keep_g = (g2 >> 63) - 1; // all ones when there was no borrow
    h0 = (h0 & ~keep_g) | (g0 & keep_g);
    h1 = (h1 & ~keep_g) | (g1 & keep_g);
    h2 = (h2 & ~keep_g) | (g2 & keep_g);
    u64 t0 = p->pad[0], t1 = p->pad[1];
    h0 += t0 & 0xfffffffffffull;
    c = h0 >> 44, h0 &= 0xfffffffffffull;
    h1 += (((t0 >> 44) | (t1 << 20)) & 0xfffffffffffull) + c;
    c = h1 >> 44, h1 &= 0xfffffffffffull;
    h2 += ((t1 >> 24) & 0x3ffffffffffull) + c;
    h2 &= 0x3ffffffffffull;
    u64 lo = h0 | (h1 << 44), hi = (h1 >> 20) | (h2 << 24);
    for (int i = 0; i < 8; i++) {
        tag[i] = (u8)(lo >> (8 * i));
        tag[8 + i] = (u8)(hi >> (8 * i));
    }
    crypto_wipe(p, sizeof *p);
}

void poly1305(u8 tag[16], const u8 *data, usize len, const u8 key[32]) {
    Poly p;
    poly_init(&p, key);
    poly_update(&p, data, len);
    poly_finish(&p, tag);
}

// --- AEAD (RFC 8439, section 2.8) -----------------------------------------------

static void aead_tag(u8 tag[16], const u8 *ct, usize len, const u8 *aad, usize aad_len,
                     const u8 key[32], const u8 nonce[12]) {
    u8 otk[64] = {0}, zero[16] = {0}, lens[16];
    chacha20_xor(otk, 64, key, nonce, 0);
    Poly p;
    poly_init(&p, otk);
    poly_update(&p, aad, aad_len);
    if (aad_len % 16) poly_update(&p, zero, 16 - aad_len % 16);
    poly_update(&p, ct, len);
    if (len % 16) poly_update(&p, zero, 16 - len % 16);
    for (int i = 0; i < 8; i++) {
        lens[i] = (u8)((u64)aad_len >> (8 * i));
        lens[8 + i] = (u8)((u64)len >> (8 * i));
    }
    poly_update(&p, lens, 16);
    poly_finish(&p, tag);
    crypto_wipe(otk, sizeof otk);
}

void aead_seal(u8 *out, const u8 *in, usize len, const u8 *aad, usize aad_len, const u8 key[32],
               const u8 nonce[12]) {
    if (out != in && len) memmove(out, in, len);
    chacha20_xor(out, len, key, nonce, 1);
    aead_tag(out + len, out, len, aad, aad_len, key, nonce);
}

bool aead_open(u8 *out, const u8 *in, usize len, const u8 *aad, usize aad_len, const u8 key[32],
               const u8 nonce[12]) {
    u8 tag[16];
    aead_tag(tag, in, len, aad, aad_len, key, nonce);
    if (!crypto_equal(tag, in + len, 16)) return false;
    if (out != in && len) memmove(out, in, len);
    chacha20_xor(out, len, key, nonce, 1);
    return true;
}
