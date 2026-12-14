#include "pcb/pcb.h"

#include <math.h>
#include <stdlib.h>

#define PI 3.14159265358979323846
// How far a flattened arc may be from the true one, in millimetres.
#define ARC_TOLERANCE 0.002
#define ARC_MAX_STEPS 720
// Ends of outline strokes closer than this are one corner.
#define JOIN_TOLERANCE 0.02
#define OUTLINE_MAX_STROKES 200000u

PcbBoard *pcb_board_new(void) {
    PcbBoard *board = calloc(1, sizeof *board);
    ASSERT(board);
    return board;
}

void pcb_layer_free(PcbLayer *layer) {
    array_free(&layer->prims);
    array_free(&layer->points);
}

void pcb_board_free(PcbBoard *board) {
    if (!board) return;
    for (usize i = 0; i < board->layers.len; i++) {
        pcb_layer_free(board->layers.items[i]);
        free(board->layers.items[i]);
    }
    array_free(&board->layers);
    pcb_layer_free(&board->substrate);
    free(board);
}

PcbLayer *pcb_layer_find(const PcbBoard *board, Str name) {
    for (usize i = 0; i < board->layers.len; i++)
        if (str_eq(str_from_cstr(board->layers.items[i]->name), name))
            return board->layers.items[i];
    return NULL;
}

PcbLayer *pcb_layer_add(PcbBoard *board, Str name, PcbLayerKind kind, PcbSide side) {
    if (board->layers.len >= PCB_MAX_LAYERS) return NULL;
    PcbLayer *layer = calloc(1, sizeof *layer);
    ASSERT(layer);
    usize n = 0;
    for (usize i = 0; i < name.len && n + 1 < sizeof layer->name; i++) {
        u8 c = (u8)name.ptr[i];
        layer->name[n++] = c < 0x20 || c == 0x7f ? '?' : (char)c;
    }
    layer->kind = kind;
    layer->side = side;
    array_push(&board->layers, layer);
    return layer;
}

static bool usable(f64 v) {
    return isfinite(v) && fabs(v) <= PCB_MAX_COORD;
}

static bool usable_point(PcbPoint p) {
    return usable(p.x) && usable(p.y);
}

static bool take(PcbBoard *board, u32 items) {
    if (items > PCB_MAX_ITEMS || board->items > PCB_MAX_ITEMS - items) return false;
    board->items += items;
    return true;
}

bool pcb_add_circle(PcbBoard *board, PcbLayer *layer, PcbPoint c, f64 r, bool clear) {
    if (!usable_point(c) || !usable(r) || r < 0 || !take(board, 1)) return false;
    PcbPrim prim = {.kind = PCB_CIRCLE, .clear = clear, .a = c, .b = c, .r = r};
    array_push(&layer->prims, prim);
    return true;
}

bool pcb_add_stroke(PcbBoard *board, PcbLayer *layer, PcbPoint a, PcbPoint b, f64 width,
                    bool clear) {
    if (!usable_point(a) || !usable_point(b) || !usable(width) || width < 0 || !take(board, 1))
        return false;
    PcbPrim prim = {.kind = PCB_STROKE, .clear = clear, .a = a, .b = b, .r = width * 0.5};
    array_push(&layer->prims, prim);
    return true;
}

bool pcb_add_polygon(PcbBoard *board, PcbLayer *layer, const PcbPoint *points, u32 count,
                     bool clear, bool more) {
    if (count < 3 || count > PCB_MAX_ITEMS) return false;
    for (u32 i = 0; i < count; i++)
        if (!usable_point(points[i])) return false;
    if (!take(board, count + 1)) return false;
    PcbPrim prim = {.kind = PCB_POLYGON,
                    .clear = clear,
                    .more = more,
                    .first = (u32)layer->points.len,
                    .count = count};
    // The points may be the layer's own, which growing it would move.
    array_reserve(&layer->points, layer->points.len + count);
    for (u32 i = 0; i < count; i++) layer->points.items[layer->points.len + i] = points[i];
    layer->points.len += count;
    array_push(&layer->prims, prim);
    return true;
}

