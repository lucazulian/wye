#include "base/svg.h"

#include "base/array.h"

#include <math.h>
#include <stdlib.h>

#define PI 3.14159265358979323846
#define SUBROWS 8 // samples per pixel row; columns are exact

typedef struct Segment {
    f64 x0, y0, x1, y1;
} Segment;

typedef struct Path {
    Array(Segment) segments;
    f64 x, y, start_x, start_y;
    const char *p, *end;
} Path;

static void skip(Path *s) {
    while (s->p < s->end && (*s->p == ' ' || *s->p == ',' || *s->p == '\n' || *s->p == '\t'))
        s->p++;
}

// "1.5.5-2" is three numbers.
static f64 number(Path *s) {
    skip(s);
    f64 sign = 1, v = 0, unit = 1;
    if (s->p < s->end && (*s->p == '-' || *s->p == '+')) sign = *s->p++ == '-' ? -1 : 1;
    for (; s->p < s->end && *s->p >= '0' && *s->p <= '9'; s->p++) v = v * 10 + (*s->p - '0');
    if (s->p < s->end && *s->p == '.')
        for (s->p++; s->p < s->end && *s->p >= '0' && *s->p <= '9'; s->p++)
            v += (*s->p - '0') * (unit /= 10);
    return sign * v;
}

// The flags of an arc are single digits, often with nothing after them.
static bool flag(Path *s) {
    skip(s);
    return s->p < s->end && *s->p++ == '1';
}

static void line_to(Path *s, f64 x, f64 y) {
    Segment seg = {s->x, s->y, x, y};
    array_push(&s->segments, seg);
    s->x = x;
    s->y = y;
}

static void cubic_to(Path *s, f64 x1, f64 y1, f64 x2, f64 y2, f64 x, f64 y) {
    f64 x0 = s->x, y0 = s->y;
    for (int i = 1; i <= 12; i++) {
        f64 t = i / 12.0, u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t,
            d = t * t * t;
        line_to(s, a * x0 + b * x1 + c * x2 + d * x, a * y0 + b * y1 + c * y2 + d * y);
    }
}

// From end points to center, as in the SVG specification (F.6.5).
static void arc_to(Path *s, f64 rx, f64 ry, f64 angle, bool large, bool sweep, f64 x, f64 y) {
    rx = fabs(rx), ry = fabs(ry);
    f64 c = cos(angle * PI / 180), n = sin(angle * PI / 180);
    f64 dx = (s->x - x) / 2, dy = (s->y - y) / 2;
    if (rx < 1e-9 || ry < 1e-9 || (dx == 0 && dy == 0)) {
        line_to(s, x, y);
        return;
    }
    f64 px = c * dx + n * dy, py = c * dy - n * dx;
    f64 grow = px * px / (rx * rx) + py * py / (ry * ry);
    if (grow > 1) rx *= sqrt(grow), ry *= sqrt(grow);
    f64 den = rx * rx * py * py + ry * ry * px * px;
    f64 k = sqrt(MAX((rx * rx * ry * ry - den) / den, 0)) * (large == sweep ? -1 : 1);
    f64 cx = k * rx * py / ry, cy = -k * ry * px / rx;
    f64 a0 = atan2((py - cy) / ry, (px - cx) / rx), a1 = atan2((-py - cy) / ry, (-px - cx) / rx);
    if (sweep && a1 < a0) a1 += 2 * PI;
    if (!sweep && a1 > a0) a1 -= 2 * PI;
    f64 ox = c * cx - n * cy + (s->x + x) / 2, oy = n * cx + c * cy + (s->y + y) / 2;
    int steps = 2 + (int)(fabs(a1 - a0) * 6);
    for (int i = 1; i < steps; i++) {
        f64 a = a0 + (a1 - a0) * i / steps;
        line_to(s, ox + c * rx * cos(a) - n * ry * sin(a), oy + n * rx * cos(a) + c * ry * sin(a));
    }
    line_to(s, x, y);
}

static void close_path(Path *s) {
    if (s->x != s->start_x || s->y != s->start_y) line_to(s, s->start_x, s->start_y);
}

