#include "text/mermaid.h"

#include "base/utf8.h"
#include "text/mermaid_draw.h"

#include <math.h>

#include <string.h>

#define MAX_CLASS_DEFS 64
#define MAX_NODE_CLASSES 4
#define MAX_LINK_STYLES 64

typedef struct ClassDef {
    Str name;
    MermaidStyle style;
} ClassDef;

typedef struct LinkStyle {
    Str which; // "default", or edge numbers with commas
    Str css;
} LinkStyle;

// What a flowchart says beside its nodes and links, resolved once the whole text is read: the
// classes and styles of nodes may be given before or after the nodes.
typedef struct Extras {
    Str classes[MERMAID_MAX_NODES][MAX_NODE_CLASSES];
    u8 class_count[MERMAID_MAX_NODES];
    Str style[MERMAID_MAX_NODES]; // the css of `style id ...`, all of them joined
    ClassDef defs[MAX_CLASS_DEFS];
    u32 def_count;
    LinkStyle links[MAX_LINK_STYLES];
    u32 link_count;
} Extras;

typedef struct Reader {
    Arena *arena;
    MermaidGraph *g;
    Extras *x;
    Str s; // one statement
    usize at;
    i32 cluster; // the subgraph being read, or -1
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

static char peek(const Reader *r, usize ahead) {
    return r->at + ahead < r->s.len ? r->s.ptr[r->at + ahead] : 0;
}

static i32 node_index(const MermaidGraph *g, Str id) {
    // mutate: ignore below: one node past is unused, with an empty id that matches no id.
    for (u32 i = 0; i < g->node_count; i++) // mutate: ignore
        if (str_eq(g->nodes[i].id, id)) return (i32)i;
    return -1;
}

static i32 cluster_index(const MermaidGraph *g, Str id) {
    for (u32 i = 0; i < g->cluster_count; i++)
        if (str_eq(g->clusters[i].id, id)) return (i32)i;
    return -1;
}

// The names of the shapes written as @{ shape: name }, and which of ours each is drawn as.
static const struct {
    const char *name;
    u8 shape;
} k_shape_names[] = {
    {"rect", MERMAID_BOX},
    {"rectangle", MERMAID_BOX},
    {"proc", MERMAID_BOX},
    {"process", MERMAID_BOX},
    {"rounded", MERMAID_ROUND},
    {"event", MERMAID_ROUND},
    {"stadium", MERMAID_STADIUM},
    {"pill", MERMAID_STADIUM},
    {"terminal", MERMAID_STADIUM},
    {"fr-rect", MERMAID_SUBROUTINE},
    {"subproc", MERMAID_SUBROUTINE},
    {"subprocess", MERMAID_SUBROUTINE},
    {"subroutine", MERMAID_SUBROUTINE},
    {"framed-rectangle", MERMAID_SUBROUTINE},
    {"cyl", MERMAID_CYLINDER},
    {"cylinder", MERMAID_CYLINDER},
    {"db", MERMAID_CYLINDER},
    {"database", MERMAID_CYLINDER},
    {"circle", MERMAID_CIRCLE},
    {"circ", MERMAID_CIRCLE},
    {"dbl-circ", MERMAID_DOUBLE_CIRCLE},
    {"double-circle", MERMAID_DOUBLE_CIRCLE},
    {"diam", MERMAID_DIAMOND},
    {"diamond", MERMAID_DIAMOND},
    {"decision", MERMAID_DIAMOND},
    {"question", MERMAID_DIAMOND},
    {"hex", MERMAID_HEXAGON},
    {"hexagon", MERMAID_HEXAGON},
    {"prepare", MERMAID_HEXAGON},
    {"lean-r", MERMAID_LEAN_RIGHT},
    {"lean-right", MERMAID_LEAN_RIGHT},
    {"in-out", MERMAID_LEAN_RIGHT},
    {"lean-l", MERMAID_LEAN_LEFT},
    {"lean-left", MERMAID_LEAN_LEFT},
    {"out-in", MERMAID_LEAN_LEFT},
    {"trap-b", MERMAID_TRAPEZOID},
    {"trapezoid", MERMAID_TRAPEZOID},
    {"priority", MERMAID_TRAPEZOID},
    {"trapezoid-bottom", MERMAID_TRAPEZOID},
    {"trap-t", MERMAID_TRAPEZOID_ALT},
    {"manual", MERMAID_TRAPEZOID_ALT},
    {"inv-trapezoid", MERMAID_TRAPEZOID_ALT},
    {"trapezoid-top", MERMAID_TRAPEZOID_ALT},
    {"odd", MERMAID_ASYMMETRIC},
    {"asymmetric", MERMAID_ASYMMETRIC},
    {"sm-circ", MERMAID_CIRCLE},
    {"small-circle", MERMAID_CIRCLE},
    {"start", MERMAID_CIRCLE},
    {"fr-circ", MERMAID_DOUBLE_CIRCLE},
    {"framed-circle", MERMAID_DOUBLE_CIRCLE},
    {"stop", MERMAID_DOUBLE_CIRCLE},
    {"f-circ", MERMAID_CIRCLE},
    {"junction", MERMAID_CIRCLE},
    {"filled-circle", MERMAID_CIRCLE},
    {"h-cyl", MERMAID_CYLINDER},
    {"das", MERMAID_CYLINDER},
    {"horizontal-cylinder", MERMAID_CYLINDER},
    {"lin-cyl", MERMAID_CYLINDER},
    {"disk", MERMAID_CYLINDER},
    {"lined-cylinder", MERMAID_CYLINDER},
};

// The other shapes Mermaid names (documents, notches, flags...) are drawn as boxes.
// clang-format off
static const char *const k_box_names[] = {
    "doc", "document", "docs", "documents", "st-doc", "stacked-document", "lin-doc",
    "lined-document", "tag-doc", "tagged-document", "notch-rect", "card", "notched-rectangle",
    "notch-pent", "loop-limit", "notched-pentagon", "flag", "paper-tape", "bolt", "com-link",
    "lightning-bolt", "brace", "brace-l", "comment", "brace-r", "braces", "lin-rect",
    "lined-rectangle", "lin-proc", "lined-process", "shaded-process", "div-rect", "div-proc",
    "divided-rectangle", "divided-process", "st-rect", "procs", "processes", "stacked-rectangle",
    "tag-rect", "tag-proc", "tagged-rectangle", "tagged-process", "win-pane", "internal-storage",
    "window-pane", "curv-trap", "display", "curved-trapezoid", "bow-rect", "stored-data",
    "bow-tie-rectangle", "cross-circ", "summary", "crossed-circle", "delay",
    "half-rounded-rectangle", "hourglass", "collate", "fork", "join", "tri", "extract", "triangle",
    "flip-tri", "manual-file", "flipped-triangle", "sl-rect", "manual-input", "sloped-rectangle",
    "text", "odd",
};
// clang-format on

// v11's A@{ shape: name, label: "text" }: the shape and the label, from just after the @.
static bool read_attributes(Reader *r, MermaidNode *node) {
    if (!starts(r, "@{")) return true;
    usize close = str_find_char(str_sub(r->s, r->at, r->s.len), '}');
    if (close == STR_NPOS) return false;
    Str body = str_sub(r->s, r->at + 2, r->at + close);
    r->at += close + 1;
    usize at = 0;
    while (at < body.len) {
        // Pairs are split by commas outside quotes.
        usize end = at;
        bool quoted = false;
        while (end < body.len && (quoted || body.ptr[end] != ',')) {
            if (body.ptr[end] == '"') quoted = !quoted;
            end++;
        }
        Str key, value;
        if (mermaid_split(str_sub(body, at, end), S(":"), &key, &value)) {
            if (str_eq(key, S("label"))) {
                Str label = mermaid_label(r->arena, value);
                if (label.len) node->label = label;
            } else if (str_eq(key, S("shape"))) {
                bool found = false;
                for (usize k = 0; k < ARRAY_LEN(k_shape_names) && !found; k++)
                    if (str_eq(value, str_from_cstr(k_shape_names[k].name))) {
                        node->shape = k_shape_names[k].shape;
                        found = true;
                    }
                for (usize k = 0; k < ARRAY_LEN(k_box_names) && !found; k++)
                    if (str_eq(value, str_from_cstr(k_box_names[k]))) {
                        node->shape = MERMAID_BOX;
                        found = true;
                    }
                if (!found) return false;
            }
        }
        at = end + 1;
    }
    return true;
}

// A shape where the reader is: the brackets that open it say which, and close it. The
// brackets [/ and [\ open two shapes each, told apart by how they close.
static const struct {
    const char *open, *close;
    u8 shape;
} k_shapes[] = {
    {"(((", ")))", MERMAID_DOUBLE_CIRCLE},
    {"((", "))", MERMAID_CIRCLE},
    {"([", "])", MERMAID_STADIUM},
    {"[[", "]]", MERMAID_SUBROUTINE},
    {"[(", ")]", MERMAID_CYLINDER},
    {"{{", "}}", MERMAID_HEXAGON},
    {"[/", "/]", MERMAID_LEAN_RIGHT},
    {"[/", "\\]", MERMAID_TRAPEZOID},
    {"[\\", "\\]", MERMAID_LEAN_LEFT},
    {"[\\", "/]", MERMAID_TRAPEZOID_ALT},
    {"[", "]", MERMAID_BOX},
    {"(", ")", MERMAID_ROUND},
    {"{", "}", MERMAID_DIAMOND},
    {">", "]", MERMAID_ASYMMETRIC},
};

// Where the closing brackets are from `from`, past a quoted label that may hold them;
// STR_NPOS when they are not there.
static usize find_close(Str s, usize from, const char *close) {
    usize search = from;
    if (search < s.len && s.ptr[search] == '"') { // mutate: ignore: ASan sees <=
        usize quote = str_find_char(str_sub(s, search + 1, s.len), '"');
        if (quote == STR_NPOS) return STR_NPOS;
        search += quote + 2; // mutate: ignore: from the quote, the bracket is found as well
    }
    usize at = str_find(str_sub(s, search, s.len), str_from_cstr(close));
    return at == STR_NPOS ? STR_NPOS : search + at;
}

static bool read_shape(Reader *r, MermaidNode *node) {
    for (usize k = 0; k < ARRAY_LEN(k_shapes); k++) {
        if (!starts(r, k_shapes[k].open)) continue;
        // Of the shapes this opens, the one whose closing comes first.
        usize from = r->at + strlen(k_shapes[k].open), best = STR_NPOS, which = k;
        for (usize j = k; j < ARRAY_LEN(k_shapes) && !strcmp(k_shapes[j].open, k_shapes[k].open);
             j++) {
            usize close = find_close(r->s, from, k_shapes[j].close);
            if (close != STR_NPOS && (best == STR_NPOS || close < best)) {
                best = close;
                which = j;
            }
        }
        if (best == STR_NPOS) return false; // mutate: ignore: [ is no link either
        Str label = mermaid_label(r->arena, str_sub(r->s, from, best));
        if (label.len) node->label = label;
        node->shape = k_shapes[which].shape;
        r->at = best + strlen(k_shapes[which].close);
        return true;
    }
    return true;
}

// :::name after a node: a class of its.
static bool read_class_mark(Reader *r, u32 node) {
    while (starts(r, ":::")) {
        r->at += 3;
        usize start = r->at;
        while (r->at < r->s.len && (is_id(r->s.ptr[r->at]) || r->s.ptr[r->at] == '-')) r->at++;
        if (r->at == start) return false;
        if (r->x->class_count[node] < MAX_NODE_CLASSES)
            r->x->classes[node][r->x->class_count[node]++] = str_sub(r->s, start, r->at);
    }
    return true;
}

// A node where the reader is: its id, and its shape and label when they are given here.
// Returns its index; a subgraph named alone is -2 minus its index; -1 is a failure.
static i32 read_node(Reader *r) {
    blanks(r);
    usize start = r->at;
    while (r->at < r->s.len && is_id(r->s.ptr[r->at])) r->at++;
    Str id = str_sub(r->s, start, r->at);
    if (!id.len) return -1;
    MermaidGraph *g = r->g;
    i32 found = node_index(g, id);
    if (found < 0) {
        bool shaped = r->at < r->s.len && strchr("[({>@:", r->s.ptr[r->at]);
        i32 cluster = cluster_index(g, id);
        if (cluster >= 0 && !shaped) return -2 - cluster;
        if (g->node_count >= MERMAID_MAX_NODES) return -1;
        found = (i32)g->node_count++;
        // Without a shape the id is shown, cut as a label is.
        g->nodes[found] = (MermaidNode){.id = str_dup(r->arena, id),
                                        .label = mermaid_label(r->arena, id),
                                        .shape = MERMAID_BOX,
                                        .cluster = -1};
    }
    MermaidNode *node = &g->nodes[found];
    if (node->cluster < 0) node->cluster = r->cluster;
    if (!read_shape(r, node) || !read_attributes(r, node) || !read_class_mark(r, (u32)found))
        return -1;
    return found;
}

// A link where the reader is: its kind of line, its ends, how long it is, its label.
static bool read_edge(Reader *r, MermaidEdge *e) {
    blanks(r); // mutate: ignore: read_statement skipped them
    *e = (MermaidEdge){.line = MERMAID_SOLID, .span = 1};
    // An end at the start: <--, o--, x--, before the line itself.
    char first = peek(r, 0), second = peek(r, 1);
    if ((first == '<' || first == 'o' || first == 'x') &&
        (second == '-' || second == '=' || second == '.')) {
        e->tail = first == '<'   ? MERMAID_END_ARROW
                  : first == 'o' ? MERMAID_END_CIRCLE
                                 : MERMAID_END_CROSS;
        r->at++;
    }
    if (starts(r, "~~~")) {
        e->line = MERMAID_INVISIBLE;
        while (peek(r, 0) == '~') r->at++;
        e->tail = MERMAID_END_NONE;
        return true;
    }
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
    // "-- text -->": a label written inside the link, up to where the line goes on. The line
    // that goes on is not longer for that.
    u32 resumed = 0;
    if (r->at < r->s.len && r->s.ptr[r->at] == ' ') {
        const char *resume = fill == '.' ? ".-" : fill == '=' ? "==" : "--";
        usize end = str_find(str_sub(r->s, r->at, r->s.len), str_from_cstr(resume));
        if (end != STR_NPOS) {
            Str label = str_trim(str_sub(r->s, r->at, r->at + end));
            if (label.len) {
                e->label = mermaid_label(r->arena, label);
                r->at += end;
                resumed = fill == '.' ? 1 : 2;
            }
        }
    }
    // Its length: each - (or = or .) more than the shortest link has goes over a layer more.
    u32 count = 0;
    while (r->at < r->s.len &&
           (r->s.ptr[r->at] == '-' || r->s.ptr[r->at] == '.' || r->s.ptr[r->at] == '=')) {
        count += r->s.ptr[r->at] == fill;
        r->at++;
    }
    count = count > resumed ? count - resumed : 0;
    char end = peek(r, 0), after = peek(r, 1);
    if (end == '>') {
        e->head = MERMAID_END_ARROW;
        r->at++;
    } else if ((end == 'o' || end == 'x') && !is_id(after)) {
        e->head = end == 'o' ? MERMAID_END_CIRCLE : MERMAID_END_CROSS;
        r->at++;
    } else if (fill != '.') {
        count = count ? count - 1 : 0; // "---" is the shortest link without a head
    }
    e->span = (u8)MIN(1 + count, 8);
    blanks(r);
    // "-->|text|": a label after the link.
    if (r->at < r->s.len && r->s.ptr[r->at] == '|') {
        usize close = str_find_char(str_sub(r->s, r->at + 1, r->s.len), '|');
        if (close == STR_NPOS)
            return false; // mutate: ignore: without it the node after fails to read
        e->label = mermaid_label(r->arena, str_sub(r->s, r->at + 1, r->at + 1 + close));
        r->at += close + 2;
    }
    return true;
}

#define MAX_GROUP 16

// Nodes joined with &: A & B. Their count, or 0 on a failure.
static u32 read_group(Reader *r, i32 *out) {
    u32 n = 0;
    for (;;) {
        i32 node = read_node(r);
        if (node == -1 || n >= MAX_GROUP) return 0;
        out[n++] = node;
        blanks(r);
        if (peek(r, 0) != '&') return n;
        r->at++;
    }
}

// One statement: a node, or a chain of groups of nodes and links.
static bool read_statement(Reader *r) {
    i32 from[MAX_GROUP], to[MAX_GROUP];
    u32 from_n = read_group(r, from);
    if (!from_n) return false;
    for (;;) {
        blanks(r); // mutate: ignore: read_edge skips them too
        if (r->at >= r->s.len) return true;
        MermaidEdge e;
        if (!read_edge(r, &e)) return false;
        u32 to_n = read_group(r, to);
        if (!to_n) return false;
        for (u32 a = 0; a < from_n; a++)
            for (u32 b = 0; b < to_n; b++) {
                if (r->g->edge_count >= MERMAID_MAX_EDGES) return false;
                // A subgraph's end is kept as it was read, and settled at the end.
                e.from = (u32)from[a];
                e.to = (u32)to[b];
                r->g->edges[r->g->edge_count++] = e;
            }
        memcpy(from, to, sizeof to);
        from_n = to_n;
    }
}

static bool first_word_is(Str line, const char *word) {
    usize n = strlen(word);
    return line.len >= n && !memcmp(line.ptr, word, n) && (line.len == n || line.ptr[n] == ' ');
}

// The names in a list written with commas: "a,b, c".
static u32 split_names(Str list, Str *out, u32 cap) {
    u32 n = 0;
    usize at = 0;
    while (at <= list.len && n < cap) {
        usize comma = str_find_char(str_sub(list, at, list.len), ',');
        usize end = comma == STR_NPOS ? list.len : at + comma;
        Str name = str_trim(str_sub(list, at, end));
        if (name.len) out[n++] = name;
        at = end + 1;
    }
    return n;
}

// The first word of a line and what follows it.
static void word_and_rest(Str line, Str *word, Str *rest) {
    usize end = 0;
    while (end < line.len && line.ptr[end] != ' ' && line.ptr[end] != '\t') end++;
    *word = str_sub(line, 0, end);
    *rest = str_trim(str_sub(line, end, line.len));
}

// subgraph id, subgraph id [Title], subgraph id["Title"], subgraph "Title", subgraph Words.
static bool read_subgraph(Reader *r, Str rest) {
    MermaidGraph *g = r->g;
    if (!rest.len || g->cluster_count >= MERMAID_MAX_CLUSTERS) return false;
    Str id = rest, title = rest;
    usize start = 0;
    while (start < rest.len && is_id(rest.ptr[start])) start++;
    if (rest.ptr[0] == '"') {
        title = mermaid_label(r->arena, rest);
        id = title;
    } else if (start > 0) {
        Str after = str_trim(str_sub(rest, start, rest.len));
        if (after.len && after.ptr[0] == '[') {
            if (after.ptr[after.len - 1] != ']') return false;
            id = str_sub(rest, 0, start);
            title = mermaid_label(r->arena, str_sub(after, 1, after.len - 1));
        } else {
            title = mermaid_label(r->arena, rest);
        }
    } else {
        title = mermaid_label(r->arena, rest);
    }
    g->clusters[g->cluster_count] = (MermaidCluster){str_dup(r->arena, id), title, r->cluster};
    r->cluster = (i32)g->cluster_count++;
    return true;
}

static void style_over(MermaidStyle *dst, const MermaidStyle *src) {
    if (src->has_fill) dst->has_fill = true, dst->fill = src->fill;
    if (src->has_stroke) dst->has_stroke = true, dst->stroke = src->stroke;
    if (src->has_color) dst->has_color = true, dst->color = src->color;
    if (src->has_width) dst->has_width = true, dst->stroke_w = src->stroke_w;
    dst->dashed |= src->dashed;
    dst->bold |= src->bold;
    dst->italic |= src->italic;
}

static const MermaidStyle *class_def(const Extras *x, Str name) {
    for (u32 i = x->def_count; i-- > 0;)
        if (str_eq(x->defs[i].name, name)) return &x->defs[i].style;
    return NULL;
}

// Styles, classes, link styles and links to subgraphs, once everything is read.
static bool settle(Arena *arena, MermaidGraph *g, Extras *x) {
    const MermaidStyle *fallback = class_def(x, S("default"));
    for (u32 i = 0; i < g->node_count; i++) {
        MermaidStyle st = {0};
        if (fallback) style_over(&st, fallback);
        for (u32 k = 0; k < x->class_count[i]; k++) {
            const MermaidStyle *def = class_def(x, x->classes[i][k]);
            if (def) style_over(&st, def);
        }
        if (x->style[i].len) mermaid_style_read(x->style[i], &st);
        g->nodes[i].style = st;
    }
    for (u32 l = 0; l < x->link_count; l++) {
        MermaidStyle st = {0};
        mermaid_style_read(x->links[l].css, &st);
        Str which[MERMAID_MAX_EDGES];
        u32 n = split_names(x->links[l].which, which, MERMAID_MAX_EDGES);
        for (u32 k = 0; k < n; k++) {
            bool all = str_eq(which[k], S("default"));
            f64 index = -1;
            if (!all && (!mermaid_number(which[k], &index) || index < 0 || index != floor(index)))
                return false;
            for (u32 e = 0; e < g->edge_count; e++)
                if (all || (f64)e == index) style_over(&g->edges[e].style, &st);
        }
    }
    // A link to a subgraph goes to the first node in it, or in one of its own subgraphs.
    for (u32 e = 0; e < g->edge_count; e++) {
        u32 *ends[2] = {&g->edges[e].from, &g->edges[e].to};
        for (u32 k = 0; k < 2; k++) {
            i32 v = (i32)*ends[k];
            if (v >= 0) continue;
            i32 cluster = -2 - v;
            i32 found = -1;
            for (u32 i = 0; i < g->node_count && found < 0; i++)
                for (i32 c = g->nodes[i].cluster; c >= 0 && found < 0; c = g->clusters[c].parent)
                    if (c == cluster) found = (i32)i;
            if (found < 0) return false;
            *ends[k] = (u32)found;
        }
    }
    UNUSED(arena);
    return true;
}

// The statements of a line: split at semicolons that are not inside quotes.
static usize statement_end(Str source, usize at) {
    bool quoted = false;
    while (at < source.len && source.ptr[at] != '\n' && (quoted || source.ptr[at] != ';')) {
        if (source.ptr[at] == '"') quoted = !quoted;
        at++;
    }
    return at;
}

bool mermaid_parse(Arena *arena, Str source, MermaidGraph *out) {
    *out = (MermaidGraph){0};
    // Labels are shown as they are written, so the source must be text.
    if (source.len > MERMAID_MAX_SOURCE || !utf8_valid(source)) return false;
    out->nodes = arena_alloc_n(arena, MermaidNode, MERMAID_MAX_NODES);
    out->edges = arena_alloc_n(arena, MermaidEdge, MERMAID_MAX_EDGES);
    out->clusters = arena_alloc_n(arena, MermaidCluster, MERMAID_MAX_CLUSTERS);
    Extras *x = arena_alloc(arena, Extras);
    Reader r = {arena, out, x, {0}, 0, -1};
    bool headed = false, in_descr = false;
    usize at = 0;
    while (at < source.len) { // mutate: ignore: at the end the line is empty and skipped
        usize end = statement_end(source, at);
        Str line = str_sub(source, at, end);
        at = end + 1;
        usize comment = str_find(line, S("%%"));
        if (comment != STR_NPOS) line = str_sub(line, 0, comment);
        line = str_trim(line);
        if (!line.len) continue;
        // accDescr { ... } over several lines describes the chart for screen readers.
        if (in_descr) {
            in_descr = str_find_char(line, '}') == STR_NPOS;
            continue;
        }
        if (headed && mermaid_word(line, "accDescr", "{") && str_find_char(line, '{') != STR_NPOS) {
            in_descr = str_find_char(line, '}') == STR_NPOS;
            continue;
        }
        if (!headed) {
            // "graph TD" or "flowchart LR": what it is, and which way it runs.
            bool graph = first_word_is(line, "graph"), flow = first_word_is(line, "flowchart");
            bool elk = first_word_is(line, "flowchart-elk");
            if (!graph && !flow && !elk) return false;
            Str way = str_trim(str_sub(line,
                                       graph  ? 5
                                       : flow ? 9
                                              : 13,
                                       line.len)); // mutate: ignore: the blank is trimmed
            out->across = str_eq(way, S("LR")) || str_eq(way, S("RL"));
            out->reversed = str_eq(way, S("BT")) || str_eq(way, S("RL"));
            if (way.len && !out->across && !str_eq(way, S("TD")) && !str_eq(way, S("TB")) &&
                !str_eq(way, S("BT")))
                return false;
            headed = true;
            continue;
        }
        Str word, rest;
        word_and_rest(line, &word, &rest);
        if (first_word_is(line, "subgraph")) {
            if (!read_subgraph(&r, rest)) return false;
            continue;
        }
        if (str_eq(line, S("end"))) {
            if (r.cluster < 0) return false;
            r.cluster = out->clusters[r.cluster].parent;
            continue;
        }
        if (first_word_is(line, "classDef")) {
            Str names, css;
            word_and_rest(rest, &names, &css);
            Str list[16];
            u32 n = split_names(names, list, 16);
            for (u32 k = 0; k < n && x->def_count < MAX_CLASS_DEFS; k++) {
                ClassDef *def = &x->defs[x->def_count++];
                *def = (ClassDef){list[k], {0}};
                mermaid_style_read(css, &def->style);
            }
            continue;
        }
        if (first_word_is(line, "class")) {
            Str ids, name;
            word_and_rest(rest, &ids, &name);
            Str list[MERMAID_MAX_NODES];
            u32 n = split_names(ids, list, MERMAID_MAX_NODES);
            for (u32 k = 0; k < n; k++) {
                i32 node = node_index(out, list[k]);
                if (node >= 0 && x->class_count[node] < MAX_NODE_CLASSES)
                    x->classes[node][x->class_count[node]++] = name;
            }
            continue;
        }
        if (first_word_is(line, "style")) {
            Str id, css;
            word_and_rest(rest, &id, &css);
            i32 node = node_index(out, id);
            if (node >= 0)
                x->style[node] = x->style[node].len ? str_fmt(arena, "%.*s,%.*s",
                                                              STR_ARG(x->style[node]), STR_ARG(css))
                                                    : css;
            continue;
        }
        if (first_word_is(line, "linkStyle")) {
            Str which, css;
            word_and_rest(rest, &which, &css);
            if (x->link_count < MAX_LINK_STYLES)
                x->links[x->link_count++] = (LinkStyle){which, css};
            continue;
        }
        // What only decorates, or changes nothing here.
        static const char *const k_skipped[] = {"click", "direction",
                                                "accTitle:", "accDescr:", "accDescr"};
        bool skip = false;
        for (usize k = 0; k < ARRAY_LEN(k_skipped) && !skip; k++)
            skip = first_word_is(line, k_skipped[k]) ||
                   (str_starts_with(line, str_from_cstr(k_skipped[k])) &&
                    k_skipped[k][strlen(k_skipped[k]) - 1] == ':');
        if (skip) continue;
        r.s = line;
        r.at = 0;
        if (!read_statement(&r)) return false;
    }
    if (!headed || r.cluster >= 0 || !out->node_count) return false;
    return settle(arena, out, x);
}

// --- layout ---------------------------------------------------------------------------------

#define MAX_LINES 16

// The size a label takes: its widest line, in pixels, and its count of lines.
static f32 label_width(Str label, f32 cell_w, u32 *lines) {
    Str each[MAX_LINES];
    *lines = mermaid_label_lines(label, each, MAX_LINES);
    f32 w = 0;
    for (u32 i = 0; i < *lines; i++)
        w = MAX(w, mermaid_text_width((MermaidMetrics){cell_w, 1, 0}, each[i]));
    return w;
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
    // Sizes: the label and room around it; shapes with corners or slanted sides need more.
    f32 pad_x = cell_w * 1.5f, pad_y = line_h * 0.45f;
    for (u32 i = 0; i < n; i++) {
        MermaidNode *node = &g->nodes[i];
        u32 lines;
        f32 text_w = label_width(node->label, cell_w, &lines);
        node->w = MAX(text_w, 2 * cell_w) + 2 * pad_x;
        node->h = (f32)MAX(lines, 1) * line_h + 2 * pad_y;
        switch (node->shape) {
        case MERMAID_DIAMOND:
            node->w = node->w * 1.35f + 2 * cell_w;
            node->h *= 1.7f;
            break;
        case MERMAID_CIRCLE:
            node->w = node->h = MAX(node->w, node->h);
            break;
        case MERMAID_DOUBLE_CIRCLE:
            node->w = node->h = MAX(node->w, node->h) + cell_w;
            break;
        case MERMAID_STADIUM:
            node->w += node->h * 0.5f;
            break;
        case MERMAID_SUBROUTINE:
            node->w += 2 * cell_w;
            break;
        case MERMAID_CYLINDER:
            node->h += line_h * 0.6f;
            break;
        case MERMAID_ASYMMETRIC:
            node->w += node->h * 0.4f;
            break;
        case MERMAID_HEXAGON:
        case MERMAID_LEAN_RIGHT:
        case MERMAID_LEAN_LEFT:
        case MERMAID_TRAPEZOID:
        case MERMAID_TRAPEZOID_ALT:
            node->w += node->h * 0.8f;
            break;
        default:
            break;
        }
    }
    // mutate: ignore below: one link past is a slot no one reads.
    for (u32 e = 0; e < g->edge_count; e++) { // mutate: ignore
        MermaidEdge *edge = &g->edges[e];
        u32 lines;
        f32 text_w = label_width(edge->label, cell_w, &lines);
        edge->label_w = edge->label.len ? text_w + cell_w : 0;
        edge->label_h = edge->label.len ? (f32)lines * line_h : 0;
    }
    mermaid_place(g, gap);
}

// The subgraph a node is in at the top, or -1.
static i32 top_cluster(const MermaidGraph *g, const MermaidNode *node) {
    i32 c = node->cluster, top = -1;
    for (u32 depth = 0; c >= 0 && (u32)c < g->cluster_count && depth < MERMAID_MAX_CLUSTERS;
         depth++) {
        top = c;
        c = g->clusters[c].parent;
    }
    return top;
}

// In each layer the nodes of a subgraph come one after another, where the first of them was,
// so that its frame holds no other node of the layer.
static void keep_clusters_together(MermaidGraph *g, u32 ranks) {
    if (!g->cluster_count) return;
    for (u32 rank = 0; rank < ranks; rank++) {
        u32 in_rank[MERMAID_MAX_NODES], m = 0;
        f32 key[MERMAID_MAX_NODES];
        for (u32 i = 0; i < g->node_count; i++)
            if (g->nodes[i].rank == rank) in_rank[m++] = i;
        for (u32 a = 0; a < m; a++) {
            const MermaidNode *node = &g->nodes[in_rank[a]];
            i32 top = top_cluster(g, node);
            f32 first = (f32)node->order;
            for (u32 b = 0; b < m && top >= 0; b++)
                if (top_cluster(g, &g->nodes[in_rank[b]]) == top)
                    first = MIN(first, (f32)g->nodes[in_rank[b]].order);
            // The node's own place breaks ties within the group, which is never a whole place.
            key[in_rank[a]] = first + (f32)node->order / (f32)(m + 1);
        }
        for (u32 a = 1; a < m; a++) {
            u32 moving = in_rank[a], b = a;
            while (b > 0 && key[in_rank[b - 1]] > key[moving]) {
                in_rank[b] = in_rank[b - 1];
                b--;
            }
            in_rank[b] = moving;
        }
        for (u32 a = 0; a < m; a++) g->nodes[in_rank[a]].order = a;
    }
}

// BT and RL: the picture turned over, along the way its layers go.
static void turn_over(MermaidGraph *g) {
    for (u32 i = 0; i < g->node_count; i++) {
        MermaidNode *node = &g->nodes[i];
        if (g->across)
            node->x = g->width - node->x - node->w;
        else
            node->y = g->height - node->y - node->h;
    }
    for (u32 e = 0; e < g->edge_count; e++) {
        MermaidEdge *edge = &g->edges[e];
        for (u32 c = 0; c < MERMAID_POINTS; c++) {
            if (g->across)
                edge->px[c] = g->width - edge->px[c];
            else
                edge->py[c] = g->height - edge->py[c];
        }
        if (g->across)
            edge->label_x = g->width - edge->label_x;
        else
            edge->label_y = g->height - edge->label_y;
    }
}

void mermaid_place(MermaidGraph *g, f32 gap) {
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
            // A long link asks for more layers, as many as there is room for.
            u32 want = MIN(g->nodes[edge->from].rank + MAX(edge->span, 1u), MERMAID_MAX_NODES - 1u);
            if (g->nodes[edge->to].rank < want) { // mutate: ignore
                g->nodes[edge->to].rank = want;
                moved = true;
            }
        }
        if (!moved) break;
    }
    u32 ranks = 0; // mutate: ignore: a maximum of values from 1 up
    for (u32 i = n; i-- > 0;) ranks = MAX(ranks, g->nodes[i].rank + 1);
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
    keep_clusters_together(g, ranks);
    // Along a layer nodes follow one another; layers are centred on the longest.
    f32 along[MERMAID_MAX_NODES] = {0};              // what is laid along each layer
    f32 thick[MERMAID_MAX_NODES] = {0}, longest = 0; // mutate: ignore: maxima of sizes
    for (u32 i = n; i-- > 0;) {
        const MermaidNode *node = &g->nodes[i];
        along[node->rank] += (g->across ? node->h : node->w) + gap;
        thick[node->rank] = MAX(thick[node->rank], g->across ? node->w : node->h);
    }
    for (u32 rank = 0; rank < ranks; rank++) longest = MAX(longest, along[rank] - gap);
    // The room after each layer is 1.6 gaps, or more where the label of a link to the next
    // layer, drawn in its middle, needs it: 0.6 gap stays free on each side of the label for
    // the links that cross the room beside it.
    f32 room[MERMAID_MAX_NODES];
    for (u32 rank = 0; rank < ranks; rank++) room[rank] = gap * 1.6f;
    for (u32 e = 0; e < g->edge_count; e++) {
        const MermaidEdge *edge = &g->edges[e];
        u32 rank = g->nodes[edge->from].rank;
        if (g->nodes[edge->to].rank != rank + 1) continue;
        f32 label = g->across ? edge->label_w : edge->label_h;
        room[rank] = MAX(room[rank], label + gap * 1.2f); // without a label, 1.6 gaps stay
    }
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
        start += thick[rank] + room[rank];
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
        f32 label_a, label_l; // the middle of its label, on A and on L