bool pcb_add_group(PcbBoard *board, PcbLayer *layer, u32 count, bool clear) {
    if (!count || !take(board, 1)) return false;
    PcbPrim prim = {.kind = PCB_GROUP, .clear = clear, .count = count};
    array_push(&layer->prims, prim);
    return true;
}

bool pcb_arc_points(PcbPoint c, PcbPoint start, f64 sweep, PcbPoints *out) {
    if (!usable_point(c) || !usable_point(start) || !isfinite(sweep)) return false;
    sweep = CLAMP(sweep, -2 * PI, 2 * PI);
    f64 dx = start.x - c.x, dy = start.y - c.y, r = hypot(dx, dy);
    // The step that keeps the chord within the tolerance of the arc.
    f64 step = r > ARC_TOLERANCE ? 2 * acos(1 - ARC_TOLERANCE / r) : PI;
    f64 wanted = ceil(fabs(sweep) / MAX(step, 1e-3));
    u32 steps = (u32)CLAMP(wanted, 1, ARC_MAX_STEPS);
    f64 from = atan2(dy, dx);
    for (u32 i = 1; i <= steps; i++) {
        f64 a = from + sweep * (f64)i / (f64)steps;
        PcbPoint p = {c.x + r * cos(a), c.y + r * sin(a)};
        array_push(out, p);
    }
    return true;
}

bool pcb_add_arc(PcbBoard *board, PcbLayer *layer, PcbPoint c, PcbPoint start, f64 sweep, f64 width,
                 bool clear) {
    PcbPoints points = {0};
    bool ok = pcb_arc_points(c, start, sweep, &points);
    PcbPoint from = start;
    for (usize i = 0; ok && i < points.len; i++) {
        ok = pcb_add_stroke(board, layer, from, points.items[i], width, clear);
        from = points.items[i];
    }
    array_free(&points);
    return ok;
}

bool pcb_arc_through(PcbPoint a, PcbPoint mid, PcbPoint b, PcbPoint *c, f64 *sweep) {
    f64 ax = a.x - mid.x, ay = a.y - mid.y, bx = b.x - mid.x, by = b.y - mid.y;
    f64 cross = ax * by - ay * bx;
    f64 size = (ax * ax + ay * ay) * (bx * bx + by * by);
    if (!isfinite(cross) || !isfinite(size) || fabs(cross) <= 1e-9 * sqrt(size) || size <= 0)
        return false;
    // The centre is where the perpendicular bisectors of mid-a and mid-b meet.
    f64 a2 = ax * ax + ay * ay, b2 = bx * bx + by * by;
    c->x = mid.x + (by * a2 - ay * b2) / (2 * cross);
    c->y = mid.y + (ax * b2 - bx * a2) / (2 * cross);
    f64 from = atan2(a.y - c->y, a.x - c->x), to = atan2(b.y - c->y, b.x - c->x);
    f64 turn = to - from;
    // a, mid, b turn left when the cross product of (a - mid) and (b - mid) is negative.
    if (cross < 0) { // mutate: ignore (a cross product of 0 was refused above)
        while (turn <= 0) turn += 2 * PI;
    } else {
        while (turn >= 0) turn -= 2 * PI;
    }
    *sweep = turn;
    return isfinite(c->x) && isfinite(c->y);
}

PcbPoint pcb_place(const PcbPlace *place, PcbPoint p) {
    f64 k = place->scale != 0 ? place->scale : 1;
    f64 x = place->mirror_x ? -p.x : p.x, y = place->mirror_y ? -p.y : p.y;
    f64 c = cos(place->turn), s = sin(place->turn);
    return (PcbPoint){place->at.x + k * (x * c - y * s), place->at.y + k * (x * s + y * c)};
}

