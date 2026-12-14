// KiCad boards (.kicad_pcb): one file with every layer, written as nested lists,
//   (kicad_pcb (segment (start 1 2) (end 3 4) (width 0.25) (layer "F.Cu")) ...)
// in millimetres with y going down. What is read: tracks and their arcs, vias, the filled
// areas of zones, the graphics on any layer, and the footprints with their pads and graphics.
// Text is not drawn. The files of KiCad 5 ("module", arcs by centre and angle) to 9 are read.
#include "pcb/pcb.h"

#include <math.h>
#include <stdlib.h>

#define PI 3.14159265358979323846
#define MAX_DEPTH 64
#define CURVE_STEPS 24

typedef struct Node Node;
struct Node {
    Str text; // an atom's text; a list's is its first atom ("segment")
    Node *first, *next;
    bool list;
};

typedef struct Kicad {
    PcbBoard *board;
    Arena *arena;
    Str error;
    bool failed;
    Str text;
    usize at;
    PcbLayer *drill;
    PcbPoints scratch;
} Kicad;

static bool fail(Kicad *k, const char *message) {
    if (!k->failed) {
        k->failed = true;
        k->error = str_dup(k->arena, str_from_cstr(message));
    }
    return false;
}

// --- the lists -------------------------------------------------------------------------------

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static Node *parse_list(Kicad *k, int depth);

static Node *parse_item(Kicad *k, int depth) {
    while (k->at < k->text.len && is_space(k->text.ptr[k->at])) k->at++;
    if (k->at >= k->text.len) return NULL;
    char c = k->text.ptr[k->at];
    if (c == '(') return parse_list(k, depth + 1);
    Node *node = arena_alloc(k->arena, Node);
    if (c == '"') {
        usize from = ++k->at;
        while (k->at < k->text.len && k->text.ptr[k->at] != '"') {
            if (k->text.ptr[k->at] == '\\') k->at++;
            k->at++;
        }
        if (k->at >= k->text.len) {
            fail(k, "a quoted text is not closed");
            return NULL;
        }
        node->text = str_sub(k->text, from, k->at++);
        return node;
    }
    usize from = k->at;
    while (k->at < k->text.len && !is_space(k->text.ptr[k->at]) && k->text.ptr[k->at] != '(' &&
           k->text.ptr[k->at] != ')')
        k->at++;
    node->text = str_sub(k->text, from, k->at);
    return node;
}

static Node *parse_list(Kicad *k, int depth) {
    if (depth > MAX_DEPTH) {
        fail(k, "the lists are nested too deep");
        return NULL;
    }
    k->at++; // the (
    Node *list = arena_alloc(k->arena, Node);
    list->list = true;
    Node **tail = &list->first;
    for (;;) {
        while (k->at < k->text.len && is_space(k->text.ptr[k->at])) k->at++;
        if (k->at >= k->text.len) {
            fail(k, "a list is not closed");
            return NULL;
        }
        if (k->text.ptr[k->at] == ')') {
            k->at++;
            break;
        }
        Node *item = parse_item(k, depth);
        if (!item) return NULL;
        *tail = item;
        tail = &item->next;
    }
    if (list->first && !list->first->list) list->text = list->first->text;
    return list;
}

// The first list named `name` in a list.
static const Node *child(const Node *list, const char *name) {
    Str want = str_from_cstr(name);
    for (const Node *n = list ? list->first : NULL; n; n = n->next)
        if (n->list && str_eq(n->text, want)) return n;
    return NULL;
}

// The atom at position `index` of a list, the name being 0.
static Str atom(const Node *list, int index) {
    const Node *n = list ? list->first : NULL;
    for (int i = 0; n && i < index; i++) n = n->next;
    return n && !n->list ? n->text : S("");
}

static f64 number(const Node *list, int index, f64 fallback) {
    f64 v;
    return pcb_number(atom(list, index), &v) ? v : fallback;
}

// The items of a list after its name.
static const Node *rest(const Node *list) {
    return list && list->first ? list->first->next : NULL;
}

static PcbPoint point(const Node *list) {
    return (PcbPoint){number(list, 1, 0), number(list, 2, 0)};
}

// --- layers ----------------------------------------------------------------------------------

