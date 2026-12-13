#include "base/svg.h"

#include "base/array.h"

#include <math.h>
#include <stdlib.h>

#define PI 3.14159265358979323846
#define SUBROWS 8                   // samples per pixel row; columns are exact
#define MAX_SEGMENTS 8192           // in the whole file, once curves are flattened
#define MAX_STROKE_WORK (32u << 20) // pixels looked at by strokes, in the whole file
#define MAX_DEPTH 16                // nested elements
#define MAX_ATTRS 32                // per element; more are not read
#define MAX_COORD 1e6
// Where a coordinate may fall once scaled to the picture, in pixels.
#define MAX_PIXEL 1e15

typedef struct Segment {
    f64 x0, y0, x1, y1; // in pixels
    bool implicit;      // the side that closes a shape to fill it, which is not stroked
} Segment;

// From the drawing's units to pixels: pixel = unit * scale + offset.
typedef struct View {
    f64 scale, dx, dy;
} View;

// What a file may cost, whatever it holds.
typedef struct Limits {
    u32 segments;
    u32 stroke_work;
    bool exceeded;
} Limits;

typedef struct Path {
    Array(Segment) segments;
    const View *view;
    Limits *limits;
    f64 x, y, start_x, start_y; // in the drawing's units
    const char *p, *end;
} Path;

