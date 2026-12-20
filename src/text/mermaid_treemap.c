// Treemaps ("treemap-beta", "treemap"), as Mermaid 11 draws them.
//
// Understood: title, accTitle, accDescr; sections `"Name"` and leaves `"Name": 12` (or
// `"Name", 12`), the names in double or single quotes, nested by indentation (a line belongs to
// the nearest section above it that is less indented; a leaf holds nothing, so what is indented
// under a leaf belongs to the leaf's section), values written with digits, '.', ',' and '_' as
// Mermaid's grammar takes them, the commas dropped; `:::cls` after a section or a leaf, and
// `classDef cls fill:...,stroke:...,color:...` (what mermaid_style_read understands). Nesting
// deeper than 32 levels, or anything else, is refused.
//
// Laid out as Mermaid lays it out (d3's squarified treemap, children largest first): each
// section a tinted box with a header band holding its name (cut with an ellipsis when it does
// not fit) and, at the right, its total; inside it its children, with padding; each leaf a box
// in the color of its section, with its name in the middle, cut with an ellipsis when it does
// not fit (Mermaid shrinks the font instead) and left out when too little of it would remain,
// and its value under it when there is room. Colors follow Mermaid's: one per section in the order
// the treemap lists them breadth first, leaves taking their section's; a leaf at the top takes the
// first. Values are written with commas between thousands.
#include "text/mermaid_draw.h"

#include "base/utf8.h"

#include <math.h>

#define MAX_NODES 500
#define MAX_DEPTH 32
#define MAX_CLASSES 64

typedef struct Node {
    Str name, cls;
    bool section;
    f64 value; // a leaf's own, a section's sum
    i32 parent;
    u32 color, depth;
    f32 x0, y0, x1, y1;
    u32 *children;
    u32 child_count;
} Node;

typedef struct Class {
    Str name;
    MermaidStyle style;
} Class;

typedef struct Tree {
    Node *nodes; // nodes[0] is the root, which is not drawn
    u32 count;
    Class classes[MAX_CLASSES];
    u32 class_count;
    f32 pad, inner, header;
} Tree;

// A value as the grammar writes it ([0-9_.,]+), read as parseFloat reads it with the commas
// taken out: the longest number at its start.
static bool read_value(Str t, f64 *out) {
    if (!t.len) return false;
    char buf[64];
    usize n = 0;
    for (usize i = 0; i < t.len; i++) {
        char c = t.ptr[i];
        if (!((c >= '0' && c <= '9') || c == '.' || c == ',' || c == '_')) return false;
        if (c != ',' && n < sizeof buf - 1) buf[n++] = c; // mutate: ignore: buf has a byte to spare
    }
    // parseFloat stops at what does not continue the number: a '_' or a second '.'.
    usize end = 0;
    bool dot = false;
    while (end < n && ((buf[end] >= '0' && buf[end] <= '9') || (buf[end] == '.' && !dot))) {
        dot |= buf[end] == '.';
        end++;
    }
    return mermaid_number((Str){buf, end}, out) && *out <= 1e15;
}

// A quoted name at the start of *t.
static bool take_name(Arena *arena, Str *t, Str *name) {
    if (!t->len || (t->ptr[0] != '"' && t->ptr[0] != '\'')) return false;
    usize close = str_find_char(str_sub(*t, 1, t->len), t->ptr[0]);
    if (close == STR_NPOS) return false;
    *name = mermaid_label(arena, str_sub(*t, 1, close + 1));
    *t = mermaid_rest(*t, close + 2);
    return true;
}

static bool take_class(Str *t, Str *cls) {
    if (!t->len) return true;
    if (!str_starts_with(*t, S(":::"))) return false;
    *cls = mermaid_rest(*t, 3);
    *t = (Str){0};
    if (!cls->len) return false;
    for (usize i = 0; i < cls->len; i++) {
        char c = cls->ptr[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
              (i && c >= '0' && c <= '9')))
            return false;
    }
    return true;
}

