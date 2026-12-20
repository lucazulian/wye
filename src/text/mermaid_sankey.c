// Sankey diagrams ("sankey-beta", "sankey"): flows between nodes, as Mermaid 11 draws them.
//
// Understood: lines of three comma-separated fields, `source,target,value`, as CSV writes them:
// a field may be quoted, with "" for a quote inside and commas allowed; fields are trimmed;
// the value is a number of zero or more. A node is made the first time its name appears. A
// negative value, a flow from a node to itself, flows that go round in a circle, a quoted field
// that spans lines, or a line of more or fewer than three fields is refused (Mermaid's layout
// cannot place a circle either).
//
// Laid out as Mermaid lays it out with d3-sankey and its defaults: each node in the column of
// the longest path that leads to it, the nodes that lead nowhere pushed to the last column
// ("justify"); a node is a bar as tall as the larger of what comes in and what goes out, the
// columns scaled alike; the nodes of a column start in the order they appear and are then moved
// six times toward the nodes they are linked with, then kept apart (d3's relaxation, with the
// weighted middle of the linked nodes where d3 uses the exact ends of the links). Each flow is
// a band as wide as its value, curved from its source to its target, translucent in the color
// of its source (Mermaid's default blends source and target), its ends stacked on the nodes in
// the order of the nodes at their other ends. Next to each node, on the right for nodes in the
// left half and the middle column, on the left for the others, its name and, under it, its value
// rounded to two decimals.
#include "text/mermaid_draw.h"

#include <math.h>

#define MAX_NODES 200
#define MAX_LINKS 600
#define ITERATIONS 6

typedef struct Node {
    Str name, label; // the label: the name and the value under it
    f64 in, out, value;
    u32 depth, column;
    f32 x0, x1, y0, y1;
} Node;

typedef struct Link {
    u32 source, target;
    f64 value;
    f32 width, sy, ty; // the middle of its band at either end
} Link;

typedef struct Sankey {
    Node nodes[MAX_NODES];
    Link links[MAX_LINKS];
    u32 node_count, link_count, columns;
    f32 py, height;
} Sankey;

// One CSV field at the start of *line; the line moves past it and its comma.
static bool take_field(Arena *arena, Str *line, Str *out, bool last) {
    Str t = *line;
    if (t.len && t.ptr[0] == '"') {
        char *buf = arena_push(arena, t.len, 1);
        usize n = 0, i = 1;
        for (;; i++) {
            if (i >= t.len) return false; // mutate: ignore: a line ends in a newline
            if (t.ptr[i] != '"') {
                buf[n++] = t.ptr[i];
                continue;
            }
            if (i + 1 < t.len && t.ptr[i + 1] == '"') { // mutate: ignore: a newline follows
                buf[n++] = '"';
                i++;
                continue;
            }
            break;
        }
        *out = str_trim((Str){buf, n});
        t = mermaid_rest(t, i + 1);
    } else {
        usize end = 0; // mutate: ignore: a first ',' makes an empty name either way
        while (end < t.len && t.ptr[end] != ',' && t.ptr[end] != '"') end++;
        if (end < t.len && t.ptr[end] == '"') return false;
        *out = str_trim(str_sub(t, 0, end));
        t = str_sub(t, end, t.len);
    }
    if (last) {
        *line = t;
        return t.len == 0;
    }
    if (!t.len || t.ptr[0] != ',') return false;
    *line = mermaid_rest(t, 1);
    return true;
}

static i32 node_of(Sankey *k, Str name) {
    // The slot after the last node is empty, and names never are: `<=` there changes nothing.
    for (u32 i = 0; i < k->node_count; i++) // mutate: ignore: see above
        if (str_eq(k->nodes[i].name, name)) return (i32)i;
    if (k->node_count == MAX_NODES) return -1;
    k->nodes[k->node_count] = (Node){.name = name};
    return (i32)k->node_count++;
}

static bool read_link(Arena *arena, Sankey *k, Str line) {
    Str a, b, v;
    if (!take_field(arena, &line, &a, false) || !take_field(arena, &line, &b, false) ||
        !take_field(arena, &line, &v, true))
        return false;
    f64 value;
    if (!a.len || !b.len || !mermaid_number(v, &value) || value < 0 || value > 1e15) return false;
    i32 s = node_of(k, a), t = node_of(k, b);
    // A flow from a node to itself is a circle, which depths() refuses.
    if (s < 0 || t < 0 || k->link_count == MAX_LINKS) return false;
    k->links[k->link_count++] = (Link){.source = (u32)s, .target = (u32)t, .value = value};
    return true;
}