bool pcb_stamp(PcbBoard *board, PcbLayer *to, const PcbLayer *from, u32 first, u32 count,
               const PcbPlace *place, bool clear, bool grouped) {
    if (first > from->prims.len || count > from->prims.len - first) return false;
    if (!count) return true;
    if (grouped && !pcb_add_group(board, to, count, clear)) return false;
    f64 k = fabs(place->scale != 0 ? place->scale : 1);
    PcbPoints scratch = {0};
    bool ok = true;
    for (u32 i = 0; ok && i < count; i++) {
        // By index: `from` may be `to`, whose shapes move as it grows.
        PcbPrim prim = from->prims.items[first + i];
        bool polarity = grouped ? prim.clear : prim.clear != clear;
        switch (prim.kind) {
        case PCB_CIRCLE:
            ok = pcb_add_circle(board, to, pcb_place(place, prim.a), prim.r * k, polarity);
            break;
        case PCB_STROKE:
            ok = pcb_add_stroke(board, to, pcb_place(place, prim.a), pcb_place(place, prim.b),
                                prim.r * k * 2, polarity);
            break;
        case PCB_POLYGON:
            array_clear(&scratch);
            for (u32 j = 0; j < prim.count; j++)
                array_push(&scratch, pcb_place(place, from->points.items[prim.first + j]));
            ok = pcb_add_polygon(board, to, scratch.items, prim.count, polarity, prim.more);
            break;
        default:
            ok = pcb_add_group(board, to, prim.count, prim.clear != (grouped ? false : clear));
            break;
        }
    }
    array_free(&scratch);
    return ok;
}

static void grow(PcbRect *box, bool *any, f64 x, f64 y, f64 r) {
    if (!*any) {
        *box = (PcbRect){x - r, y - r, x + r, y + r};
        *any = true;
        return;
    }
    box->x0 = MIN(box->x0, x - r);
    box->y0 = MIN(box->y0, y - r);
    box->x1 = MAX(box->x1, x + r);
    box->y1 = MAX(box->y1, y + r);
}

static void layer_grow(const PcbLayer *layer, PcbRect *box, bool *any) {
    for (usize i = 0; i < layer->prims.len; i++) {
        const PcbPrim *prim = &layer->prims.items[i];
        if (prim->clear && prim->kind != PCB_GROUP) continue;
        if (prim->kind == PCB_CIRCLE || prim->kind == PCB_STROKE) {
            grow(box, any, prim->a.x, prim->a.y, prim->r);
            grow(box, any, prim->b.x, prim->b.y, prim->r);
        } else if (prim->kind == PCB_POLYGON) {
            for (u32 j = 0; j < prim->count; j++) {
                PcbPoint p = layer->points.items[prim->first + j];
                grow(box, any, p.x, p.y, 0);
            }
        }
    }
}

bool pcb_layer_bounds(const PcbLayer *layer, PcbRect *out) {
    bool any = false;
    layer_grow(layer, out, &any);
    return any;
}

bool pcb_bounds(const PcbBoard *board, PcbRect *out) {
    bool any = false;
    for (usize i = 0; i < board->layers.len; i++) layer_grow(board->layers.items[i], out, &any);
    return any;
}

// --- the substrate ---------------------------------------------------------------------------
// An outline is drawn as strokes, in any order and direction. They are joined end to end into
// closed loops; the board is what is inside an odd number of them.

typedef struct End {
    PcbPoint p;
    u32 stroke;
    bool second; // the stroke's b
} End;

static int end_cmp(const void *x, const void *y) {
    const End *a = x, *b = y;
    return a->p.x < b->p.x ? -1 : a->p.x > b->p.x ? 1 : 0;
}

// The unused stroke with an end at `p`, other than `self`: its end's index, or -1.
static i64 end_near(const End *ends, usize count, const bool *used, PcbPoint p, u32 self) {
    usize lo = 0, hi = count;
    while (lo < hi) {
        usize mid = lo + (hi - lo) / 2;
        if (ends[mid].p.x < p.x - JOIN_TOLERANCE)
            lo = mid + 1;
        else
            hi = mid;
    }
    i64 best = -1;
    f64 best_d = JOIN_TOLERANCE;
    for (usize i = lo; i < count && ends[i].p.x <= p.x + JOIN_TOLERANCE; i++) {
        if (used[ends[i].stroke] || ends[i].stroke == self) continue;
        f64 d = hypot(ends[i].p.x - p.x, ends[i].p.y - p.y);
        if (d <= best_d) {
            best_d = d;
            best = (i64)i;
        }
    }
    return best;
}

