// Radar charts ("radar-beta", "radar"), as Mermaid 11 draws them.
//
// Understood: title, accTitle, accDescr; axes `axis a["Label"], b, c` (several lines add up);
// curves `curve name["Label"]{1, 2, 3}` with a value for each axis in order, or
// `curve name{a: 1, b: 2}` naming the axes (the colon may be left out; a curve that names
// axes must name every one), several on a line, the braces maybe spanning lines; and the
// options `showLegend true|false`, `ticks N`, `max N`, `min N`, `graticule circle|polygon`,
// several on a line separated by commas, the last of each winning. Numbers have no sign, as in
// Mermaid's grammar; more than 32 ticks are taken as 32. Ids are letters, digits, _ and -,
// not ending with -. Anything else is refused.
//
// Laid out as Mermaid lays it out: the first axis straight up and the others clockwise, each a
// line from the middle with its label just beyond its end; `ticks` rings of the graticule,
// circles or polygons; each curve over them, filled translucent in its series color and
// outlined, its values placed between min (0 unless given) and max (the largest value unless
// given), clipped to that range; with circles the curve is rounded through its points, as
// Mermaid's (cubic pieces of tension 0.17), with polygons it is straight. A curve that has not
// one value per axis is not drawn, as in Mermaid. The legend, a square and the label of each
// curve, is at the top right.
#include "text/mermaid_draw.h"

#include <math.h>

#define MAX_AXES 64
#define MAX_CURVES 64
#define MAX_TICKS 32
#define PI_F 3.14159265f

typedef struct Axis {
    Str id, label;
} Axis;

typedef struct Curve {
    Str id, label;
    Str ids[MAX_AXES]; // the axes named, or empty
    f64 values[MAX_AXES];
    u32 count;
} Curve;

typedef struct Radar {
    Axis axes[MAX_AXES];
    Curve curves[MAX_CURVES];
    u32 axis_count, curve_count;
    bool legend, polygon, has_max;
    f64 ticks, max, min;
    Str title;
} Radar;

static bool id_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// An id at the start of *text, which moves past it.
static bool take_id(Str *text, Str *id) {
    usize n = 0;
    while (n < text->len && (id_char(text->ptr[n]) || (n && text->ptr[n] == '-'))) n++;
    while (n > 0 && text->ptr[n - 1] == '-') n--;
    if (!n) return false;
    *id = str_sub(*text, 0, n);
    *text = mermaid_rest(*text, n);
    return true;
}

// A number without a sign, as the grammar writes it, at the start of *text.
static bool take_number(Str *text, f64 *out) {
    usize n = 0;
    while (n < text->len && ((text->ptr[n] >= '0' && text->ptr[n] <= '9') || text->ptr[n] == '.'))
        n++;
    Str num = str_sub(*text, 0, n);
    if (!n || num.ptr[0] == '.' || num.ptr[n - 1] == '.' || !mermaid_number(num, out)) return false;
    *text = mermaid_rest(*text, n);
    return true;
}

static bool take_char(Str *text, char c) {
    if (!text->len || text->ptr[0] != c) return false;
    *text = mermaid_rest(*text, 1);
    return true;
}

// An optional ["Label"] after an id.
static bool take_label(Arena *arena, Str *text, Str *label) {
    if (!take_char(text, '[')) return true;
    if (!text->len || (text->ptr[0] != '"' && text->ptr[0] != '\'')) return false;
    usize close = str_find_char(str_sub(*text, 1, text->len), text->ptr[0]);
    if (close == STR_NPOS) return false; // mutate: ignore: the '"' left behind is refused
    *label = mermaid_label(arena, str_sub(*text, 1, close + 1));
    *text = mermaid_rest(*text, close + 2);
    return take_char(text, ']');
}

static bool read_axes(Arena *arena, Str text, Radar *r) {
    do {
        if (r->axis_count == MAX_AXES) return false;
        Axis *a = &r->axes[r->axis_count++];
        if (!take_id(&text, &a->id)) return false;
        a->label = a->id;
        if (!take_label(arena, &text, &a->label)) return false;
    } while (take_char(&text, ','));
    return text.len == 0;
}