static void layer_meaning(Str name, PcbLayerKind *kind, PcbSide *side) {
    *side = str_starts_with(name, S("F."))   ? PCB_TOP
            : str_starts_with(name, S("B.")) ? PCB_BOTTOM
                                             : PCB_BOTH;
    if (str_ends_with(name, S(".Cu"))) {
        *kind = PCB_COPPER;
        if (*side == PCB_BOTH) *side = PCB_INNER;
    } else if (str_ends_with(name, S(".Mask"))) {
        *kind = PCB_MASK;
    } else if (str_ends_with(name, S(".SilkS")) || str_ends_with(name, S(".Silkscreen"))) {
        *kind = PCB_SILK;
    } else if (str_ends_with(name, S(".Paste"))) {
        *kind = PCB_PASTE;
    } else if (str_eq(name, S("Edge.Cuts"))) {
        *kind = PCB_OUTLINE;
    } else {
        *kind = PCB_OTHER;
    }
}

static PcbLayer *layer_named(Kicad *k, Str name) {
    PcbLayer *layer = pcb_layer_find(k->board, name);
    if (layer || !name.len) return layer;
    PcbLayerKind kind;
    PcbSide side;
    layer_meaning(name, &kind, &side);
    layer = pcb_layer_add(k->board, name, kind, side);
    if (!layer) fail(k, "the board has too many layers");
    return layer;
}

// Calls `each` for every layer a name stands for: "*.Cu" is every copper layer, "F&B.Cu"
// the two outer ones.
typedef bool (*LayerFn)(Kicad *k, PcbLayer *layer, void *user);

static bool on_layers(Kicad *k, Str name, LayerFn each, void *user) {
    if (str_starts_with(name, S("*.")) || str_starts_with(name, S("F&B."))) {
        bool every = name.ptr[0] == '*';
        Str suffix = str_sub(name, every ? 1 : 3, name.len);
        if (!every || !str_eq(suffix, S(".Cu"))) {
            // Outer layers only: there is no mask or paste inside a board.
            Arena *a = k->arena;
            PcbLayer *front = layer_named(k, str_concat(a, S("F"), suffix));
            PcbLayer *back = layer_named(k, str_concat(a, S("B"), suffix));
            return front && back && each(k, front, user) && each(k, back, user);
        }
        for (usize i = 0; i < k->board->layers.len; i++) {
            PcbLayer *layer = k->board->layers.items[i];
            if (layer->kind == PCB_COPPER && !each(k, layer, user)) return false;
        }
        return true;
    }
    PcbLayer *layer = layer_named(k, name);
    return layer && each(k, layer, user);
}

// --- shapes ----------------------------------------------------------------------------------
// Everything is worked out in KiCad's coordinates and turned over (y negated) as it is added.

// Where a footprint's or a pad's own coordinates are on the board.
typedef struct Frame {
    PcbPoint at;
    f64 angle; // degrees, as KiCad writes them
} Frame;

static PcbPoint frame_point(const Frame *f, PcbPoint p) {
    f64 a = f->angle * PI / 180, c = cos(a), s = sin(a);
    return (PcbPoint){f->at.x + p.x * c + p.y * s, f->at.y - p.x * s + p.y * c};
}

static PcbPoint flip(PcbPoint p) {
    return (PcbPoint){p.x, -p.y};
}

static bool put_stroke(Kicad *k, PcbLayer *layer, PcbPoint a, PcbPoint b, f64 width) {
    return pcb_add_stroke(k->board, layer, flip(a), flip(b), width, false) ||
           fail(k, "a coordinate is out of range or the board is too large");
}

static bool put_circle(Kicad *k, PcbLayer *layer, PcbPoint c, f64 r) {
    return pcb_add_circle(k->board, layer, flip(c), r, false) ||
           fail(k, "a coordinate is out of range or the board is too large");
}

// A filled polygon of the scratch points, with an outline of a width when it has one.
static bool put_polygon(Kicad *k, PcbLayer *layer, f64 width, bool fill) {
    PcbPoints *pts = &k->scratch;
    for (usize i = 0; i < pts->len; i++) pts->items[i] = flip(pts->items[i]);
    bool ok = true;
    if (fill && pts->len >= 3)
        ok = pcb_add_polygon(k->board, layer, pts->items, (u32)pts->len, false, false);
    for (usize i = 0; ok && width > 0 && pts->len >= 2 && i < pts->len; i++)
        ok = pcb_add_stroke(k->board, layer, pts->items[i], pts->items[(i + 1) % pts->len], width,
                            false);
    return ok || fail(k, "a coordinate is out of range or the board is too large");
}

