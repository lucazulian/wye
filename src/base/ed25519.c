// RFC 8032, Ed25519 (not the prehashed or context variants).
//
// A field element is 16 limbs of 16 bits in 64-bit integers, which leaves room for a product's
// partial sums before any carry: slow beside what a 51-bit representation does, and simple
// enough to read against the RFC. A point is in extended coordinates (X, Y, Z, T), x = X/Z,
// y = Y/Z, xy = T/Z, where one formula adds any two points of the curve, the same one
// included.
#include "base/ed25519.h"

#include "base/secret.h"
#include "base/sha512.h"

#include <string.h>

typedef i64 Fe[16];
typedef Fe Point[4];

static const Fe k_zero = {0};
static const Fe k_one = {1};
// d = -121665/121666, the curve's constant, and 2d.
static const Fe k_d = {0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
                       0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203};
static const Fe k_d2 = {0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
                        0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406};
// The base point: y = 4/5, x the even root.
static const Fe k_base_x = {0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
                            0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169};
static const Fe k_base_y = {0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
                            0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666};
// A square root of -1.
static const Fe k_sqrt_m1 = {0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
                             0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83};
// The order of the base point, least significant byte first.
static const u8 k_order[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                               0xa2, 0xde, 0xf9, 0xde, 0x14, 0,    0,    0,    0,    0,    0,
                               0,    0,    0,    0,    0,    0,    0,    0,    0,    0x10};

static void fe_copy(Fe out, const Fe a) {
    memcpy(out, a, sizeof(Fe));
}