static bool outline_loops(PcbBoard *board) {
    typedef struct Stroke {
        PcbPoint a, b;
    } Stroke;
    Array(Stroke) strokes = {0};
    bool closed = false;
    PcbLayer *sub = &board->substrate;
    for (usize l = 0; l < board->layers.len; l++) {
        const PcbLayer *layer = board->layers.items[l];
        if (layer->kind != PCB_OUTLINE) continue;
        for (usize i = 0; i < layer->prims.len; i++) {
            const PcbPrim *prim = &layer->prims.items[i];
            if (prim->clear) continue;
            if (prim->kind == PCB_POLYGON) {
                // An outline given as a filled shape is a loop already.
                closed |= pcb_add_polygon(board, sub, layer->points.items + prim->first,
                                          prim->count, false, true);
            } else if (prim->kind == PCB_STROKE && strokes.len < OUTLINE_MAX_STROKES &&
                       (prim->a.x != prim->b.x || prim->a.y != prim->b.y)) {
                Stroke s = {prim->a, prim->b};
                array_push(&strokes, s);
            }
        }
    }
    usize n = strokes.len;
    End *ends = calloc(MAX(n, 1) * 2, sizeof *ends);
    bool *used = calloc(MAX(n, 1), sizeof *used);
    ASSERT(ends && used);
    for (usize i = 0; i < n; i++) {
        ends[2 * i] = (End){strokes.items[i].a, (u32)i, false};
        ends[2 * i + 1] = (End){strokes.items[i].b, (u32)i, true};
    }
    qsort(ends, n * 2, sizeof *ends, end_cmp);
    PcbPoints loop = {0};
    // A loop is found from any of its strokes, so the first need not start one: any change here is
    // the same.
    for (usize i = 0; i < n; i++) { // mutate: ignore
        if (used[i]) continue;
        used[i] = true;
        array_clear(&loop);
        PcbPoint start = strokes.items[i].a, at = strokes.items[i].b;
        array_push(&loop, start);
        bool shut = false;
        for (;;) {
            if (loop.len >= 2 && hypot(at.x - start.x, at.y - start.y) <= JOIN_TOLERANCE) {
                shut = true;
                break;
            }
            array_push(&loop, at);
            i64 next = end_near(ends, n * 2, used, at, (u32)i);
            if (next < 0) break;
            const End *e = &ends[next];
            used[e->stroke] = true;
            at = e->second ? strokes.items[e->stroke].a : strokes.items[e->stroke].b;
        }
        if (shut && loop.len >= 3)
            closed |= pcb_add_polygon(board, sub, loop.items, (u32)loop.len, false, true);
    }
    array_free(&loop);
    array_free(&strokes);
    free(ends);
    free(used);
    return closed;
}

void pcb_finish(PcbBoard *board) {
    pcb_layer_free(&board->substrate);
    board->outline_closed = outline_loops(board);
    PcbLayer *sub = &board->substrate;
    if (board->outline_closed) {
        // The last contour ends the shape.
        sub->prims.items[sub->prims.len - 1].more = false;
        return;
    }
    array_clear(&sub->prims);
    array_clear(&sub->points);
    PcbRect box;
    if (!pcb_bounds(board, &box)) return;
    PcbPoint corners[4] = {{box.x0, box.y0}, {box.x1, box.y0}, {box.x1, box.y1}, {box.x0, box.y1}};
    pcb_add_polygon(board, sub, corners, 4, false, false);
}

// --- numbers, names --------------------------------------------------------------------------