// Each node's depth, the longest path to it, in an order where links go forward (Kahn's):
// false when some links go round in a circle.
static bool depths(Sankey *k) {
    u32 indegree[MAX_NODES] = {0}, queue[MAX_NODES], head = 0, tail = 0;
    for (u32 i = 0; i < k->link_count; i++) indegree[k->links[i].target]++;
    for (u32 i = 0; i < k->node_count; i++)
        if (!indegree[i]) queue[tail++] = i;
    while (head < tail) {
        u32 n = queue[head++];
        for (u32 i = 0; i < k->link_count; i++) {
            const Link *l = &k->links[i];
            if (l->source != n) continue;
            k->nodes[l->target].depth = MAX(k->nodes[l->target].depth, k->nodes[n].depth + 1);
            if (--indegree[l->target] == 0) queue[tail++] = l->target;
        }
    }
    return tail == k->node_count;
}

static f32 center(const Node *n) {
    return (n->y0 + n->y1) * 0.5f;
}

static bool below(const Sankey *k, u32 a, u32 b) {
    return k->nodes[a].y0 > k->nodes[b].y0; // mutate: ignore: see column_nodes
}

// The nodes of a column, top to bottom.
static u32 column_nodes(const Sankey *k, u32 column, u32 *out) {
    u32 n = 0;
    for (u32 i = 0; i < k->node_count; i++)
        if (k->nodes[i].column == column) out[n++] = i;
    // By their tops, the order written among equals (which never meet: `>=` changes nothing).
    for (u32 i = 1; i < n; i++) // mutate: ignore: from 0 moves nothing
        for (u32 j = i; j > 0 && below(k, out[j - 1], out[j]); j--) {
            u32 swap = out[j];
            out[j] = out[j - 1];
            out[j - 1] = swap;
        }
    return n;
}

static void shift(Node *n, f32 dy) {
    n->y0 += dy;
    n->y1 += dy;
}

// d3's resolveCollisions: nodes pushed apart from the middle one, then into the extent.
static void resolve(Sankey *k, const u32 *ids, u32 n, f32 alpha) {
    if (!n) return;
    u32 mid = n / 2;
    f32 y = k->nodes[ids[mid]].y0 - k->py;
    for (i32 i = (i32)mid - 1; i >= 0; i--) {
        Node *node = &k->nodes[ids[i]];
        f32 dy = (node->y1 - y) * alpha;
        if (dy > 1e-6f) shift(node, -dy);
        y = node->y0 - k->py;
    }
    y = k->nodes[ids[mid]].y1 + k->py;
    for (u32 i = mid + 1; i < n; i++) {
        Node *node = &k->nodes[ids[i]];
        f32 dy = (y - node->y0) * alpha;
        if (dy > 1e-6f) shift(node, dy);
        y = node->y1 + k->py;
    }
    y = k->height;
    for (i32 i = (i32)n - 1; i >= 0; i--) {
        Node *node = &k->nodes[ids[i]];
        f32 dy = (node->y1 - y) * alpha;
        if (dy > 1e-6f) shift(node, -dy);
        y = node->y0 - k->py;
    }
    y = 0;
    for (u32 i = 0; i < n; i++) {
        Node *node = &k->nodes[ids[i]];
        f32 dy = (y - node->y0) * alpha;
        if (dy > 1e-6f) shift(node, dy);
        y = node->y1 + k->py;
    }
}

// Moves each node of a column toward the weighted middle of the nodes it is linked with in the
// columns before it (forward) or after it.
static void relax(Sankey *k, u32 column, bool forward, f32 alpha, f32 beta) {
    u32 ids[MAX_NODES];
    u32 n = column_nodes(k, column, ids);
    for (u32 c = 0; c < n; c++) {
        Node *node = &k->nodes[ids[c]];
        f64 y = 0, w = 0;
        for (u32 i = 0; i < k->link_count; i++) {
            const Link *l = &k->links[i];
            u32 other = forward ? l->source : l->target;
            if ((forward ? l->target : l->source) != ids[c]) continue;
            const Node *o = &k->nodes[other];
            f64 v = l->value * fabs((f64)node->column - (f64)o->column);
            y += center(o) * v;
            w += v;
        }
        if (w > 0) shift(node, (f32)(y / w - center(node)) * alpha);
    }
    n = column_nodes(k, column, ids);
    resolve(k, ids, n, beta);
}

