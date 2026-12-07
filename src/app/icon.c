#include "app/icon.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

// The logo is a wye: three strokes meeting at a point, with a node at each
// end, on a dark rounded square. A wye is a three-way junction, and the three
// nodes stand for replicas of one document. Everything is a signed distance
// in the unit square, so it is sharp at any size.

typedef struct Vec2 {
    f32 x, y;
} Vec2;

static f32 clamp01(f32 v) {
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

static f32 sd_round_box(Vec2 p, Vec2 c, f32 half, f32 r) {
    f32 qx = fabsf(p.x - c.x) - half + r, qy = fabsf(p.y - c.y) - half + r;
    f32 ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    f32 inside = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (inside < 0 ? inside : 0) - r;
}

static f32 sd_segment(Vec2 p, Vec2 a, Vec2 b) {
    f32 pax = p.x - a.x, pay = p.y - a.y, bax = b.x - a.x, bay = b.y - a.y;
    f32 h = clamp01((pax * bax + pay * bay) / (bax * bax + bay * bay));
    f32 dx = pax - bax * h, dy = pay - bay * h;
    return sqrtf(dx * dx + dy * dy);
}

static f32 mix(f32 a, f32 b, f32 t) {
    return a + (b - a) * t;
}

// Composites a color over dst (straight alpha) with the given coverage.
static void over(f32 *dst, f32 r, f32 g, f32 b, f32 coverage) {
    f32 a = clamp01(coverage);
    f32 out_a = a + dst[3] * (1 - a);
    if (out_a <= 0) return;
    dst[0] = (r * a + dst[0] * dst[3] * (1 - a)) / out_a;
    dst[1] = (g * a + dst[1] * dst[3] * (1 - a)) / out_a;
    dst[2] = (b * a + dst[2] * dst[3] * (1 - a)) / out_a;
    dst[3] = out_a;
}

void icon_render(u8 *rgba, int size) {
    const Vec2 center = {0.5f, 0.5f};
    const Vec2 joint = {0.5f, 0.535f};
    const Vec2 ends[3] = {{0.305f, 0.300f}, {0.695f, 0.300f}, {0.5f, 0.765f}};
    // macOS icons leave a margin around the rounded square.
    const f32 half = 0.402f, radius = 0.185f;
    const f32 stroke = 0.043f, node = 0.074f, hub = 0.058f;
    f32 px = 1.0f / (f32)size; // one pixel, for antialiasing

    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            Vec2 p = {((f32)x + 0.5f) * px, ((f32)y + 0.5f) * px};
            f32 c[4] = {0, 0, 0, 0};

            // Soft shadow under the square.
            f32 shadow = sd_round_box(p, (Vec2){0.5f, 0.512f}, half, radius);
            over(c, 0, 0, 0, 0.30f * clamp01(1 - shadow / 0.03f) * (shadow > 0 ? 1.0f : 0));

            // The square: a dark vertical gradient with a faint rim at the top.
            f32 d = sd_round_box(p, center, half, radius);
            f32 t = clamp01((p.y - (0.5f - half)) / (2 * half));
            over(c, mix(0.165f, 0.075f, t), mix(0.185f, 0.085f, t), mix(0.225f, 0.105f, t),
                 0.5f - d / px);
            f32 rim = clamp01(1 - fabsf(d + 0.006f) / 0.006f) * clamp01(1 - t * 2.2f);
            over(c, 1, 1, 1, 0.22f * rim * (d < 0 ? 1.0f : 0));

            // Strokes and nodes, blue shading to cyan towards the top.
            f32 shape = 1e9f;
            for (int i = 0; i < 3; i++) {
                f32 seg = sd_segment(p, joint, ends[i]) - stroke;
                f32 dx = p.x - ends[i].x, dy = p.y - ends[i].y;
                f32 dot = sqrtf(dx * dx + dy * dy) - node;
                shape = fminf(shape, fminf(seg, dot));
            }
            f32 hx = p.x - joint.x, hy = p.y - joint.y;
            shape = fminf(shape, sqrtf(hx * hx + hy * hy) - hub);
            f32 g = clamp01((p.y - 0.22f) / 0.60f);
            over(c, mix(0.40f, 0.30f, g), mix(0.80f, 0.56f, g), mix(1.00f, 1.00f, g),
                 0.5f - shape / px);

            // A dark core in each end node, so they read as rings.
            for (int i = 0; i < 3; i++) {
                f32 dx = p.x - ends[i].x, dy = p.y - ends[i].y;
                f32 core = sqrtf(dx * dx + dy * dy) - node * 0.46f;
                over(c, 0.10f, 0.115f, 0.145f, 0.5f - core / px);
            }

            u8 *out = rgba + ((usize)y * (usize)size + (usize)x) * 4;
            for (int k = 0; k < 4; k++) out[k] = (u8)(clamp01(c[k]) * 255.0f + 0.5f);
        }
    }
}