// An arc through three points, as strokes.
static bool put_arc(Kicad *k, PcbLayer *layer, PcbPoint a, PcbPoint mid, PcbPoint b, f64 width) {
    PcbPoint c;
    f64 sweep;
    a = flip(a), mid = flip(mid), b = flip(b);
    if (!pcb_arc_through(a, mid, b, &c, &sweep))
        return pcb_add_stroke(k->board, layer, a, b, width, false) ||
               fail(k, "a coordinate is out of range or the board is too large");
    return pcb_add_arc(k->board, layer, c, a, sweep, width, false) ||
           fail(k, "a coordinate is out of range or the board is too large");
}

static f64 stroke_width(const Node *n, f64 fallback) {
    const Node *stroke = child(n, "stroke");
    const Node *width = child(stroke ? stroke : n, "width");
    return width ? MAX(number(width, 1, fallback), 0) : fallback;
}

static bool is_filled(const Node *n) {
    const Node *fill = child(n, "fill");
    Str how = atom(fill, 1);
    return str_eq(how, S("solid")) || str_eq(how, S("yes"));
}

// The points of a (pts (xy 1 2) (xy 3 4) (arc (start) (mid) (end))) list, in a frame.
static bool read_points(Kicad *k, const Node *pts, const Frame *frame) {
    array_clear(&k->scratch);
    for (const Node *n = pts ? pts->first : NULL; n; n = n->next) {
        if (!n->list) continue;
        if (str_eq(n->text, S("xy"))) {
            array_push(&k->scratch, frame_point(frame, point(n)));
        } else if (str_eq(n->text, S("arc"))) {
            PcbPoint a = frame_point(frame, point(child(n, "start"))),
                     mid = frame_point(frame, point(child(n, "mid"))),
                     b = frame_point(frame, point(child(n, "end"))), c;
            f64 sweep;
            array_push(&k->scratch, a);
            if (pcb_arc_through(a, mid, b, &c, &sweep))
                pcb_arc_points(c, a, sweep, &k->scratch);
            else
                array_push(&k->scratch, b);
        }
        if (k->scratch.len > PCB_MAX_ITEMS) return fail(k, "the board is too large");
    }
    return true;
}

// A drawing: gr_line, fp_line, gr_rect, gr_circle, gr_arc, gr_poly, gr_curve, and the same
// inside a pad. `name` is the kind without its prefix.
static bool graphic(Kicad *k, const Node *n, Str name, PcbLayer *layer, const Frame *frame,
                    f64 default_width) {
    f64 width = stroke_width(n, default_width);
    PcbPoint start = frame_point(frame, point(child(n, "start")));
    PcbPoint end = frame_point(frame, point(child(n, "end")));
    if (str_eq(name, S("line"))) return put_stroke(k, layer, start, end, width);
    if (str_eq(name, S("rect"))) {
        PcbPoint a = point(child(n, "start")), b = point(child(n, "end"));
        array_clear(&k->scratch);
        array_push(&k->scratch, frame_point(frame, a));
        array_push(&k->scratch, frame_point(frame, (PcbPoint){b.x, a.y}));
        array_push(&k->scratch, frame_point(frame, b));
        array_push(&k->scratch, frame_point(frame, (PcbPoint){a.x, b.y}));
        return put_polygon(k, layer, width, is_filled(n));
    }
    if (str_eq(name, S("circle"))) {
        PcbPoint c = frame_point(frame, point(child(n, "center")));
        f64 r = hypot(end.x - c.x, end.y - c.y);
        if (is_filled(n)) return put_circle(k, layer, c, r + width / 2);
        PcbPoint on = flip((PcbPoint){c.x + r, c.y});
        return pcb_add_arc(k->board, layer, flip(c), on, 2 * PI, width, false) ||
               fail(k, "a coordinate is out of range or the board is too large");
    }
    if (str_eq(name, S("arc"))) {
        const Node *mid = child(n, "mid"), *angle = child(n, "angle");
        if (mid) return put_arc(k, layer, start, frame_point(frame, point(mid)), end, width);
        // KiCad 5: "start" is the centre, "end" where the arc begins, and the angle turns
        // clockwise on the screen.
        f64 turn = number(angle, 1, 0) * PI / 180;
        PcbPoint c = point(child(n, "start")), from = point(child(n, "end"));
        PcbPoint parts[2];
        for (int i = 0; i < 2; i++) {
            f64 a = turn * (i + 1) / 2, dx = from.x - c.x, dy = from.y - c.y;
            parts[i] = frame_point(frame, (PcbPoint){c.x + dx * cos(a) - dy * sin(a),
                                                     c.y + dx * sin(a) + dy * cos(a)});
        }
        return put_arc(k, layer, frame_point(frame, from), parts[0], parts[1], width);
    }
    if (str_eq(name, S("poly"))) {
        // A polygon was always filled before KiCad said so.
        bool fill = !child(n, "fill") || is_filled(n);
        return read_points(k, child(n, "pts"), frame) && put_polygon(k, layer, width, fill);
    }
    if (str_eq(name, S("curve"))) {
        // A Bezier curve of four points.
        const Node *pts = child(n, "pts");
        PcbPoint p[4];
        int count = 0;
        for (const Node *xy = pts ? pts->first : NULL; xy && count < 4; xy = xy->next)
            if (xy->list && str_eq(xy->text, S("xy"))) p[count++] = frame_point(frame, point(xy));
        if (count < 4) return true;
        PcbPoint from = p[0];
        for (int i = 1; i <= CURVE_STEPS; i++) {
            f64 t = (f64)i / CURVE_STEPS, u = 1 - t;
            f64 w0 = u * u * u, w1 = 3 * u * u * t, w2 = 3 * u * t * t, w3 = t * t * t;
            PcbPoint to = {w0 * p[0].x + w1 * p[1].x + w2 * p[2].x + w3 * p[3].x,
                           w0 * p[0].y + w1 * p[1].y + w2 * p[2].y + w3 * p[3].y};
            if (!put_stroke(k, layer, from, to, width)) return false;
            from = to;
        }
        return true;
    }
    return true; // text, dimensions, images
}