// Where each link meets its nodes: stacked down each node in the order of the other ends.
static void place_links(Sankey *k) {
    for (u32 i = 0; i < k->node_count; i++) {
        f32 out_y = k->nodes[i].y0, in_y = k->nodes[i].y0;
        // Links in the order of the nodes at their other ends, top to bottom.
        u32 order[MAX_LINKS], n = 0;
        for (u32 l = 0; l < k->link_count; l++)
            if (k->links[l].source == i || k->links[l].target == i) order[n++] = l;
        for (u32 a = 1; a < n; a++)
            for (u32 b = a; b > 0; b--) {
                const Link *p = &k->links[order[b - 1]], *q = &k->links[order[b]];
                f32 py = k->nodes[p->source == i ? p->target : p->source].y0;
                f32 qy = k->nodes[q->source == i ? q->target : q->source].y0;
                if (py <= qy) break;
                u32 swap = order[b];
                order[b] = order[b - 1];
                order[b - 1] = swap;
            }
        for (u32 a = 0; a < n; a++) {
            Link *l = &k->links[order[a]];
            if (l->source == i)
                l->sy = out_y + l->width * 0.5f, out_y += l->width;
            else
                l->ty = in_y + l->width * 0.5f, in_y += l->width;
        }
    }
}

// Mermaid puts the label of a node that starts left of the middle of the picture on its right,
// the others on their left: a middle column starts just left of it.
static bool label_right(u32 column, u32 last) {
    return column * 2 <= last;
}

// Where each column goes: between two columns, room for the labels that face each other there
// (d3 spaces the columns evenly and lets labels run over one another), at least a page wide.
static void place_columns(const Sankey *k, MermaidMetrics m, f32 node_w, f32 *x) {
    f32 widest[MAX_NODES] = {0};
    u32 last = k->columns - 1;
    for (u32 i = 0; i < k->node_count; i++) {
        const Node *n = &k->nodes[i];
        widest[n->column] = MAX(widest[n->column], mermaid_label_size(m, n->label).w);
    }
    x[0] = 0;
    for (u32 c = 0; c < last; c++)
        x[c + 1] = x[c] + node_w + m.gap + (label_right(c, last) ? widest[c] : 0) +
                   (label_right(c + 1, last) ? 0 : widest[c + 1]);
    f32 least = m.cell_w * 80 - node_w;
    if (last && x[last] < least)
        for (u32 c = 1; c <= last; c++) x[c] *= least / x[last];
}

