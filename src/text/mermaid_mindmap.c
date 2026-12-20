// Mind maps ("mindmap"): a tree written by indentation, drawn around its root.
//
// Understood: one node per line, its parent the nearest node above it that is less indented;
// a node is `id[square]`, `id(rounded)`, `id((circle))`, `id))bang((`, `id)cloud(`,
// `id{{hexagon}}`, the same without an id, or bare text (the default shape); labels in quotes,
// Markdown strings (`...`) and <br>. `::icon(...)` and `:::classes`, on their own line or after
// a node, are read and passed over: icons are not drawn and classes do not style. accTitle
// and accDescr lines are passed over; the title shown is the front matter's (a line
// `title ...` is a node, as in Mermaid). Refused: a second root, an icon or a class before
// any node, brackets that do not close, more than 300 nodes or a tree deeper than 32. A
// node's text is wrapped and cut after 8 lines.
//
// Layout: Mermaid places a mind map with a force layout, which spreads the branches around
// the root. Here the root is in the middle, its children are shared between its right and its
// left side (the first ones on the right, top down, the others on the left, bottom up, so
// that they read clockwise) as evenly as their subtrees allow, and each branch grows away
// from the root as a tree whose nodes are centred on their children. Each first-level branch
// has a color of the series, which its nodes and links keep; links are curves, thicker near
// the root.
#include "text/mermaid_draw.h"

#include "base/grapheme.h"

#include <math.h>

#define MAX_NODES 300
#define MAX_DEPTH 32
#define MAX_LINES 8
#define PI_F 3.14159265f

typedef enum Shape {
    SHAPE_DEFAULT,
    SHAPE_SQUARE,
    SHAPE_ROUNDED,
    SHAPE_CIRCLE,
    SHAPE_BANG,
    SHAPE_CLOUD,
    SHAPE_HEXAGON
} Shape;

typedef struct Node {
    Str label;
    u8 shape; // Shape
    i32 parent;
    u32 depth, branch; // branch: which child of the root it descends from
    i32 side;          // 1 right of the root, -1 left
    f32 w, h, extent;  // extent: the height of its subtree
    f32 cx, cy;
} Node;

typedef struct Map {
    Node nodes[MAX_NODES];
    u32 count;
} Map;

static u32 wrap_label(MermaidMetrics m, Str label, f32 max_w, Str *out, u32 cap) {
    Str lines[32];
    u32 n = mermaid_label_lines(label, lines, 32), count = 0;
    for (u32 i = 0; i < n && count < cap; i++) {
        Str line = lines[i];
        usize at = 0;
        while (at < line.len && line.ptr[at] == ' ') at++;
        if (at >= line.len) {
            out[count++] = (Str){line.ptr, 0};
            continue;
        }
        while (at < line.len && count < cap) {
            usize best = at, end = at;
            while (end < line.len) {
                usize word_end = end;
                while (word_end < line.len && line.ptr[word_end] == ' ') word_end++;
                while (word_end < line.len && line.ptr[word_end] != ' ') word_end++;
                if (mermaid_text_width(m, str_sub(line, at, word_end)) > max_w) break;
                best = end = word_end;
            }
            if (best == at) {
                do {
                    usize next = grapheme_next(line, best);
                    if (next <= best) break; // mutate: ignore: grapheme_next always moves on
                    if (best > at && mermaid_text_width(m, str_sub(line, at, next)) > max_w) break;
                    best = next;
                } while (best < line.len && line.ptr[best] != ' ');
            }
            out[count++] = str_sub(line, at, best);
            at = best;
            while (at < line.len && line.ptr[at] == ' ') at++;
        }
    }
    return count;
}

// What follows a node on its line, `::icon(...)` or `:::classes`, cut off. False when an icon
// does not close.
static bool cut_decorations(Str *text) {
    usize icon = str_find(*text, S("::icon(")), cls = str_find(*text, S(":::"));
    usize at = MIN(icon, cls);
    if (at == STR_NPOS) return true;
    if (icon != STR_NPOS && str_find_char(str_sub(*text, icon, text->len), ')') == STR_NPOS)
        return false;
    *text = str_trim(str_sub(*text, 0, at));
    return true;
}

