#include "base/png.h"

#include "base/inflate.h"

#include <stdlib.h>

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
        ok = raw && out && zlib_inflate((Str){(char *)packed, packed_len}, raw, total);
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
