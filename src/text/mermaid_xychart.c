// XY charts ("xychart-beta", "xychart"): bars and lines over categories or numbers, as
// Mermaid 11 draws them.
//
// Understood: "xychart-beta" with "vertical" (the default) or "horizontal"; title, accTitle,
// accDescr; `x-axis "Title" [a, b, "c d"]` (categories), `x-axis "Title" 1 --> 10` (a range of
// numbers), `x-axis "Title"` alone, or the data without a title; `y-axis "Title" 0 --> 100`,
// `y-axis "Title"` or the range alone; `bar "Name" [1, 2.5, -3]` and `line "Name" [...]`,
// the name optional, a value maybe followed by a quoted label (read and not shown), several
// series of each kind. Keywords are taken in any case, as Mermaid's lexer takes them. Texts may
// be quoted; unquoted, their words keep their spaces (Mermaid's lexer runs them together). A
// statement may end with ';'. Anything else is refused.
//
// Laid out as Mermaid lays it out, with these differences: bars of several series stand side
// by side in their category rather than over one another, and they rise from 0 (from the edge
// of the range when 0 is outside it) rather than from the bottom of the plot, so that when no
// range is given for the values it is widened to take in 0 when there are bars. Otherwise: the
// values that a range of categories has no room for are dropped; without an x-axis the values
// are spread over 1 to their count; with a range of numbers they are spread evenly over it;
// the value axis has d3's ticks for its range (about ten at most, fewer when the plot is short);
// the series take the series colors in the order written; the legend (a square for bars, a
// stroke for lines) lists the named series to the right. Horizontal charts put the categories
// down the left and the values along the top, as Mermaid does.
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

#define MAX_SERIES 32
#define MAX_VALUES 500
#define MAX_TICKS 64

typedef struct Series {
    bool line;
    Str name;
    f64 *values;
    u32 count;
} Series;

typedef struct Axis {
    Str title;
    bool range; // min and max were given
    f64 min, max;
} Axis;

typedef struct Chart {
    Str title;
    bool horizontal, has_x, band;
    Axis x, y;
    Str *categories;
    u32 category_count, series_count;
    Series series[MAX_SERIES];
} Chart;

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

// `word` at the start of the line in any case, followed by its end or a blank or one of `after`.
static bool word_ci(Str line, const char *word, const char *after) {
    usize n = 0;
    for (; word[n]; n++)
        if (n >= line.len || lower(line.ptr[n]) != word[n]) return false;
    if (n == line.len || line.ptr[n] == ' ' || line.ptr[n] == '\t') return true;
    for (const char *a = after; a && *a; a++)
        if (line.ptr[n] == *a) return true;
    return false;
}

// A text at the start of `t`: quoted ("..." or `...`), or the words up to one of `stops`.
static Str take_text(Arena *arena, Str *t, const char *stops) {
    if (t->len && t->ptr[0] == '"') {
        usize close = str_find_char(str_sub(*t, 1, t->len), '"');
        if (close == STR_NPOS) return (Str){0};
        Str text = str_sub(*t, 1, close + 1);
        *t = mermaid_rest(*t, close + 2);
        return mermaid_label(arena, text);
    }
    usize n = 0;
    while (n < t->len && !strchr(stops, t->ptr[n])) n++; // mutate: ignore: str_sub clamps
    Str text = str_trim(str_sub(*t, 0, n));
    *t = mermaid_rest(*t, n);
    return mermaid_label(arena, text);
}

// `min --> max` as the whole of `t`.
static bool read_range(Str t, f64 *min, f64 *max) {
    Str a, b;
    return mermaid_split(t, S("-->"), &a, &b) && mermaid_number(a, min) && mermaid_number(b, max);
}

// The last word of a text, when it is a number: where it starts, or STR_NPOS.
static usize trailing_number(Str t) {
    usize at = t.len;
    while (at > 0 && t.ptr[at - 1] != ' ' && t.ptr[at - 1] != '\t' && t.ptr[at - 1] != '"') at--;
    f64 v;
    return mermaid_number(str_sub(t, at, t.len), &v) ? at : STR_NPOS;
}