static bool read_node(Arena *arena, Str text, Node *node) {
    static const struct {
        const char *open, *close;
        Shape shape;
    } k_shapes[] = {
        {"((", "))", SHAPE_CIRCLE}, {"))", "((", SHAPE_BANG}, {"{{", "}}", SHAPE_HEXAGON},
        {"(", ")", SHAPE_ROUNDED},  {")", "(", SHAPE_CLOUD},  {"[", "]", SHAPE_SQUARE},
    };
    usize at = 0;
    while (at < text.len && str_find_char(S("[({)"), text.ptr[at]) == STR_NPOS) at++;
    if (at == text.len) {
        node->label = mermaid_label(arena, text);
        return text.len > 0; // mutate: ignore: a line is never empty, nor one cut at a decoration
    }
    Str rest = str_sub(text, at, text.len);
    for (usize k = 0; k < ARRAY_LEN(k_shapes); k++) {
        Str open = str_from_cstr(k_shapes[k].open), close = str_from_cstr(k_shapes[k].close);
        if (!str_starts_with(rest, open) || !str_ends_with(rest, close)) continue;
        // Never true: no opener shares a character with its closer.
        if (rest.len < open.len + close.len) continue; // mutate: ignore: see above
        node->shape = (u8)k_shapes[k].shape;
        node->label = mermaid_label(arena, str_sub(rest, open.len, rest.len - close.len));
        return true;
    }
    return false;
}

static bool read_map(Arena *arena, const MermaidSource *src, Map *map) {
    if (src->head.len) return false;
    u32 stack[MAX_DEPTH], stack_indent[MAX_DEPTH], depth = 0, branches = 0;
    for (u32 i = 0; i < src->count; i++) {
        Str line = src->lines[i].text;
        if (str_starts_with(line, S("::icon(")) || str_starts_with(line, S(":::"))) {
            if (!map->count || !cut_decorations(&line)) return false;
            continue;
        }
        // There is no title statement: a line "title" is a node, as in Mermaid.
        if (mermaid_word(line, "accTitle", ":") || mermaid_word(line, "accDescr", ":{")) continue;
        if (!cut_decorations(&line)) return false;
        u32 indent = src->lines[i].indent;
        while (depth && stack_indent[depth - 1] >= indent) depth--;
        if ((!depth && map->count) || depth >= MAX_DEPTH || map->count >= MAX_NODES) return false;
        Node *n = &map->nodes[map->count];
        *n = (Node){.parent = depth ? (i32)stack[depth - 1] : -1, .depth = depth};
        if (!read_node(arena, line, n)) return false;
        if (depth == 1)
            n->branch = branches++;
        else if (depth > 1) // mutate: ignore: depth 1 is taken above
            n->branch = map->nodes[n->parent].branch;
        stack[depth] = map->count, stack_indent[depth] = indent;
        depth++;
        map->count++;
    }
    return map->count > 0;
}

static void size_nodes(Map *map, MermaidMetrics m) {
    for (u32 i = 0; i < map->count; i++) {
        Node *n = &map->nodes[i];
        Str lines[MAX_LINES];
        u32 count = wrap_label(m, n->label, 22 * m.cell_w, lines, MAX_LINES);
        f32 w = 0; // mutate: ignore: at least two cells, below
        for (u32 k = 0; k < count; k++) w = MAX(w, mermaid_text_width(m, lines[k]));
        w = MAX(w, m.cell_w * 2);
        f32 h = (f32)MAX(count, 1u) * m.line_h;
        switch (n->shape) {
        case SHAPE_CIRCLE:
            n->w = n->h = sqrtf(w * w + h * h) + m.cell_w;
            break;
        case SHAPE_BANG:
        case SHAPE_CLOUD:
            n->w = w * 1.25f + 4 * m.cell_w;
            n->h = h * 1.4f + 1.6f * m.line_h;
            break;
        case SHAPE_HEXAGON:
            n->w = w + 2 * m.cell_w + h;
            n->h = h + m.line_h;
            break;
        default:
            n->w = w + 3 * m.cell_w;
            n->h = h + m.line_h * 0.8f;
        }
    }
}

