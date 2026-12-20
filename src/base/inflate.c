#include "base/inflate.h"

#include <string.h>

typedef struct Inflate {
    const u8 *in;
    usize in_len, in_pos;
    u64 bits;
    u32 bit_count;
    u8 *out;
    usize out_len, out_pos;
    bool error;
} Inflate;

static u32 take(Inflate *z, u32 n) {
    while (z->bit_count < n) {
        if (z->in_pos >= z->in_len) {
            z->error = true;
            return 0;
        }
        z->bits |= (u64)z->in[z->in_pos++] << z->bit_count;
        z->bit_count += 8;
    }
    u32 v = (u32)(z->bits & ((1ull << n) - 1));
    z->bits >>= n;
    z->bit_count -= n;
    return v;
}

// Canonical Huffman code: how many codes there are of each length, and the
// symbols in code order.
typedef struct Huffman {
    u16 counts[16];
    u16 symbols[288];
} Huffman;

static bool huffman_build(Huffman *h, const u8 *lengths, u32 n) {
    memset(h->counts, 0, sizeof h->counts);
    for (u32 i = 0; i < n; i++) h->counts[lengths[i]]++;
    h->counts[0] = 0;
    int left = 1;
    for (int i = 1; i < 16; i++) {
        left = left * 2 - h->counts[i];
        if (left < 0) return false; // more codes than fit
    }
    u16 offsets[16] = {0}; // mutate: ignore (offsets[0] is never read: no code has length 0)
    for (int i = 1; i < 15; i++) offsets[i + 1] = (u16)(offsets[i] + h->counts[i]);
    for (u32 i = 0; i < n; i++)
        if (lengths[i]) h->symbols[offsets[lengths[i]]++] = (u16)i;
    return true;
}

static u32 decode_symbol(Inflate *z, const Huffman *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= (int)take(z, 1);
        if (z->error) return 256; // mutate: ignore (every caller looks at the error first)
        int count = h->counts[len];
        if (code - count < first) return h->symbols[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    z->error = true;
    return 256;
}

static void inflate_block(Inflate *z, const Huffman *lit, const Huffman *dist) {
    static const u16 len_base[] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                   31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const u8 len_extra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                   2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const u16 dist_base[] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                    33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                    1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const u8 dist_extra[] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    while (!z->error) {
        u32 sym = decode_symbol(z, lit);
        if (z->error || sym == 256) return;
        if (sym < 256) {
            // More data than asked for is ignored, as other decoders do.
            if (z->out_pos >= z->out_len) return;
            z->out[z->out_pos++] = (u8)sym;
            continue;
        }
        sym -= 257;
        if (sym >= ARRAY_LEN(len_base)) break;
        u32 len = len_base[sym] + take(z, len_extra[sym]);
        u32 d = decode_symbol(z, dist);
        if (z->error || d >= ARRAY_LEN(dist_base)) break;
        usize back = dist_base[d] + take(z, dist_extra[d]);
        if (z->error || back > z->out_pos) break;
        for (u32 i = 0; i < len && z->out_pos < z->out_len; i++, z->out_pos++)
            z->out[z->out_pos] = z->out[z->out_pos - back];
    }
    z->error = true;
}

static bool dynamic_tables(Inflate *z, Huffman *lit, Huffman *dist) {
    static const u8 order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    u32 nlit = take(z, 5) + 257, ndist = take(z, 5) + 1, ncode = take(z, 4) + 4;
    u8 lengths[320] = {0};
    for (u32 i = 0; i < ncode; i++) lengths[order[i]] = (u8)take(z, 3);
    Huffman codes;
    if (z->error || nlit > 286 || ndist > 30 || !huffman_build(&codes, lengths, 19)) return false;
    // The loop writes every length up to nlit + ndist, over those of the code lengths.
    for (u32 i = 0; i < nlit + ndist;) {
        u32 sym = decode_symbol(z, &codes), repeat = 1;
        u8 value = (u8)sym;
        if (z->error) return false;
        if (sym == 16) {
            if (i == 0) return false;
            value = lengths[i - 1];
            repeat = 3 + take(z, 2);
        } else if (sym > 16) {
            value = 0;
            repeat = sym == 17 ? 3 + take(z, 3) : 11 + take(z, 7);
        }
        if (i + repeat > nlit + ndist) return false;
        while (repeat--) lengths[i++] = value;
    }
    return huffman_build(lit, lengths, nlit) && huffman_build(dist, lengths + nlit, ndist);
}

bool inflate_raw(Str in, u8 *out, usize out_len) {
    Inflate z = {.in = (const u8 *)in.ptr, .in_len = in.len, .out = out, .out_len = out_len};
    for (bool last = false; !last && !z.error && z.out_pos < z.out_len;) {
        last = take(&z, 1);
        u32 type = take(&z, 2);
        Huffman lit, dist;
        if (type == 0) {
            take(&z, z.bit_count); // the rest of the byte: take keeps fewer than 8 bits
            u32 len = take(&z, 16);
            take(&z, 16); // the length again, inverted
            for (u32 i = 0; i < len && z.out_pos < z.out_len; i++) {
                u8 byte = (u8)take(&z, 8);
                if (z.error) break; // a byte cut off is not a zero
                z.out[z.out_pos++] = byte;
            }
        } else if (type == 1) {
            u8 lengths[288];
            for (int i = 0; i < 288; i++) lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            huffman_build(&lit, lengths, 288);
            memset(lengths, 5, 30);
            huffman_build(&dist, lengths, 30);
            inflate_block(&z, &lit, &dist);
        } else if (type == 2 && dynamic_tables(&z, &lit, &dist)) {
            inflate_block(&z, &lit, &dist);
        } else {
            return false;
        }
    }
    return z.out_pos == z.out_len;
}

bool zlib_inflate(Str in, u8 *out, usize out_len) {
    // The two bytes of the zlib header say nothing a decoder needs.
    if (in.len < 2) return false;
    return inflate_raw(str_sub(in, 2, in.len), out, out_len);
}
