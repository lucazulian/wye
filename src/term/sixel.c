// The sixel format as the VT340 and xterm read it: a band of six rows at a time, each data
// byte from '?' to '~' six pixels of one column, bit 0 at the top.
#include "term/sixel.h"

#include <stdlib.h>
#include <string.h>

#define SIXEL_REGISTERS 256u
#define SIXEL_MAX_PARAMS 5u

// The VT340's sixteen colors, in percent, then black.
static const u8 k_vt340[16][3] = {
    {0, 0, 0},    {20, 20, 80}, {80, 13, 13}, {20, 80, 20}, {80, 20, 80}, {20, 80, 80},
    {80, 80, 20}, {53, 53, 53}, {26, 26, 26}, {33, 33, 60}, {60, 26, 26}, {33, 60, 33},
    {60, 33, 60}, {33, 60, 60}, {60, 60, 33}, {80, 80, 80},
};

// Pixels as r | g << 8 | b << 16 | a << 24; a is 0 where no sixel was drawn.
typedef struct Canvas {
    u32 *px;
    u32 cap_w, cap_h; // what px holds
    u32 w, h;         // what was drawn
} Canvas;

static u32 rgb(u32 r, u32 g, u32 b) {
    return r | g << 8 | b << 16 | 0xFFu << 24;
}

static u32 percent(u32 v) {
    return (MIN(v, 100u) * 255 + 50) / 100; // mutate: ignore (v * 255 ends in 0 or 5)
}

static f32 hue_part(f32 p, f32 q, f32 t) {
    if (t < 0) t += 1; // mutate: ignore (the curve is continuous: 0 and 1 give the same)
    if (t > 1) t -= 1; // mutate: ignore (the curve is continuous: 0 and 1 give the same)
    if (t < 1.0f / 6) return p + (q - p) * 6 * t;
    if (t < 0.5f) return q; // mutate: ignore (both sides give q at 0.5)
    if (t < 2.0f / 3) return p + (q - p) * (2.0f / 3 - t) * 6;
    return p;
}

// DEC's hue starts at blue: 0 is blue, 120 red, 240 green.
static u32 hls(u32 h, u32 l, u32 s) {
    f32 hue = (f32)((h % 360 + 240) % 360) / 360, light = (f32)MIN(l, 100u) / 100,
        sat = (f32)MIN(s, 100u) / 100;
    if (sat == 0) {
        u32 v = (u32)(light * 255 + 0.5f);
        return rgb(v, v, v);
    }
    f32 q = light < 0.5f ? light * (1 + sat) : light + sat - light * sat, p = 2 * light - q;
    return rgb((u32)(hue_part(p, q, hue + 1.0f / 3) * 255 + 0.5f),
               (u32)(hue_part(p, q, hue) * 255 + 0.5f),
               (u32)(hue_part(p, q, hue - 1.0f / 3) * 255 + 0.5f));
}

// Room for (need_w, need_h), cut at SIXEL_MAX_SIDE; false when memory runs out.
static bool grow(Canvas *c, u32 need_w, u32 need_h) {
    need_w = MIN(need_w, SIXEL_MAX_SIDE); // mutate: ignore (only spares growing again)
    need_h = MIN(need_h, SIXEL_MAX_SIDE); // mutate: ignore (only spares growing again)
    if (need_w <= c->cap_w && need_h <= c->cap_h) return true;
    // How much room is kept ahead changes memory, never what is drawn: no test can tell.
    u32 w = MAX(c->cap_w, 64u), h = MAX(c->cap_h, 64u); // mutate: ignore (see above)
    while (w < need_w) w *= 2;                          // mutate: ignore (see above)
    while (h < need_h) h *= 2;                          // mutate: ignore (see above)
    w = MIN(w, SIXEL_MAX_SIDE);                         // mutate: ignore (see above)
    h = MIN(h, SIXEL_MAX_SIDE);                         // mutate: ignore (see above)
    u32 *px = calloc((usize)w * h, sizeof *px);
    if (!px) return false; // mutate: ignore (out of memory is not reached in a test)
    for (u32 y = 0; y < c->cap_h; y++)
        memcpy(px + (usize)y * w, c->px + (usize)y * c->cap_w, c->cap_w * sizeof *px);
    free(c->px); // mutate: ignore (a leak, which LeakSanitizer does not see on macOS)
    c->px = px;
    c->cap_w = w;
    c->cap_h = h;
    return true;
}