// The entries between the braces: all numbers, or all `axis: number`.
static bool read_entries(Str *text, Curve *c) {
    bool named =
        text->len && id_char(text->ptr[0]) && !(text->ptr[0] >= '0' && text->ptr[0] <= '9');
    do {
        if (c->count == MAX_AXES) return false; // mutate: ignore: '}' is then missing
        if (named) {
            if (!take_id(text, &c->ids[c->count])) return false;
            take_char(text, ':');
        }
        // The text is left where the number is not, and refused by the caller.
        if (!take_number(text, &c->values[c->count])) return false; // mutate: ignore: see above
        c->count++;
    } while (take_char(text, ','));
    return take_char(text, '}');
}

static bool read_curves(Arena *arena, Str text, Radar *r) {
    do {
        if (r->curve_count == MAX_CURVES) return false;
        Curve *c = &r->curves[r->curve_count++];
        if (!take_id(&text, &c->id)) return false;
        c->label = c->id;
        if (!take_label(arena, &text, &c->label) || !take_char(&text, '{')) return false;
        if (!read_entries(&text, c)) return false;
    } while (take_char(&text, ','));
    return text.len == 0;
}

static bool read_options(Str text, Radar *r) {
    do {
        if (mermaid_word(text, "showLegend", NULL)) {
            text = mermaid_rest(text, 10); // mutate: ignore: a blank follows
            if (mermaid_word(text, "true", ","))
                r->legend = true, text = mermaid_rest(text, 4);
            else if (mermaid_word(text, "false", ","))
                r->legend = false, text = mermaid_rest(text, 5);
            else
                return false;
        } else if (mermaid_word(text, "graticule", NULL)) {
            text = mermaid_rest(text, 9); // mutate: ignore: a blank follows
            if (mermaid_word(text, "circle", ","))
                r->polygon = false, text = mermaid_rest(text, 6);
            else if (mermaid_word(text, "polygon", ","))
                r->polygon = true, text = mermaid_rest(text, 7);
            else
                return false;
        } else if (mermaid_word(text, "ticks", NULL)) {
            text = mermaid_rest(text, 5);                     // mutate: ignore: a blank follows
            if (!take_number(&text, &r->ticks)) return false; // mutate: ignore: then refused
        } else if (mermaid_word(text, "max", NULL)) {
            text = mermaid_rest(text, 3); // mutate: ignore: a blank follows
            if (!take_number(&text, &r->max)) return false;
            r->has_max = true;
        } else if (mermaid_word(text, "min", NULL)) {
            text = mermaid_rest(text, 3); // mutate: ignore: a blank follows
            if (!take_number(&text, &r->min)) return false;
        } else {
            return false;
        }
    } while (take_char(&text, ','));
    return text.len == 0;
}

// The values of a curve in the order of the axes and their count, or false when it names an
// axis it lacks.
static bool curve_values(const Radar *r, const Curve *c, f64 *out, u32 *count) {
    if (!c->count || !c->ids[0].len) {
        for (u32 i = 0; i < c->count; i++) out[i] = c->values[i];
        *count = c->count;
        return true;
    }
    for (u32 a = 0; a < r->axis_count; a++) {
        bool found = false;
        for (u32 k = 0; k < c->count && !found; k++) {
            if (!str_eq(c->ids[k], r->axes[a].id)) continue;
            out[a] = c->values[k];
            found = true;
        }
        if (!found) return false;
    }
    *count = r->axis_count;
    return true;
}

static i32 brace_depth(Str line) {
    i32 depth = 0;
    for (usize i = 0; i < line.len; i++)
        depth += line.ptr[i] == '{' ? 1 : line.ptr[i] == '}' ? -1 : 0;
    return depth;
}