typedef struct GraphicCall {
    const Node *node;
    Str name;
    const Frame *frame;
} GraphicCall;

static bool graphic_on(Kicad *k, PcbLayer *layer, void *user) {
    const GraphicCall *call = user;
    return graphic(k, call->node, call->name, layer, call->frame, 0.1);
}

// A drawing on the layers it names.
static bool graphic_node(Kicad *k, const Node *n, usize prefix, const Frame *frame) {
    GraphicCall call = {n, str_sub(n->text, prefix, n->text.len), frame};
    const Node *layer = child(n, "layer"), *layers = child(n, "layers");
    if (layer) return on_layers(k, atom(layer, 1), graphic_on, &call);
    for (const Node *l = rest(layers); l; l = l->next)
        if (!l->list && !on_layers(k, l->text, graphic_on, &call)) return false;
    return true;
}

// --- pads ------------------------------------------------------------------------------------

typedef struct Pad {
    const Node *node;
    Frame frame; // the pad's own: its position on the board and its angle
    PcbPoint size;
    PcbPoint offset; // of the shape from the hole
    Str shape;
    f64 ratio; // a rounded rectangle's corner radius over its shorter side
} Pad;

// The corners of a rectangle around a frame's origin, into the scratch points.
static void rect_points(Kicad *k, const Frame *f, f64 w, f64 h) {
    array_clear(&k->scratch);
    array_push(&k->scratch, frame_point(f, (PcbPoint){-w / 2, -h / 2}));
    array_push(&k->scratch, frame_point(f, (PcbPoint){w / 2, -h / 2}));
    array_push(&k->scratch, frame_point(f, (PcbPoint){w / 2, h / 2}));
    array_push(&k->scratch, frame_point(f, (PcbPoint){-w / 2, h / 2}));
}

