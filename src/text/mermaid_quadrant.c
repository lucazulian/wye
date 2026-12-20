// Quadrant charts ("quadrantChart"), as Mermaid 11 draws them.
//
// Understood: title, accTitle, accDescr; `x-axis Low --> High`, `x-axis Low -->` (Mermaid then
// writes an arrow after the label) and `x-axis Low`, the same for y-axis; `quadrant-1 Text` to
// `quadrant-4 Text` (1 is the top right, 2 the top left, 3 the bottom left, 4 the bottom right);
// points `Name: [0.3, 0.6]`, each coordinate 1, 0 or 0 followed by a fraction, as Mermaid's
// lexer takes them, then maybe `radius: 12, color: #ff3300, stroke-color: #10f0f0,
// stroke-width: 5px` (a whole number, a hex color of 3 or 6 digits, whole pixels), and a class
// `Name:::cls: [x, y]` with `classDef cls color: #109060, radius: 10`; the point's own styles
// win over its class's. Texts may be quoted. A style other than those four, or a value not of
// its kind, is refused, as Mermaid refuses it; so is a point outside 0 to 1.
//
// Laid out as Mermaid lays it out: a square of four tinted quadrants with a frame and the two
// middle lines; a quadrant's text in its middle, or at its top when there are points; each
// point a disc with its name under it; the x-axis labels under the square (at the top when
// there are no points), centred on each half, or from the left when there is only one; the
// y-axis labels to the left, written across rather than turned as Mermaid turns them, at the
// middle of each half, or from the bottom when there is only one.
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

#define MAX_POINTS 500
#define MAX_CLASSES 64

typedef struct PointStyle {
    bool has_radius, has_color, has_stroke, has_width;
    f32 radius, stroke_w;
    u32 color, stroke;
} PointStyle;

typedef struct Point {
    Str name, cls;
    f32 x, y;
    PointStyle style;
} Point;

typedef struct Class {
    Str name;
    PointStyle style;
} Class;

static bool all_digits(Str t) {
    if (!t.len) return false;
    for (usize i = 0; i < t.len; i++)
        if (t.ptr[i] < '0' || t.ptr[i] > '9') return false;
    return true;
}

// #rgb or #rrggbb, the # being optional as in Mermaid's check.
static bool hex_color(Str t, u32 *rgb) {
    if (t.len && t.ptr[0] == '#') t = str_sub(t, 1, t.len);
    if (t.len != 3 && t.len != 6) return false;
    u32 v = 0;
    for (usize i = 0; i < t.len; i++) {
        char c = t.ptr[i];
        u32 d = c >= '0' && c <= '9'   ? (u32)(c - '0')
                : c >= 'a' && c <= 'f' ? (u32)(c - 'a' + 10)
                : c >= 'A' && c <= 'F' ? (u32)(c - 'A' + 10)
                                       : 16;
        if (d == 16) return false;
        v = v << 4 | d;
    }
    if (t.len == 3) v = (v >> 8 & 0xf) * 0x110000 + (v >> 4 & 0xf) * 0x1100 + (v & 0xf) * 0x11;
    *rgb = v;
    return true;
}

// "radius: 12, color: #ff3300, ...": false when a style is unknown or its value is not valid.
static bool read_styles(Str text, PointStyle *st) {
    while (text.len) {
        usize comma = str_find_char(text, ',');
        Str one = str_trim(str_sub(text, 0, comma == STR_NPOS ? text.len : comma));
        text = comma == STR_NPOS ? (Str){0} : str_trim(str_sub(text, comma + 1, text.len));
        Str key, value;
        if (!mermaid_split(one, S(":"), &key, &value)) return false;
        if (str_eq(key, S("radius"))) {
            if (!all_digits(value) || value.len > 4) return false;
            f64 r = 0; // mutate: ignore: mermaid_number reads every run of digits
            mermaid_number(value, &r);
            st->has_radius = true, st->radius = (f32)MIN(r, 200);
        } else if (str_eq(key, S("color"))) {
            if (!hex_color(value, &st->color)) return false;
            st->has_color = true;
        } else if (str_eq(key, S("stroke-color"))) {
            if (!hex_color(value, &st->stroke)) return false;
            st->has_stroke = true;
        } else if (str_eq(key, S("stroke-width"))) {
            if (!str_ends_with(value, S("px"))) return false;
            Str num = str_sub(value, 0, value.len - 2);
            if (!all_digits(num) || num.len > 4) return false;
            f64 w = 0; // mutate: ignore: mermaid_number reads every run of digits
            mermaid_number(num, &w);
            st->has_width = true, st->stroke_w = (f32)MIN(w, 50);
        } else {
            return false;
        }
    }
    return true;
}

