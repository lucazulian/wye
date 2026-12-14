// Drawing a board into pixels, on the processor: no window and no GPU, so that it runs on a
// pool thread and in the tests.
//
// A layer is first turned into coverage, one byte a pixel, its shapes in the order of the
// file: a dark one adds, a clear one removes. Circles and strokes are measured from their
// centre line; polygons go through a scanline accumulator, which gives each pixel the part of
// it the polygon covers. The picture is then put together from those coverages as the board
// looks: see pcb_render.
#include "pcb/pcb.h"

#include <math.h>
#include <stdlib.h>

#define MAX_SCALE 100000.0
// A stroke thinner than this many pixels is drawn this wide, so that it stays visible when
// the whole board is on the screen.
#define MIN_HALF_WIDTH 0.35

typedef struct Raster {
    int w, h;
    f64 ox, oy, scale;
    bool bottom;
    f32 *sums; // the accumulator of the polygon being filled
    usize sums_cap;
    u8 *group; // the coverage of the group being drawn
    usize group_cap;
} Raster;

// Where coverage is written: a rectangle of pixels of the picture.
typedef struct Target {
    u8 *pixels;
    int x0, y0, w, h;
} Target;

static f64 to_px_x(const Raster *r, f64 x) {
    return ((r->bottom ? -x : x) - r->ox) * r->scale;
}

static f64 to_px_y(const Raster *r, f64 y) {
    return (-y - r->oy) * r->scale;
}

// A double as a pixel index within [lo, hi], whatever its size.
static int clamp_int(f64 v, int lo, int hi) {
    return v <= lo ? lo : v >= hi ? hi : (int)v;
}

static void put(u8 *pixel, f64 coverage, bool clear) {
    int c = (int)(coverage * 255 + 0.5);
    int v = clear ? *pixel * (255 - c) / 255 : *pixel + c;
    *pixel = (u8)MIN(v, 255);
}

// A stroke with round ends, or a circle when its ends are one point: every pixel by its
// distance from the centre line.
static void fill_capsule(const Target *t, f64 ax, f64 ay, f64 bx, f64 by, f64 radius, bool clear) {
    radius = MAX(radius, MIN_HALF_WIDTH);
    f64 reach = radius + 0.5;
    int y_from = clamp_int(floor(MIN(ay, by) - reach), t->y0, t->y0 + t->h);
    int y_to = clamp_int(ceil(MAX(ay, by) + reach), t->y0, t->y0 + t->h);
    f64 dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    // At a radius of half a pixel the inside is a single point: any change here is the same.
    f64 inner = radius > 0.5 ? (radius - 0.5) * (radius - 0.5) : -1; // mutate: ignore
    for (int y = y_from; y < y_to; y++) {
        f64 py = y + 0.5;
        // The part of the centre line near this row, and so the pixels it can reach.
        f64 x_lo = MIN(ax, bx), x_hi = MAX(ax, bx);
        if (fabs(dy) > 1e-9) { // mutate: ignore (a guard against dividing by nothing)
            f64 t0 = (py - reach - ay) / dy, t1 = (py + reach - ay) / dy;
            if (t0 > t1) {
                f64 swap = t0;
                t0 = t1;
                t1 = swap;
            }
            t0 = CLAMP(t0, 0, 1);
            t1 = CLAMP(t1, 0, 1);
            x_lo = MIN(ax + dx * t0, ax + dx * t1);
            x_hi = MAX(ax + dx * t0, ax + dx * t1);
        }
        int x_from = clamp_int(floor(x_lo - reach), t->x0, t->x0 + t->w);
        int x_to = clamp_int(ceil(x_hi + reach), t->x0, t->x0 + t->w);
        u8 *row = t->pixels + (usize)(y - t->y0) * (usize)t->w;
        for (int x = x_from; x < x_to; x++) {
            u8 *pixel = &row[x - t->x0];
            f64 px = x + 0.5;
            f64 along = len2 > 0 ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0;
            along = CLAMP(along, 0, 1);
            f64 ex = px - (ax + dx * along), ey = py - (ay + dy * along);
            f64 d2 = ex * ex + ey * ey;
            if (d2 <= inner) {
                *pixel = clear ? 0 : 255;
            } else if (d2 < reach * reach) {
                f64 coverage = reach - sqrt(d2);
                put(pixel, MIN(coverage, 1), clear);
            }
        }
    }
}