static bool pad_on(Kicad *k, PcbLayer *layer, void *user) {
    const Pad *pad = user;
    f64 w = pad->size.x, h = pad->size.y;
    Frame f = pad->frame;
    f.at = frame_point(&pad->frame, pad->offset);
    if (str_eq(pad->shape, S("circle"))) return put_circle(k, layer, f.at, w / 2);
    if (str_eq(pad->shape, S("oval"))) {
        f64 across = MIN(w, h);
        // As wide as high, it is a circle either way: any change here is the same.
        PcbPoint half =
            w > h ? (PcbPoint){(w - h) / 2, 0} : (PcbPoint){0, (h - w) / 2}; // mutate: ignore
        return put_stroke(k, layer, frame_point(&f, (PcbPoint){-half.x, -half.y}),
                          frame_point(&f, half), across);
    }
    if (str_eq(pad->shape, S("custom"))) {
        // The anchor, then the drawings that make the rest of the pad.
        const Node *options = child(pad->node, "options"), *anchor = child(options, "anchor");
        bool ok;
        if (str_eq(atom(anchor, 1), S("rect"))) {
            rect_points(k, &f, w, h);
            ok = put_polygon(k, layer, 0, true);
        } else {
            ok = put_circle(k, layer, f.at, w / 2);
        }
        const Node *prims = child(pad->node, "primitives");
        for (const Node *p = prims ? prims->first : NULL; ok && p; p = p->next) {
            if (!p->list || !str_starts_with(p->text, S("gr_"))) continue;
            Str name = str_sub(p->text, 3, p->text.len);
            ok = graphic(k, p, name, layer, &pad->frame, 0);
        }
        return ok;
    }
    // A rectangle, with round corners when it says so. A trapezoid is drawn as its rectangle.
    f64 r = str_eq(pad->shape, S("roundrect")) ? CLAMP(pad->ratio, 0, 0.5) * MIN(w, h) : 0;
    array_clear(&k->scratch);
    if (r <= 0) {
        rect_points(k, &f, w, h);
    } else {
        for (int corner = 0; corner < 4; corner++) {
            f64 cx = (corner == 0 || corner == 3 ? 1 : -1) * (w / 2 - r);
            f64 cy = (corner < 2 ? 1 : -1) * (h / 2 - r);
            for (int i = 0; i <= 6; i++) {
                f64 a = PI / 2 * corner + PI / 2 * i / 6;
                array_push(&k->scratch,
                           frame_point(&f, (PcbPoint){cx + r * cos(a), cy + r * sin(a)}));
            }
        }
    }
    return put_polygon(k, layer, 0, true);
}

static bool pad(Kicad *k, const Node *n, const Frame *footprint) {
    const Node *at = child(n, "at"), *size = child(n, "size"), *drill = child(n, "drill");
    Pad p = {.node = n, .shape = atom(n, 3)};
    // A pad's angle is written with its footprint's already in it.
    p.frame = (Frame){frame_point(footprint, point(at)), number(at, 3, 0)};
    p.size = (PcbPoint){fabs(number(size, 1, 0)), fabs(number(size, 2, 0))};
    p.ratio = number(child(n, "roundrect_rratio"), 1, 0.25);
    const Node *offset = child(drill, "offset");
    if (offset) p.offset = point(offset);
    const Node *layers = child(n, "layers");
    for (const Node *l = rest(layers); l; l = l->next)
        if (!l->list && !on_layers(k, l->text, pad_on, &p)) return false;
    if (!drill || !k->drill) return true;
    // (drill 0.8) is round; (drill oval 1 2) a slot along the longer side.
    bool oval = str_eq(atom(drill, 1), S("oval"));
    f64 dw = fabs(number(drill, oval ? 2 : 1, 0)), dh = oval ? fabs(number(drill, 3, dw)) : dw;
    if (!(dw > 0)) return true;
    if (!oval || dw == dh) return put_circle(k, k->drill, p.frame.at, dw / 2);
    PcbPoint half = dw > dh ? (PcbPoint){(dw - dh) / 2, 0} : (PcbPoint){0, (dh - dw) / 2};
    return put_stroke(k, k->drill, frame_point(&p.frame, (PcbPoint){-half.x, -half.y}),
                      frame_point(&p.frame, half), MIN(dw, dh));
}

static bool footprint(Kicad *k, const Node *n) {
    const Node *at = child(n, "at");
    Frame frame = {point(at), number(at, 3, 0)};
    for (const Node *c = n->first; c && !k->failed; c = c->next) {
        if (!c->list) continue;
        if (str_eq(c->text, S("pad"))) {
            if (!pad(k, c, &frame)) return false;
        } else if (str_starts_with(c->text, S("fp_"))) {
            if (!graphic_node(k, c, 3, &frame)) return false;
        }
    }
    return true;
}

// --- tracks, vias, zones ---------------------------------------------------------------------

typedef struct Via {
    PcbPoint at;
    f64 size;
} Via;