// A coordinate as Mermaid's lexer takes it: 1, 0, or 0 and a fraction.
static bool coordinate(Str t, f32 *out) {
    f64 v;
    if (!str_eq(t, S("1")) && !(t.len && t.ptr[0] == '0')) return false;
    if (t.len > 1 && (t.ptr[1] != '.' || t.len < 3 || !all_digits(str_sub(t, 2, t.len))))
        return false;
    if (!mermaid_number(t, &v)) return false; // mutate: ignore: always a number by now
    *out = (f32)v;
    return true;
}

// `Name: [x, y] styles` or `Name:::cls: [x, y] styles`.
static bool read_point(Arena *arena, Str line, Point *p) {
    usize open = str_find_char(line, '[');
    if (open == STR_NPOS) return false;
    Str head = str_trim(str_sub(line, 0, open));
    if (!head.len || head.ptr[head.len - 1] != ':') return false;
    head = str_trim(str_sub(head, 0, head.len - 1));
    usize cls = str_find(head, S(":::"));
    *p = (Point){0};
    if (cls != STR_NPOS) {
        p->cls = str_trim(str_sub(head, cls + 3, head.len));
        head = str_trim(str_sub(head, 0, cls));
        if (!p->cls.len) return false;
    }
    if (!head.len) return false;
    p->name = mermaid_label(arena, head);
    Str rest = str_sub(line, open + 1, line.len);
    usize close = str_find_char(rest, ']');
    if (close == STR_NPOS) return false;
    Str xs, ys;
    if (!mermaid_split(str_sub(rest, 0, close), S(","), &xs, &ys)) return false;
    if (!coordinate(xs, &p->x) || !coordinate(ys, &p->y)) return false;
    return read_styles(str_trim(str_sub(rest, close + 1, rest.len)), &p->style);
}

// `Low --> High`, `Low -->` or `Low`: the two labels (the second may be empty).
static void read_axis(Arena *arena, Str text, Str *low, Str *high) {
    usize arrow = str_find(text, S("--"));
    if (arrow != STR_NPOS) {
        usize end = arrow;
        while (end < text.len && text.ptr[end] == '-') end++;
        if (end < text.len && text.ptr[end] == '>') {
            *low = mermaid_label(arena, str_sub(text, 0, arrow));
            *high = mermaid_label(arena, str_sub(text, end + 1, text.len));
            if (!high->len) *low = str_concat(arena, *low, S(" \xe2\x9f\xb6"));
            return;
        }
    }
    *low = mermaid_label(arena, text);
    *high = (Str){0};
}

static void apply_style(PointStyle *to, const PointStyle *from) {
    if (from->has_radius && !to->has_radius) to->has_radius = true, to->radius = from->radius;
    if (from->has_color && !to->has_color) to->has_color = true, to->color = from->color;
    if (from->has_stroke && !to->has_stroke) to->has_stroke = true, to->stroke = from->stroke;
    if (from->has_width && !to->has_width) to->has_width = true, to->stroke_w = from->stroke_w;
}

typedef struct Chart {
    Str title, x_low, x_high, y_low, y_high, quadrant[4];
    Point *points;
    Class *classes;
    u32 point_count, class_count;
} Chart;

static bool read_line(Arena *arena, Str line, Chart *c) {
    if (mermaid_common_line(line, &c->title)) return true;
    if (mermaid_word(line, "x-axis", NULL)) {
        read_axis(arena, mermaid_rest(line, 6), &c->x_low, &c->x_high);
        return c->x_low.len > 0;
    }
    if (mermaid_word(line, "y-axis", NULL)) {
        read_axis(arena, mermaid_rest(line, 6), &c->y_low, &c->y_high);
        return c->y_low.len > 0;
    }
    for (u32 q = 0; q < 4; q++) {
        char word[16] = "quadrant-1";
        word[9] = (char)('1' + q);
        if (mermaid_word(line, word, NULL)) {
            c->quadrant[q] =
                mermaid_label(arena, mermaid_rest(line, 10)); // mutate: ignore: a blank follows
            return c->quadrant[q].len > 0;
        }
    }
    if (mermaid_word(line, "classDef", NULL)) {
        Str rest = mermaid_rest(line, 8); // mutate: ignore: a blank follows
        usize blank = 0;
        while (blank < rest.len && rest.ptr[blank] != ' ' && rest.ptr[blank] != '\t') blank++;
        if (!blank || c->class_count == MAX_CLASSES) return false;
        Class *k = &c->classes[c->class_count++];
        *k = (Class){.name = str_sub(rest, 0, blank)};
        return read_styles(mermaid_rest(rest, blank), &k->style);
    }
    if (c->point_count == MAX_POINTS) return false;
    if (!read_point(arena, line, &c->points[c->point_count])) return false;
    c->point_count++;
    return true;
}