// Brings every limb back to 16 bits; what leaves the top comes back at the bottom times 38,
// since 2^256 = 38 modulo 2^255 - 19. Limbs may be negative on the way in.
static void fe_carry(Fe a) {
    for (int i = 0; i < 16; i++) {
        a[i] += (i64)1 << 16;
        i64 c = a[i] >> 16;
        a[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        a[i] -= c * 65536;
    }
}

// Swaps a and b when bit is 1, in the same time when it is 0.
static void fe_swap(Fe a, Fe b, i64 bit) {
    i64 mask = ~(bit - 1);
    for (int i = 0; i < 16; i++) {
        i64 t = mask & (a[i] ^ b[i]);
        a[i] ^= t;
        b[i] ^= t;
    }
}

// The canonical 32 bytes: the value below 2^255 - 19.
static void fe_bytes(u8 out[32], const Fe a) {
    Fe m, t;
    fe_copy(t, a);
    fe_carry(t);
    fe_carry(t);
    fe_carry(t);
    for (int pass = 0; pass < 2; pass++) {
        // m = t - p; kept when that did not borrow.
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        i64 borrow = (m[15] >> 16) & 1;
        m[14] &= 0xffff;
        fe_swap(t, m, 1 - borrow);
    }
    for (int i = 0; i < 16; i++) {
        out[2 * i] = (u8)(t[i] & 0xff);
        out[2 * i + 1] = (u8)(t[i] >> 8);
    }
}

static void fe_from_bytes(Fe out, const u8 in[32]) {
    for (int i = 0; i < 16; i++) out[i] = in[2 * i] + ((i64)in[2 * i + 1] << 8);
    out[15] &= 0x7fff;
}

static bool fe_equal(const Fe a, const Fe b) {
    u8 x[32], y[32];
    fe_bytes(x, a);
    fe_bytes(y, b);
    return crypto_equal(x, y, 32);
}

static u8 fe_is_odd(const Fe a) {
    u8 bytes[32];
    fe_bytes(bytes, a);
    return bytes[0] & 1;
}

static void fe_add(Fe out, const Fe a, const Fe b) {
    for (int i = 0; i < 16; i++) out[i] = a[i] + b[i];
}

static void fe_sub(Fe out, const Fe a, const Fe b) {
    for (int i = 0; i < 16; i++) out[i] = a[i] - b[i];
}

static void fe_mul(Fe out, const Fe a, const Fe b) {
    i64 t[31] = {0};
    for (int i = 0; i < 16; i++)
        for (int k = 0; k < 16; k++) t[i + k] += a[i] * b[k];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    memcpy(out, t, sizeof(Fe));
    fe_carry(out);
    fe_carry(out);
}

static void fe_square(Fe out, const Fe a) {
    fe_mul(out, a, a);
}

// a^(p-2), which is 1/a: the exponent is 2^255 - 21, every bit set but bits 2 and 4.
static void fe_invert(Fe out, const Fe a) {
    Fe c;
    fe_copy(c, a);
    for (int bit = 253; bit >= 0; bit--) {
        fe_square(c, c);
        if (bit != 2 && bit != 4) fe_mul(c, c, a);
    }
    fe_copy(out, c);
}

// a^((p-5)/8), the power a square root is made from: 2^252 - 3, every bit set but bit 1.
static void fe_pow_root(Fe out, const Fe a) {
    Fe c;
    fe_copy(c, a);
    for (int bit = 250; bit >= 0; bit--) {
        fe_square(c, c);
        if (bit != 1) fe_mul(c, c, a);
    }
    fe_copy(out, c);
}

// p += q.
static void point_add(Point p, Point q) {
    Fe a, b, c, d, e, f, g, h, t;
    fe_sub(a, p[1], p[0]);
    fe_sub(t, q[1], q[0]);
    fe_mul(a, a, t);
    fe_add(b, p[0], p[1]);
    fe_add(t, q[0], q[1]);
    fe_mul(b, b, t);
    fe_mul(c, p[3], q[3]);
    fe_mul(c, c, k_d2);
    fe_mul(d, p[2], q[2]);
    fe_add(d, d, d);
    fe_sub(e, b, a);
    fe_sub(f, d, c);
    fe_add(g, d, c);
    fe_add(h, b, a);
    fe_mul(p[0], e, f);
    fe_mul(p[1], h, g);
    fe_mul(p[2], g, f);
    fe_mul(p[3], e, h);
}

static void point_swap(Point p, Point q, u8 bit) {
    for (int i = 0; i < 4; i++) fe_swap(p[i], q[i], bit);
}

static void point_bytes(u8 out[32], Point p) {
    Fe x, y, inverse;
    fe_invert(inverse, p[2]);
    fe_mul(x, p[0], inverse);
    fe_mul(y, p[1], inverse);
    fe_bytes(out, y);
    out[31] ^= (u8)(fe_is_odd(x) << 7);
}

// out = scalar * q, by a ladder that does the same work for every scalar. q is used up.
static void point_multiply(Point out, Point q, const u8 scalar[32]) {
    fe_copy(out[0], k_zero);
    fe_copy(out[1], k_one);
    fe_copy(out[2], k_one);
    fe_copy(out[3], k_zero);
    for (int i = 255; i >= 0; i--) {
        u8 bit = (scalar[i / 8] >> (i & 7)) & 1;
        point_swap(out, q, bit);
        point_add(q, out);
        point_add(out, out);
        point_swap(out, q, bit);
    }
}

static void point_multiply_base(Point out, const u8 scalar[32]) {
    Point base;
    fe_copy(base[0], k_base_x);
    fe_copy(base[1], k_base_y);
    fe_copy(base[2], k_one);
    // mutate: ignore: bit 255 of a scalar is clear, so the ladder's first step makes it again
    fe_mul(base[3], k_base_x, k_base_y); // mutate: ignore
    point_multiply(out, base, scalar);
}

// The point the 32 bytes encode, negated: verification wants -A. False for bytes that are not
// the canonical encoding of a point of the curve.
static bool point_negated_from_bytes(Point out, const u8 in[32]) {
    Fe t, check, num, den, den2, den4, den6;
    fe_copy(out[2], k_one);
    fe_from_bytes(out[1], in);
    // The y of an encoding is below p: one that is not would be a second name for a point.
    u8 again[32];
    fe_bytes(again, out[1]);
    again[31] |= in[31] & 0x80;
    if (memcmp(again, in, 32) != 0) return false;
    // x^2 = (y^2 - 1) / (d y^2 + 1).
    fe_square(num, out[1]);
    fe_mul(den, num, k_d);
    fe_sub(num, num, out[2]);
    fe_add(den, out[2], den);
    fe_square(den2, den);
    fe_square(den4, den2);
    fe_mul(den6, den4, den2);
    fe_mul(t, den6, num);
    fe_mul(t, t, den);
    fe_pow_root(t, t);
    fe_mul(t, t, num);
    fe_mul(t, t, den);
    fe_mul(t, t, den);
    fe_mul(out[0], t, den);
    fe_square(check, out[0]);
    fe_mul(check, check, den);
    if (!fe_equal(check, num)) fe_mul(out[0], out[0], k_sqrt_m1);
    fe_square(check, out[0]);
    fe_mul(check, check, den);
    if (!fe_equal(check, num)) return false;
    // x = 0 has no odd form: its sign bit must be clear.
    if (fe_equal(out[0], k_zero) && (in[31] >> 7)) return false;
    if (fe_is_odd(out[0]) == (in[31] >> 7)) fe_sub(out[0], k_zero, out[0]);
    fe_mul(out[3], out[0], out[1]); // mutate: ignore: as the base point's, made again
    return true;
}

// out = x modulo the order, x being 64 bytes as integers, least significant first. x is used up.
static void scalar_reduce(u8 out[32], i64 x[64]) {
    i64 carry;
    for (int i = 63; i >= 32; i--) {
        carry = 0;
        int k = i - 32;
        for (; k < i - 12; k++) {
            x[k] += carry - 16 * x[i] * k_order[k - (i - 32)];
            carry = (x[k] + 128) >> 8;
            x[k] -= carry * 256;
        }
        x[k] += carry;
        x[i] = 0;
    }
    carry = 0;
    for (int k = 0; k < 32; k++) {
        x[k] += carry - (x[31] >> 4) * k_order[k];
        carry = x[k] >> 8;
        x[k] &= 255;
    }
    for (int k = 0; k < 32; k++) x[k] -= carry * k_order[k];
    for (int i = 0; i < 32; i++) {
        x[i + 1] += x[i] >> 8;
        out[i] = (u8)(x[i] & 255);
    }
}

static void scalar_from_hash(u8 out[32], const u8 hash[64]) {
    i64 x[64];
    for (int i = 0; i < 64; i++) x[i] = hash[i];
    scalar_reduce(out, x);
}

// SHA-512 of up to three parts, one after the other.
static void hash3(u8 out[64], Str a, Str b, Str c) {
    Sha512 s;
    sha512_init(&s);
    sha512_update(&s, a.ptr, a.len);
    sha512_update(&s, b.ptr, b.len);
    sha512_update(&s, c.ptr, c.len);
    sha512_final(&s, out);
}

static Str bytes(const u8 *p, usize len) {
    return (Str){(const char *)p, len};
}

// The secret scalar and the prefix that makes each signature's nonce, from the seed.
static void expand(const u8 seed[32], u8 expanded[64]) {
    hash3(expanded, bytes(seed, 32), S(""), S(""));
    expanded[0] &= 248;
    expanded[31] &= 127;
    expanded[31] |= 64;
}

void ed25519_public(const u8 seed[ED25519_KEY], u8 public_key[ED25519_KEY]) {
    u8 expanded[64];
    Point a;
    expand(seed, expanded);
    point_multiply_base(a, expanded);
    point_bytes(public_key, a);
    crypto_wipe(expanded, sizeof expanded); // mutate: ignore: no test can read the stack
}

void ed25519_sign(const u8 seed[ED25519_KEY], Str message, u8 signature[ED25519_SIGNATURE]) {
    u8 expanded[64], public_key[32], hash[64], nonce[32], challenge[32];
    Point p;
    expand(seed, expanded);
    point_multiply_base(p, expanded);
    point_bytes(public_key, p);

    hash3(hash, bytes(expanded + 32, 32), message, S(""));
    scalar_from_hash(nonce, hash);
    point_multiply_base(p, nonce);
    point_bytes(signature, p);

    hash3(hash, bytes(signature, 32), bytes(public_key, 32), message);
    scalar_from_hash(challenge, hash);

    // S = nonce + challenge * secret, modulo the order.
    i64 x[64] = {0};
    for (int i = 0; i < 32; i++) x[i] = nonce[i];
    for (int i = 0; i < 32; i++)
        for (int k = 0; k < 32; k++) x[i + k] += (i64)challenge[i] * expanded[k];
    scalar_reduce(signature + 32, x);
    crypto_wipe(expanded, sizeof expanded); // mutate: ignore: as in ed25519_public
    crypto_wipe(nonce, sizeof nonce);       // mutate: ignore
    crypto_wipe(x, sizeof x);               // mutate: ignore
}

// Whether the 32 bytes, as a number, are below the order.
static bool scalar_is_reduced(const u8 s[32]) {
    for (int i = 31; i >= 0; i--) {
        if (s[i] < k_order[i]) return true;
        if (s[i] > k_order[i]) return false;
    }
    return false;
}

bool ed25519_verify(const u8 public_key[ED25519_KEY], Str message,
                    const u8 signature[ED25519_SIGNATURE]) {
    Point a, p, q;
    u8 hash[64], challenge[32], r[32];
    if (!scalar_is_reduced(signature + 32)) return false;
    if (!point_negated_from_bytes(a, public_key)) return false;
    hash3(hash, bytes(signature, 32), bytes(public_key, 32), message);
    scalar_from_hash(challenge, hash);
    // S*B - challenge*A must be R. Its bytes are compared, so an R that is not canonical fails.
    point_multiply(p, a, challenge);
    point_multiply_base(q, signature + 32);
    point_add(p, q);
    point_bytes(r, p);
    return memcmp(r, signature, 32) == 0;
}