static void parse_path(Path *s, Str d, bool fill) {
    s->p = d.ptr;
    s->end = d.ptr + d.len;
    s->x = s->y = s->start_x = s->start_y = 0;
    f64 cx = 0, cy = 0; // the last control point, which S and T mirror
    char cmd = 0, last = 0;
    for (;;) {
        skip(s);
        if (s->p >= s->end) break;
        const char *before = s->p;
        if ((*s->p >= 'a' && *s->p <= 'z') || (*s->p >= 'A' && *s->p <= 'Z')) cmd = *s->p++;
        bool rel = cmd >= 'a';
        f64 ox = rel ? s->x : 0, oy = rel ? s->y : 0, a[6] = {0};
        char up = rel ? (char)(cmd - 32) : cmd;
        int n = up == 'M' || up == 'L' || up == 'T' ? 2
                : up == 'S' || up == 'Q'            ? 4
                : up == 'C'                         ? 6
                                                    : 0;
        for (int i = 0; i < n; i++) a[i] = number(s) + (i % 2 ? oy : ox);
        bool smooth = up == 'S' ? last == 'C' || last == 'S' : last == 'Q' || last == 'T';
        f64 mx = smooth ? 2 * s->x - cx : s->x, my = smooth ? 2 * s->y - cy : s->y;
        f64 x0 = s->x, y0 = s->y;
        switch (up) {
        case 'M':
            if (fill) close_path(s);
            s->x = s->start_x = a[0];
            s->y = s->start_y = a[1];
            cmd = rel ? 'l' : 'L'; // more pairs are lines
            break;
        case 'L':
            line_to(s, a[0], a[1]);
            break;
        case 'H':
            line_to(s, number(s) + ox, s->y);
            break;
        case 'V':
            line_to(s, s->x, number(s) + oy);
            break;
        case 'C':
            cubic_to(s, a[0], a[1], cx = a[2], cy = a[3], a[4], a[5]);
            break;
        case 'S':
            cubic_to(s, mx, my, cx = a[0], cy = a[1], a[2], a[3]);
            break;
        case 'Q':
        case 'T': {
            f64 x = up == 'Q' ? a[2] : a[0], y = up == 'Q' ? a[3] : a[1];
            cx = up == 'Q' ? a[0] : mx, cy = up == 'Q' ? a[1] : my;
            cubic_to(s, x0 + (cx - x0) * 2 / 3, y0 + (cy - y0) * 2 / 3, x + (cx - x) * 2 / 3,
                     y + (cy - y) * 2 / 3, x, y);
            break;
        }
        case 'A': {
            f64 rx = number(s), ry = number(s), angle = number(s);
            bool large = flag(s), sweep = flag(s);
            f64 x = number(s) + ox, y = number(s) + oy;
            arc_to(s, rx, ry, angle, large, sweep, x, y);
            break;
        }
        case 'Z':
            close_path(s);
            cmd = 0;
            break;
        default:
            return;
        }
        last = up;
        if (s->p == before) return; // not a path after all
    }
    if (fill) close_path(s);
}

typedef struct Crossing {
    f64 x;
    int dir;
} Crossing;

static int crossing_cmp(const void *a, const void *b) {
    f64 x = ((const Crossing *)a)->x, y = ((const Crossing *)b)->x;
    return x < y ? -1 : x > y;
}

// Non-zero winding rule.
static void fill_path(const Path *s, f64 scale, int size, f32 *sum) {
    Array(Crossing) cross = {0};
    for (int row = 0; row < size * SUBROWS; row++) {
        f64 y = (row + 0.5) / SUBROWS / scale;
        array_clear(&cross);
        for (usize i = 0; i < s->segments.len; i++) {
            Segment g = s->segments.items[i];
            if ((g.y0 <= y) == (g.y1 <= y)) continue;
            Crossing c = {(g.x0 + (y - g.y0) / (g.y1 - g.y0) * (g.x1 - g.x0)) * scale,
                          g.y1 > g.y0 ? 1 : -1};
            array_push(&cross, c);
        }
        if (cross.len) qsort(cross.items, cross.len, sizeof(Crossing), crossing_cmp);
        int winding = 0;
        for (usize i = 0; i + 1 < cross.len; i++) {
            winding += cross.items[i].dir;
            f64 x0 = CLAMP(cross.items[i].x, 0, size), x1 = CLAMP(cross.items[i + 1].x, 0, size);
            for (int x = (int)x0; winding && x < size && x < x1; x++)
                sum[row / SUBROWS * size + x] += (f32)((MIN(x1, x + 1.0) - MAX(x0, x)) / SUBROWS);
        }
    }
    array_free(&cross);
}

// By distance to the line, which gives round ends and joins for free.
static void stroke_path(const Path *s, f64 scale, f64 width, int size, f32 *sum) {
    for (int i = 0; i < size * size; i++) {
        f64 px = (i % size + 0.5) / scale, py = (i / size + 0.5) / scale, best = 1e9;
        for (usize k = 0; k < s->segments.len; k++) {
            Segment g = s->segments.items[k];
            f64 dx = g.x1 - g.x0, dy = g.y1 - g.y0, len = dx * dx + dy * dy;
            f64 t = len > 0 ? CLAMP(((px - g.x0) * dx + (py - g.y0) * dy) / len, 0, 1) : 0;
            best = MIN(best, hypot(px - g.x0 - t * dx, py - g.y0 - t * dy));
        }
        f64 c = (width / 2 - best) * scale + 0.5;
        sum[i] = MAX(sum[i], (f32)CLAMP(c, 0, 1));
    }
}

void svg_render(Str svg, int size, u8 *coverage) {
    bool fill = str_find(svg, S("fill=\"none\"")) == STR_NPOS;
    f32 *sum = calloc((usize)size * (usize)size, sizeof *sum);
    ASSERT(sum);
    f64 scale = size / 24.0, width = 2;
    usize at = str_find(svg, S("stroke-width=\""));
    if (at != STR_NPOS) {
        Path p = {.p = svg.ptr + at + 14, .end = svg.ptr + svg.len};
        width = number(&p);
    }
    while ((at = str_find(svg, S(" d=\""))) != STR_NPOS) {
        svg = str_sub(svg, at + 4, svg.len);
        Path p = {0};
        parse_path(&p, str_sub(svg, 0, MIN(str_find_char(svg, '"'), svg.len)), fill);
        if (fill)
            fill_path(&p, scale, size, sum);
        else
            stroke_path(&p, scale, width, size, sum);
        array_free(&p.segments);
    }
    for (int i = 0; i < size * size; i++) coverage[i] = (u8)(CLAMP(sum[i], 0, 1) * 255 + 0.5f);
    free(sum);
}
