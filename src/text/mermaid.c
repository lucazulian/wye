#include "text/mermaid.h"

#include "base/utf8.h"

#include <math.h>

#include <string.h>

typedef struct Reader {
    Arena *arena;
    MermaidGraph *g;
    Str s; // one statement
    usize at;
} Reader;

static bool is_id(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           (u8)c >= 0x80;
}

static void blanks(Reader *r) {
    while (r->at < r->s.len && (r->s.ptr[r->at] == ' ' || r->s.ptr[r->at] == '\t')) r->at++;
}

static bool starts(const Reader *r, const char *word) {
    usize n = strlen(word);
    return r->at + n <= r->s.len && !memcmp(r->s.ptr + r->at, word, n); // mutate: ignore
}

// A label as shown: without its quotes, <br> as a space, cut at MERMAID_MAX_LABEL bytes.
static Str label_of(Arena *arena, Str raw) {
    raw = str_trim(raw);
    if (raw.len >= 2 && raw.ptr[0] == '"' && raw.ptr[raw.len - 1] == '"')
        raw = str_sub(raw, 1, raw.len - 1);
    char *out = arena_push(arena, raw.len + 1, 1); // mutate: ignore: one byte more than is written
    usize n = 0;
    for (usize i = 0; i < raw.len && n < MERMAID_MAX_LABEL; i++) {
        if (raw.ptr[i] == '<') {
            usize close = str_find_char(str_sub(raw, i, raw.len), '>');
            if (close != STR_NPOS && close <= 6) { // <br>, <br/>, <br />
                out[n++] = ' ';
                i += close;
                continue;
            }
        }
        out[n++] = raw.ptr[i] == '\n' || raw.ptr[i] == '\t' ? ' ' : raw.ptr[i];
    }
    Str label = {out, n};
    // The cut may have fallen inside a character (the source is valid UTF-8).
    while (label.len && !utf8_valid(label)) label.len--;
    return label;
}

static i32 node_index(const MermaidGraph *g, Str id) {
    // mutate: ignore below: one node past is unused, with an empty id that matches no id.
    for (u32 i = 0; i < g->node_count; i++) // mutate: ignore
        if (str_eq(g->nodes[i].id, id)) return (i32)i;
    return -1;
}

// A node where the reader is: its id, and its shape and label when they are given here.
// Returns its index, or -1.
static i32 read_node(Reader *r) {
    blanks(r);
    usize start = r->at;
    while (r->at < r->s.len && is_id(r->s.ptr[r->at])) r->at++;
    Str id = str_sub(r->s, start, r->at);
    if (!id.len) return -1;
    MermaidGraph *g = r->g;
    i32 found = node_index(g, id);
    if (found < 0) {
        if (g->node_count >= MERMAID_MAX_NODES) return -1;
        found = (i32)g->node_count++;
        g->nodes[found] = (MermaidNode){.id = str_dup(r->arena, id), .shape = MERMAID_BOX};
        // Without a shape the id is shown, cut as a label is.
        g->nodes[found].label = label_of(r->arena, id);
    }
    // A shape: the brackets that open it say which, and close it the other way round.
    static const struct {
        const char *open, *close;
        u8 shape;
    } k_shapes[] = {
        {"((", "))", MERMAID_CIRCLE}, {"([", "])", MERMAID_ROUND},   {"[[", "]]", MERMAID_BOX},
        {"[(", ")]", MERMAID_ROUND},  {"{{", "}}", MERMAID_DIAMOND}, {"[", "]", MERMAID_BOX},
        {"(", ")", MERMAID_ROUND},    {"{", "}", MERMAID_DIAMOND},   {">", "]", MERMAID_BOX},
    };
    for (usize k = 0; k < ARRAY_LEN(k_shapes); k++) {
        if (!starts(r, k_shapes[k].open)) continue;
        usize from = r->at + strlen(k_shapes[k].open);
        // A quoted label may hold the closing brackets.
        usize search = from;
        if (search < r->s.len && r->s.ptr[search] == '"') { // mutate: ignore: ASan sees <=
            usize quote = str_find_char(str_sub(r->s, search + 1, r->s.len), '"');
            if (quote == STR_NPOS) return -1; // mutate: ignore: [ is no link either
            search += quote + 2; // mutate: ignore: from the quote, the bracket is found as well
        }
        usize close = str_find(str_sub(r->s, search, r->s.len), str_from_cstr(k_shapes[k].close));
        if (close == STR_NPOS) return -1; // mutate: ignore: [ is no link either
        Str label = label_of(r->arena, str_sub(r->s, from, search + close));
        if (label.len) g->nodes[found].label = label;
        g->nodes[found].shape = k_shapes[k].shape;
        r->at = search + close + strlen(k_shapes[k].close);
        break;
    }
    return found;
}