// --- polygons --------------------------------------------------------------------------------
// The accumulator has a row for each pixel row of the polygon's box and a cell for each
// column, plus two. An edge adds to the cells it crosses how much of each lies to its right,
// signed by its direction; the running sum along a row is then the coverage.

typedef struct Fill {
    f32 *sums;
    int w, h; // the box, in pixels
    usize stride;
} Fill;

// An edge inside the box: 0 <= x <= w, 0 <= y <= h.
static void edge_inside(Fill *f, f64 x0, f64 y0, f64 x1, f64 y1) {
    if (y0 == y1) return;
    f64 dir = 1;
    if (y0 > y1) { // mutate: ignore (equal was returned above)
        f64 sx = x0, sy = y0;
        x0 = x1, y0 = y1, x1 = sx, y1 = sy;
        dir = -1;
    }
    f64 dxdy = (x1 - x0) / (y1 - y0);
    f64 x = x0;
    int row_from = clamp_int(floor(y0), 0, f->h), row_to = clamp_int(ceil(y1), 0, f->h);
    for (int row = row_from; row < row_to; row++) {
        f32 *cells = f->sums + (usize)row * f->stride;
        f64 dy = MIN(row + 1.0, y1) - MAX((f64)row, y0);
        f64 x_next = CLAMP(x + dxdy * dy, 0, (f64)f->w);
        f64 d = dy * dir;
        f64 left = MIN(x, x_next), right = MAX(x, x_next);
        f64 left_floor = floor(left);
        int first = clamp_int(left_floor, 0, f->w), last = clamp_int(ceil(right), 0, f->w);
        if (last <= first + 1) {
            f64 mid = 0.5 * (x + x_next) - left_floor;
            cells[first] += (f32)(d - d * mid);
            cells[first + 1] += (f32)(d * mid);
        } else {
            f64 s = 1 / (right - left);
            f64 from = left - left_floor;
            f64 a0 = 0.5 * s * (1 - from) * (1 - from);
            f64 to = right - last + 1;
            f64 am = 0.5 * s * to * to;
            cells[first] += (f32)(d * a0);
            if (last == first + 2) {
                cells[first + 1] += (f32)(d * (1 - a0 - am));
            } else {
                f64 a1 = s * (1.5 - from);
                cells[first + 1] += (f32)(d * (a1 - a0));
                for (int c = first + 2; c < last - 1; c++) cells[c] += (f32)(d * s);
                f64 a2 = a1 + (last - first - 3) * s;
                cells[last - 1] += (f32)(d * (1 - a2 - am));
            }
            cells[last] += (f32)(d * am);
        }
        x = x_next;
    }
}

// Any edge, in the box's coordinates: the parts above and below the box are dropped, the
// part to its left counts as running down its left side, the part to its right not at all.
static void edge(Fill *f, f64 x0, f64 y0, f64 x1, f64 y1) {
    if (!(isfinite(x0) && isfinite(y0) && isfinite(x1) && isfinite(y1))) return;
    f64 h = f->h, w = f->w;
    // It only saves the cutting below, which leaves nothing of such an edge: any change here is the
    // same.
    if ((y0 <= 0 && y1 <= 0) || (y0 >= h && y1 >= h) || y0 == y1) return; // mutate: ignore
    // Cut to the rows of the box.
    if (y0 < 0 || y0 > h) {
        f64 y = y0 < 0 ? 0 : h;
        x0 += (x1 - x0) * (y - y0) / (y1 - y0);
        y0 = y;
    }
    if (y1 < 0 || y1 > h) {
        f64 y = y1 < 0 ? 0 : h;
        x1 = x0 + (x1 - x0) * (y - y0) / (y1 - y0);
        y1 = y;
    }
    if (y0 == y1) return;
    if (x0 >= w && x1 >= w) return;
    if (x0 <= 0 && x1 <= 0) {
        edge_inside(f, 0, y0, 0, y1);
        return;
    }
    // Split where it crosses the sides, in order along the edge.
    f64 cuts[4] = {0, 1, 1, 1};
    int n = 1;
    for (int side = 0; side < 2; side++) {
        f64 at = side ? w : 0;
        if ((x0 < at) != (x1 < at)) {
            f64 t = (at - x0) / (x1 - x0);
            if (t > 0 && t < 1) cuts[n++] = t; // mutate: ignore (a cut at an end cuts nothing)
        }
    }
    if (n == 3 && cuts[1] > cuts[2]) {
        f64 swap = cuts[1];
        cuts[1] = cuts[2];
        cuts[2] = swap;
    }
    cuts[n] = 1;
    for (int i = 0; i < n; i++) {
        f64 ta = cuts[i], tb = cuts[i + 1];
        f64 xa = x0 + (x1 - x0) * ta, ya = y0 + (y1 - y0) * ta;
        f64 xb = x0 + (x1 - x0) * tb, yb = y0 + (y1 - y0) * tb;
        f64 mid = 0.5 * (xa + xb);
        if (mid >= w) continue;
        if (mid <= 0)
            edge_inside(f, 0, ya, 0, yb);
        else
            edge_inside(f, CLAMP(xa, 0, w), ya, CLAMP(xb, 0, w), yb);
    }
}

