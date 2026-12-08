#include "base/png.h"

#include <stdlib.h>

// --- inflate (RFC 1951) ---------------------------------------------------------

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
    u16 offsets[16] = {0};
    for (int i = 1; i < 15; i++) offsets[i + 1] = (u16)(offsets[i] + h->counts[i]);
    for (u32 i = 0; i < n; i++)
        if (lengths[i]) h->symbols[offsets[lengths[i]]++] = (u16)i;
    return true;
}

static u32 decode_symbol(Inflate *z, const Huffman *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        // Topping up a byte at a time keeps the common path free of checks.
        if (!z->bit_count && z->in_pos >= z->in_len) break;
        code |= (int)take(z, 1);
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
            // More data than the image needs is ignored, as other decoders do.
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
        if (back > z->out_pos) break;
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
    memset(lengths, 0, sizeof lengths);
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

// Fills out completely, or fails.
static bool inflate(Str in, u8 *out, usize out_len) {
    if (in.len < 2) return false;
    Inflate z = {
        .in = (const u8 *)in.ptr, .in_len = in.len, .in_pos = 2, .out = out, .out_len = out_len};
    for (bool last = false; !last && !z.error && z.out_pos < z.out_len;) {
        last = take(&z, 1);
        u32 type = take(&z, 2);
        Huffman lit, dist;
        if (type == 0) {
            take(&z, z.bit_count % 8);
            u32 len = take(&z, 16);
            take(&z, 16); // the length again, inverted
            for (u32 i = 0; i < len && !z.error && z.out_pos < z.out_len; i++)
                z.out[z.out_pos++] = (u8)take(&z, 8);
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

// --- png ------------------------------------------------------------------------------

typedef struct Png {
    u32 w, h;
    u8 depth, color;
    u32 channels;
    u8 palette[256][4];
    u32 palette_len;
    bool has_key; // one color stands for transparent
    u16 key[3];
} Png;

static u32 be32(const u8 *p) {
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

bool png_is(Str d) {
    return d.len >= 8 && !memcmp(d.ptr, "\x89PNG\r\n\x1a\n", 8);
}

static usize row_bytes(const Png *p, u32 w) {
    return ((usize)w * p->channels * p->depth + 7) / 8;
}

static bool unfilter(u8 *cur, const u8 *prev, usize n, usize bpp, u8 filter) {
    if (filter > 4) return false;
    for (usize i = 0; i < n; i++) {
        int a = i >= bpp ? cur[i - bpp] : 0, b = prev ? prev[i] : 0;
        int c = prev && i >= bpp ? prev[i - bpp] : 0, add = 0;
        if (filter == 1) add = a;
        if (filter == 2) add = b;
        if (filter == 3) add = (a + b) / 2;
        if (filter == 4) {
            int pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);
            add = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
        }
        cur[i] = (u8)(cur[i] + add);
    }
    return true;
}

static u32 sample(const u8 *row, usize index, u8 depth) {
    if (depth == 16) return (u32)row[index * 2] << 8 | row[index * 2 + 1];
    if (depth == 8) return row[index];
    u32 per_byte = 8 / depth, shift = 8 - depth * (u32)(index % per_byte + 1);
    return row[index / per_byte] >> shift & ((1u << depth) - 1);
}

static void write_pixel(const Png *p, const u8 *row, u32 x, u8 *out) {
    u32 s[4] = {0}, rgba[4] = {0, 0, 0, 255}, max = (1u << p->depth) - 1;
    for (u32 c = 0; c < p->channels; c++) s[c] = sample(row, (usize)x * p->channels + c, p->depth);
    if (p->color == 3) {
        for (int c = 0; c < 4; c++) rgba[c] = p->palette[s[0] & 255][c];
    } else {
        bool gray = p->color == 0 || p->color == 4;
        for (u32 c = 0; c < 3; c++) rgba[c] = s[gray ? 0 : c] * 255 / max;
        if (p->color == 4) rgba[3] = s[1] * 255 / max;
        if (p->color == 6) rgba[3] = s[3] * 255 / max;
        if (p->has_key && s[0] == p->key[0] && (gray || (s[1] == p->key[1] && s[2] == p->key[2])))
            rgba[3] = 0;
    }
    for (int c = 0; c < 3; c++) out[c] = (u8)((rgba[c] * rgba[3] + 127) / 255);
    out[3] = (u8)rgba[3];
}

static bool read_header(Png *p, const u8 *d, u32 len) {
    if (len != 13) return false;
    p->w = be32(d);
    p->h = be32(d + 4);
    p->depth = d[8];
    p->color = d[9];
    static const u8 channels[] = {1, 0, 3, 1, 2, 0, 4};
    if (p->color > 6 || !channels[p->color]) return false;
    p->channels = channels[p->color];
    bool small = p->depth == 1 || p->depth == 2 || p->depth == 4;
    bool depth_ok = p->depth == 8 || (p->depth == 16 && p->color != 3) ||
                    (small && (p->color == 0 || p->color == 3));
    return depth_ok && p->w && p->h && p->w <= PNG_MAX_SIDE && p->h <= PNG_MAX_SIDE &&
           (u64)p->w * p->h <= PNG_MAX_PIXELS && d[10] == 0 && d[11] == 0 && d[12] <= 1;
}

u8 *png_decode(Str data, int *width, int *height) {
    if (!png_is(data)) return NULL;
    Png p = {0};
    bool interlaced = false, ok = true;
    u8 *packed = malloc(data.len);
    ASSERT(packed);
    usize packed_len = 0;
    const u8 *d = (const u8 *)data.ptr;
    for (usize pos = 8; ok && pos + 12 <= data.len;) {
        u32 len = be32(d + pos);
        const u8 *type = d + pos + 4, *body = d + pos + 8;
        if (len > data.len - pos - 12) break;
        pos += 12 + (usize)len;
        if (!memcmp(type, "IHDR", 4)) {
            ok = !p.w && read_header(&p, body, len);
            interlaced = ok && body[12];
        } else if (!memcmp(type, "PLTE", 4)) {
            p.palette_len = MIN(len / 3, 256);
            for (u32 i = 0; i < p.palette_len; i++) {
                memcpy(p.palette[i], body + i * 3, 3);
                p.palette[i][3] = 255;
            }
        } else if (!memcmp(type, "tRNS", 4)) {
            for (u32 i = 0; p.color == 3 && i < MIN(len, 256); i++) p.palette[i][3] = body[i];
            p.has_key = (p.color == 0 && len >= 2) || (p.color == 2 && len >= 6);
            for (u32 i = 0; p.has_key && i < (p.color == 0 ? 1u : 3u); i++)
                p.key[i] = (u16)(body[i * 2] << 8 | body[i * 2 + 1]);
        } else if (!memcmp(type, "IDAT", 4)) {
            memcpy(packed + packed_len, body, len);
            packed_len += len;
        } else if (!memcmp(type, "IEND", 4)) {
            break;
        }
    }
    // An interlaced image is seven smaller ones, each a regular grid of pixels.
    static const u8 x0[] = {0, 4, 0, 2, 0, 1, 0}, y0[] = {0, 0, 4, 0, 2, 0, 1};
    static const u8 dx[] = {8, 8, 4, 4, 2, 2, 1}, dy[] = {8, 8, 8, 4, 4, 2, 2};
    u8 *raw = NULL, *out = NULL;
    usize total = 0;
    for (int i = 0; i < (interlaced ? 7 : 1) && ok && p.w; i++) {
        u32 w = interlaced ? (p.w + dx[i] - 1 - x0[i]) / dx[i] : p.w;
        u32 h = interlaced ? (p.h + dy[i] - 1 - y0[i]) / dy[i] : p.h;
        if (w) total += (row_bytes(&p, w) + 1) * h;
    }
    // Deflate shrinks at most about a thousand times: a small file that claims
    // to be enormous is not worth the memory.
    ok = ok && p.w && packed_len && total / 1100 <= packed_len && (p.color != 3 || p.palette_len);
    if (ok) {
        raw = malloc(total);
        out = malloc((usize)p.w * p.h * 4);
        ok = raw && out && inflate((Str){(char *)packed, packed_len}, raw, total);
    }
    u8 *at = raw;
    usize bpp = MAX((usize)p.channels * p.depth / 8, 1);
    for (int i = 0; i < (interlaced ? 7 : 1) && ok; i++) {
        u32 w = interlaced ? (p.w + dx[i] - 1 - x0[i]) / dx[i] : p.w;
        u32 h = interlaced ? (p.h + dy[i] - 1 - y0[i]) / dy[i] : p.h;
        u32 sx = interlaced ? dx[i] : 1, sy = interlaced ? dy[i] : 1;
        u32 ox = interlaced ? x0[i] : 0, oy = interlaced ? y0[i] : 0;
        if (!w) continue;
        usize n = row_bytes(&p, w);
        const u8 *prev = NULL;
        for (u32 y = 0; y < h && ok; y++, at += n + 1) {
            ok = unfilter(at + 1, prev, n, bpp, at[0]);
            prev = at + 1;
            for (u32 x = 0; x < w; x++)
                write_pixel(&p, prev, x, out + ((usize)(oy + y * sy) * p.w + ox + x * sx) * 4);
        }
    }
    free(packed);
    free(raw);
    if (!ok) {
        free(out);
        return NULL;
    }
    *width = (int)p.w;
    *height = (int)p.h;
    return out;
}