// The heights of the subtrees, from the leaves up: a child always comes after its parent.
static void measure(Arena *arena, Map *map, f32 vgap) {
    f32 *children = arena_alloc_n(arena, f32, map->count);
    for (u32 i = 0; i < map->count; i++) children[i] = -vgap;
    for (u32 i = map->count; i-- > 0;) { // mutate: ignore: the root's extent is not used
        Node *n = &map->nodes[i];
        n->extent = MAX(n->h, children[i]);
        if (n->parent >= 0) children[n->parent] += n->extent + vgap; // mutate: ignore: as above
    }
}

// Places the children of `parent` on one side, from top to bottom in `order`, centred on the
// parent, and their own children after them (they come later in the list).
static void place_children(Map *map, u32 parent, const u32 *order, u32 count, i32 side, f32 hgap,
                           f32 vgap) {
    const Node *p = &map->nodes[parent];
    f32 total = -vgap;
    for (u32 k = 0; k < count; k++) total += map->nodes[order[k]].extent + vgap;
    f32 y = p->cy - total * 0.5f;
    for (u32 k = 0; k < count; k++) {
        Node *c = &map->nodes[order[k]];
        c->side = side;
        c->cy = y + c->extent * 0.5f;
        c->cx = p->cx + (f32)side * (p->w * 0.5f + hgap + c->w * 0.5f);
        y += c->extent + vgap;
    }
}

static void layout(Arena *arena, Map *map, MermaidMetrics m) {
    f32 hgap = MAX(m.gap * 1.6f, 4 * m.cell_w), vgap = roundf(m.line_h * 0.6f);
    size_nodes(map, m);
    measure(arena, map, vgap);
    u32 *order = arena_alloc_n(arena, u32, map->count);
    // The root's children: the first ones on the right until it holds half of their height.
    u32 n = 0;
    f32 all = 0, right = 0;
    for (u32 i = 1; i < map->count; i++) // mutate: ignore: the root is no child of its own
        if (map->nodes[i].parent == 0) order[n++] = i, all += map->nodes[i].extent;
    u32 split = 0;
    while (split < n &&
           (split == 0 || right + map->nodes[order[split]].extent * 0.5f <= all * 0.5f))
        right += map->nodes[order[split++]].extent;
    map->nodes[0].cx = map->nodes[0].cy = 0; // mutate: ignore: the picture is moved to (0, 0)
    place_children(map, 0, order, split, 1, hgap, vgap);
    // The left side reads clockwise: bottom up.
    for (u32 a = split, b = n; a + 1 < b; a++, b--) {
        u32 t = order[a];
        order[a] = order[b - 1];
        order[b - 1] = t;
    }
    place_children(map, 0, order + split, n - split, -1, hgap, vgap);
    for (u32 i = 1; i < map->count; i++) { // mutate: ignore: the slot after the last has no child
        u32 k = 0;
        for (u32 j = i + 1; j < map->count; j++) // mutate: ignore: children come after parents
            if (map->nodes[j].parent == (i32)i) order[k++] = j;
        if (k) place_children(map, i, order, k, map->nodes[i].side, hgap, vgap);
    }
}

static MermaidPaint fill_of(const Node *n, f32 alpha) {
    if (n->parent < 0) return mermaid_paint_alpha(MERMAID_TONE_EDGE, alpha);
    return mermaid_series(n->branch, alpha);
}

// A shape whose outline is a function of the angle around its centre: filled as a fan from
// the centre, outlined by a closed line.
static void polar_shape(MermaidScene *s, const Node *n, f32 thin) {
    enum { N = 96 };
    MermaidPoint fan[N + 2], ring[N + 1]; // mutate: ignore: sizes, every point is written
    fan[0] = (MermaidPoint){n->cx, n->cy};
    f32 rx = n->w * 0.5f, ry = n->h * 0.5f;
    for (u32 i = 0; i <= N; i++) {
        f32 a = 2 * PI_F * (f32)(i % N) / N, r;
        if (n->shape == SHAPE_BANG)
            r = (i % 2) ? 0.82f : 1.0f; // spikes
        else
            r = 0.88f + 0.12f * fabsf(sinf(a * 4.5f)); // bumps
        ring[i] = fan[i + 1] = (MermaidPoint){n->cx + rx * r * sinf(a), n->cy - ry * r * cosf(a)};
    }
    mermaid_polygon(s, fan, N + 2, mermaid_paint(MERMAID_TONE_PAGE),
                    mermaid_paint(MERMAID_TONE_NONE), 0);
    mermaid_polygon(s, fan, N + 2, fill_of(n, 0.3f), mermaid_paint(MERMAID_TONE_NONE), 0);
    mermaid_line(s, ring, N + 1, fill_of(n, 1), thin * 1.5f, MERMAID_DASH_NONE);
}