// The polygon made of the contours [first, last] of a layer, into a target.
static void fill_polygon(Raster *r, const Target *t, const PcbLayer *layer, usize first, usize last,
                         bool clear) {
    // The box of all the contours, cut to the target.
    f64 x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (usize i = first; i <= last; i++) {
        const PcbPrim *prim = &layer->prims.items[i];
        for (u32 j = 0; j < prim->count; j++) {
            PcbPoint p = layer->points.items[prim->first + j];
            f64 x = to_px_x(r, p.x), y = to_px_y(r, p.y);
            x0 = MIN(x0, x), x1 = MAX(x1, x), y0 = MIN(y0, y), y1 = MAX(y1, y);
        }
    }
    int bx0 = clamp_int(floor(x0), t->x0, t->x0 + t->w);
    int bx1 = clamp_int(ceil(x1), t->x0, t->x0 + t->w);
    int by0 = clamp_int(floor(y0), t->y0, t->y0 + t->h);
    int by1 = clamp_int(ceil(y1), t->y0, t->y0 + t->h);
    if (bx1 <= bx0 || by1 <= by0) return;
    Fill f = {.w = bx1 - bx0, .h = by1 - by0};
    f.stride = (usize)f.w + 2;
    usize need = f.stride * (usize)f.h;
    if (need > r->sums_cap) {
        free(r->sums);
        r->sums = malloc(need * sizeof *r->sums);
        ASSERT(r->sums);
        r->sums_cap = need; // mutate: ignore (without it the buffer is only made each time)
    }
    f.sums = r->sums;
    memset(f.sums, 0, need * sizeof *f.sums);
    for (usize i = first; i <= last; i++) {
        const PcbPrim *prim = &layer->prims.items[i];
        const PcbPoint *pts = layer->points.items + prim->first;
        for (u32 j = 0; j < prim->count; j++) {
            PcbPoint a = pts[j], b = pts[(j + 1) % prim->count];
            edge(&f, to_px_x(r, a.x) - bx0, to_px_y(r, a.y) - by0, to_px_x(r, b.x) - bx0,
                 to_px_y(r, b.y) - by0);
        }
    }
    bool even_odd = last > first;
    for (int row = 0; row < f.h; row++) {
        const f32 *cells = f.sums + (usize)row * f.stride;
        u8 *out = t->pixels + (usize)(by0 + row - t->y0) * (usize)t->w + (usize)(bx0 - t->x0);
        f64 sum = 0;
        for (int c = 0; c < f.w; c++) {
            sum += cells[c];
            f64 coverage = fabs(sum);
            if (even_odd) {
                // Inside an odd number of contours.
                coverage = fmod(coverage, 2);
                if (coverage > 1) coverage = 2 - coverage;
            }
            if (coverage > 1.0 / 512) put(&out[c], MIN(coverage, 1), clear);
        }
    }
}