static void layout(Arena *arena, Sankey *k, MermaidMetrics m) {
    for (u32 i = 0; i < k->link_count; i++) {
        k->nodes[k->links[i].source].out += k->links[i].value;
        k->nodes[k->links[i].target].in += k->links[i].value;
    }
    u32 last = 0;
    for (u32 i = 0; i < k->node_count; i++) {
        Node *n = &k->nodes[i];
        n->value = MAX(n->in, n->out);
        n->label = str_fmt(arena, "%.*s\n%.*s", STR_ARG(n->name),
                           STR_ARG(mermaid_number_text(arena, round(n->value * 100) / 100, 2)));
        last = MAX(last, n->depth);
    }
    k->columns = last + 1;
    // d3 justifies by whether a node has links out, whatever their value.
    for (u32 i = 0; i < k->node_count; i++) {
        bool any_out = false;
        for (u32 l = 0; l < k->link_count && !any_out; l++) any_out = k->links[l].source == i;
        k->nodes[i].column = any_out ? k->nodes[i].depth : last;
    }

    f32 node_w = roundf(m.cell_w * 1.25f);
    u32 most = 0;
    f64 ky = INFINITY;
    for (u32 c = 0; c < k->columns; c++) {
        u32 ids[MAX_NODES];
        u32 n = column_nodes(k, c, ids);
        most = MAX(most, n);
    }
    k->height = MAX(m.line_h * 20, (f32)most * (k->py + m.line_h * 2.5f));
    for (u32 c = 0; c < k->columns; c++) {
        u32 ids[MAX_NODES];
        u32 n = column_nodes(k, c, ids);
        f64 sum = 0;
        for (u32 i = 0; i < n; i++) sum += k->nodes[ids[i]].value;
        if (n && sum > 0) ky = MIN(ky, (k->height - (f32)(n - 1) * k->py) / sum);
    }
    if (!isfinite(ky) || ky < 0) ky = 0;
    f32 *column_x = arena_alloc_n(arena, f32, k->columns);
    place_columns(k, m, node_w, column_x);
    for (u32 c = 0; c < k->columns; c++) {
        u32 ids[MAX_NODES], n = 0;
        for (u32 i = 0; i < k->node_count; i++)
            if (k->nodes[i].column == c) ids[n++] = i;
        f32 y = 0;
        for (u32 i = 0; i < n; i++) {
            Node *node = &k->nodes[ids[i]];
            node->x0 = column_x[c], node->x1 = node->x0 + node_w;
            node->y0 = y, node->y1 = y + (f32)(node->value * ky);
            y = node->y1 + k->py;
        }
        f32 spread = (k->height - y + k->py) / (f32)(n + 1);
        for (u32 i = 0; i < n; i++) shift(&k->nodes[ids[i]], spread * (f32)(i + 1));
    }
    for (u32 i = 0; i < k->link_count; i++) k->links[i].width = (f32)(k->links[i].value * ky);
    for (u32 it = 0; it < ITERATIONS; it++) {
        f32 alpha = powf(0.99f, (f32)it), beta = MAX(1 - alpha, (f32)(it + 1) / ITERATIONS);
        for (u32 c = k->columns - 1; c-- > 0;) relax(k, c, false, alpha, beta);
        for (u32 c = 1; c < k->columns; c++) relax(k, c, true, alpha, beta);
    }
    place_links(k);
}

bool mermaid_draw_sankey(MermaidScene *s, const MermaidSource *src) {
    if (src->head.len) return false; // mutate: ignore: an empty scene is refused
    Sankey *k = arena_alloc(s->arena, Sankey);
    for (u32 i = 0; i < src->count; i++)
        if (!read_link(s->arena, k, src->lines[i].text))
            return false;                           // mutate: ignore: an empty scene is refused
    if (!k->link_count || !depths(k)) return false; // mutate: ignore: an empty scene is refused

    MermaidMetrics m = s->m;
    k->py = roundf(m.line_h * 1.7f);
    layout(s->arena, k, m);

    for (u32 i = 0; i < k->link_count; i++) {
        const Link *l = &k->links[i];
        const Node *a = &k->nodes[l->source], *b = &k->nodes[l->target];
        enum { STEPS = 24 };
        f32 xm = (a->x1 + b->x0) * 0.5f;
        MermaidPoint mid[STEPS], band[STEPS * 2];
        mermaid_bezier((MermaidPoint){a->x1, l->sy}, (MermaidPoint){xm, l->sy},
                       (MermaidPoint){xm, l->ty}, (MermaidPoint){b->x0, l->ty}, mid, STEPS);
        f32 half = MAX(l->width * 0.5f, 0.5f);
        for (u32 p = 0; p < STEPS; p++) {
            band[2 * p] = (MermaidPoint){mid[p].x, mid[p].y - half};
            band[2 * p + 1] = (MermaidPoint){mid[p].x, mid[p].y + half};
        }
        mermaid_strip(s, band, STEPS * 2, mermaid_series(l->source, 0.4f));
    }
    MermaidPaint text = mermaid_paint(MERMAID_TONE_TEXT), none = mermaid_paint(MERMAID_TONE_NONE);
    for (u32 i = 0; i < k->node_count; i++) {
        const Node *n = &k->nodes[i];
        mermaid_rect(s, n->x0, n->y0, n->x1 - n->x0, MAX(n->y1 - n->y0, 1), mermaid_series(i, 1),
                     none, 0, 0);
    }
    for (u32 i = 0; i < k->node_count; i++) {
        const Node *n = &k->nodes[i];
        bool right = label_right(n->column, k->columns - 1);
        f32 x = right ? n->x1 + m.cell_w * 0.75f : n->x0 - m.cell_w * 0.75f;
        mermaid_label_at(s, x, center(n), n->label, right ? MERMAID_LEFT : MERMAID_RIGHT, 0, text);
    }
    mermaid_finish(s, src->title);
    return true;
}