// A section or a leaf: the node, not yet placed in the tree.
static bool read_item(Arena *arena, Str line, Node *n) {
    *n = (Node){0};
    if (!take_name(arena, &line, &n->name)) return false;
    n->section = true;
    if (line.len &&
        (line.ptr[0] == ',' || (line.ptr[0] == ':' && !str_starts_with(line, S(":::"))))) {
        line = mermaid_rest(line, 1);
        usize end = 0; // mutate: ignore: a first ':' is refused either way
        while (end < line.len && line.ptr[end] != ':' && line.ptr[end] != ' ' &&
               line.ptr[end] != '\t')
            end++;
        if (!read_value(str_sub(line, 0, end), &n->value)) return false;
        line = mermaid_rest(line, end);
        n->section = false;
    }
    return take_class(&line, &n->cls);
}

static bool add_child(Arena *arena, Tree *t, u32 parent, u32 child) {
    Node *p = &t->nodes[parent];
    if (!p->children) p->children = arena_alloc_n(arena, u32, MAX_NODES);
    p->children[p->child_count++] = child;
    t->nodes[child].parent = (i32)parent;
    t->nodes[child].depth = p->depth + 1;
    return t->nodes[child].depth <= MAX_DEPTH;
}

// Children largest first, those of equal value in the order written, as d3's sort leaves them.
static void sort_children(const Tree *t, Node *n) {
    for (u32 i = 1; i < n->child_count; i++) { // mutate: ignore: from 0 moves nothing
        u32 child = n->children[i], k = i;
        for (; k > 0 && t->nodes[n->children[k - 1]].value < t->nodes[child].value; k--)
            n->children[k] = n->children[k - 1];
        n->children[k] = child;
    }
}

// Sums the values up the tree: children come after their parents, so backwards is bottom up.
static void sum_values(Tree *t) {
    for (u32 i = t->count; i-- > 0;)
        if (t->nodes[i].section) {
            f64 sum = 0;
            // The slot after the last child is 0, the root, whose value is still 0 here.
            for (u32 k = 0; k < t->nodes[i].child_count; k++) // mutate: ignore: see above
                sum += t->nodes[t->nodes[i].children[k]].value;
            t->nodes[i].value = sum;
        }
}

// d3's dice (side by side across) and slice (stacked down) of a row of children. Placing one
// child more (`<=` in their loops) changes nothing seen: the next row places it again, and past
// the last row is a zero, the root, whose box is no longer read.
static void dice(Tree *t, const u32 *kids, u32 n, f32 x0, f32 y0, f32 x1, f32 y1, f64 value) {
    f64 k = value > 0 ? (x1 - x0) / value : 0;
    for (u32 i = 0; i < n; i++) { // mutate: ignore: see above
        Node *c = &t->nodes[kids[i]];
        c->y0 = y0, c->y1 = y1;
        c->x0 = x0, c->x1 = x0 += (f32)(c->value * k);
    }
}

static void slice(Tree *t, const u32 *kids, u32 n, f32 x0, f32 y0, f32 x1, f32 y1, f64 value) {
    f64 k = value > 0 ? (y1 - y0) / value : 0;
    for (u32 i = 0; i < n; i++) { // mutate: ignore: see above
        Node *c = &t->nodes[kids[i]];
        c->x0 = x0, c->x1 = x1;
        c->y0 = y0, c->y1 = y0 += (f32)(c->value * k);
    }
}