// Draws shapes [from, to) of a layer into a target; a group is drawn apart and merged.
static void draw_prims(Raster *r, const Target *t, const PcbLayer *layer, usize from, usize to,
                       bool in_group);

static void draw_group(Raster *r, const Target *t, const PcbLayer *layer, usize from, usize to,
                       bool clear) {
    // The pixels the group can touch.
    f64 x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (usize i = from; i < to; i++) {
        const PcbPrim *prim = &layer->prims.items[i];
        if (prim->kind == PCB_POLYGON) {
            // A point too many only makes the box larger: any change here is the same.
            for (u32 j = 0; j < prim->count; j++) { // mutate: ignore
                PcbPoint p = layer->points.items[prim->first + j];
                f64 x = to_px_x(r, p.x), y = to_px_y(r, p.y);
                x0 = MIN(x0, x), x1 = MAX(x1, x), y0 = MIN(y0, y), y1 = MAX(y1, y);
            }
        } else if (prim->kind != PCB_GROUP) {
            f64 reach = MAX(prim->r * r->scale, MIN_HALF_WIDTH) + 1;
            f64 ax = to_px_x(r, prim->a.x), ay = to_px_y(r, prim->a.y);
            f64 bx = to_px_x(r, prim->b.x), by = to_px_y(r, prim->b.y);
            x0 = MIN(x0, MIN(ax, bx) - reach), x1 = MAX(x1, MAX(ax, bx) + reach);
            y0 = MIN(y0, MIN(ay, by) - reach), y1 = MAX(y1, MAX(ay, by) + reach);
        }
    }
    Target g = {.x0 = clamp_int(floor(x0), t->x0, t->x0 + t->w),
                .y0 = clamp_int(floor(y0), t->y0, t->y0 + t->h)};
    g.w = clamp_int(ceil(x1), t->x0, t->x0 + t->w) - g.x0;
    g.h = clamp_int(ceil(y1), t->y0, t->y0 + t->h) - g.y0;
    if (g.w <= 0 || g.h <= 0) return;
    usize need = (usize)g.w * (usize)g.h;
    if (need > r->group_cap) { // mutate: ignore (the same, for a buffer that fits exactly)
        free(r->group);
        r->group = malloc(need);
        ASSERT(r->group);
        r->group_cap = need;
    }
    g.pixels = r->group;
    memset(g.pixels, 0, need);
    draw_prims(r, &g, layer, from, to, true);
    for (int y = 0; y < g.h; y++) {
        const u8 *src = g.pixels + (usize)y * (usize)g.w;
        u8 *dst = t->pixels + (usize)(g.y0 + y - t->y0) * (usize)t->w + (usize)(g.x0 - t->x0);
        for (int x = 0; x < g.w; x++)
            if (src[x]) put(&dst[x], src[x] / 255.0, clear);
    }
}

static void draw_prims(Raster *r, const Target *t, const PcbLayer *layer, usize from, usize to,
                       bool in_group) {
    for (usize i = from; i < to; i++) {
        const PcbPrim *prim = &layer->prims.items[i];
        switch (prim->kind) {
        case PCB_CIRCLE:
        case PCB_STROKE:
            fill_capsule(t, to_px_x(r, prim->a.x), to_px_y(r, prim->a.y), to_px_x(r, prim->b.x),
                         to_px_y(r, prim->b.y), prim->r * r->scale, prim->clear);
            break;
        case PCB_POLYGON: {
            usize last = i;
            while (layer->prims.items[last].more && last + 1 < to &&
                   layer->prims.items[last + 1].kind == PCB_POLYGON)
                last++;
            fill_polygon(r, t, layer, i, last, prim->clear);
            i = last;
            break;
        }
        default: {
            // A group inside a group is drawn with it.
            usize end = MIN(i + 1 + (usize)prim->count, to);
            if (!in_group) {
                draw_group(r, t, layer, i + 1, end, prim->clear);
                i = end - 1;
            }
            break;
        }
        }
    }
}

