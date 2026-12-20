// Pie charts ("pie"), as Mermaid 11 draws them.
//
// Understood: "pie", "pie showData", a title on the first line ("pie title Pets", "pie showData
// title Pets") or on a line of its own, accTitle and accDescr, and slices `"Label" : 42.5`
// with the label in double or single quotes and a value written as Mermaid's grammar takes
// it: digits, maybe a minus sign and a fraction, no exponent. A negative value is refused, as
// Mermaid refuses it; a label given twice keeps its first value. Anything else is refused.
//
// Laid out as Mermaid lays it out: the slices clockwise from the top in the order written,
// each in the series color of its place in that order; a slice under 1% of the whole is left
// out of the disc (the others share the full turn) but stays in the legend; each slice drawn
// carries its whole percentage of the total, rounded, at three quarters of the radius, in the
// page's color so that it stands out on the slice's. The legend is to the right: a square of
// each slice's color and its label, followed by " [value]" with showData.
#include "text/mermaid_draw.h"

#include <math.h>

#define MAX_SLICES 200
#define PI_F 3.14159265f

typedef struct Slice {
    Str label;
    f64 value;
} Slice;

static bool digit_at(Str text, usize i) {
    if (i >= text.len) return false; // mutate: ignore: a line is followed by a newline
    return text.ptr[i] >= '0' && text.ptr[i] <= '9';
}

// A value as the pie grammar writes it: -?(0|[1-9][0-9]*)(\.[0-9]+)?.
static bool pie_value(Str text, f64 *out) {
    if (!text.len) return false;
    usize i = text.ptr[0] == '-';
    usize digits = i;
    while (digit_at(text, i)) i++;
    if (i == digits || (text.ptr[digits] == '0' && i - digits > 1)) return false;
    if (i < text.len && text.ptr[i] == '.') { // mutate: ignore: a line is followed by a newline
        usize frac = ++i;
        while (digit_at(text, i)) i++;
        if (i == frac) return false;
    }
    return i == text.len && mermaid_number(text, out);
}

// `"Label" : value`: the label without its quotes, or false.
static bool read_slice(Arena *arena, Str line, Slice *out) {
    if (!line.len || (line.ptr[0] != '"' && line.ptr[0] != '\'')) return false;
    char quote = line.ptr[0];
    usize close = str_find_char(str_sub(line, 1, line.len), quote);
    if (close == STR_NPOS) return false;
    Str label = str_sub(line, 1, close + 1);
    Str rest = mermaid_rest(line, close + 2);
    if (!rest.len || rest.ptr[0] != ':') return false;
    if (!pie_value(mermaid_rest(rest, 1), &out->value)) return false;
    out->label = mermaid_label(arena, str_trim(label));
    return true;
}

// What the first line says after "pie": showData, then maybe a title.
static bool read_head(Str head, bool *show_data, Str *title) {
    if (mermaid_word(head, "showData", NULL)) {
        *show_data = true;
        head = mermaid_rest(head, 8); // mutate: ignore: a blank follows
    }
    if (!head.len) return true;
    return mermaid_word(head, "title", NULL) && mermaid_common_line(head, title);
}

typedef struct Pie {
    Str title;
    bool show_data;
    Slice *slices;
    u32 count;
} Pie;

static bool read_pie(Arena *arena, const MermaidSource *src, Pie *pie) {
    *pie = (Pie){.title = src->title, .slices = arena_alloc_n(arena, Slice, MAX_SLICES)};
    if (!read_head(src->head, &pie->show_data, &pie->title)) return false;
    for (u32 i = 0; i < src->count; i++) {
        Str line = src->lines[i].text;
        if (mermaid_common_line(line, &pie->title)) continue;
        Slice slice = {0};
        if (!read_slice(arena, line, &slice) || slice.value < 0) return false;
        bool known = false;
        for (u32 k = 0; k < pie->count && !known; k++)
            known = str_eq(pie->slices[k].label, slice.label);
        if (known) continue;
        if (pie->count == MAX_SLICES) return false;
        pie->slices[pie->count++] = slice;
    }
    return pie->count > 0;
}

bool mermaid_draw_pie(MermaidScene *s, const MermaidSource *src) {
    Pie pie;
    if (!read_pie(s->arena, src, &pie)) return false; // mutate: ignore: an empty scene is refused
    const Slice *slices = pie.slices;
    u32 count = pie.count;
    bool show_data = pie.show_data;
    f64 sum = 0, drawn = 0;
    // Values have at most 48 characters, so the sum is finite. The slot after the last is zero.
    for (u32 i = 0; i < count; i++) sum += slices[i].value; // mutate: ignore: see above
    // Mermaid leaves the slices under 1% out of the disc, which the others then fill. When every
    // value is 0, the shares are NaN and nothing is drawn but the legend.
    for (u32 i = 0; i < count; i++) // mutate: ignore: the slot after the last is zero
        if (slices[i].value / sum * 100 >= 1) drawn += slices[i].value;

    MermaidMetrics m = s->m;
    f32 thin = MAX(1, roundf(m.line_h / 13));
    f32 r = roundf(m.line_h * 8);
    MermaidPaint page = mermaid_paint(MERMAID_TONE_PAGE), text = mermaid_paint(MERMAID_TONE_TEXT);
    mermaid_ellipse(s, -r - thin, -r - thin, 2 * (r + thin), 2 * (r + thin),
                    mermaid_paint(MERMAID_TONE_NONE), mermaid_paint(MERMAID_TONE_DIM), thin);
    f32 at = 0;
    for (u32 i = 0; i < count && drawn > 0; i++) {
        if (slices[i].value / sum * 100 < 1) continue;
        f32 turn = (f32)(slices[i].value / drawn) * 2 * PI_F;
        mermaid_wedge(s, 0, 0, r, at, at + turn, mermaid_series(i, 1), page, thin * 1.5f);
        at += turn;
    }
    at = 0;
    for (u32 i = 0; i < count && drawn > 0; i++) {
        f64 percent = slices[i].value / sum * 100;
        if (percent < 1) continue;
        f32 turn = (f32)(slices[i].value / drawn) * 2 * PI_F, mid = at + turn * 0.5f;
        at += turn;
        Str label = mermaid_number_text(s->arena, round(percent), 0);
        label = str_concat(s->arena, label, S("%"));
        // On the slice's color, which is far from the page's: text of the page's color stands out.
        mermaid_text(s, r * 0.75f * sinf(mid), -r * 0.75f * cosf(mid) - m.line_h * 0.5f, label,
                     MERMAID_CENTER, 0, page);
    }

    f32 box = roundf(m.line_h * 0.9f), row = roundf(m.line_h * 1.25f);
    f32 lx = r + m.gap * 1.5f, ly = -(f32)count * row * 0.5f;
    for (u32 i = 0; i < count; i++) {
        f32 y = ly + (f32)i * row;
        mermaid_rect(s, lx, y + (row - box) * 0.5f, box, box, mermaid_series(i, 1),
                     mermaid_paint(MERMAID_TONE_NONE), 0, 0);
        Str label = slices[i].label;
        if (show_data)
            label = str_fmt(s->arena, "%.*s [%.*s]", STR_ARG(label),
                            STR_ARG(mermaid_number_text(s->arena, slices[i].value, 6)));
        Str first[1];
        mermaid_label_lines(label, first, 1);
        mermaid_text(s, lx + box + m.cell_w, y + (row - m.line_h) * 0.5f, first[0], MERMAID_LEFT, 0,
                     text);
    }
    mermaid_finish(s, pie.title);
    return true;
}