// d3's squarify: rows of children whose worst aspect ratio is kept near the golden ratio.
static void squarify(Tree *t, const Node *parent, f32 x0, f32 y0, f32 x1, f32 y1) {
    const f64 ratio = (1 + sqrt(5)) / 2;
    const u32 *kids = parent->children;
    u32 n = parent->child_count, i0 = 0, i1 = 0;
    f64 value = parent->value;
    while (i0 < n) {
        f64 dx = x1 - x0, dy = y1 - y0, sum, lo, hi, node_value;
        do sum = t->nodes[kids[i1++]].value;
        while (sum <= 0 && i1 < n);
        lo = hi = sum;
        f64 alpha = MAX(dy / dx, dx / dy) / (value * ratio);
        f64 beta = sum * sum * alpha, worst = MAX(hi / beta, beta / lo);
        for (; i1 < n; i1++) {
            sum += node_value = t->nodes[kids[i1]].value;
            lo = MIN(lo, node_value), hi = MAX(hi, node_value);
            beta = sum * sum * alpha;
            f64 next = MAX(hi / beta, beta / lo);
            if (next > worst) {
                sum -= node_value;
                break;
            }
            worst = next;
        }
        if (dx < dy) {
            f32 y = value > 0 ? y0 + (f32)(dy * sum / value) : y1;
            dice(t, kids + i0, i1 - i0, x0, y0, x1, y, sum);
            y0 = y;
        } else {
            f32 x = value > 0 ? x0 + (f32)(dx * sum / value) : x1;
            slice(t, kids + i0, i1 - i0, x0, y0, x, y1, sum);
            x0 = x;
        }
        value -= sum;
        i0 = i1;
    }
}

// d3's treemap: a node's box shrunk by half the inner padding, its children laid out in what
// its own padding leaves. Depth is at most MAX_DEPTH.
static void place(Tree *t, u32 index, f32 inherited) {
    Node *n = &t->nodes[index];
    f32 x0 = n->x0 + inherited, y0 = n->y0 + inherited, x1 = n->x1 - inherited,
        y1 = n->y1 - inherited;
    if (x1 < x0) x0 = x1 = (x0 + x1) * 0.5f;
    if (y1 < y0) y0 = y1 = (y0 + y1) * 0.5f;
    n->x0 = x0, n->y0 = y0, n->x1 = x1, n->y1 = y1;
    if (!n->child_count) return;
    f32 p = t->inner * 0.5f;
    x0 += t->pad - p, y0 += t->header + t->pad - p, x1 -= t->pad - p, y1 -= t->pad - p;
    if (x1 < x0) x0 = x1 = (x0 + x1) * 0.5f;
    if (y1 < y0) y0 = y1 = (y0 + y1) * 0.5f;
    if (n->value > 0 && x1 > x0 && y1 > y0) {
        squarify(t, n, x0, y0, x1, y1);
    } else {
        for (u32 k = 0; k < n->child_count; k++) {
            Node *c = &t->nodes[n->children[k]];
            c->x0 = c->x1 = x0, c->y0 = c->y1 = y0;
        }
    }
    for (u32 k = 0; k < n->child_count; k++) place(t, n->children[k], p);
}

// A value with commas between thousands, as d3's format(",") writes it.
static Str value_text(Arena *arena, f64 v) {
    Str plain = mermaid_number_text(arena, v, 6);
    usize dot = str_find_char(plain, '.');
    usize whole = dot == STR_NPOS ? plain.len : dot;
    char buf[96];
    usize n = 0;
    for (usize i = 0; i < whole; i++) {
        if (i && (whole - i) % 3 == 0) buf[n++] = ',';
        buf[n++] = plain.ptr[i];
    }
    for (usize i = whole; i < plain.len && n < sizeof buf; i++) buf[n++] = plain.ptr[i];
    return str_dup(arena, (Str){buf, n});
}

// The text cut at a character boundary, with an ellipsis, so that it is at most `width` wide;
// empty when not even the ellipsis fits.
static Str fit_text(Arena *arena, MermaidMetrics m, Str text, f32 width) {
    if (mermaid_text_width(m, text) <= width) return text;
    Str dots = S("\xe2\x80\xa6");
    for (usize end = text.len; end > 0; end--) {
        Str cut = str_concat(arena, str_trim(str_sub(text, 0, end)), dots);
        if (utf8_valid(cut) && mermaid_text_width(m, cut) <= width) return cut;
    }
    return (Str){0};
}

