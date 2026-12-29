#include "app/icon.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

// The logo is a river: two parallel currents on a dark rounded square. The
// Wye is a river, and the two currents are two people in the same text. The
// design is documentation/logo/fiume.svg; here it is drawn with signed distances in
// the unit square, so it is sharp at any size.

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

#define WAVE_STEPS 24 // line segments per Bezier curve

// Maps a coordinate of the 256-unit design to the unit square, `scale` times its size around
// the middle.
static f32 unit(f32 v, f32 scale) {
    return 0.5f + (v / 256.0f - 0.5f) * scale;
}

// macOS icons leave a margin around the rounded square.
#define TILE 0.804f
// The two currents alone, as wide as the picture.
#define TEMPLATE 1.6f

// Flattens the upper current into points; the lower one is the same, moved down.
static void wave_points(Vec2 *out, f32 scale) {
    static const Vec2 curve[7] = {{60, 104},  {82, 72},   {106, 72}, {128, 104},
                                  {150, 136}, {174, 136}, {196, 104}};
    for (int i = 0; i <= 2 * WAVE_STEPS; i++) {
        int c = i < WAVE_STEPS ? 0 : 1;
        const Vec2 *b = curve + 3 * c;
        f32 t = (f32)(i - c * WAVE_STEPS) / WAVE_STEPS, u = 1 - t;
        f32 w0 = u * u * u, w1 = 3 * u * u * t, w2 = 3 * u * t * t, w3 = t * t * t;
        out[i].x = unit(w0 * b[0].x + w1 * b[1].x + w2 * b[2].x + w3 * b[3].x, scale);
        out[i].y = unit(w0 * b[0].y + w1 * b[1].y + w2 * b[2].y + w3 * b[3].y, scale);
    }
}

static f32 sd_wave(Vec2 p, const Vec2 *points, f32 stroke) {
    f32 d = 1e9f;
    for (int i = 0; i < 2 * WAVE_STEPS; i++) d = fminf(d, sd_segment(p, points[i], points[i + 1]));
    return d - stroke;
}

void icon_render(u8 *rgba, int size) {
    const f32 half = TILE / 2, radius = 56.0f / 256 * TILE;
    const f32 stroke = 8.0f / 256 * TILE; // half the line width
    const f32 gap = 48.0f / 256 * TILE;   // between the two currents
    const f32 px = 1.0f / (f32)size;      // one pixel, for antialiasing
    Vec2 wave[2 * WAVE_STEPS + 1];
    wave_points(wave, TILE);

    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            Vec2 p = {((f32)x + 0.5f) * px, ((f32)y + 0.5f) * px};
            f32 c[4] = {0, 0, 0, 0};

            // Soft shadow under the square, then the square.
            f32 shadow = sd_round_box(p, (Vec2){0.5f, 0.512f}, half, radius);
            over(c, 0, 0, 0, 0.30f * clamp01(1 - shadow / 0.03f));
            f32 tile = sd_round_box(p, (Vec2){0.5f, 0.5f}, half, radius);
            over(c, 0.090f, 0.102f, 0.125f, 0.5f - tile / px);

            if (tile < 0) {
                over(c, 0.910f, 0.922f, 0.941f, 0.5f - sd_wave(p, wave, stroke) / px);
                Vec2 q = {p.x, p.y - gap};
                over(c, 0.353f, 0.663f, 1.000f, 0.5f - sd_wave(q, wave, stroke) / px);
            }

            u8 *out = rgba + ((usize)y * (usize)size + (usize)x) * 4;
            for (int k = 0; k < 4; k++) out[k] = (u8)(clamp01(c[k]) * 255.0f + 0.5f);
        }
    }
}

void icon_render_template(u8 *rgba, int size) {
    const f32 stroke = 8.0f / 256 * TEMPLATE; // half the line width
    const f32 gap = 48.0f / 256 * TEMPLATE;   // between the two currents
    const f32 px = 1.0f / (f32)size;
    Vec2 wave[2 * WAVE_STEPS + 1];
    wave_points(wave, TEMPLATE);

    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            Vec2 p = {((f32)x + 0.5f) * px, ((f32)y + 0.5f) * px}, q = {p.x, p.y - gap};
            f32 d = fminf(sd_wave(p, wave, stroke), sd_wave(q, wave, stroke));
            u8 *out = rgba + ((usize)y * (usize)size + (usize)x) * 4;
            out[0] = out[1] = out[2] = 0;
            out[3] = (u8)(clamp01(0.5f - d / px) * 255.0f + 0.5f);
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