// A line, with those after it while the braces it opens are not closed.
static Str joined_line(Arena *arena, const MermaidSource *src, u32 *i) {
    Str line = src->lines[*i].text;
    while (brace_depth(line) > 0 && *i + 1 < src->count) {
        (*i)++;
        line = str_fmt(arena, "%.*s %.*s", STR_ARG(line), STR_ARG(src->lines[*i].text));
    }
    return line;
}

// The closed curve Mermaid draws through the points: a cubic piece between each two, its
// handles along the line from the point before to the point after.
static u32 round_curve(const MermaidPoint *p, u32 n, MermaidPoint *out) {
    enum { STEPS = 12 };
    const f32 tension = 0.17f;
    u32 count = 0;
    for (u32 i = 0; i < n; i++) {
        MermaidPoint p0 = p[(i + n - 1) % n], p1 = p[i], p2 = p[(i + 1) % n], p3 = p[(i + 2) % n];
        MermaidPoint c1 = {p1.x + (p2.x - p0.x) * tension, p1.y + (p2.y - p0.y) * tension};
        MermaidPoint c2 = {p2.x - (p3.x - p1.x) * tension, p2.y - (p3.y - p1.y) * tension};
        MermaidPoint piece[STEPS + 1];
        mermaid_bezier(p1, c1, c2, p2, piece, STEPS + 1);
        for (u32 k = 0; k < STEPS; k++) out[count++] = piece[k];
    }
    return count;
}

static void draw_curve(MermaidScene *s, const Radar *r, const f64 *values, u32 index, f32 radius,
                       f32 thin) {
    u32 n = r->axis_count;
    MermaidPoint p[MAX_AXES];
    for (u32 i = 0; i < n; i++) {
        f64 v = CLAMP(values[i], r->min, r->max);
        f32 d = (f32)(radius * (v - r->min) / (r->max - r->min));
        f32 a = 2 * PI_F * (f32)i / (f32)n - PI_F / 2;
        p[i] = (MermaidPoint){d * cosf(a), d * sinf(a)};
    }
    MermaidPoint *outline = arena_alloc_n(s->arena, MermaidPoint, n * 12 + 2);
    u32 count = 0;
    if (r->polygon) {
        for (u32 i = 0; i < n; i++) outline[count++] = p[i];
    } else {
        count = round_curve(p, n, outline);
    }
    outline[count] = outline[0];
    // The fill is a fan from the middle, around which a radar's curve turns once.
    MermaidPoint *fan = arena_alloc_n(s->arena, MermaidPoint, count + 2);
    fan[0] = (MermaidPoint){0, 0};
    for (u32 i = 0; i <= count; i++) fan[i + 1] = outline[i];
    mermaid_polygon(s, fan, count + 2, mermaid_series(index, 0.35f),
                    mermaid_paint(MERMAID_TONE_NONE), 0);
    mermaid_line(s, outline, count + 1, mermaid_series(index, 1), thin * 2, MERMAID_DASH_NONE);
}