// What follows "x-axis" or "y-axis": a title, then categories (x only) or a range.
static bool read_axis(Arena *arena, Str t, Axis *axis, Chart *c, bool x) {
    *axis = (Axis){0};
    usize arrow = str_find(t, S("-->"));
    if (arrow != STR_NPOS) {
        Str left = str_trim(str_sub(t, 0, arrow));
        usize num = trailing_number(left);
        if (num == STR_NPOS) return false;
        Str title = str_trim(str_sub(left, 0, num));
        if (!read_range(str_sub(t, num, t.len), &axis->min, &axis->max)) return false;
        axis->range = true;
        axis->title = take_text(arena, &title, "");
        return title.len == 0;
    }
    axis->title = take_text(arena, &t, "[");
    if (!t.len) return true;
    if (!x || t.ptr[0] != '[' || t.ptr[t.len - 1] != ']') return false;
    Str list = str_trim(str_sub(t, 1, t.len - 1));
    c->band = true;
    c->category_count = 0;
    while (list.len) {
        if (c->category_count == MAX_VALUES) return false;
        Str item = take_text(arena, &list, ",");
        if (!item.len) return false;
        c->categories[c->category_count++] = item;
        if (!list.len) break;
        if (list.ptr[0] != ',') return false;
        list = mermaid_rest(list, 1);
        if (!list.len) return false;
    }
    return c->category_count > 0; // mutate: ignore: no categories leaves no places, refused
}

// What follows "bar" or "line": an optional name, then [values].
static bool read_series(Arena *arena, Str t, Series *s) {
    s->name = take_text(arena, &t, "[");
    if (!t.len || t.ptr[0] != '[' || t.ptr[t.len - 1] != ']') return false;
    Str list = str_trim(str_sub(t, 1, t.len - 1));
    s->values = arena_alloc_n(arena, f64, MAX_VALUES);
    while (list.len) {
        usize comma = str_find_char(list, ',');
        Str item = str_trim(str_sub(list, 0, comma == STR_NPOS ? list.len : comma));
        list = comma == STR_NPOS ? (Str){0} : mermaid_rest(list, comma + 1);
        // A value may carry a quoted label, which Mermaid keeps for nothing it shows here.
        usize quote = str_find_char(item, '"');
        if (quote != STR_NPOS) {
            if (item.ptr[item.len - 1] != '"' || item.len - quote < 2) return false;
            item = str_trim(str_sub(item, 0, quote));
        }
        if (s->count == MAX_VALUES || !mermaid_number(item, &s->values[s->count])) return false;
        if (fabs(s->values[s->count]) > 1e15) return false;
        s->count++;
        if (comma != STR_NPOS && !list.len) return false;
    }
    return s->count > 0;
}

static bool read_line(Arena *arena, Str line, Chart *c) {
    if (line.len && line.ptr[line.len - 1] == ';') line = str_trim(str_sub(line, 0, line.len - 1));
    if (word_ci(line, "title", "\"")) {
        Str t = mermaid_rest(line, 5);
        c->title = take_text(arena, &t, "");
        return true;
    }
    if (mermaid_common_line(line, NULL)) return true;
    if (word_ci(line, "x-axis", "\"[")) {
        c->has_x = true;
        c->band = false;
        return read_axis(arena, mermaid_rest(line, 6), &c->x, c, true);
    }
    if (word_ci(line, "y-axis", "\""))
        return read_axis(arena, mermaid_rest(line, 6), &c->y, c, false);
    bool bar = word_ci(line, "bar", "\"[");
    if (!bar && !word_ci(line, "line", "\"[")) return false;
    if (c->series_count == MAX_SERIES) return false;
    Series *s = &c->series[c->series_count++];
    *s = (Series){.line = !bar};
    return read_series(arena, mermaid_rest(line, bar ? 3 : 4), s);
}

// d3's tickIncrement and ticks: round steps of 1, 2 or 5 times a power of ten.
static u32 nice_ticks(f64 lo, f64 hi, u32 count, f64 *out) {
    if (!(hi > lo) || !count) {
        out[0] = lo;
        return 1;
    }
    f64 step = (hi - lo) / count, power = floor(log10(step)), error = step / pow(10, power);
    f64 factor = error >= sqrt(50) ? 10 : error >= sqrt(10) ? 5 : error >= sqrt(2) ? 2 : 1;
    step = factor * pow(10, power);
    f64 first = ceil(lo / step - 1e-9), last = floor(hi / step + 1e-9);
    u32 n = 0;
    for (f64 k = first; k <= last && n < MAX_TICKS; k++) out[n++] = k * step;
    return n;
}