static const MermaidStyle *class_style(const Tree *t, Str cls) {
    if (!cls.len) return NULL;
    for (u32 k = t->class_count; k-- > 0;)
        if (str_eq(t->classes[k].name, cls)) return &t->classes[k].style;
    return NULL;
}

static void draw_section(MermaidScene *s, const Tree *t, const Node *n, f32 thin) {
    MermaidMetrics m = s->m;
    f32 w = n->x1 - n->x0, h = n->y1 - n->y0;
    const MermaidStyle *style = class_style(t, n->cls);
    MermaidItem *box = mermaid_rect(s, n->x0, n->y0, w, h, mermaid_series(n->color, 0.15f),
                                    mermaid_series(n->color, 0.6f), thin, 0);
    if (style) mermaid_style_apply(style, box);
    mermaid_rect(s, n->x0, n->y0, w, MIN(t->header, h), mermaid_series(n->color, 0.3f),
                 mermaid_paint(MERMAID_TONE_NONE), 0, 0);
    if (h < m.line_h) return;
    f32 ty = n->y0 + (MIN(t->header, h) - m.line_h) * 0.5f, inset = m.cell_w * 0.75f;
    Str value = value_text(s->arena, n->value);
    f32 value_w = mermaid_text_width(m, value) + m.cell_w;
    bool show_value = n->value > 0 && value_w * 2 < w;
    Str first[1];
    mermaid_label_lines(n->name, first, 1);
    Str name = fit_text(s->arena, m, first[0], w - 2 * inset - (show_value ? value_w : 0));
    MermaidItem *it = mermaid_text(s, n->x0 + inset, ty, name, MERMAID_LEFT, MERMAID_BOLD,
                                   mermaid_paint(MERMAID_TONE_TEXT));
    if (style) mermaid_style_apply(style, it);
    if (show_value)
        mermaid_text(s, n->x1 - inset, ty, value, MERMAID_RIGHT, MERMAID_ITALIC,
                     mermaid_paint(MERMAID_TONE_DIM));
}

static void draw_leaf(MermaidScene *s, const Tree *t, const Node *n, f32 thin) {
    MermaidMetrics m = s->m;
    f32 w = n->x1 - n->x0, h = n->y1 - n->y0;
    if (w <= 0 || h <= 0) return;
    const MermaidStyle *style = class_style(t, n->cls);
    MermaidItem *box = mermaid_rect(s, n->x0, n->y0, w, h, mermaid_series(n->color, 0.3f),
                                    mermaid_series(n->color, 1), thin * 2, 0);
    if (style) mermaid_style_apply(style, box);
    // The name in the middle, cut to fit (Mermaid shrinks the font instead), its value under it
    // when there is room for both.
    f32 room_w = w - m.cell_w, room_h = h - m.line_h * 0.25f;
    Str first[1];
    mermaid_label_lines(n->name, first, 1);
    Str name = fit_text(s->arena, m, first[0], room_w);
    bool cut = name.len != first[0].len;
    if (!name.len || (cut && mermaid_text_width(m, name) < m.cell_w * 4) || room_h < m.line_h)
        return;
    first[0] = name;
    Str value = value_text(s->arena, n->value);
    bool both = room_h >= 2 * m.line_h && mermaid_text_width(m, value) <= room_w;
    f32 cy = n->y0 + h * 0.5f, top = both ? cy - m.line_h : cy - m.line_h * 0.5f;
    MermaidItem *it = mermaid_text(s, n->x0 + w * 0.5f, top, first[0], MERMAID_CENTER, 0,
                                   mermaid_paint(MERMAID_TONE_TEXT));
    if (style) mermaid_style_apply(style, it);
    if (both) {
        it = mermaid_text(s, n->x0 + w * 0.5f, cy, value, MERMAID_CENTER, 0,
                          mermaid_paint(MERMAID_TONE_DIM));
        if (style) mermaid_style_apply(style, it);
    }
}