// One data byte, `count` times from column x.
static bool paint(Canvas *c, u32 x, u32 y, u32 bits, u32 count, u32 color) {
    if (x >= SIXEL_MAX_SIDE || y >= SIXEL_MAX_SIDE) return true; // cut
    count = MIN(count, SIXEL_MAX_SIDE - x);
    if (!grow(c, x + count, y + 6)) return false; // mutate: ignore (more room draws the same)
    c->w = MAX(c->w, x + count);
    for (u32 k = 0; k < 6 && y + k < c->cap_h; k++) { // mutate: ignore (a 7th bit is never set)
        if (!(bits & (1u << k))) continue;
        u32 *row = c->px + (usize)(y + k) * c->cap_w;
        for (u32 i = 0; i < count; i++) row[x + i] = color;
        c->h = MAX(c->h, y + k + 1);
    }
    return true;
}

// Numbers separated by ';' from *i on; missing ones are 0 and values stop at 65535.
static u32 params(Str d, usize *i, u32 *out) {
    u32 n = 0; // mutate: ignore (1 gives the same: the first digit or ';' sets it anyway)
    memset(out, 0, SIXEL_MAX_PARAMS * sizeof *out);
    for (; *i < d.len; (*i)++) {
        char ch = d.ptr[*i];
        if (ch >= '0' && ch <= '9') {
            if (n == 0) n = 1;
            if (n <= SIXEL_MAX_PARAMS) out[n - 1] = MIN(out[n - 1] * 10 + (u32)(ch - '0'), 65535u);
        } else if (ch == ';') {
            n = n ? n + 1 : 2;
        } else {
            break;
        }
    }
    return MIN(n, SIXEL_MAX_PARAMS);
}

u8 *sixel_decode(Str data, bool transparent, u32 *width, u32 *height) {
    u32 palette[SIXEL_REGISTERS];
    for (u32 i = 0; i < SIXEL_REGISTERS; i++)
        palette[i] =
            i < 16 ? rgb(percent(k_vt340[i][0]), percent(k_vt340[i][1]), percent(k_vt340[i][2]))
                   : rgb(0, 0, 0);
    Canvas c = {0};
    u32 x = 0, y = 0, color = palette[0], raster_h = 0;
    u32 raster_w = 0; // mutate: ignore (a row drawn is at least a column wide)
    u32 p[SIXEL_MAX_PARAMS];
    bool ok = true;
    for (usize i = 0; i < data.len && ok;) {
        char ch = data.ptr[i];
        if (ch >= '?' && ch <= '~') {
            ok = paint(&c, x, y, (u32)(ch - '?'), 1, color);
            x = MIN(x + 1, SIXEL_MAX_SIDE);
            i++;
        } else if (ch == '!') { // a repeat: "!count" then the data byte
            i++;
            params(data, &i, p);
            if (i < data.len && data.ptr[i] >= '?' && data.ptr[i] <= '~') {
                u32 count = MAX(p[0], 1u);
                ok = paint(&c, x, y, (u32)(data.ptr[i] - '?'), count, color);
                x = MIN(x + count, SIXEL_MAX_SIDE);
                i++;
            }
        } else if (ch == '#') { // a color: "#n" chooses it, "#n;system;a;b;c" defines it
            i++;
            u32 n = params(data, &i, p);
            u32 reg = p[0] % SIXEL_REGISTERS;
            if (n >= 5 && p[1] == 1) palette[reg] = hls(p[2], p[3], p[4]);
            if (n >= 5 && p[1] == 2)
                palette[reg] = rgb(percent(p[2]), percent(p[3]), percent(p[4]));
            color = palette[reg];
        } else if (ch == '"') { // raster attributes: aspect, then the size
            i++;
            u32 n = params(data, &i, p);
            if (n >= 4) {
                raster_w = MIN(p[2], SIXEL_MAX_SIDE);
                raster_h = MIN(p[3], SIXEL_MAX_SIDE);
            }
        } else if (ch == '$') {
            x = 0;
            i++;
        } else if (ch == '-') {
            x = 0;
            y = MIN(y + 6, SIXEL_MAX_SIDE);
            i++;
        } else {
            i++; // anything else is ignored, as terminals do
        }
    }
    u32 w = MAX(c.w, raster_w), h = MAX(c.h, raster_h);
    u8 *out = NULL;
    if (ok && w && h && grow(&c, w, h)) out = malloc((usize)w * h * 4);
    if (out) {
        u32 background = transparent ? 0 : palette[0];
        for (u32 row = 0; row < h; row++)
            for (u32 col = 0; col < w; col++) {
                u32 v = c.px[(usize)row * c.cap_w + col];
                if (!(v >> 24)) v = background; // mutate: ignore (alpha is 0 or 255)
                u8 *o = out + ((usize)row * w + col) * 4;
                o[0] = (u8)v;
                o[1] = (u8)(v >> 8);
                o[2] = (u8)(v >> 16);
                o[3] = (u8)(v >> 24); // opaque or clear: premultiplied as it is
            }
        *width = w;
        *height = h;
    }
    free(c.px); // mutate: ignore (a leak, which LeakSanitizer does not see on macOS)
    return out;
}