static Str tick_text(Arena *arena, f64 v) {
    if (fabs(v) < 1e-12) v = 0;
    return mermaid_number_text(arena, v, 6);
}

// Where a value goes along an axis from a to b (pixels) for the range lo to hi.
static f32 scale(f64 v, f64 lo, f64 hi, f32 a, f32 b) {
    if (hi == lo) return (a + b) * 0.5f;
    return a + (f32)((v - lo) / (hi - lo)) * (b - a);
}

bool mermaid_draw_xychart(MermaidScene *s, const MermaidSource *src) {
    Chart *c = arena_alloc(s->arena, Chart);
    *c = (Chart){.title = src->title};
    c->categories = arena_alloc_n(s->arena, Str, MAX_VALUES);
    Str head = src->head;
    if (word_ci(head, "horizontal", NULL))
        c->horizontal = true, head = mermaid_rest(head, 10); // mutate: ignore: a blank follows
    else if (word_ci(head, "vertical", NULL))
        head = mermaid_rest(head, 8); // mutate: ignore: a blank follows
    if (head.len) return false;       // mutate: ignore: an empty scene is refused
    for (u32 i = 0; i < src->count; i++)
        if (!read_line(s->arena, src->lines[i].text, c))
            return false;               // mutate: ignore: an empty scene is refused
    if (!c->series_count) return false; // mutate: ignore: an empty scene is refused

    // The places along the category axis: the categories, or the longest series.
    u32 places = 0, bars = 0;
    for (u32 i = 0; i < c->series_count; i++) {
        if (c->band) c->series[i].count = MIN(c->series[i].count, c->category_count);
        places = MAX(places, c->series[i].count);
        bars += !c->series[i].line;
    }
    if (c->band) places = c->category_count;
    if (!c->has_x) c->x = (Axis){.range = true, .min = 1, .max = MAX(places, 1)};
    if (!places) return false; // mutate: ignore: an empty scene is refused
    f64 lo = c->y.min, hi = c->y.max;
    if (!c->y.range) {
        bool any = false;
        for (u32 i = 0; i < c->series_count; i++)
            for (u32 k = 0; k < c->series[i].count; k++) {
                f64 v = c->series[i].values[k];
                lo = any ? MIN(lo, v) : v, hi = any ? MAX(hi, v) : v;
                any = true;
            }
        if (bars) lo = MIN(lo, 0), hi = MAX(hi, 0);
        if (!any) lo = 0, hi = 1;
    }
    if (!isfinite(lo) || !isfinite(hi) || fabs(lo) > 1e15 || fabs(hi) > 1e15)
        return false; // mutate: ignore: an empty scene is refused

    MermaidMetrics m = s->m;
    f32 thin = MAX(1, roundf(m.line_h / 13)), pad = roundf(m.cell_w);
    MermaidPaint text = mermaid_paint(MERMAID_TONE_TEXT), dim = mermaid_paint(MERMAID_TONE_DIM);
    MermaidPaint grid = mermaid_paint(MERMAID_TONE_GRID), none = mermaid_paint(MERMAID_TONE_NONE);
    // The labels of the category axis: the categories, or numbers along the range.
    f64 cat_ticks[MAX_TICKS];
    u32 cat_tick_count = 0;
    f32 widest_cat = 0;
    if (c->band) {
        for (u32 i = 0; i < places; i++) // mutate: ignore: the next slot is an empty label
            widest_cat = MAX(widest_cat, mermaid_label_size(m, c->categories[i]).w);
    } else {
        f64 a = MIN(c->x.min, c->x.max), b = MAX(c->x.min, c->x.max);
        cat_tick_count = nice_ticks(a, b, 10, cat_ticks);
        for (u32 i = 0; i < cat_tick_count; i++)
            widest_cat = MAX(widest_cat, mermaid_text_width(m, tick_text(s->arena, cat_ticks[i])));
    }
    // Along the categories: room for each label; across: a fixed height of plot.
    f32 along = c->horizontal ? MAX(m.line_h * 18, (f32)places * m.line_h * 1.6f)
                              : MAX(m.cell_w * 70, (f32)places * (widest_cat + 2 * pad));
    f32 across = c->horizontal ? m.cell_w * 60 : m.line_h * 18;
    along = MIN(along, 20000);
    u32 want =
        (u32)CLAMP(c->horizontal ? across / (m.cell_w * 10) : across / (m.line_h * 2.5f), 2, 10);
    f64 ticks[MAX_TICKS];
    u32 tick_count = nice_ticks(MIN(lo, hi), MAX(lo, hi), want, ticks);

    // The plot is the box (0, 0, w, h); values go up (or right), categories right (or down).
    f32 w = c->horizontal ? across : along, h = c->horizontal ? along : across;
    f32 band = along / (f32)places;
    // The value axis: y from the bottom up, or x from the left.
#define VALUE_AT(v) (c->horizontal ? scale((v), lo, hi, 0, w) : scale((v), lo, hi, h, 0))
    // The middle of place i along the category axis.
    f32 *mid = arena_alloc_n(s->arena, f32, places);
    for (u32 i = 0; i < places; i++) {
        f32 t = band * ((f32)i + 0.5f);
        if (!c->band && places > 1) {
            f64 v = c->x.min + (c->x.max - c->x.min) * i / (places - 1);
            t = scale(v, MIN(c->x.min, c->x.max), MAX(c->x.min, c->x.max), band * 0.5f,
                      along - band * 0.5f);
        }
        mid[i] = t;
    }

    for (u32 i = 0; i < tick_count; i++) {
        f32 p = VALUE_AT(ticks[i]);
        Str label = tick_text(s->arena, ticks[i]);
        if (c->horizontal) {
            mermaid_segment(s, p, 0, p, h, grid, thin, MERMAID_DASH_NONE);
            mermaid_segment(s, p, -pad * 0.5f, p, 0, dim, thin, MERMAID_DASH_NONE);
            mermaid_text(s, p, -pad * 0.5f - m.line_h, label, MERMAID_CENTER, 0, dim);
        } else {
            mermaid_segment(s, 0, p, w, p, grid, thin, MERMAID_DASH_NONE);
            mermaid_segment(s, -pad * 0.5f, p, 0, p, dim, thin, MERMAID_DASH_NONE);
            mermaid_text(s, -pad, p - m.line_h * 0.5f, label, MERMAID_RIGHT, 0, dim);
        }
    }
    if (c->band) {
        for (u32 i = 0; i < places; i++) {
            if (c->horizontal)
                mermaid_label_at(s, -pad, mid[i], c->categories[i], MERMAID_RIGHT, 0, text);
            else
                mermaid_label_at(s, mid[i],
                                 h + pad * 0.5f + mermaid_label_size(m, c->categories[i]).h * 0.5f,
                                 c->categories[i], MERMAID_CENTER, 0, text);
        }
    } else {
        f64 a = MIN(c->x.min, c->x.max), b = MAX(c->x.min, c->x.max);
        for (u32 i = 0; i < cat_tick_count; i++) {
            f32 t = places > 1 ? scale(cat_ticks[i], a, b, band * 0.5f, along - band * 0.5f)
                               : along * 0.5f;
            Str label = tick_text(s->arena, cat_ticks[i]);
            if (c->horizontal)
                mermaid_text(s, -pad, t - m.line_h * 0.5f, label, MERMAID_RIGHT, 0, text);
            else
                mermaid_text(s, t, h + pad * 0.5f, label, MERMAID_CENTER, 0, text);
        }
    }

    // Bars side by side in their place, from 0 or the nearer edge of the range.
    f64 base = CLAMP(0, MIN(lo, hi), MAX(lo, hi));
    f32 group = band * 0.8f, bar_w = bars ? group / (f32)bars : 0;
    u32 bar_index = 0;
    for (u32 si = 0; si < c->series_count; si++) {
        const Series *se = &c->series[si];
        if (se->line) continue;
        for (u32 k = 0; k < se->count; k++) {
            f32 a = mid[k] - group * 0.5f + bar_w * (f32)bar_index;
            f32 v0 = VALUE_AT(base), v1 = VALUE_AT(CLAMP(se->values[k], MIN(lo, hi), MAX(lo, hi)));
            f32 from = MIN(v0, v1), size = fabsf(v1 - v0);
            if (c->horizontal)
                mermaid_rect(s, from, a, size, bar_w, mermaid_series(si, 1), none, 0, 0);
            else
                mermaid_rect(s, a, from, bar_w, size, mermaid_series(si, 1), none, 0, 0);
        }
        bar_index++;
    }
    for (u32 si = 0; si < c->series_count; si++) {
        const Series *se = &c->series[si];
        if (!se->line) continue;
        MermaidPoint *p = arena_alloc_n(s->arena, MermaidPoint, se->count);
        for (u32 k = 0; k < se->count; k++) {
            f32 v = VALUE_AT(se->values[k]);
            p[k] = c->horizontal ? (MermaidPoint){v, mid[k]} : (MermaidPoint){mid[k], v};
        }
        if (se->count == 1) {
            f32 r = thin * 2;
            mermaid_rect(s, p[0].x - r, p[0].y - r, 2 * r, 2 * r, mermaid_series(si, 1), none, 0,
                         r);
        } else {
            mermaid_line(s, p, se->count, mermaid_series(si, 1), thin * 2, MERMAID_DASH_NONE);
        }
    }
#undef VALUE_AT
    // The axes' lines, on the plot's left and bottom (left and top when horizontal).
    if (c->horizontal) {
        mermaid_segment(s, 0, 0, w, 0, dim, thin, MERMAID_DASH_NONE);
        mermaid_segment(s, 0, 0, 0, h, dim, thin, MERMAID_DASH_NONE);
    } else {
        mermaid_segment(s, 0, h, w, h, dim, thin, MERMAID_DASH_NONE);
        mermaid_segment(s, 0, 0, 0, h, dim, thin, MERMAID_DASH_NONE);
    }

    // The axes' titles: the categories' under (or left of) their labels, the values' beyond
    // their labels, written across.
    Str cat_title = c->x.title, value_title = c->y.title;
    if (c->horizontal) {
        if (value_title.len)
            mermaid_text(s, w * 0.5f, -pad - m.line_h * 2.2f, value_title, MERMAID_CENTER,
                         MERMAID_BOLD, text);
        if (cat_title.len)
            mermaid_text(s, -pad, -pad - m.line_h * 2.2f, cat_title, MERMAID_RIGHT, MERMAID_BOLD,
                         text);
    } else {
        f32 below = h + pad * 0.5f + (c->band ? 0 : m.line_h);
        for (u32 i = 0; c->band && i < places; i++)
            below = MAX(below, h + pad * 0.5f + mermaid_label_size(m, c->categories[i]).h);
        if (cat_title.len)
            mermaid_text(s, w * 0.5f, below + pad * 0.5f, cat_title, MERMAID_CENTER, MERMAID_BOLD,
                         text);
        if (value_title.len)
            mermaid_text(s, 0, -m.line_h * 1.8f, value_title, MERMAID_LEFT, MERMAID_BOLD, text);
    }

    // The legend: the named series, to the right of the plot, in its middle.
    u32 named = 0;
    for (u32 i = 0; i < c->series_count; i++) named += c->series[i].name.len > 0;
    f32 row = roundf(m.line_h * 1.25f), box = roundf(m.line_h * 0.7f);
    f32 lx = w + m.gap, ly = h * 0.5f - (f32)named * row * 0.5f;
    for (u32 i = 0, n = 0; i < c->series_count; i++) {
        const Series *se = &c->series[i];
        if (!se->name.len) continue;
        f32 y = ly + (f32)n++ * row;
        if (se->line)
            mermaid_segment(s, lx, y + m.line_h * 0.5f, lx + box, y + m.line_h * 0.5f,
                            mermaid_series(i, 1), thin * 2, MERMAID_DASH_NONE);
        else
            mermaid_rect(s, lx, y + (m.line_h - box) * 0.5f, box, box, mermaid_series(i, 1), none,
                         0, 0);
        Str first[1];
        mermaid_label_lines(se->name, first, 1);
        mermaid_text(s, lx + box + m.cell_w * 0.5f, y, first[0], MERMAID_LEFT, 0, text);
    }
    mermaid_finish(s, c->title);
    return true;
}