bool pcb_number(Str s, f64 *out) {
    usize i = 0;
    bool negative = false;
    if (i < s.len && (s.ptr[i] == '+' || s.ptr[i] == '-')) negative = s.ptr[i++] == '-';
    f64 value = 0;
    int exponent = 0;
    usize digits = 0;
    for (; i < s.len && s.ptr[i] >= '0' && s.ptr[i] <= '9'; i++, digits++)
        value = value * 10 + (s.ptr[i] - '0');
    if (i < s.len && s.ptr[i] == '.') {
        for (i++; i < s.len && s.ptr[i] >= '0' && s.ptr[i] <= '9'; i++, digits++) {
            value = value * 10 + (s.ptr[i] - '0');
            if (exponent > -400) exponent--; // mutate: ignore (any bound past 1e-324 does)
        }
    }
    if (!digits) return false;
    if (i < s.len && (s.ptr[i] == 'e' || s.ptr[i] == 'E')) {
        i++;
        bool down = false;
        if (i < s.len && (s.ptr[i] == '+' || s.ptr[i] == '-')) down = s.ptr[i++] == '-';
        int e = 0;
        usize exp_from = i;
        for (; i < s.len && s.ptr[i] >= '0' && s.ptr[i] <= '9'; i++)
            if (e < 1000) e = e * 10 + (s.ptr[i] - '0');
        if (i == exp_from) return false;
        exponent += down ? -e : e;
    }
    if (i != s.len) return false;
    value *= pow(10, exponent);
    if (!isfinite(value)) return false;
    *out = negative ? -value : value;
    return true;
}

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

// Whether `s` contains `word` (lower case), whatever the case, with '.', '-' and ' ' in `s`
// read as '_'.
static bool has_word(Str s, const char *word) {
    usize n = strlen(word);
    for (usize i = 0; n && i + n <= s.len; i++) {
        usize k = 0;
        while (k < n) {
            char c = lower(s.ptr[i + k]);
            if (c == '.' || c == '-' || c == ' ') c = '_';
            if (c != word[k]) break;
            k++;
        }
        if (k == n) return true;
    }
    return false;
}

static Str extension(Str name) {
    for (usize i = name.len; i-- > 0;) {
        if (name.ptr[i] == '/') break;
        if (name.ptr[i] == '.') return str_sub(name, i + 1, name.len);
    }
    return S("");
}

static bool ext_is(Str ext, const char *want) {
    usize n = strlen(want);
    if (ext.len != n) return false;
    for (usize i = 0; i < n; i++)
        if (lower(ext.ptr[i]) != want[i]) return false;
    return true;
}

typedef struct NameRule {
    const char *text;
    bool is_extension;
    PcbLayerKind kind;
    PcbSide side;
} NameRule;

// The first rule that matches names the layer: the more telling ones come first.
static const NameRule k_name_rules[] = {
    {"edge_cuts", false, PCB_OUTLINE, PCB_BOTH},
    {"f_cu", false, PCB_COPPER, PCB_TOP},
    {"b_cu", false, PCB_COPPER, PCB_BOTTOM},
    {"_cu", false, PCB_COPPER, PCB_INNER},
    {"f_mask", false, PCB_MASK, PCB_TOP},
    {"b_mask", false, PCB_MASK, PCB_BOTTOM},
    {"f_silk", false, PCB_SILK, PCB_TOP},
    {"b_silk", false, PCB_SILK, PCB_BOTTOM},
    {"f_paste", false, PCB_PASTE, PCB_TOP},
    {"b_paste", false, PCB_PASTE, PCB_BOTTOM},
    {"gtl", true, PCB_COPPER, PCB_TOP},
    {"gbl", true, PCB_COPPER, PCB_BOTTOM},
    {"gts", true, PCB_MASK, PCB_TOP},
    {"gbs", true, PCB_MASK, PCB_BOTTOM},
    {"gto", true, PCB_SILK, PCB_TOP},
    {"gbo", true, PCB_SILK, PCB_BOTTOM},
    {"gtp", true, PCB_PASTE, PCB_TOP},
    {"gbp", true, PCB_PASTE, PCB_BOTTOM},
    {"gko", true, PCB_OUTLINE, PCB_BOTH},
    {"gm1", true, PCB_OUTLINE, PCB_BOTH},
    {"gml", true, PCB_OUTLINE, PCB_BOTH},
    {"g1", true, PCB_COPPER, PCB_INNER},
    {"g2", true, PCB_COPPER, PCB_INNER},
    {"g3", true, PCB_COPPER, PCB_INNER},
    {"g4", true, PCB_COPPER, PCB_INNER},
    {"drl", true, PCB_DRILL, PCB_BOTH},
    {"xln", true, PCB_DRILL, PCB_BOTH},
    {"drd", true, PCB_DRILL, PCB_BOTH},
    {"outline", false, PCB_OUTLINE, PCB_BOTH},
    {"profile", false, PCB_OUTLINE, PCB_BOTH},
    {"top_copper", false, PCB_COPPER, PCB_TOP},
    {"bottom_copper", false, PCB_COPPER, PCB_BOTTOM},
    {"top_mask", false, PCB_MASK, PCB_TOP},
    {"bottom_mask", false, PCB_MASK, PCB_BOTTOM},
    {"top_silk", false, PCB_SILK, PCB_TOP},
    {"bottom_silk", false, PCB_SILK, PCB_BOTTOM},
};