bool mermaid_draw_radar(MermaidScene *s, const MermaidSource *src) {
    if (src->head.len) return false; // mutate: ignore: an empty scene is refused
    Radar *r = arena_alloc(s->arena, Radar);
    *r = (Radar){.legend = true, .ticks = 5, .title = src->title};
    for (u32 i = 0; i < src->count; i++) {
        Str line = joined_line(s->arena, src, &i);
        bool ok = mermaid_common_line(line, &r->title) ? true
                  : mermaid_word(line, "axis", NULL) ? read_axes(s->arena, mermaid_rest(line, 4), r)
                  : mermaid_word(line, "curve", NULL)
                      ? read_curves(s->arena, mermaid_rest(line, 5), r)
                      : read_options(line, r);
        if (!ok) return false; // mutate: ignore: an empty scene is refused
    }
    if (!r->axis_count) return false; // mutate: ignore: an empty scene is refused
    f64 *values = arena_alloc_n(s->arena, f64, (usize)MAX_CURVES * MAX_AXES);
    u32 counts[MAX_CURVES];
    f64 largest = 0;
    bool any = false;
    for (u32 c = 0; c < r->curve_count; c++) {
        if (!curve_values(r, &r->curves[c], values + c * MAX_AXES, &counts[c]))
            return false;                     // mutate: ignore: an empty scene is refused
        for (u32 i = 0; i < counts[c]; i++) { // mutate: ignore: one more is 0 or included
            f64 v = values[c * MAX_AXES + i];
            largest = any ? MAX(largest, v) : v;
            any = true;
        }
    }
    if (!r->has_max) r->max = largest;
    u32 ticks = (u32)MIN(ceil(r->ticks), MAX_TICKS);

    MermaidMetrics m = s->m;
    f32 thin = MAX(1, roundf(m.line_h / 13));
    f32 radius = roundf(m.line_h * 10);
    u32 n = r->axis_count;
    MermaidPaint none = mermaid_paint(MERMAID_TONE_NONE), grid = mermaid_paint(MERMAID_TONE_GRID);
    MermaidPaint faint = mermaid_paint_alpha(MERMAID_TONE_GROUP, 0.5f);
    for (u32 t = ticks; t >= 1; t--) {
        f32 d = radius * (f32)t / (f32)ticks;
        if (!r->polygon) {
            mermaid_ellipse(s, -d, -d, 2 * d, 2 * d, faint, grid, thin);
            continue;
        }
        MermaidPoint p[MAX_AXES + 1];
        for (u32 i = 0; i < n; i++) {
            f32 a = 2 * PI_F * (f32)i / (f32)n - PI_F / 2;
            p[i] = (MermaidPoint){d * cosf(a), d * sinf(a)};
        }
        p[n] = p[0];
        if (n >= 3) mermaid_polygon(s, p, n, faint, none, 0);
        mermaid_line(s, p, n + 1, grid, thin, MERMAID_DASH_NONE);
    }
    MermaidPaint dim = mermaid_paint(MERMAID_TONE_DIM), text = mermaid_paint(MERMAID_TONE_TEXT);
    for (u32 i = 0; i < n; i++) {
        f32 a = 2 * PI_F * (f32)i / (f32)n - PI_F / 2, ca = cosf(a), sa = sinf(a);
        mermaid_segment(s, 0, 0, radius * ca, radius * sa, dim, thin, MERMAID_DASH_NONE);
        // Beyond the end of the axis, anchored on the side it points to.
        f32 d = radius * 1.05f + m.cell_w * 0.5f, x = d * ca, y = d * sa;
        u8 align = ca > 0.01f ? MERMAID_LEFT : ca < -0.01f ? MERMAID_RIGHT : MERMAID_CENTER;
        MermaidSize size = mermaid_label_size(m, r->axes[i].label);
        f32 cy = sa > 0.01f ? y + size.h * 0.5f : sa < -0.01f ? y - size.h * 0.5f : y;
        mermaid_label_at(s, x, cy, r->axes[i].label, align, 0, text);
    }
    if (r->max > r->min) {
        for (u32 c = 0; c < r->curve_count; c++)
            if (counts[c] == n) draw_curve(s, r, values + c * MAX_AXES, c, radius, thin);
    }
    if (r->legend) {
        f32 lx = radius * 0.875f + m.gap, ly = -radius * 0.875f, row = roundf(m.line_h * 1.25f);
        f32 box = roundf(m.line_h * 0.75f);
        for (u32 c = 0; c < r->curve_count; c++) {
            f32 y = ly + (f32)c * row;
            mermaid_rect(s, lx, y + (m.line_h - box) * 0.5f, box, box, mermaid_series(c, 0.6f),
                         mermaid_series(c, 1), thin, 0);
            Str first[1];
            mermaid_label_lines(r->curves[c].label, first, 1);
            mermaid_text(s, lx + box + m.cell_w * 0.5f, y, first[0], MERMAID_LEFT, 0, text);
        }
    }
    mermaid_finish(s, r->title);
    return true;
}