// A link where the reader is: its kind of line, whether it ends in an arrow, its label.
static bool read_edge(Reader *r, MermaidEdge *e) {
    blanks(r); // mutate: ignore: read_statement skipped them
    *e = (MermaidEdge){.line = MERMAID_SOLID};
    char fill;
    if (starts(r, "-.")) {
        e->line = MERMAID_DOTTED;
        fill = '.';
        r->at += 2;
    } else if (starts(r, "--")) {
        fill = '-'; // mutate: ignore: any other fill resumes with "--" too
        r->at += 2;
    } else if (starts(r, "==")) {
        e->line = MERMAID_THICK;
        fill = '=';
        r->at += 2;
    } else {
        return false;
    }
    // "-- text -->": a label written inside the link, up to where the line goes on.
    if (r->at < r->s.len && r->s.ptr[r->at] == ' ') {
        const char *resume = fill == '.' ? ".-" : fill == '=' ? "==" : "--";
        usize end = str_find(str_sub(r->s, r->at, r->s.len), str_from_cstr(resume));
        if (end != STR_NPOS) {
            Str label = str_trim(str_sub(r->s, r->at, r->at + end));
            if (label.len) {
                e->label = label_of(r->arena, label);
                r->at += end;
            }
        }
    }
    while (r->at < r->s.len &&
           (r->s.ptr[r->at] == '-' || r->s.ptr[r->at] == '.' || r->s.ptr[r->at] == '='))
        r->at++;
    if (r->at < r->s.len && r->s.ptr[r->at] == '>') {
        e->arrow = true;
        r->at++;
    }
    blanks(r);
    // "-->|text|": a label after the link.
    if (r->at < r->s.len && r->s.ptr[r->at] == '|') {
        usize close = str_find_char(str_sub(r->s, r->at + 1, r->s.len), '|');
        if (close == STR_NPOS)
            return false; // mutate: ignore: without it the node after fails to read
        e->label = label_of(r->arena, str_sub(r->s, r->at + 1, r->at + 1 + close));
        r->at += close + 2;
    }
    return true;
}

// One statement: a node, or a chain of nodes and links.
static bool read_statement(Reader *r) {
    i32 from = read_node(r);
    if (from < 0) return false;
    for (;;) {
        blanks(r); // mutate: ignore: read_edge skips them too
        if (r->at >= r->s.len) return true;
        MermaidEdge e;
        if (!read_edge(r, &e)) return false;
        i32 to = read_node(r);
        if (to < 0 || r->g->edge_count >= MERMAID_MAX_EDGES) return false;
        e.from = (u32)from;
        e.to = (u32)to;
        r->g->edges[r->g->edge_count++] = e;
        from = to;
    }
}

static bool first_word_is(Str line, const char *word) {
    usize n = strlen(word);
    return line.len >= n && !memcmp(line.ptr, word, n) && (line.len == n || line.ptr[n] == ' ');
}

bool mermaid_parse(Arena *arena, Str source, MermaidGraph *out) {
    *out = (MermaidGraph){0};
    // Labels are shown as they are written, so the source must be text.
    if (source.len > MERMAID_MAX_SOURCE || !utf8_valid(source)) return false;
    out->nodes = arena_alloc_n(arena, MermaidNode, MERMAID_MAX_NODES);
    out->edges = arena_alloc_n(arena, MermaidEdge, MERMAID_MAX_EDGES);
    bool headed = false;
    usize at = 0;
    while (at < source.len) { // mutate: ignore: at the end the line is empty and skipped
        // A statement ends with the line, or with a semicolon.
        usize end = at;
        while (end < source.len && source.ptr[end] != '\n' && source.ptr[end] != ';') end++;
        Str line = str_sub(source, at, end);
        at = end + 1;
        usize comment = str_find(line, S("%%"));
        if (comment != STR_NPOS) line = str_sub(line, 0, comment);
        line = str_trim(line);
        if (!line.len) continue;
        if (!headed) {
            // "graph TD" or "flowchart LR": what it is, and which way it runs.
            bool graph = first_word_is(line, "graph"), flow = first_word_is(line, "flowchart");
            if (!graph && !flow) return false;
            Str way =
                str_trim(str_sub(line, graph ? 5 : 9,
                                 line.len)); // mutate: ignore: the blank after the word is trimmed
            out->across = str_eq(way, S("LR")) || str_eq(way, S("RL"));
            if (way.len && !out->across && !str_eq(way, S("TD")) && !str_eq(way, S("TB")) &&
                !str_eq(way, S("BT")))
                return false;
            headed = true;
            continue;
        }
        // What only groups or decorates.
        static const char *const k_skipped[] = {"subgraph", "end",       "classDef", "class",
                                                "style",    "linkStyle", "click",    "direction"};
        bool skip = false;
        for (usize k = 0; k < ARRAY_LEN(k_skipped) && !skip; k++)
            skip = first_word_is(line, k_skipped[k]);
        if (skip) continue;
        Reader r = {arena, out, line, 0};
        if (!read_statement(&r)) return false;
    }
    return headed && out->node_count > 0;
}