bool mermaid_draw_quadrant(MermaidScene *s, const MermaidSource *src) {
    if (src->head.len) return false; // mutate: ignore: an empty scene is refused
    Chart c = {.title = src->title};
    c.points = arena_alloc_n(s->arena, Point, MAX_POINTS);
    c.classes = arena_alloc_n(s->arena, Class, MAX_CLASSES);
    for (u32 i = 0; i < src->count; i++)
        if (!read_line(s->arena, src->lines[i].text, &c))
            return false; // mutate: ignore: an empty scene is refused
    for (u32 i = 0; i < c.point_count; i++) {
        // A class named after its point: the last definition of that name, as Mermaid's map.
        for (u32 k = c.class_count; k-- > 0;) {
            if (!str_eq(c.classes[k].name, c.points[i].cls)) continue;
            apply_style(&c.points[i].style, &c.classes[k].style);
            break;
        }
    }

    MermaidMetrics m = s->m;
    f32 thin = MAX(1, roundf(m.line_h / 13));
    f32 size = roundf(m.line_h * 26), half = size * 0.5f, pad = roundf(m.line_h * 0.5f);
    bool points = c.point_count > 0;
    MermaidPaint none = mermaid_paint(MERMAID_TONE_NONE), text = mermaid_paint(MERMAID_TONE_TEXT);
    // Quadrants 1 to 4: top right, top left, bottom left, bottom right.
    static const f32 k_qx[4] = {1, 0, 0, 1}, k_qy[4] = {0, 0, 1, 1};
    static const f32 k_alpha[4] = {0.22f, 0.16f, 0.10f, 0.16f};
    for (u32 q = 0; q < 4; q++)
        mermaid_rect(s, k_qx[q] * half, k_qy[q] * half, half, half,
                     mermaid_paint_alpha(MERMAID_TONE_EDGE, k_alpha[q]), none, 0, 0);
    MermaidPaint grid = mermaid_paint(MERMAID_TONE_GRID);
    mermaid_segment(s, half, 0, half, size, grid, thin, MERMAID_DASH_NONE);
    mermaid_segment(s, 0, half, size, half, grid, thin, MERMAID_DASH_NONE);
    mermaid_rect(s, 0, 0, size, size, none, mermaid_paint(MERMAID_TONE_EDGE), thin * 2, 0);
    for (u32 q = 0; q < 4; q++) {
        f32 cx = k_qx[q] * half + half * 0.5f;
        f32 cy = points ? k_qy[q] * half + pad + mermaid_label_size(m, c.quadrant[q]).h * 0.5f
                        : k_qy[q] * half + half * 0.5f;
        mermaid_label_at(s, cx, cy, c.quadrant[q], MERMAID_CENTER, 0, text);
    }

    // The axes' labels: two centred on the halves, or one from the start of the side.
    f32 x_y = points ? size + pad : -pad - m.line_h;
    if (c.x_high.len) {
        mermaid_text(s, half * 0.5f, x_y, c.x_low, MERMAID_CENTER, 0, text);
        mermaid_text(s, half * 1.5f, x_y, c.x_high, MERMAID_CENTER, 0, text);
    } else {
        mermaid_text(s, 0, x_y, c.x_low, MERMAID_LEFT, 0, text);
    }
    f32 y_x = -pad;
    if (c.y_high.len) {
        mermaid_text(s, y_x, half * 1.5f - m.line_h * 0.5f, c.y_low, MERMAID_RIGHT, 0, text);
        mermaid_text(s, y_x, half * 0.5f - m.line_h * 0.5f, c.y_high, MERMAID_RIGHT, 0, text);
    } else {
        mermaid_text(s, y_x, size - m.line_h, c.y_low, MERMAID_RIGHT, 0, text);
    }

    // Mermaid puts the points written last under the others.
    for (u32 i = c.point_count; i-- > 0;) {
        const Point *p = &c.points[i];
        f32 x = p->x * size, y = (1 - p->y) * size;
        f32 r = p->style.has_radius ? p->style.radius : roundf(m.line_h * 0.32f);
        MermaidPaint fill =
            p->style.has_color ? mermaid_rgb(p->style.color) : mermaid_paint(MERMAID_TONE_EDGE);
        MermaidPaint stroke = p->style.has_stroke ? mermaid_rgb(p->style.stroke) : fill;
        f32 width = p->style.has_width ? p->style.stroke_w : 0;
        if (r > 0) mermaid_rect(s, x - r, y - r, 2 * r, 2 * r, fill, stroke, width, r);
        mermaid_label_at(s, x, y + r + pad * 0.5f + mermaid_label_size(m, p->name).h * 0.5f,
                         p->name, MERMAID_CENTER, 0, text);
    }
    mermaid_finish(s, c.title);
    return true;
}