static void skip(Path *s) {
    while (s->p < s->end &&
           (*s->p == ' ' || *s->p == ',' || *s->p == '\n' || *s->p == '\t' || *s->p == '\r'))
        s->p++;
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

// "1.5.5-2" is three numbers. Values are kept within MAX_COORD; what a viewBox scales
// them to is checked again in push.
static f64 number(Path *s) {
    skip(s);
    f64 sign = 1, v = 0, unit = 1;
    if (s->p < s->end && (*s->p == '-' || *s->p == '+')) sign = *s->p++ == '-' ? -1 : 1;
    for (; s->p < s->end && is_digit(*s->p); s->p++)
        if (v < MAX_COORD) v = v * 10 + (*s->p - '0');
    if (s->p < s->end && *s->p == '.')
        for (s->p++; s->p < s->end && is_digit(*s->p); s->p++) v += (*s->p - '0') * (unit /= 10);
    // An exponent, only when digits follow: "e" is not a path command.
    if (s->p < s->end && (*s->p == 'e' || *s->p == 'E')) {
        const char *q = s->p + 1;
        int esign = 1, e = 0;
        if (q < s->end && (*q == '-' || *q == '+')) esign = *q++ == '-' ? -1 : 1;
        if (q < s->end && is_digit(*q)) {
            for (; q < s->end && is_digit(*q); q++)
                if (e < 100) e = e * 10 + (*q - '0');
            v *= pow(10, esign * e);
            s->p = q;
        }
    }
    return CLAMP(sign * v, -MAX_COORD, MAX_COORD);
}

// The flags of an arc are single digits, often with nothing after them.
static bool flag(Path *s) {
    skip(s);
    return s->p < s->end && *s->p++ == '1';
}

static void push(Path *s, f64 x, f64 y, bool implicit) {
    if (!s->limits->segments) {
        s->limits->exceeded = true;
        return;
    }
    s->limits->segments--;
    const View *v = s->view;
    Segment seg = {s->x * v->scale + v->dx, s->y * v->scale + v->dy, x * v->scale + v->dx,
                   y * v->scale + v->dy, implicit};
    // A tiny viewBox or a degenerate arc gives coordinates that are infinite or not numbers:
    // none may reach the rasteriser, whose arithmetic and conversions assume finite pixels.
    if (!(fabs(seg.x0) < MAX_PIXEL && fabs(seg.y0) < MAX_PIXEL && fabs(seg.x1) < MAX_PIXEL &&
          fabs(seg.y1) < MAX_PIXEL)) {
        s->limits->exceeded = true;
        return;
    }
    array_push(&s->segments, seg);
}

static void line_to(Path *s, f64 x, f64 y) {
    push(s, x, y, false);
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
    // End points so close that the centre cannot be told: a line, as for no radius.
    if (!isfinite(a0) || !isfinite(a1)) {
        line_to(s, x, y);
        return;
    }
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

// Z closes with a side that is stroked; a shape left open is closed for its
// fill only.
static void close_path(Path *s, bool implicit) {
    if (s->x != s->start_x || s->y != s->start_y) push(s, s->start_x, s->start_y, implicit);
    s->x = s->start_x;
    s->y = s->start_y;
}

static void move_to(Path *s, f64 x, f64 y) {
    close_path(s, true);
    s->x = s->start_x = x;
    s->y = s->start_y = y;
}

// False when the data stops making sense before its end; what came before is kept.
static bool parse_path(Path *s, Str d) {
    s->p = d.ptr;
    s->end = d.ptr + d.len;
    f64 cx = 0, cy = 0; // the last control point, which S and T mirror
    char cmd = 0, last = 0;
    for (;;) {
        skip(s);
        if (s->p >= s->end) return true;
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
            move_to(s, a[0], a[1]);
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
            close_path(s, false);
            cmd = 0;
            break;
        default:
            return false;
        }
        last = up;
        if (s->p == before) return false; // not a path after all
    }
}

static void rect_path(Path *s, f64 x, f64 y, f64 w, f64 h, f64 rx, f64 ry) {
    if (w <= 0 || h <= 0) return;
    rx = CLAMP(rx, 0, w / 2);
    ry = CLAMP(ry, 0, h / 2);
    move_to(s, x + rx, y);
    line_to(s, x + w - rx, y);
    arc_to(s, rx, ry, 0, false, true, x + w, y + ry);
    line_to(s, x + w, y + h - ry);
    arc_to(s, rx, ry, 0, false, true, x + w - rx, y + h);
    line_to(s, x + rx, y + h);
    arc_to(s, rx, ry, 0, false, true, x, y + h - ry);
    line_to(s, x, y + ry);
    arc_to(s, rx, ry, 0, false, true, x + rx, y);
    close_path(s, false);
}

static void ellipse_path(Path *s, f64 cx, f64 cy, f64 rx, f64 ry) {
    if (rx <= 0 || ry <= 0) return;
    move_to(s, cx + rx, cy);
    arc_to(s, rx, ry, 0, false, true, cx - rx, cy);
    arc_to(s, rx, ry, 0, false, true, cx + rx, cy);
    close_path(s, false);
}

static bool points_path(Path *s, Str points, bool closed) {
    Path in = {.p = points.ptr, .end = points.ptr + points.len};
    for (bool first = true;; first = false) {
        skip(&in);
        if (in.p >= in.end) break;
        const char *before = in.p;
        f64 x = number(&in), y = number(&in);
        if (in.p == before) return false;
        if (first)
            move_to(s, x, y);
        else
            line_to(s, x, y);
    }
    if (closed) close_path(s, false);
    return true;
}

typedef struct Crossing {
    f64 x;
    int dir;
} Crossing;

static int crossing_cmp(const void *a, const void *b) {
    f64 x = ((const Crossing *)a)->x, y = ((const Crossing *)b)->x;
    return x < y ? -1 : x > y;
}

// Non-zero winding rule, or even-odd.
static void fill_path(const Path *s, bool evenodd, int size, f32 *sum) {
    if (!s->segments.len) return;
    f64 top = 1e300, bottom = -1e300;
    for (usize i = 0; i < s->segments.len; i++) {
        Segment g = s->segments.items[i];
        top = MIN(top, MIN(g.y0, g.y1));
        bottom = MAX(bottom, MAX(g.y0, g.y1));
    }
    int first = (int)CLAMP(floor(top * SUBROWS), 0, size * SUBROWS);
    int last = (int)CLAMP(ceil(bottom * SUBROWS), 0, size * SUBROWS);
    Array(Crossing) cross = {0};
    for (int row = first; row < last; row++) {
        f64 y = (row + 0.5) / SUBROWS;
        array_clear(&cross);
        for (usize i = 0; i < s->segments.len; i++) {
            Segment g = s->segments.items[i];
            if ((g.y0 <= y) == (g.y1 <= y)) continue;
            Crossing c = {g.x0 + (y - g.y0) / (g.y1 - g.y0) * (g.x1 - g.x0), g.y1 > g.y0 ? 1 : -1};
            array_push(&cross, c);
        }
        if (cross.len) qsort(cross.items, cross.len, sizeof(Crossing), crossing_cmp);
        int winding = 0;
        for (usize i = 0; i + 1 < cross.len; i++) {
            winding += evenodd ? 1 : cross.items[i].dir;
            if (evenodd ? !(winding & 1) : !winding) continue;
            f64 x0 = CLAMP(cross.items[i].x, 0, size), x1 = CLAMP(cross.items[i + 1].x, 0, size);
            for (int x = (int)x0; x < size && x < x1; x++)
                sum[row / SUBROWS * size + x] += (f32)((MIN(x1, x + 1.0) - MAX(x0, x)) / SUBROWS);
        }
    }
    array_free(&cross);
}

// By distance to each side, which gives round ends and joins for free. Only
// the pixels near a side are looked at.
static void stroke_path(const Path *s, f64 half, int size, f32 *sum, Limits *limits) {
    for (usize k = 0; k < s->segments.len; k++) {
        Segment g = s->segments.items[k];
        if (g.implicit) continue;
        f64 reach = half + 1;
        int x0 = (int)CLAMP(floor(MIN(g.x0, g.x1) - reach), 0, size);
        int x1 = (int)CLAMP(ceil(MAX(g.x0, g.x1) + reach), 0, size);
        int y0 = (int)CLAMP(floor(MIN(g.y0, g.y1) - reach), 0, size);
        int y1 = (int)CLAMP(ceil(MAX(g.y0, g.y1) + reach), 0, size);
        u32 work = (u32)(x1 - x0) * (u32)(y1 - y0);
        if (work > limits->stroke_work) {
            limits->exceeded = true;
            return;
        }
        limits->stroke_work -= work;
        f64 dx = g.x1 - g.x0, dy = g.y1 - g.y0, len = dx * dx + dy * dy;
        for (int y = y0; y < y1; y++) {
            for (int x = x0; x < x1; x++) {
                f64 px = x + 0.5, py = y + 0.5;
                f64 t = len > 0 ? CLAMP(((px - g.x0) * dx + (py - g.y0) * dy) / len, 0, 1) : 0;
                f64 c = half - hypot(px - g.x0 - t * dx, py - g.y0 - t * dy) + 0.5;
                f32 *at = &sum[y * size + x];
                *at = MAX(*at, (f32)CLAMP(c, 0, 1));
            }
        }
    }
}

// --- the document -------------------------------------------------------------------

typedef struct Style {
    bool fill, stroke, evenodd, hidden;
    f64 width; // of strokes, in the drawing's units
} Style;

typedef struct Tag {
    Str name;
    Str names[MAX_ATTRS], values[MAX_ATTRS];
    u32 count;
    bool closing; // </name>
    bool empty;   // <name/>
} Tag;

typedef struct Doc {
    const char *p, *end;
    int size;
    f32 *sum; // NULL when only checking
    View view;
    bool have_root;
    Limits limits;
    bool drew;
    const char *problem; // the first reason the file is not drawn as written
    Str element;         // the element it names, if any
} Doc;

static void problem(Doc *d, const char *why, Str element) {
    if (d->problem || d->element.len) return;
    d->problem = why;
    d->element = element;
}

static bool is_space(char c) {
    return c == ' ' || c == '\n' || c == '\t' || c == '\r';
}

static Str attr(const Tag *t, const char *name, bool *found) {
    Str key = str_from_cstr(name);
    for (u32 i = 0; i < t->count; i++)
        if (str_eq(t->names[i], key)) {
            if (found) *found = true;
            return t->values[i];
        }
    if (found) *found = false;
    return S("");
}

// The number at the start of a value ("16", "16px", "1.5"); false for none.
static bool value_number(Str v, f64 *out) {
    Path p = {.p = v.ptr, .end = v.ptr + v.len};
    skip(&p);
    const char *start = p.p;
    *out = number(&p);
    return p.p != start;
}

static f64 attr_number(const Tag *t, const char *name, f64 otherwise) {
    f64 v;
    return value_number(attr(t, name, NULL), &v) ? v : otherwise;
}

static void skip_past(Doc *d, Str marker) {
    Str rest = {d->p, (usize)(d->end - d->p)};
    usize at = str_find(rest, marker);
    d->p = at == STR_NPOS ? d->end : d->p + at + marker.len;
}

// Reads the next element, skipping text, comments and declarations. False at the end.
static bool next_tag(Doc *d, Tag *t) {
    for (;;) {
        while (d->p < d->end && *d->p != '<') d->p++;
        if (d->p >= d->end) return false;
        Str rest = {d->p, (usize)(d->end - d->p)};
        if (str_starts_with(rest, S("<!--"))) {
            skip_past(d, S("-->"));
            continue;
        }
        if (str_starts_with(rest, S("<![CDATA["))) {
            skip_past(d, S("]]>"));
            continue;
        }
        if (str_starts_with(rest, S("<!")) || str_starts_with(rest, S("<?"))) {
            skip_past(d, S(">"));
            continue;
        }
        break;
    }
    d->p++;
    *t = (Tag){0};
    if (d->p < d->end && *d->p == '/') {
        t->closing = true;
        d->p++;
    }
    const char *name = d->p;
    while (d->p < d->end && !is_space(*d->p) && *d->p != '/' && *d->p != '>') d->p++;
    t->name = (Str){name, (usize)(d->p - name)};
    for (;;) {
        while (d->p < d->end && is_space(*d->p)) d->p++;
        if (d->p >= d->end) return true;
        if (*d->p == '>') {
            d->p++;
            return true;
        }
        if (*d->p == '/') {
            t->empty = true;
            d->p++;
            continue;
        }
        const char *key = d->p;
        while (d->p < d->end && !is_space(*d->p) && *d->p != '=' && *d->p != '>' && *d->p != '/')
            d->p++;
        // A name without a value has an empty one, with a pointer: what reads it may step from it.
        Str k = {key, (usize)(d->p - key)}, v = S("");
        while (d->p < d->end && is_space(*d->p)) d->p++;
        if (d->p < d->end && *d->p == '=') {
            d->p++;
            while (d->p < d->end && is_space(*d->p)) d->p++;
            if (d->p < d->end && (*d->p == '"' || *d->p == '\'')) {
                char quote = *d->p++;
                const char *value = d->p;
                while (d->p < d->end && *d->p != quote) d->p++;
                v = (Str){value, (usize)(d->p - value)};
                if (d->p < d->end) d->p++;
            } else {
                const char *value = d->p;
                while (d->p < d->end && !is_space(*d->p) && *d->p != '>') d->p++;
                v = (Str){value, (usize)(d->p - value)};
            }
        }
        if (!k.len)
            d->p++; // a stray character
        else if (t->count < MAX_ATTRS) {
            t->names[t->count] = k;
            t->values[t->count++] = v;
        }
    }
}

static bool drawn(Str color) {
    return color.len && !str_eq(color, S("none")) && !str_eq(color, S("transparent"));
}

static void apply_property(Doc *d, Style *st, Str name, Str value) {
    value = str_trim(value);
    f64 n;
    if (str_eq(name, S("fill")))
        st->fill = drawn(value);
    else if (str_eq(name, S("stroke")))
        st->stroke = drawn(value);
    else if (str_eq(name, S("stroke-width")) && value_number(value, &n))
        st->width = MAX(n, 0);
    else if (str_eq(name, S("fill-rule")))
        st->evenodd = str_eq(value, S("evenodd"));
    else if (str_eq(name, S("display")))
        st->hidden |= str_eq(value, S("none"));
    else if (str_eq(name, S("visibility")))
        st->hidden |= str_eq(value, S("hidden")) || str_eq(value, S("collapse"));
    else if (str_eq(name, S("opacity")) && value_number(value, &n))
        st->hidden |= n <= 0;
    else if (str_eq(name, S("fill-opacity")) && value_number(value, &n))
        st->fill &= n > 0;
    else if (str_eq(name, S("stroke-opacity")) && value_number(value, &n))
        st->stroke &= n > 0;
    else if (str_eq(name, S("transform")) && value.len)
        problem(d, "uses transform, which an icon cannot have", S(""));
}

// Presentation attributes, then style="...", which wins over them.
static void apply_style(Doc *d, Style *st, const Tag *t) {
    for (u32 i = 0; i < t->count; i++)
        if (!str_eq(t->names[i], S("style"))) apply_property(d, st, t->names[i], t->values[i]);
    for (Str rest = attr(t, "style", NULL); rest.len;) {
        usize end = MIN(str_find_char(rest, ';'), rest.len);
        Str decl = str_sub(rest, 0, end);
        usize colon = str_find_char(decl, ':');
        if (colon != STR_NPOS)
            apply_property(d, st, str_trim(str_sub(decl, 0, colon)),
                           str_sub(decl, colon + 1, decl.len));
        rest = str_sub(rest, end + 1, rest.len);
    }
}

static void set_view(Doc *d, const Tag *t) {
    f64 box[4] = {0};
    Str vb = attr(t, "viewBox", NULL);
    Path p = {.p = vb.ptr, .end = vb.ptr + vb.len};
    bool have = vb.len > 0;
    for (int i = 0; i < 4 && have; i++) {
        skip(&p);
        const char *before = p.p;
        box[i] = number(&p);
        have = p.p != before;
    }
    if (!have) {
        box[0] = box[1] = 0;
        box[2] = attr_number(t, "width", 0);
        box[3] = attr_number(t, "height", 0);
    }
    if (box[2] <= 0 || box[3] <= 0) {
        problem(d, "has no usable viewBox, width or height", S(""));
        return;
    }
    f64 scale = d->size / MAX(box[2], box[3]);
    d->view = (View){scale, (d->size - box[2] * scale) / 2 - box[0] * scale,
                     (d->size - box[3] * scale) / 2 - box[1] * scale};
}

static void draw_shape(Doc *d, const Tag *t, const Style *st) {
    Path s = {.view = &d->view, .limits = &d->limits};
    Str name = t->name;
    bool whole = true, fill = st->fill;
    if (str_eq(name, S("path"))) {
        whole = parse_path(&s, attr(t, "d", NULL));
    } else if (str_eq(name, S("rect"))) {
        bool has_rx, has_ry;
        f64 rx = attr_number(t, "rx", 0), ry = attr_number(t, "ry", 0);
        attr(t, "rx", &has_rx);
        attr(t, "ry", &has_ry);
        rect_path(&s, attr_number(t, "x", 0), attr_number(t, "y", 0), attr_number(t, "width", 0),
                  attr_number(t, "height", 0), has_rx ? rx : ry, has_ry ? ry : rx);
    } else if (str_eq(name, S("circle"))) {
        f64 r = attr_number(t, "r", 0);
        ellipse_path(&s, attr_number(t, "cx", 0), attr_number(t, "cy", 0), r, r);
    } else if (str_eq(name, S("ellipse"))) {
        bool has_rx, has_ry;
        f64 rx = attr_number(t, "rx", 0), ry = attr_number(t, "ry", 0);
        attr(t, "rx", &has_rx);
        attr(t, "ry", &has_ry);
        ellipse_path(&s, attr_number(t, "cx", 0), attr_number(t, "cy", 0), has_rx ? rx : ry,
                     has_ry ? ry : rx);
    } else if (str_eq(name, S("line"))) {
        move_to(&s, attr_number(t, "x1", 0), attr_number(t, "y1", 0));
        line_to(&s, attr_number(t, "x2", 0), attr_number(t, "y2", 0));
        fill = false; // a line has no inside
    } else {
        whole = points_path(&s, attr(t, "points", NULL), str_eq(name, S("polygon")));
    }
    close_path(&s, true);
    if (!whole) problem(d, "has path data that cannot be read", S(""));
    if (s.segments.len && fill) {
        d->drew = true;
        if (d->sum) fill_path(&s, st->evenodd, d->size, d->sum);
    }
    if (s.segments.len && st->stroke && st->width > 0) {
        d->drew = true;
        if (d->sum) stroke_path(&s, st->width * d->view.scale / 2, d->size, d->sum, &d->limits);
    }
    array_free(&s.segments);
}

static bool one_of(Str name, const char *const *names, usize count) {
    for (usize i = 0; i < count; i++)
        if (str_eq(name, str_from_cstr(names[i]))) return true;
    return false;
}

static void walk(Doc *d) {
    static const char *const shapes[] = {"path", "rect",     "circle", "ellipse",
                                         "line", "polyline", "polygon"};
    static const char *const groups[] = {"svg", "g", "a", "switch"};
    // What would be drawn wrongly, or not at all, without anything said.
    static const char *const refused[] = {"image",  "text",  "tspan",         "textPath", "use",
                                          "script", "style", "foreignObject", "feImage"};
    Style stack[MAX_DEPTH + 1];
    stack[0] = (Style){.fill = true, .width = 1};
    u32 depth = 0, beyond = 0; // beyond: opened past MAX_DEPTH
    Tag t;
    while (next_tag(d, &t)) {
        if (t.closing) {
            if (beyond)
                beyond--;
            else if (depth)
                depth--;
            continue;
        }
        Style st = stack[depth];
        bool shape = one_of(t.name, shapes, ARRAY_LEN(shapes));
        if (one_of(t.name, refused, ARRAY_LEN(refused))) {
            problem(d, NULL, t.name);
            st.hidden = true;
        } else if (!shape && !one_of(t.name, groups, ARRAY_LEN(groups))) {
            st.hidden = true; // <defs>, <clipPath>, <title>...
        }
        if (str_eq(t.name, S("svg")) && !d->have_root) {
            d->have_root = true;
            set_view(d, &t);
        }
        apply_style(d, &st, &t);
        if (beyond || depth == MAX_DEPTH) {
            problem(d, "is nested too deeply", S(""));
            st.hidden = true;
        }
        if (shape && !st.hidden) draw_shape(d, &t, &st);
        if (t.empty) continue;
        if (depth < MAX_DEPTH && !beyond)
            stack[++depth] = st;
        else
            beyond++;
    }
}

static void run(Doc *d, Str svg, int size, f32 *sum) {
    *d = (Doc){.p = svg.ptr,
               .end = svg.ptr + svg.len,
               .size = size,
               .sum = sum,
               .view = {size / 24.0, 0, 0}, // until an <svg> says otherwise
               .limits = {MAX_SEGMENTS, MAX_STROKE_WORK, false}};
    walk(d);
}

void svg_render(Str svg, int size, u8 *coverage) {
    f32 *sum = calloc((usize)size * (usize)size, sizeof *sum);
    ASSERT(sum);
    Doc d;
    run(&d, svg, size, sum);
    for (int i = 0; i < size * size; i++) coverage[i] = (u8)(CLAMP(sum[i], 0, 1) * 255 + 0.5f);
    free(sum);
}

bool svg_check(Str svg, Arena *arena, Str *error) {
    const char *why = NULL;
    Doc d = {0};
    if (svg.len > SVG_MAX_BYTES) {
        why = "is larger than 32 KB";
    } else {
        run(&d, svg, 64, NULL);
        if (!d.have_root)
            why = "is not an SVG file";
        else if (d.problem)
            why = d.problem;
        else if (d.element.len)
            why = NULL; // said below, with the element's name
        else if (d.limits.exceeded)
            why = "is too detailed";
        else if (!d.drew)
            why = "draws nothing";
        else
            return true;
    }
    if (error)
        *error = why ? str_fmt(arena, "%s", why)
                     : str_fmt(arena, "uses <%.*s>, which an icon cannot have",
                               (int)MIN(d.element.len, 40), d.element.ptr);
    return false;
}