#define CORNER(along, layers) (pa[k] = (along), pl[k] = (layers), k++)
        if (b->rank == a->rank + 1) {
            // To the very next layer: down, across the middle of the room between, down.
            f32 mid = (layer_at[a->rank] + thick[a->rank] + layer_at[b->rank]) * 0.5f;
            CORNER(a_mid, L0(a) + LS(a));
            CORNER(a_mid, mid);
            CORNER(b_mid, mid);
            CORNER(b_mid, L0(b));
            // The label is on the piece that crosses the room, which made room for it.
            label_a = (a_mid + b_mid) * 0.5f;
            label_l = mid;
        } else {
            // Out of a into the room after its layer (before it, for a link that goes back),
            // round beyond the nodes of the layers between, into b from the room before its
            // layer (after it, for a link that goes back or stays in its layer). The rooms
            // are 1.6 gaps wide and their middle is where the links to the next layer go
            // across: a link that skips ahead keeps 0.3 gap from the layers, one that goes
            // back 0.55, so that the two between the same nodes do not run on one line. A link
            // back to the layer just before goes straight up the room, unless it has a label:
            // then it goes round, so that its label is not on the links that come down.
            bool behind = b->rank <= a->rank, up = b->rank < a->rank;
            u32 lo = MIN(a->rank, b->rank), hi = MAX(a->rank, b->rank);
            f32 off = behind ? gap * 0.55f : gap * 0.3f;
            f32 leave = up ? layer_at[a->rank] - off : layer_at[a->rank] + thick[a->rank] + off;
            f32 enter = behind ? layer_at[b->rank] + thick[b->rank] + off : layer_at[b->rank] - off;
            f32 beyond = 0; // mutate: ignore: a maximum of edges of nodes
            for (u32 i = n; i-- > 0;)
                if (g->nodes[i].rank >= lo && g->nodes[i].rank <= hi)
                    beyond = MAX(beyond, A0(&g->nodes[i]) + AS(&g->nodes[i]));
            // A link that goes back or stays in its layer keeps off the links forward between
            // the same nodes: it leaves and enters a quarter of the way along, and one to its
            // own node leaves on one side and comes back on the other.
            f32 a_at = behind ? a_mid + AS(a) * 0.25f : a_mid;
            f32 b_at = behind ? b_mid + AS(b) * 0.25f : b_mid;
            if (edge->from == edge->to) a_at = a_mid - AS(a) * 0.25f;
            CORNER(a_at, up ? L0(a) : L0(a) + LS(a));
            CORNER(a_at, leave);
            // mutate: ignore below: a label is 0 wide, or a column at least.
            bool short_cut = up && a->rank == b->rank + 1 && edge->label_w <= 0; // mutate: ignore
            if (a->rank == b->rank || short_cut) {
                // The two meet in one room: no need to go round.
                CORNER(b_at, leave);
                CORNER(b_at, leave);
                CORNER(b_at, leave);
                label_a = (a_at + b_at) * 0.5f;
                label_l = leave;
            } else {
                // The label goes beside the piece beyond the nodes, on its outer side, and
                // the next link that goes round passes beyond the label.
                lane += gap * 0.5f;
                CORNER(beyond + lane, leave);
                CORNER(beyond + lane, enter);
                CORNER(b_at, enter);
                f32 label = g->across ? edge->label_h : edge->label_w;
                f32 beside = gap * 0.25f + label * 0.5f, past = label + gap * 0.25f;
                // mutate: ignore on the next two lines: a label is 0 wide, or a column at
                // least, and one that is 0 wide is not drawn.
                label_a = beyond + lane + (label > 0 ? beside : 0); // mutate: ignore
                if (label > 0) lane += past;                        // mutate: ignore
                label_l = (leave + enter) * 0.5f;
            }
            CORNER(b_at, behind ? L0(b) + LS(b) : L0(b));
        }
        while (k < MERMAID_POINTS) CORNER(pa[k - 1], pl[k - 1]);
#undef CORNER
        for (u32 c = 0; c < MERMAID_POINTS; c++) {
            edge->px[c] = g->across ? pl[c] : pa[c];
            edge->py[c] = g->across ? pa[c] : pl[c];
        }
        edge->label_x = g->across ? label_l : label_a;
        edge->label_y = g->across ? label_a : label_l;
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
    // unused, with corners at -5; and the corners that stick out furthest are those of a
    // link that goes round, or of one that stays in its layer, where its label is too.
    for (u32 e = 0; e < g->edge_count; e++)          // mutate: ignore
        for (u32 c = 0; c < MERMAID_POINTS; c++) {   // mutate: ignore
            width = MAX(width, g->edges[e].px[c]);   // mutate: ignore
            height = MAX(height, g->edges[e].py[c]); // mutate: ignore
        }
    for (u32 e = 0; e < g->edge_count; e++) {
        const MermaidEdge *edge = &g->edges[e];
        width = MAX(width, edge->label_x + edge->label_w * 0.5f);
        height = MAX(height, edge->label_y + edge->label_h * 0.5f);
    }
    g->width = width;
    g->height = height;
    if (g->reversed) turn_over(g);
}
