// Packet diagrams ("packet-beta", "packet"): the fields of a network packet, as Mermaid 11
// draws them.
//
// Understood: title, accTitle, accDescr, and fields `0-15: "Source Port"` (a range of bits),
// `16: "Flag"` (one bit) and `+8: "Next"` (so many bits after the last field), with the label
// in double or single quotes. As in Mermaid, the fields must follow one another without a gap
// or an overlap, from bit 0: one that does not start right after the previous one, ends before
// it starts or has zero bits is refused. Numbers are written without a sign or leading zeros.
//
// Laid out as Mermaid lays it out: rows of 32 bits, each field a box across its bits with its
// label in the middle and, above it, the number of its first bit at its left and of its last at
// its right (one number in the middle for a field of one bit). A field that crosses the end of
// a row goes on in the next row, as two boxes with the same label. The title goes under the
// rows, where Mermaid puts it.
#include "text/mermaid_draw.h"

#include <math.h>

#define BITS_PER_ROW 32
#define MAX_FIELDS 512
#define MAX_BITS (BITS_PER_ROW * 1024)

typedef struct Field {
    u32 start, end; // bits, both included
    Str label;
} Field;

// A number as the grammar writes it: 0, or digits that do not start with 0.
static bool read_int(Str text, u32 *out) {
    if (!text.len || (text.ptr[0] == '0' && text.len > 1)) return false;
    if (text.len > 9) return false; // mutate: ignore: anything near 9 digits is past MAX_BITS
    u32 v = 0;
    for (usize i = 0; i < text.len; i++) {
        if (text.ptr[i] < '0' || text.ptr[i] > '9') return false;
        v = v * 10 + (u32)(text.ptr[i] - '0');
    }
    *out = v;
    return true;
}

// A quoted label, the whole of `text`.
static bool read_quoted(Arena *arena, Str text, Str *out) {
    if (text.len < 2 || (text.ptr[0] != '"' && text.ptr[0] != '\'') ||
        text.ptr[text.len - 1] != text.ptr[0])
        return false;
    Str inner = str_sub(text, 1, text.len - 1);
    if (str_find_char(inner, text.ptr[0]) != STR_NPOS) return false;
    *out = mermaid_label(arena, inner);
    return true;
}

// One field, placed after the bit `next` - 1.
static bool read_field(Arena *arena, Str line, u32 next, Field *out) {
    Str where, label;
    if (!mermaid_split(line, S(":"), &where, &label) || !read_quoted(arena, label, &out->label))
        return false;
    u32 start = 0, end = 0; // mutate: ignore: both are set before they are read
    if (where.len && where.ptr[0] == '+') {
        u32 bits = 0; // mutate: ignore: set before it is read
        if (!read_int(mermaid_rest(where, 1), &bits) || bits == 0) return false;
        start = next;
        end = next + bits - 1;
    } else {
        Str a = where, b = where;
        usize dash = str_find_char(where, '-');
        if (dash != STR_NPOS) {
            a = str_trim(str_sub(where, 0, dash));
            b = str_trim(str_sub(where, dash + 1, where.len));
        }
        if (!read_int(a, &start) || !read_int(b, &end) || end < start) return false;
    }
    if (start != next || end >= MAX_BITS) return false;
    out->start = start;
    out->end = end;
    return true;
}

typedef struct Packet {
    Str title;
    Field *fields;
    u32 count;
} Packet;

static bool read_packet(Arena *arena, const MermaidSource *src, Packet *p) {
    *p = (Packet){.title = src->title, .fields = arena_alloc_n(arena, Field, MAX_FIELDS)};
    if (src->head.len) return false;
    u32 next = 0;
    for (u32 i = 0; i < src->count; i++) {
        Str line = src->lines[i].text;
        if (mermaid_common_line(line, &p->title)) continue;
        if (p->count == MAX_FIELDS || !read_field(arena, line, next, &p->fields[p->count]))
            return false;
        next = p->fields[p->count++].end + 1;
    }
    return p->count > 0;
}

bool mermaid_draw_packet(MermaidScene *s, const MermaidSource *src) {
    Packet packet;
    if (!read_packet(s->arena, src, &packet)) return false;
    const Field *fields = packet.fields;
    u32 count = packet.count;
    Str title = packet.title;

    MermaidMetrics m = s->m;
    f32 thin = MAX(1, roundf(m.line_h / 13));
    // A bit is wide enough for three digits, as Mermaid's 32 pixels are for its font.
    f32 bit_w = roundf(m.cell_w * 4), row_h = roundf(m.line_h * 2);
    f32 pad_x = roundf(m.cell_w * 0.5f), row_step = row_h + m.line_h + roundf(m.line_h * 0.4f);
    MermaidPaint fill = mermaid_paint(MERMAID_TONE_NODE), edge = mermaid_paint(MERMAID_TONE_EDGE);
    MermaidPaint text = mermaid_paint(MERMAID_TONE_TEXT), dim = mermaid_paint(MERMAID_TONE_DIM);
    u32 rows = 0;
    for (u32 i = 0; i < count; i++) {
        // A field crossing the end of a row is drawn as one box in each row it covers.
        for (u32 start = fields[i].start; start <= fields[i].end;) {
            u32 row = start / BITS_PER_ROW;
            u32 end = MIN(fields[i].end, row * BITS_PER_ROW + BITS_PER_ROW - 1);
            f32 x = (f32)(start % BITS_PER_ROW) * bit_w, y = (f32)row * row_step + m.line_h;
            f32 w = (f32)(end - start + 1) * bit_w - pad_x;
            mermaid_rect(s, x, y, w, row_h, fill, edge, thin, 0);
            mermaid_label_at(s, x + w * 0.5f, y + row_h * 0.5f, fields[i].label, MERMAID_CENTER, 0,
                             text);
            Str first = str_fmt(s->arena, "%u", start);
            if (start == end) {
                mermaid_text(s, x + w * 0.5f, y - m.line_h, first, MERMAID_CENTER, 0, dim);
            } else {
                mermaid_text(s, x, y - m.line_h, first, MERMAID_LEFT, 0, dim);
                mermaid_text(s, x + w, y - m.line_h, str_fmt(s->arena, "%u", end), MERMAID_RIGHT, 0,
                             dim);
            }
            rows = row + 1;
            start = end + 1;
        }
    }
    if (title.len) {
        f32 y = (f32)rows * row_step + m.line_h * 0.5f;
        mermaid_text(s, (f32)BITS_PER_ROW * bit_w * 0.5f, y, title, MERMAID_CENTER, MERMAID_BOLD,
                     text);
    }
    mermaid_finish(s, (Str){0});
    return true;
}