// --- layout ---------------------------------------------------------------------------------

static u32 label_cells(Str label) {
    u32 n = 0;
    for (usize i = 0; i < label.len; i++) n += utf8_is_boundary((u8)label.ptr[i]);
    return n;
}

// Marks the links that close a cycle (to a node still being visited), which the layers
// leave out. Without recursion.
enum { UNSEEN, VISITING, DONE };

static void find_back_edges(const MermaidGraph *g, bool *back) {
    u8 state[MERMAID_MAX_NODES] = {UNSEEN};
    u32 stack[MERMAID_MAX_NODES], next[MERMAID_MAX_NODES];
    for (u32 root = 0; root < g->node_count; root++) {
        if (state[root]) continue;
        u32 depth = 0;
        stack[0] = root;
        next[0] = 0;
        state[root] = VISITING;
        for (;;) {
            u32 node = stack[depth];
            bool went = false;
            // mutate: ignore below: one link past is unused, from no node.
            for (u32 *e = &next[depth]; *e < g->edge_count && !went; (*e)++) { // mutate: ignore
                if (g->edges[*e].from != node) continue;
                u32 to = g->edges[*e].to;
                if (state[to] == VISITING) {
                    back[*e] = true;
                } else if (state[to] == UNSEEN) {
                    state[to] = VISITING;
                    stack[depth + 1] = to;
                    next[depth + 1] = 0;
                    went = true;
                }
            }
            if (went) {
                depth++;
                continue;
            }
            state[node] = DONE;
            if (depth == 0) break;
            depth--;
        }
    }
}