bool pcb_guess_layer(Str name, PcbLayerKind *kind, PcbSide *side) {
    Str ext = extension(name);
    for (usize i = 0; i < ARRAY_LEN(k_name_rules); i++) {
        const NameRule *rule = &k_name_rules[i];
        if (rule->is_extension ? ext_is(ext, rule->text) : has_word(name, rule->text)) {
            *kind = rule->kind;
            *side = rule->side;
            return true;
        }
    }
    *kind = PCB_OTHER;
    *side = PCB_BOTH;
    return false;
}

static const char *const k_gerber_extensions[] = {"gbr", "ger", "pho", "gtl", "gbl", "gts",
                                                  "gbs", "gto", "gbo", "gtp", "gbp", "gko",
                                                  "gm1", "gml", "g1",  "g2",  "g3",  "g4"};
static const char *const k_drill_extensions[] = {"drl", "xln", "drd"};

static PcbFormat format_of_name(Str name) {
    Str ext = extension(name);
    if (ext_is(ext, "kicad_pcb")) return PCB_FORMAT_KICAD;
    for (usize i = 0; i < ARRAY_LEN(k_gerber_extensions); i++)
        if (ext_is(ext, k_gerber_extensions[i])) return PCB_FORMAT_GERBER;
    for (usize i = 0; i < ARRAY_LEN(k_drill_extensions); i++)
        if (ext_is(ext, k_drill_extensions[i])) return PCB_FORMAT_EXCELLON;
    return PCB_FORMAT_NONE;
}

bool pcb_is_board_file(Str name) {
    return format_of_name(name) != PCB_FORMAT_NONE;
}

PcbFormat pcb_sniff(Str name, Str text) {
    Str head = str_trim(str_sub(text, 0, MIN(text.len, 4096)));
    if (str_starts_with(head, S("(kicad_pcb"))) return PCB_FORMAT_KICAD;
    // A drill file opens its header with M48; a Gerber file sets its format with %FS.
    usize m48 = str_find(head, S("M48")), fs = str_find(head, S("%FS"));
    if (m48 != STR_NPOS && (fs == STR_NPOS || m48 < fs)) return PCB_FORMAT_EXCELLON;
    if (fs != STR_NPOS) return PCB_FORMAT_GERBER;
    return format_of_name(name);
}

Str pcb_board_stem(Str name) {
    for (usize i = name.len; i-- > 0;) {
        if (name.ptr[i] == '/') {
            name = str_sub(name, i + 1, name.len);
            break;
        }
    }
    for (usize i = name.len; i-- > 1;)
        if (name.ptr[i] == '-') return str_sub(name, 0, i);
    usize dot = str_find_char(name, '.');
    return dot == STR_NPOS || dot == 0 ? name : str_sub(name, 0, dot);
}

bool pcb_read(PcbBoard *board, PcbFormat format, Str text, Str name, Arena *arena, Str *error) {
    switch (format) {
    case PCB_FORMAT_GERBER:
        return gerber_read(board, text, name, arena, error);
    case PCB_FORMAT_EXCELLON:
        return excellon_read(board, text, name, arena, error);
    case PCB_FORMAT_KICAD:
        return kicad_read(board, text, arena, error);
    default:
        if (error) *error = str_dup(arena, S("not a board file"));
        return false;
    }
}