static bool read_tree(Arena *arena, const MermaidSource *src, Tree *t, Str *title) {
    // The sections open above the line, with their indents: the stack Mermaid keeps.
    u32 stack[MAX_DEPTH + 1], indents[MAX_DEPTH + 1], depth = 0;
    t->nodes[0] = (Node){.section = true, .parent = -1};
    t->count = 1;
    for (u32 i = 0; i < src->count; i++) {
        Str line = src->lines[i].text;
        if (mermaid_common_line(line, title)) continue;
        if (mermaid_word(line, "classDef", NULL)) {
            Str rest = mermaid_rest(line, 8);
            usize end = 0;
            while (end < rest.len && rest.ptr[end] != ' ' && rest.ptr[end] != '\t' &&
                   rest.ptr[end] != ';')
                end++;
            if (end < 2 || t->class_count == MAX_CLASSES) return false;
            Class *k = &t->classes[t->class_count++];
            *k = (Class){.name = str_sub(rest, 0, end)};
            Str css = mermaid_rest(rest, end);
            if (css.len && css.ptr[css.len - 1] == ';') css = str_sub(css, 0, css.len - 1);
            mermaid_style_read(css, &k->style);
            continue;
        }
        if (t->count == MAX_NODES) return false;
        u32 index = t->count;
        if (!read_item(arena, line, &t->nodes[index])) return false;
        t->count++;
        u32 indent = src->lines[i].indent;
        while (depth > 0 && indents[depth - 1] >= indent) depth--;
        if (!add_child(arena, t, depth ? stack[depth - 1] : 0, index)) return false;
        if (t->nodes[index].section) {
            if (depth == MAX_DEPTH) return false;
            stack[depth] = index;
            indents[depth++] = indent;
        }
    }
    return t->count > 1;
}

bool mermaid_draw_treemap(MermaidScene *s, const MermaidSource *src) {
    if (src->head.len) return false; // mutate: ignore: an empty scene is refused
    Tree *t = arena_alloc(s->arena, Tree);
    t->nodes = arena_alloc_n(s->arena, Node, MAX_NODES);
    Str title = src->title;
    if (!read_tree(s->arena, src, t, &title))
        return false; // mutate: ignore: an empty scene is refused
    sum_values(t);
    for (u32 i = 0; i < t->count; i++) sort_children(t, &t->nodes[i]);

    // Colors in the order d3 lists the nodes, breadth first: the root takes the first.
    u32 *queue = arena_alloc_n(s->arena, u32, t->count);
    u32 head = 0, tail = 0, next_color = 0;
    queue[tail++] = 0;
    while (head < tail) {
        Node *n = &t->nodes[queue[head++]];
        if (n->section) n->color = next_color++;
        for (u32 k = 0; k < n->child_count; k++) queue[tail++] = n->children[k];
    }
    for (u32 i = 1; i < t->count; i++)
        if (!t->nodes[i].section) t->nodes[i].color = t->nodes[t->nodes[i].parent].color;

    MermaidMetrics m = s->m;
    f32 thin = MAX(1, roundf(m.line_h / 13));
    t->pad = roundf(m.line_h * 0.6f);
    t->inner = t->pad;
    t->header = roundf(m.line_h * 1.5f);
    Node *root = &t->nodes[0];
    root->x0 = 0, root->y0 = 0, root->x1 = roundf(m.cell_w * 110), root->y1 = roundf(m.line_h * 30);
    // The root is not drawn, nor is its header: only its padding is kept, as in Mermaid.
    place(t, 0, 0);
    for (u32 h = 1; h < tail; h++) {
        const Node *n = &t->nodes[queue[h]];
        if (n->section)
            draw_section(s, t, n, thin);
        else
            draw_leaf(s, t, n, thin);
    }
    mermaid_finish(s, title);
    return true;
}