static bool via_on(Kicad *k, PcbLayer *layer, void *user) {
    const Via *via = user;
    return put_circle(k, layer, via->at, via->size / 2);
}

static bool via(Kicad *k, const Node *n) {
    Via v = {point(child(n, "at")), fabs(number(child(n, "size"), 1, 0))};
    const Node *layers = child(n, "layers");
    Str first = atom(layers, 1), second = atom(layers, 2);
    // From one outer layer to the other it goes through every copper layer.
    bool through = (str_eq(first, S("F.Cu")) && str_eq(second, S("B.Cu"))) ||
                   (str_eq(first, S("B.Cu")) && str_eq(second, S("F.Cu")));
    if (through) {
        if (!on_layers(k, S("*.Cu"), via_on, &v)) return false;
    } else {
        for (const Node *l = rest(layers); l; l = l->next)
            if (!l->list && !on_layers(k, l->text, via_on, &v))
                return false; // mutate: ignore (the reader goes by k->failed, set already)
    }
    f64 drill = fabs(number(child(n, "drill"), 1, 0));
    return !(drill > 0) || !k->drill || put_circle(k, k->drill, v.at, drill / 2);
}

static bool zone(Kicad *k, const Node *n) {
    static const Frame origin = {{0, 0}, 0};
    Str own = atom(child(n, "layer"), 1);
    for (const Node *c = n->first; c; c = c->next) {
        if (!c->list || !str_eq(c->text, S("filled_polygon"))) continue;
        const Node *on = child(c, "layer");
        PcbLayer *layer = layer_named(k, on ? atom(on, 1) : own);
        if (!layer) return !k->failed;
        if (!read_points(k, child(c, "pts"), &origin) || !put_polygon(k, layer, 0, true))
            return false;
    }
    return true;
}

bool kicad_read(PcbBoard *board, Str text, Arena *arena, Str *error) {
    static const Frame origin = {{0, 0}, 0};
    Kicad k = {.board = board, .arena = arena, .text = text};
    while (k.at < text.len && is_space(text.ptr[k.at])) k.at++;
    Node *root = k.at < text.len && text.ptr[k.at] == '(' ? parse_list(&k, 1) : NULL;
    if (!k.failed && (!root || !str_eq(root->text, S("kicad_pcb")))) fail(&k, "not a KiCad board");
    if (!k.failed) {
        // The copper layers first, so that "*.Cu" finds them all, in the board's order.
        const Node *layers = child(root, "layers");
        for (const Node *l = layers ? layers->first : NULL; l && !k.failed; l = l->next) {
            Str name = atom(l, 1);
            if (l->list && str_ends_with(name, S(".Cu"))) layer_named(&k, name);
        }
        if (!pcb_layer_find(board, S("F.Cu"))) layer_named(&k, S("F.Cu"));
        if (!pcb_layer_find(board, S("B.Cu"))) layer_named(&k, S("B.Cu"));
        k.drill = pcb_layer_add(board, S("Holes"), PCB_DRILL, PCB_BOTH);
        if (!k.drill) fail(&k, "the board has too many layers");
    }
    for (const Node *n = root && !k.failed ? root->first : NULL; n && !k.failed; n = n->next) {
        if (!n->list) continue;
        Str name = n->text;
        if (str_eq(name, S("segment"))) {
            PcbLayer *layer = layer_named(&k, atom(child(n, "layer"), 1));
            if (layer)
                put_stroke(&k, layer, point(child(n, "start")), point(child(n, "end")),
                           fabs(number(child(n, "width"), 1, 0)));
        } else if (str_eq(name, S("arc"))) {
            PcbLayer *layer = layer_named(&k, atom(child(n, "layer"), 1));
            if (layer)
                put_arc(&k, layer, point(child(n, "start")), point(child(n, "mid")),
                        point(child(n, "end")), fabs(number(child(n, "width"), 1, 0)));
        } else if (str_eq(name, S("via"))) {
            via(&k, n);
        } else if (str_eq(name, S("zone"))) {
            zone(&k, n);
        } else if (str_eq(name, S("footprint")) || str_eq(name, S("module"))) {
            footprint(&k, n);
        } else if (str_starts_with(name, S("gr_"))) {
            graphic_node(&k, n, 3, &origin);
        }
    }
    array_free(&k.scratch);
    if (k.failed && error) *error = k.error;
    return !k.failed;
}