// --- PNG (stored, no compression) ---------------------------------------------

static u32 crc32_update(u32 crc, const u8 *data, usize len) {
    static u32 table[256];
    if (!table[1]) {
        for (u32 n = 0; n < 256; n++) {
            u32 c = n;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[n] = c;
        }
    }
    for (usize i = 0; i < len; i++) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return crc;
}

static void put_be32(u8 *p, u32 v) {
    p[0] = (u8)(v >> 24), p[1] = (u8)(v >> 16), p[2] = (u8)(v >> 8), p[3] = (u8)v;
}

static bool write_chunk(FILE *f, const char *type, const u8 *data, u32 len) {
    u8 head[8];
    put_be32(head, len);
    memcpy(head + 4, type, 4);
    u32 crc = crc32_update(0xFFFFFFFFu, head + 4, 4);
    crc = crc32_update(crc, data, len) ^ 0xFFFFFFFFu;
    u8 tail[4];
    put_be32(tail, crc);
    return fwrite(head, 1, 8, f) == 8 && (len == 0 || fwrite(data, 1, len, f) == len) &&
           fwrite(tail, 1, 4, f) == 4;
}

bool icon_write_png(const char *path, const u8 *rgba, int width, int height) {
    // Raw image data: each row is a filter byte (0) followed by its pixels.
    usize row = (usize)width * 4 + 1;
    usize raw_len = row * (usize)height;
    // zlib stream of stored blocks: 2-byte header, 5 bytes per 65535-byte
    // block, 4-byte Adler-32.
    usize blocks = (raw_len + 65534) / 65535;
    usize z_len = 2 + raw_len + blocks * 5 + 4;
    u8 *z = malloc(z_len);
    if (!z) return false;
    usize o = 0;
    z[o++] = 0x78, z[o++] = 0x01;
    u32 a = 1, b = 0;
    usize done = 0;
    for (usize blk = 0; blk < blocks; blk++) {
        usize n = raw_len - done < 65535 ? raw_len - done : 65535;
        z[o++] = blk + 1 == blocks;
        z[o++] = (u8)n, z[o++] = (u8)(n >> 8);
        z[o++] = (u8)~n, z[o++] = (u8)(~n >> 8);
        for (usize i = 0; i < n; i++) {
            usize pos = done + i;
            usize col = pos % row;
            u8 byte = col == 0 ? 0 : rgba[(pos / row) * (usize)width * 4 + col - 1];
            z[o++] = byte;
            a = (a + byte) % 65521;
            b = (b + a) % 65521;
        }
        done += n;
    }
    put_be32(z + o, (b << 16) | a);
    o += 4;

    FILE *f = fopen(path, "wb");
    if (!f) {
        free(z);
        return false;
    }
    static const u8 signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    u8 ihdr[13];
    put_be32(ihdr, (u32)width);
    put_be32(ihdr + 4, (u32)height);
    ihdr[8] = 8; // bit depth
    ihdr[9] = 6; // RGBA
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    bool ok = fwrite(signature, 1, 8, f) == 8 && write_chunk(f, "IHDR", ihdr, 13) &&
              write_chunk(f, "IDAT", z, (u32)o) && write_chunk(f, "IEND", NULL, 0);
    ok = fclose(f) == 0 && ok;
    free(z);
    return ok;
}