static void draw_node(MermaidScene *s, const Node *n, f32 thin) {
    MermaidMetrics m = s->m;
    f32 x = n->cx - n->w * 0.5f, y = n->cy - n->h * 0.5f, w = n->w, h = n->h;
    MermaidPaint page = mermaid_paint(MERMAID_TONE_PAGE), none = mermaid_paint(MERMAID_TONE_NONE);
    MermaidPaint fill = fill_of(n, 0.3f), stroke = fill_of(n, 1);
    f32 sw = thin * 1.5f;
    switch (n->shape) {
    case SHAPE_BANG:
    case SHAPE_CLOUD:
        polar_shape(s, n, thin);
        break;
    case SHAPE_HEXAGON: {
        f32 d = h * 0.5f;
        MermaidPoint p[6] = {{x + d, y},         {x + w - d, y}, {x + w, y + h * 0.5f},
                             {x + w - d, y + h}, {x + d, y + h}, {x, y + h * 0.5f}};
        mermaid_polygon(s, p, 6, page, none, 0);
        mermaid_polygon(s, p, 6, fill, stroke, sw);
        break;
    }
    case SHAPE_DEFAULT: {
        f32 r = roundf(m.line_h * 0.3f);
        mermaid_rect(s, x, y, w, h, page, none, 0, r);
        mermaid_rect(s, x, y, w, h, fill, none, 0, r);
        mermaid_segment(s, x, y + h, x + w, y + h, stroke, thin * 2.5f, MERMAID_DASH_NONE);
        break;
    }
    default: {
        f32 r = n->shape == SHAPE_CIRCLE ? w * 0.5f : n->shape == SHAPE_ROUNDED ? h * 0.35f : 0;
        mermaid_rect(s, x, y, w, h, page, none, 0, r);
        mermaid_rect(s, x, y, w, h, fill, stroke, sw, r);
    }
    }
    Str lines[MAX_LINES];
    u32 count = wrap_label(m, n->label, 22 * m.cell_w, lines, MAX_LINES);
    f32 top = n->cy - (f32)count * m.line_h * 0.5f;
    for (u32 k = 0; k < count; k++)
        mermaid_text(s, n->cx, top + (f32)k * m.line_h, lines[k], MERMAID_CENTER,
                     n->parent < 0 ? MERMAID_BOLD : 0, mermaid_paint(MERMAID_TONE_TEXT));
}

bool mermaid_draw_mindmap(MermaidScene *s, const MermaidSource *src) {
    Map *map = arena_push_zero(s->arena, sizeof *map, _Alignof(Map));
    if (!read_map(s->arena, src, map)) return false;
    MermaidMetrics m = s->m;
    layout(s->arena, map, m);
    f32 thin = MAX(1, roundf(m.line_h / 13));
    for (u32 i = 1; i < map->count; i++) {
        const Node *c = &map->nodes[i], *p = &map->nodes[c->parent];
        f32 side = (f32)c->side;
        MermaidPoint a = {p->cx + side * p->w * 0.5f, p->cy};
        if (c->parent == 0) a = (MermaidPoint){p->cx + side * p->w * 0.35f, p->cy};
        MermaidPoint d = {c->cx - side * c->w * 0.5f, c->cy};
        MermaidPoint curve[24]; // mutate: ignore: a size, the 24 points are written
        f32 half = (d.x - a.x) * 0.5f;
        mermaid_bezier(a, (MermaidPoint){a.x + half, a.y}, (MermaidPoint){d.x - half, d.y}, d,
                       curve, 24);
        f32 width = thin * MAX(1.2f, 4.0f - (f32)p->depth);
        mermaid_line(s, curve, 24, fill_of(c, 1), width, MERMAID_DASH_NONE);
    }
    for (u32 i = 0; i < map->count; i++) draw_node(s, &map->nodes[i], thin);
    mermaid_finish(s, src->title);
    return true;
}