static bool view_ok(const PcbView *v) {
    return v->width > 0 && v->height > 0 && v->width <= PCB_MAX_PIXELS &&
           v->height <= PCB_MAX_PIXELS && isfinite(v->x) && isfinite(v->y) &&
           fabs(v->x) <= 4 * PCB_MAX_COORD && fabs(v->y) <= 4 * PCB_MAX_COORD && v->scale > 0 &&
           v->scale <= MAX_SCALE;
}

static Raster raster_of(const PcbView *v) {
    return (Raster){.w = v->width,
                    .h = v->height,
                    .ox = v->x,
                    .oy = v->y,
                    .scale = v->scale,
                    .bottom = v->bottom};
}

static void raster_free(Raster *r) {
    free(r->sums);
    free(r->group);
}

static void raster_layer(Raster *r, const PcbLayer *layer, u8 *coverage) {
    Target t = {coverage, 0, 0, r->w, r->h};
    draw_prims(r, &t, layer, 0, layer->prims.len, false);
}

bool pcb_render_layer(const PcbLayer *layer, const PcbView *view, u8 *coverage) {
    if (!view_ok(view)) return false;
    Raster r = raster_of(view);
    memset(coverage, 0, (usize)view->width * (usize)view->height);
    raster_layer(&r, layer, coverage);
    raster_free(&r);
    return true;
}

bool pcb_screen_bounds(const PcbBoard *board, bool bottom, PcbRect *out) {
    PcbRect box;
    if (!pcb_bounds(board, &box)) return false;
    *out = (PcbRect){bottom ? -box.x1 : box.x0, -box.y1, bottom ? -box.x0 : box.x1, -box.y0};
    return true;
}

// --- the picture -----------------------------------------------------------------------------

typedef struct Rgb {
    u8 r, g, b;
} Rgb;

static const Rgb k_substrate = {0x5c, 0x56, 0x3a};
static const Rgb k_copper = {0xd4, 0xa2, 0x3c};
static const Rgb k_inner = {0x8a, 0x6a, 0x2a};
static const Rgb k_mask = {0x0b, 0x5a, 0x2c};
static const Rgb k_silk = {0xf2, 0xf2, 0xee};
static const Rgb k_paste = {0xa8, 0xa8, 0xa8};
static const Rgb k_outline = {0xe8, 0xc8, 0x40};
static const Rgb k_hole = {0x9a, 0xa0, 0xa8};
// The layers that are neither copper nor mask nor print each take the next of these.
static const Rgb k_other[] = {{0x5a, 0x9b, 0xd5}, {0xc0, 0x6a, 0xc8}, {0x4c, 0xb8, 0xa8},
                              {0xd8, 0x7a, 0x4a}, {0x8a, 0x8a, 0xe0}, {0xb8, 0xb0, 0x50}};
#define MASK_ALPHA 205

// Paints a colour over the picture where `coverage` says, as much as `alpha` (0 to 255)
// lets through; `keep`, when given, holds the paint back where it is set (the mask's
// openings).
static void paint(u8 *rgba, usize count, const u8 *coverage, const u8 *keep, Rgb color, int alpha) {
    for (usize i = 0; i < count; i++) {
        int a = coverage[i] * alpha / 255;
        if (keep) a = a * (255 - keep[i]) / 255;
        if (!a) continue;
        u8 *p = rgba + i * 4;
        p[0] = (u8)((color.r * a + p[0] * (255 - a)) / 255);
        p[1] = (u8)((color.g * a + p[1] * (255 - a)) / 255);
        p[2] = (u8)((color.b * a + p[2] * (255 - a)) / 255);
        p[3] = (u8)(a + p[3] * (255 - a) / 255);
    }
}

static Rgb kind_color(PcbLayerKind kind, PcbSide side, usize index) {
    switch (kind) {
    case PCB_COPPER:
        return side == PCB_INNER ? k_inner : k_copper;
    case PCB_MASK:
        return k_mask;
    case PCB_SILK:
        return k_silk;
    case PCB_PASTE:
        return k_paste;
    case PCB_OUTLINE:
        return k_outline;
    case PCB_DRILL:
        return k_hole;
    default:
        return k_other[index % ARRAY_LEN(k_other)];
    }
}