void mermaid_layout(MermaidGraph *g, f32 cell_w, f32 line_h, f32 gap) {
    u32 n = g->node_count;
    // Within the limits || and && agree (mutate: ignore); exactly at them it lays out.
    if (!n || n > MERMAID_MAX_NODES || g->edge_count > MERMAID_MAX_EDGES) // mutate: ignore
        return;
    bool back[MERMAID_MAX_EDGES] = {false};
    find_back_edges(g, back);
    // Layers: one past the deepest of the nodes that lead here. Without the links that go
    // back there is no cycle, so n passes settle it.
    for (u32 i = 0; i < n; i++) g->nodes[i].rank = 0; // mutate: ignore: made with 0
    // A longest path has n - 1 links: a pass more, or less, or never stopping early, ends
    // the same. mutate: ignore on these two lines.
    for (u32 pass = 0; pass < n; pass++) { // mutate: ignore
        bool moved = false;                // mutate: ignore
        for (u32 e = 0; e < g->edge_count; e++) {
            const MermaidEdge *edge = &g->edges[e];
            if (back[e] || edge->from == edge->to) continue;
            // mutate: ignore below: <= sets the same value again, only for longer.
            if (g->nodes[edge->to].rank < g->nodes[edge->from].rank + 1) { // mutate: ignore
                g->nodes[edge->to].rank = g->nodes[edge->from].rank + 1;
                moved = true;
            }
        }
        if (!moved) break;
    }
    u32 ranks = 0; // mutate: ignore: a maximum of values from 1 up
    for (u32 i = n; i-- > 0;) ranks = MAX(ranks, g->nodes[i].rank + 1);
    // Sizes: the label and room around it; a diamond needs more to hold its corners.
    f32 pad_x = cell_w * 1.5f, pad_y = line_h * 0.45f;
    for (u32 i = 0; i < n; i++) {
        MermaidNode *node = &g->nodes[i];
        node->w = (f32)MAX(label_cells(node->label), 2) * cell_w + 2 * pad_x;
        node->h = line_h + 2 * pad_y;
        if (node->shape == MERMAID_DIAMOND) {
            node->w = node->w * 1.35f + 2 * cell_w;
            node->h *= 1.7f;
        } else if (node->shape == MERMAID_CIRCLE) {
            node->w = node->h = MAX(node->w, node->h);
        }
    }
    // The place in a layer: in the order written, then by where the nodes that lead here
    // are, so that fewer links cross.
    u32 count[MERMAID_MAX_NODES] = {0};
    for (u32 i = 0; i < n; i++) g->nodes[i].order = count[g->nodes[i].rank]++;
    for (u32 rank = 1; rank < ranks; rank++) { // mutate: ignore: layer 0 has no parents
        f32 key[MERMAID_MAX_NODES];
        u32 in_rank[MERMAID_MAX_NODES], m = 0;
        for (u32 i = 0; i < n; i++) { // mutate: ignore: one past is in no layer
            if (g->nodes[i].rank != rank) continue;
            f32 sum = 0;
            u32 parents = 0;
            for (u32 e = g->edge_count; e-- > 0;)
                if (g->edges[e].to == i && g->nodes[g->edges[e].from].rank < rank) {
                    sum += (f32)g->nodes[g->edges[e].from].order;
                    parents++;
                }
            key[i] = parents ? sum / (f32)parents : (f32)g->nodes[i].order;
            in_rank[m++] = i;
        }
        // Sorted by that, keeping the order written among equals.
        for (u32 a = 1; a < m; a++) { // mutate: ignore: one element is sorted
            u32 moving = in_rank[a], b = a;
            while (b > 0 && key[in_rank[b - 1]] > key[moving]) {
                in_rank[b] = in_rank[b - 1];
                b--;
            }
            in_rank[b] = moving;
        }
        for (u32 a = 0; a < m; a++) g->nodes[in_rank[a]].order = a;
    }
    // Along a layer nodes follow one another; layers are centred on the longest.
    f32 along[MERMAID_MAX_NODES] = {0};              // what is laid along each layer
    f32 thick[MERMAID_MAX_NODES] = {0}, longest = 0; // mutate: ignore: maxima of sizes
    for (u32 i = n; i-- > 0;) {
        const MermaidNode *node = &g->nodes[i];
        along[node->rank] += (g->across ? node->h : node->w) + gap;
        thick[node->rank] = MAX(thick[node->rank], g->across ? node->w : node->h);
    }
    for (u32 rank = 0; rank < ranks; rank++) longest = MAX(longest, along[rank] - gap);
    // Where each layer starts across the page (down it, for TD) and how thick it is.
    f32 layer_at[MERMAID_MAX_NODES] = {0}; // mutate: ignore: each is written
    f32 start = 0;
    for (u32 rank = 0; rank < ranks; rank++) {
        layer_at[rank] = start;
        f32 pen = (longest - (along[rank] - gap)) * 0.5f;
        for (u32 order = 0; order < count[rank]; order++) { // mutate: ignore: no node has it
            for (u32 i = n; i-- > 0;) {
                MermaidNode *node = &g->nodes[i];
                if (node->rank != rank || node->order != order) continue;
                f32 size = g->across ? node->h : node->w;
                f32 across_layer = start + (thick[rank] - (g->across ? node->w : node->h)) * 0.5f;
                node->x = g->across ? across_layer : pen;
                node->y = g->across ? pen : across_layer;
                pen += size + gap;
            }
        }
        start += thick[rank] + gap * 1.6f;
    }
    // Links are worked out on two axes: L, along which the layers follow one another (down
    // for TD, across for LR), and A, along a layer.
#define L0(nd) (g->across ? (nd)->x : (nd)->y)
#define LS(nd) (g->across ? (nd)->w : (nd)->h)
#define A0(nd) (g->across ? (nd)->y : (nd)->x)
#define AS(nd) (g->across ? (nd)->h : (nd)->w)
    f32 lane = 0; // how far beyond the nodes the next link that goes round is
    for (u32 e = 0; e < g->edge_count; e++) {
        MermaidEdge *edge = &g->edges[e];
        const MermaidNode *a = &g->nodes[edge->from], *b = &g->nodes[edge->to];
        f32 a_mid = A0(a) + AS(a) * 0.5f, b_mid = A0(b) + AS(b) * 0.5f;
        f32 pa[MERMAID_POINTS], pl[MERMAID_POINTS]; // the corners, on A and on L
        u32 k = 0;
#define CORNER(along, layers) (pa[k] = (along), pl[k] = (layers), k++)
        if (b->rank == a->rank + 1) {
            // To the very next layer: down, across the middle of the room between, down.
            f32 mid = (layer_at[a->rank] + thick[a->rank] + layer_at[b->rank]) * 0.5f;
            CORNER(a_mid, L0(a) + LS(a));
            CORNER(a_mid, mid);
            CORNER(b_mid, mid);
            CORNER(b_mid, L0(b));
        } else {
            // Out of a into the room after its layer (before it, for a link that goes back),
            // round beyond the nodes of the layers between, into b from the room before its
            // layer (after it, for a link that goes back or stays in its layer). The rooms
            // are 1.6 gaps wide and their middle is where the links to the next layer go
            // across: a link that skips ahead keeps 0.3 gap from the layers, one that goes
            // back 0.55, so that the two between the same nodes do not run on one line.
            bool behind = b->rank <= a->rank;
            u32 lo = MIN(a->rank, b->rank), hi = MAX(a->rank, b->rank);
            f32 off = behind ? gap * 0.55f : gap * 0.3f;
            f32 leave = behind && b->rank < a->rank ? layer_at[a->rank] - off
                                                    : layer_at[a->rank] + thick[a->rank] + off;
            f32 enter = behind ? layer_at[b->rank] + thick[b->rank] + off : layer_at[b->rank] - off;
            f32 beyond = 0; // mutate: ignore: a maximum of edges of nodes
            for (u32 i = n; i-- > 0;)
                if (g->nodes[i].rank >= lo && g->nodes[i].rank <= hi)
                    beyond = MAX(beyond, A0(&g->nodes[i]) + AS(&g->nodes[i]));
            bool up = behind && b->rank < a->rank;
            // A link that goes back or stays in its layer keeps off the links forward between
            // the same nodes: it leaves and enters a quarter of the way along, and one to its
            // own node leaves on one side and comes back on the other.
            f32 a_at = behind ? a_mid + AS(a) * 0.25f : a_mid;
            f32 b_at = behind ? b_mid + AS(b) * 0.25f : b_mid;
            if (edge->from == edge->to) a_at = a_mid - AS(a) * 0.25f;
            CORNER(a_at, up ? L0(a) : L0(a) + LS(a));
            CORNER(a_at, leave);
            if (a->rank == b->rank || (up && a->rank == b->rank + 1)) {
                // The two meet in one room: no need to go round.
                CORNER(b_at, leave);
                CORNER(b_at, leave);
                CORNER(b_at, leave);
            } else {
                lane += gap * 0.5f;
                CORNER(beyond + lane, leave);
                CORNER(beyond + lane, enter);
                CORNER(b_at, enter);
            }
            CORNER(b_at, behind ? L0(b) + LS(b) : L0(b));
        }
        while (k < MERMAID_POINTS) CORNER(pa[k - 1], pl[k - 1]);
#undef CORNER
        for (u32 c = 0; c < MERMAID_POINTS; c++) {
            edge->px[c] = g->across ? pl[c] : pa[c];
            edge->py[c] = g->across ? pa[c] : pl[c];
        }
        // The label: on the longest piece, in its middle.
        // mutate: ignore on the choice: piece 0 is a short stub, and ties do not occur.
        u32 best = 0;                                  // mutate: ignore
        f32 best_len = -1;                             // mutate: ignore
        for (u32 c = 0; c + 1 < MERMAID_POINTS; c++) { // mutate: ignore
            f32 len = fabsf(edge->px[c + 1] - edge->px[c]) + fabsf(edge->py[c + 1] - edge->py[c]);
            // The middle piece of a link to the next layer, where it crosses the room.
            if (b->rank == a->rank + 1 && c == 1) len += 1e6f;
            if (len > best_len) { // mutate: ignore
                best_len = len;
                best = c;
            }
        }
        edge->label_x = (edge->px[best] + edge->px[best + 1]) * 0.5f;
        edge->label_y = (edge->py[best] + edge->py[best + 1]) * 0.5f;
    }
#undef L0
#undef LS
#undef A0
#undef AS
    // The picture holds the nodes and every corner. None is left of 0 or above it: a link
    // leaves the first layer downwards, and comes back into it from below.
    f32 width = 0, height = 0; // mutate: ignore: maxima of sizes
    for (u32 i = n; i-- > 0;) {
        width = MAX(width, g->nodes[i].x + g->nodes[i].w);
        height = MAX(height, g->nodes[i].y + g->nodes[i].h);
    }
    // mutate: ignore below: a link starts on its node, which is inside already; one past is
    // unused, with corners at -5.
    for (u32 e = 0; e < g->edge_count; e++)        // mutate: ignore
        for (u32 c = 0; c < MERMAID_POINTS; c++) { // mutate: ignore
            width = MAX(width, g->edges[e].px[c]);
            height = MAX(height, g->edges[e].py[c]);
        }
    g->width = width;
    g->height = height;
}
