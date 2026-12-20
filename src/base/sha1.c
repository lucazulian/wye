#include "base/sha1.h"

#include <string.h>

static u32 rol(u32 v, u32 n) {
    return v << n | v >> (32 - n);
}

static void block(Sha1 *s, const u8 *p) {
    u32 w[80];
    for (u32 i = 0; i < 16; i++)
        w[i] = (u32)p[4 * i] << 24 | (u32)p[4 * i + 1] << 16 | (u32)p[4 * i + 2] << 8 |
               (u32)p[4 * i + 3];
    for (u32 i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    u32 a = s->state[0], b = s->state[1], c = s->state[2], d = s->state[3], e = s->state[4];
    for (u32 i = 0; i < 80; i++) {
        u32 f, k;
        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5a827999;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdc;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6;
        }
        u32 t = rol(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol(b, 30);
        b = a;
        a = t;
    }
    s->state[0] += a;
    s->state[1] += b;
    s->state[2] += c;
    s->state[3] += d;
    s->state[4] += e;
}

void sha1_init(Sha1 *s) {
    static const u32 k_init[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    memcpy(s->state, k_init, sizeof k_init);
    s->length = 0;
}

void sha1_update(Sha1 *s, const void *data, usize len) {
    const u8 *p = data;
    while (len) {
        usize at = (usize)(s->length % 64);
        usize n = MIN(64 - at, len);
        memcpy(s->block + at, p, n);
        s->length += n;
        p += n;
        len -= n;
        if (at + n == 64) block(s, s->block);
    }
}

void sha1_final(Sha1 *s, u8 out[20]) {
    u64 bits = s->length * 8;
    u8 pad = 0x80;
    sha1_update(s, &pad, 1);
    u8 zero = 0;
    while (s->length % 64 != 56) sha1_update(s, &zero, 1);
    u8 len[8];
    for (u32 i = 0; i < 8; i++) len[i] = (u8)(bits >> (56 - 8 * i));
    sha1_update(s, len, 8);
    for (u32 i = 0; i < 5; i++) {
        out[4 * i] = (u8)(s->state[i] >> 24);
        out[4 * i + 1] = (u8)(s->state[i] >> 16);
        out[4 * i + 2] = (u8)(s->state[i] >> 8);
        out[4 * i + 3] = (u8)s->state[i];
    }
}

void sha1(u8 out[20], const void *data, usize len) {
    Sha1 s;
    sha1_init(&s);
    sha1_update(&s, data, len);
    sha1_final(&s, out);
}