// The coverage of every layer of a kind on the side seen, together. False when there is none.
static bool gather(Raster *r, const PcbBoard *board, const PcbView *view, PcbLayerKind kind,
                   bool inner, u8 *coverage) {
    usize count = (usize)r->w * (usize)r->h;
    memset(coverage, 0, count);
    bool any = false;
    PcbSide seen = view->bottom ? PCB_BOTTOM : PCB_TOP;
    for (usize i = 0; i < board->layers.len; i++) {
        const PcbLayer *layer = board->layers.items[i];
        if (layer->kind != kind) continue;
        if (inner ? layer->side != PCB_INNER : layer->side != seen && layer->side != PCB_BOTH)
            continue;
        raster_layer(r, layer, coverage);
        any = true;
    }
    return any;
}

bool pcb_render(const PcbBoard *board, const PcbView *view, u8 *rgba) {
    if (!view_ok(view)) return false;
    Raster r = raster_of(view);
    usize count = (usize)view->width * (usize)view->height;
    memset(rgba, 0, count * 4);
    u8 *cover = malloc(count), *open = malloc(count);
    ASSERT(cover && open);
    u32 show = view->show;
    if (board->layers.len == 1) {
        // One file of a board: what it draws, in the colour of what it is.
        const PcbLayer *layer = board->layers.items[0];
        memset(cover, 0, count);
        raster_layer(&r, layer, cover);
        paint(rgba, count, cover, NULL, kind_color(layer->kind, layer->side, 0), 255);
    } else if (board->layers.len > 1) {
        memset(cover, 0, count);
        raster_layer(&r, &board->substrate, cover);
        paint(rgba, count, cover, NULL, k_substrate, 255);
        if ((show & PCB_SHOW_INNER) && gather(&r, board, view, PCB_COPPER, true, cover))
            paint(rgba, count, cover, NULL, k_inner, 255);
        if ((show & PCB_KIND_BIT(PCB_COPPER)) && gather(&r, board, view, PCB_COPPER, false, cover))
            paint(rgba, count, cover, NULL, k_copper, 255);
        // The mask covers the board except where its layer opens it.
        bool masked =
            (show & PCB_KIND_BIT(PCB_MASK)) && gather(&r, board, view, PCB_MASK, false, open);
        if (masked) {
            memset(cover, 0, count);
            raster_layer(&r, &board->substrate, cover);
            paint(rgba, count, cover, open, k_mask, MASK_ALPHA);
        }
        if ((show & PCB_KIND_BIT(PCB_PASTE)) && gather(&r, board, view, PCB_PASTE, false, cover))
            paint(rgba, count, cover, NULL, k_paste, 255);
        // Print never lands on a pad: the fabricator cuts it by the mask's openings.
        if ((show & PCB_KIND_BIT(PCB_SILK)) && gather(&r, board, view, PCB_SILK, false, cover))
            paint(rgba, count, cover, masked ? open : NULL, k_silk, 255);
        if (show & PCB_KIND_BIT(PCB_OTHER)) {
            PcbSide seen = view->bottom ? PCB_BOTTOM : PCB_TOP;
            usize index = 0;
            for (usize i = 0; i < board->layers.len; i++) {
                const PcbLayer *layer = board->layers.items[i];
                if (layer->kind != PCB_OTHER) continue;
                index++;
                if (layer->side != seen && layer->side != PCB_BOTH) continue;
                memset(cover, 0, count);
                raster_layer(&r, layer, cover);
                paint(rgba, count, cover, NULL, kind_color(PCB_OTHER, layer->side, index - 1), 230);
            }
        }
        if ((show & PCB_KIND_BIT(PCB_OUTLINE)) &&
            gather(&r, board, view, PCB_OUTLINE, false, cover))
            paint(rgba, count, cover, NULL, k_outline, 255);
        // A hole goes through everything.
        if ((show & PCB_KIND_BIT(PCB_DRILL)) && gather(&r, board, view, PCB_DRILL, false, cover)) {
            for (usize i = 0; i < count; i++) {
                if (!cover[i]) continue;
                u8 *p = rgba + i * 4;
                for (int c = 0; c < 4; c++) p[c] = (u8)(p[c] * (255 - cover[i]) / 255);
            }
        }
    }
    free(cover);
    free(open);
    raster_free(&r);
    return true;
}
