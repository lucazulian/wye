// Entity-relationship diagrams ("erDiagram"), as Mermaid v11 writes them.
//
// Understood: entities named by use or alone, with an alias `E["Alias"]` or `E[Alias]`, with
// `:::name`, in double quotes when their name has blanks; their attributes `E { type name PK,
// FK "comment" }`, one per line, the keys among PK, FK and UK; relationships `A ||--o{ B :
// label` with every cardinality on either side (|o o| || }o o{ }| |{) and the word forms
// (`only one`, `one`, `1`, `zero or one`, `one or zero`, `zero or more`, `zero or many`,
// `many`, `many(0)`, `0+`, `one or more`, `one or many`, `many(1)`, `1+`), identifying `--` or
// `to` (solid) and non-identifying `..` or `optionally to` (dashed); a label after the colon,
// quoted or one word; `direction TB|BT|LR|RL`; `style a,b css`, `classDef a,b css`, `class a,b
// name`. Title and accessibility lines are passed over.
//
// Not understood (refused): attributes whose keys are not PK, FK or UK, an attribute without
// a type and a name, relationships without both cardinalities.
//
// Layout: each entity is a box with its name in a header and, under it, a table of its
// attributes in columns, as Mermaid draws it: type, name, keys and comment (the last two only
// when an attribute has them), rows painted in turn. The boxes are placed in layers by
// mermaid_place and the relationships drawn along its routes, with crow's feet at both ends
// and their label in the middle; relationships between the same two entities side by side.
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

#define MAX_ATTRS 1024
#define MAX_REFS 4
#define MAX_DEFS 64
#define MAX_JOINED 4096

typedef struct Attr {
    u32 owner;
    Str type, name, keys, comment;
} Attr;

typedef struct Info {
    Str refs[MAX_REFS];
    u32 ref_count;
    Str css;
    f32 cols[4]; // the widths of the columns of its table
    f32 head;    // the height of its header
} Info;

typedef struct Rel {
    u8 from_mark, to_mark;
    bool dashed;
} Rel;

typedef struct StyleDef {
    Str name, css;
} StyleDef;

typedef struct Reader {
    Arena *arena;
    MermaidGraph g;
    Info *info;
    Rel *rel;
    Attr *attrs;
    u32 attr_count;
    StyleDef defs[MAX_DEFS];
    u32 def_count;
    i32 body; // the entity whose { } is being read, or -1
    Str title;
} Reader;

// `text`, then `sep` and `more`. Past MAX_JOINED bytes more is left out, so that a thing
// named on many lines costs no more than the room it could take.
static Str join(Arena *arena, Str text, char sep, Str more) {
    if (!text.len) return more;
    if (text.len + more.len >= MAX_JOINED) return text;
    return str_fmt(arena, "%.*s%c%.*s", STR_ARG(text), sep, STR_ARG(more));
}

static bool is_alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           (u8)c >= 0x80;
}

static void skip_blanks(Str s, usize *at) {
    while (*at < s.len && (s.ptr[*at] == ' ' || s.ptr[*at] == '\t')) (*at)++;
}

static bool starts_at(Str s, usize at, const char *text) {
    usize n = strlen(text);
    // Each of these marks is followed by more on its line: one at its very end is refused
    // whether it is found or not.
    return at + n <= s.len && !memcmp(s.ptr + at, text, n); // mutate: ignore: see above
}

static i32 entity(Reader *r, Str id) {
    u32 before = r->g.node_count;
    i32 at = mermaid_graph_node(r->arena, &r->g, id);
    // A node read again after a rollback starts afresh.
    if ((u32)at == before) r->info[at] = (Info){0};
    return at;
}

static void add_ref(Reader *r, u32 node, Str name) {
    Info *info = &r->info[node];
    if (name.len && info->ref_count < MAX_REFS) info->refs[info->ref_count++] = name;
}

// An entity's name where `at` is, in quotes or not, then its alias in brackets and its
// `:::name`: its node, or -1. On a failure `*at` has not moved, and the caller, reading on from
// there, refuses the line whatever was returned.
static i32 read_entity(Reader *r, Str s, usize *at) {
    skip_blanks(s, at);
    usize i = *at;
    Str id;
    if (i < s.len && s.ptr[i] == '"') {
        usize close = str_find_char(str_sub(s, i + 1, s.len), '"');
        if (close == STR_NPOS || !close) {
            return -1; // mutate: ignore: see above
        }
        id = str_sub(s, i + 1, i + 1 + close);
        i += close + 2;
    } else {
        while (i < s.len) {
            char c = s.ptr[i];
            bool joiner = c == '-' && i > *at && i + 1 < s.len && is_alnum(s.ptr[i + 1]);
            if (!is_alnum(c) && !joiner) break;
            i++;
        }
        if (i == *at) return -1;
        id = str_sub(s, *at, i);
    }
    i32 node = entity(r, id);
    if (node < 0) {
        return -1; // mutate: ignore: see above
    }
    if (i < s.len && s.ptr[i] == '[') {
        usize close = str_find_char(str_sub(s, i + 1, s.len), ']');
        if (close == STR_NPOS) {
            return -1; // mutate: ignore: see above
        }
        Str alias = mermaid_label(r->arena, str_sub(s, i + 1, i + 1 + close));
        if (!alias.len) {
            return -1; // mutate: ignore: see above
        }
        r->g.nodes[node].label = alias;
        i += close + 2;
    }
    if (starts_at(s, i, ":::")) {
        usize from = i + 3;
        i = from;
        while (i < s.len && (is_alnum(s.ptr[i]) || s.ptr[i] == '-')) i++;
        if (i == from) {
            return -1; // mutate: ignore: see above
        }
        add_ref(r, (u32)node, str_sub(s, from, i));
    }
    *at = i;
    return node;
}

// --- relationships ----------------------------------------------------------------------------

static const struct {
    const char *text;
    u8 mark;
} k_cards[] = {
    // Longest first, so that "one or more" is not read as "one".
    {"zero or more", MERMAID_MARK_ZERO_MANY},
    {"zero or many", MERMAID_MARK_ZERO_MANY},
    {"one or more", MERMAID_MARK_ONE_MANY},
    {"one or many", MERMAID_MARK_ONE_MANY},
    {"zero or one", MERMAID_MARK_ZERO_ONE},
    {"one or zero", MERMAID_MARK_ZERO_ONE},
    {"only one", MERMAID_MARK_ONE},
    {"many(0)", MERMAID_MARK_ZERO_MANY},
    {"many(1)", MERMAID_MARK_ONE_MANY},
    {"many", MERMAID_MARK_ZERO_MANY},
    {"one", MERMAID_MARK_ONE},
    {"0+", MERMAID_MARK_ZERO_MANY},
    {"1+", MERMAID_MARK_ONE_MANY},
    {"1", MERMAID_MARK_ONE},
    {"||", MERMAID_MARK_ONE},
    {"|o", MERMAID_MARK_ZERO_ONE},
    {"o|", MERMAID_MARK_ZERO_ONE},
    {"}o", MERMAID_MARK_ZERO_MANY},
    {"o{", MERMAID_MARK_ZERO_MANY},
    {"}|", MERMAID_MARK_ONE_MANY},
    {"|{", MERMAID_MARK_ONE_MANY},
};

static u8 read_card(Str s, usize *at) {
    skip_blanks(s, at);
    for (usize k = 0; k < ARRAY_LEN(k_cards); k++) {
        const char *text = k_cards[k].text;
        usize n = strlen(text);
        if (!starts_at(s, *at, text)) continue;
        // A word ends where the name or the line would go on.
        if (is_alnum(text[0]) && *at + n < s.len && is_alnum(s.ptr[*at + n])) continue;
        *at += n;
        return k_cards[k].mark;
    }
    return MERMAID_MARK_NONE;
}

static bool read_line_kind(Str s, usize *at, bool *dashed) {
    skip_blanks(s, at);
    static const struct {
        const char *text;
        bool dashed;
    } k_lines[] = {{"--", false}, {"..", true}, {"optionally to ", true}, {"to ", false}};
    for (usize k = 0; k < ARRAY_LEN(k_lines); k++)
        if (starts_at(s, *at, k_lines[k].text)) {
            *at += strlen(k_lines[k].text);
            *dashed = k_lines[k].dashed;
            return true;
        }
    return false;
}

// `A ||--o{ B : label`. 0 when the line is no relationship, -1 when it is a broken one.
static int read_relationship(Reader *r, Str line) {
    usize at = 0;
    u32 nodes_before = r->g.node_count;
    i32 a = read_entity(r, line, &at);
    if (a < 0) return 0;
    Rel rel = {0}; // mutate: ignore: every field is read into before it is used
    rel.from_mark = read_card(line, &at);
    if (!rel.from_mark || !read_line_kind(line, &at, &rel.dashed)) {
        r->g.node_count = nodes_before; // the entity read is the statement's, not new yet
        return 0;
    }
    rel.to_mark = read_card(line, &at);
    if (!rel.to_mark) return -1;
    i32 b = read_entity(r, line, &at);
    if (b < 0) return -1;
    skip_blanks(line, &at);
    Str label = {0};
    if (at < line.len) {
        if (line.ptr[at] != ':') return -1;
        label = mermaid_label(r->arena, mermaid_rest(line, at + 1));
    }
    if (!mermaid_graph_edge(&r->g, (u32)a, (u32)b)) return -1;
    MermaidEdge *e = &r->g.edges[r->g.edge_count - 1];
    e->head = MERMAID_END_NONE;
    e->label = label;
    r->rel[r->g.edge_count - 1] = rel;
    return 1;
}

// --- attributes -------------------------------------------------------------------------------

static Str word_at(Str s, usize *at) {
    skip_blanks(s, at);
    usize from = *at;
    while (*at < s.len && s.ptr[*at] != ' ' && s.ptr[*at] != '\t' && s.ptr[*at] != '"' &&
           s.ptr[*at] != ',')
        (*at)++;
    return str_sub(s, from, *at);
}

static Str tildes(Arena *arena, Str text) {
    if (str_find_char(text, '~') == STR_NPOS) return text;
    char *out = arena_push(arena, text.len, 1);
    bool open = false;
    for (usize i = 0; i < text.len; i++) {
        out[i] = text.ptr[i] == '~' ? (open ? '>' : '<') : text.ptr[i];
        if (text.ptr[i] == '~') open = !open;
    }
    return (Str){out, text.len};
}

// `type name PK, FK "comment"`.
static bool read_attr(Reader *r, u32 owner, Str line) {
    if (r->attr_count >= MAX_ATTRS) return false;
    usize at = 0;
    Attr a = {.owner = owner};
    a.type = tildes(r->arena, word_at(line, &at));
    a.name = word_at(line, &at);
    if (!a.type.len || !a.name.len) return false;
    Str keys = {0};
    for (;;) {
        skip_blanks(line, &at);
        if (at >= line.len || line.ptr[at] == '"') break;
        if (line.ptr[at] == ',') {
            if (!keys.len) return false;
            at++;
            continue;
        }
        Str key = word_at(line, &at);
        if (!str_eq(key, S("PK")) && !str_eq(key, S("FK")) && !str_eq(key, S("UK"))) return false;
        keys = keys.len ? str_fmt(r->arena, "%.*s, %.*s", STR_ARG(keys), STR_ARG(key)) : key;
    }
    a.keys = keys;
    if (at < line.len) {
        Str rest = str_sub(line, at, line.len);
        if (rest.len < 2 || rest.ptr[rest.len - 1] != '"') return false;
        a.comment = mermaid_label(r->arena, rest);
    }
    r->attrs[r->attr_count++] = a;
    return true;
}

// --- statements -------------------------------------------------------------------------------

static bool add_def(Reader *r, Str names, Str css) {
    while (names.len) {
        usize comma = str_find_char(names, ',');
        Str name = str_trim(comma == STR_NPOS ? names : str_sub(names, 0, comma));
        names = comma == STR_NPOS ? (Str){0} : str_sub(names, comma + 1, names.len);
        if (!name.len) continue;
        if (r->def_count >= MAX_DEFS) return false;
        r->defs[r->def_count++] = (StyleDef){name, css};
    }
    return true;
}

static bool give_names(Reader *r, Str list, Str value, bool css) {
    while (list.len) {
        usize comma = str_find_char(list, ',');
        Str id = str_trim(comma == STR_NPOS ? list : str_sub(list, 0, comma));
        list = comma == STR_NPOS ? (Str){0} : str_sub(list, comma + 1, list.len);
        if (!id.len) continue;
        i32 node = entity(r, id);
        if (node < 0) return false;
        Info *info = &r->info[node];
        if (!css)
            add_ref(r, (u32)node, value);
        else
            info->css = join(r->arena, info->css, ',', value);
    }
    return true;
}

static bool read_direction(MermaidGraph *g, Str way) {
    g->across = str_eq(way, S("LR")) || str_eq(way, S("RL"));
    g->reversed = str_eq(way, S("BT")) || str_eq(way, S("RL"));
    return g->across || str_eq(way, S("TB")) || str_eq(way, S("TD")) || str_eq(way, S("BT"));
}

static bool read_line(Reader *r, Str line) {
    if (r->body >= 0) {
        if (str_eq(line, S("}"))) {
            r->body = -1;
            return true;
        }
        return read_attr(r, (u32)r->body, line);
    }
    if (mermaid_common_line(line, &r->title)) return true;
    if (mermaid_word(line, "direction", NULL))
        return read_direction(&r->g, mermaid_rest(line, 9)); // mutate: ignore: a blank follows
    if (mermaid_word(line, "classDef", NULL)) {
        Str names, css;
        Str rest = mermaid_rest(line, 8); // mutate: ignore: a blank follows, and is trimmed
        return mermaid_split(rest, S(" "), &names, &css) && add_def(r, names, css);
    }
    if (mermaid_word(line, "class", NULL)) {
        Str list, name;
        return mermaid_split(mermaid_rest(line, 5), S(" "), &list, &name) && name.len &&
               give_names(r, list, name, false);
    }
    if (mermaid_word(line, "style", NULL)) {
        Str list, css;
        return mermaid_split(mermaid_rest(line, 5), S(" "), &list, &css) &&
               give_names(r, list, css, true);
    }
    int rel = read_relationship(r, line);
    if (rel) return rel > 0;
    usize at = 0;
    i32 node = read_entity(r, line, &at);
    if (node < 0) return false;
    Str rest = mermaid_rest(line, at);
    if (!rest.len) return true;
    if (rest.ptr[0] != '{') return false;
    rest = mermaid_rest(rest, 1);
    if (str_eq(rest, S("}"))) return true;
    if (rest.len) return false;
    r->body = node;
    return true;
}

// --- the picture ------------------------------------------------------------------------------

enum { COL_TYPE, COL_NAME, COL_KEYS, COL_COMMENT };

static Str column(const Attr *a, u32 c) {
    return c == COL_TYPE ? a->type : c == COL_NAME ? a->name : c == COL_KEYS ? a->keys : a->comment;
}

static void measure(Reader *r, u32 node, MermaidMetrics m) {
    MermaidNode *n = &r->g.nodes[node];
    Info *info = &r->info[node];
    f32 pad_x = m.cell_w, pad_y = m.line_h * 0.35f;
    MermaidSize name = mermaid_label_size(m, n->label);
    info->head = name.h + 2 * pad_y;
    u32 rows = 0;
    for (u32 c = 0; c < 4; c++) info->cols[c] = 0;
    for (u32 i = 0; i < r->attr_count; i++) {
        const Attr *a = &r->attrs[i];
        if (a->owner != node) continue;
        rows++;
        for (u32 c = 0; c < 4; c++) {
            Str text = column(a, c);
            if (text.len)
                info->cols[c] = MAX(info->cols[c], mermaid_text_width(m, text) + 2 * pad_x);
        }
    }
    f32 table = info->cols[0] + info->cols[1] + info->cols[2] + info->cols[3];
    f32 w = MAX(MAX(name.w + 2 * pad_x * 2, table), m.cell_w * 10);
    n->w = w;
    n->h = info->head + (f32)rows * (m.line_h + pad_y);
}

static MermaidStyle style_of(const Reader *r, u32 node) {
    MermaidStyle style = {0};
    const Info *info = &r->info[node];
    for (u32 k = 0; k <= info->ref_count; k++) {
        Str name = k == 0 ? S("default") : info->refs[k - 1];
        for (u32 i = 0; i < r->def_count; i++)
            if (str_eq(r->defs[i].name, name)) mermaid_style_read(r->defs[i].css, &style);
    }
    mermaid_style_read(info->css, &style);
    return style;
}

static void draw_entity(MermaidScene *s, const Reader *r, u32 node, f32 thin) {
    MermaidMetrics m = s->m;
    const MermaidNode *n = &r->g.nodes[node];
    const Info *info = &r->info[node];
    MermaidStyle style = style_of(r, node);
    f32 x = n->x, y = n->y, w = n->w, h = n->h, sw = MAX(thin, 1.25f);
    f32 pad_x = m.cell_w, pad_y = m.line_h * 0.35f, row_h = m.line_h + pad_y;
    MermaidPaint none = mermaid_paint(MERMAID_TONE_NONE), edge = mermaid_paint(MERMAID_TONE_EDGE);
    MermaidPaint text =
        style.has_color ? mermaid_rgb(style.color) : mermaid_paint(MERMAID_TONE_TEXT);
    mermaid_rect(s, x, y, w, h, mermaid_paint(MERMAID_TONE_PAGE), none, 0, 0);
    MermaidItem *head =
        mermaid_rect(s, x, y, w, info->head, mermaid_paint(MERMAID_TONE_NODE), none, 0, 0);
    if (head && style.has_fill) head->fill = mermaid_rgb(style.fill);
    f32 pen = y + info->head;
    u32 row = 0;
    for (u32 i = 0; i < r->attr_count; i++) {
        const Attr *a = &r->attrs[i];
        if (a->owner != node) continue;
        // Rows painted in turn, the even ones fainter.
        mermaid_rect(s, x, pen, w, row_h,
                     mermaid_paint_alpha(MERMAID_TONE_GROUP, row % 2 ? 1 : 0.5f), none, 0, 0);
        f32 col_x = x;
        for (u32 c = 0; c < 4; c++) {
            if (info->cols[c] <= 0) continue; // mutate: ignore: an empty column has no text
            mermaid_text(s, col_x + pad_x, pen + pad_y * 0.5f, column(a, c), MERMAID_LEFT, 0, text);
            col_x += info->cols[c];
        }
        pen += row_h;
        row++;
    }
    // The lines of the table over the rows, then the outline.
    MermaidPaint grid = mermaid_paint_alpha(MERMAID_TONE_EDGE, 0.45f);
    if (row) {
        // A line before each column shown but the first; what the columns leave is the last's.
        f32 col_x = x;
        for (u32 c = 0; c < 4; c++) {
            // An empty column would draw its line where the next one draws its own.
            if (info->cols[c] <= 0) continue; // mutate: ignore: see above
            if (col_x > x)
                mermaid_segment(s, col_x, y + info->head, col_x, y + h, grid, thin,
                                MERMAID_DASH_NONE);
            col_x += info->cols[c];
        }
        mermaid_segment(s, x, y + info->head, x + w, y + info->head, edge, thin, MERMAID_DASH_NONE);
    }
    MermaidItem *box = mermaid_rect(s, x, y, w, h, none, edge, sw, 0);
    if (box && style.has_stroke) box->stroke = mermaid_rgb(style.stroke);
    if (box && style.has_width) box->stroke_w = style.stroke_w;
    if (box && style.dashed) box->dash = MERMAID_DASHED;
    mermaid_label_at(s, x + w * 0.5f, y + info->head * 0.5f, n->label, MERMAID_CENTER, MERMAID_BOLD,
                     text);
}

// The room between layers holds the links' marks and, across the page, their labels side by
// side with the marks: the gap is widened for the widest label, up to 24 columns.
static f32 layer_gap(const MermaidGraph *g, MermaidMetrics m) {
    f32 gap = m.gap * 1.5f;
    if (!g->across) return gap;
    f32 widest = 0;
    for (u32 e = 0; e < g->edge_count; e++)
        widest = MAX(widest, mermaid_label_size(m, g->edges[e].label).w);
    widest = MIN(widest, m.cell_w * 24);
    return MAX(gap, (widest + m.cell_w * 2 + m.line_h * 2.5f) / 1.6f);
}

// The ends of the links on one side of a box are spread along it, in the order of where
// their other ends are, so that marks and arrows do not fall on one another, and the links
// from one side to the next layer cross the room between on lines of their own. Labels go on
// the middle of their link's longest piece between rooms, those of links between the same
// two boxes one under the other.
static void spread_ends(MermaidGraph *g, MermaidMetrics m) {
#define A_OF(e, c) (g->across ? (e)->py[c] : (e)->px[c])
#define L_OF(e, c) (g->across ? (e)->px[c] : (e)->py[c])
    enum { LAST = MERMAID_POINTS - 1 };
    // Where each link's end on its box turns into the room: 1 at its start, and at its end
    // the last corner before those that repeat the end.
    u32 turn[MERMAID_MAX_EDGES];
    bool staggered[MERMAID_MAX_EDGES] = {false};
    for (u32 e = 0; e < g->edge_count; e++) {
        const MermaidEdge *edge = &g->edges[e];
        u32 c = LAST;
        // A route's first three corners are never its end: where this stops among them does
        // not matter.
        while (c > 2 && edge->px[c - 1] == edge->px[LAST] && // mutate: ignore
               edge->py[c - 1] == edge->py[LAST])
            c--;
        turn[e] = c - 1;
    }
    for (u32 node = 0; node < g->node_count; node++) {
        const MermaidNode *n = &g->nodes[node];
        f32 a0 = g->across ? n->y : n->x, size = g->across ? n->h : n->w;
        for (u32 side = 0; side < 2; side++) {
            bool high = side;
            // The ends on this side: link * 2, plus 1 for its end rather than its start.
            u32 ends[2 * MERMAID_MAX_EDGES], count = 0;
            f32 key[2 * MERMAID_MAX_EDGES];
            for (u32 e = 0; e < g->edge_count; e++) {
                const MermaidEdge *edge = &g->edges[e];
                for (u32 at_end = 0; at_end < 2; at_end++) {
                    if ((at_end ? edge->to : edge->from) != node) continue;
                    u32 tip = at_end ? LAST : 0, room = at_end ? turn[e] : 1;
                    // The two passes take the two sides, in either order.
                    if ((L_OF(edge, room) > L_OF(edge, tip)) != high) continue; // mutate: ignore
                    // Where it goes once in the room: the corner after the turn.
                    key[count] = A_OF(edge, at_end ? turn[e] - 1 : 2);
                    ends[count++] = e * 2 + at_end;
                }
            }
            for (u32 i = 1; i < count; i++) { // in the order of the other ends
                u32 moving = ends[i], j = i;
                f32 k = key[i];
                while (j > 0 && key[j - 1] > k) {
                    ends[j] = ends[j - 1], key[j] = key[j - 1];
                    j--;
                }
                ends[j] = moving, key[j] = k;
            }
            for (u32 i = 0; i < count && count > 1; i++) {
                MermaidEdge *edge = &g->edges[ends[i] / 2];
                bool at_end = ends[i] % 2;
                f32 a = a0 + size * (f32)(i + 1) / (f32)(count + 1);
                u32 from = at_end ? turn[ends[i] / 2] : 0, to = at_end ? LAST : 1;
                for (u32 c = from; c <= to; c++) {
                    if (g->across)
                        edge->py[c] = a;
                    else
                        edge->px[c] = a;
                }
            }
            // Links that leave here for the next layer cross the room between on lines of
            // their own, the one that goes farthest across nearest this box.
            u32 cross[2 * MERMAID_MAX_EDGES], crossing = 0;
            for (u32 i = 0; i < count; i++) {
                const MermaidEdge *edge = &g->edges[ends[i] / 2];
                if (ends[i] % 2 || turn[ends[i] / 2] != 2 || L_OF(edge, 1) != L_OF(edge, 2))
                    continue;
                cross[crossing++] = ends[i] / 2;
                staggered[ends[i] / 2] = true;
            }
            for (u32 i = 1; i < crossing; i++) {
                u32 moving = cross[i], j = i;
                const MermaidEdge *edge = &g->edges[moving];
                f32 far = fabsf(A_OF(edge, LAST) - A_OF(edge, 0));
                while (j > 0) {
                    const MermaidEdge *prev = &g->edges[cross[j - 1]];
                    if (fabsf(A_OF(prev, LAST) - A_OF(prev, 0)) >= far) break;
                    cross[j] = cross[j - 1];
                    j--;
                }
                cross[j] = moving;
            }
            // A link alone stays where it is, whatever the step.
            f32 step = 0;
            if (crossing > 1) // mutate: ignore: see above
                step = MIN(m.line_h * 1.1f, m.gap * 0.8f / (f32)(crossing - 1));
            for (u32 i = 0; i < crossing; i++) {
                MermaidEdge *edge = &g->edges[cross[i]];
                f32 toward = L_OF(edge, 1) > L_OF(edge, 0) ? 1.0f : -1.0f;
                f32 l = L_OF(edge, 1) + toward * ((f32)i - (f32)(crossing - 1) * 0.5f) * step;
                if (g->across)
                    edge->px[1] = edge->px[2] = l;
                else
                    edge->py[1] = edge->py[2] = l;
            }
        }
    }
    // A link to the next layer that would jog by a little goes straight.
    for (u32 e = 0; e < g->edge_count; e++) {
        MermaidEdge *edge = &g->edges[e];
        const MermaidNode *to = &g->nodes[edge->to];
        f32 a = A_OF(edge, 0), lo = g->across ? to->y : to->x,
            hi = lo + (g->across ? to->h : to->w);
        if (turn[e] != 2 || fabsf(a - A_OF(edge, LAST)) >= m.line_h * 0.5f || a <= lo || a >= hi)
            continue;
        for (u32 c = 2; c <= LAST; c++) {
            if (g->across)
                edge->py[c] = a;
            else
                edge->px[c] = a;
        }
    }
    for (u32 e = 0; e < g->edge_count; e++) {
        MermaidEdge *edge = &g->edges[e];
        MermaidPoint p[MERMAID_POINTS] = {{0, 0}};
        u32 n = mermaid_edge_points(edge, p), best = n > 1 ? 1 : 0;
        f32 best_len = -1;
        for (u32 c = 1; c + 2 < n; c++) {
            f32 len = fabsf(p[c + 1].x - p[c].x) + fabsf(p[c + 1].y - p[c].y);
            if (len > best_len) best_len = len, best = c;
        }
        u32 next = best + 1 < n && best_len >= 0 ? best + 1 : best;
        edge->label_x = (p[best].x + p[next].x) * 0.5f;
        edge->label_y = (p[best].y + p[next].y) * 0.5f;
        // Labels go one under the other: across the page they sit on upright pieces, and
        // down it the links that cross the room on lines of their own are apart already.
        if (staggered[e] && !g->across) continue;
        u32 count = 0, index = 0;
        for (u32 o = 0; o < g->edge_count; o++) {
            const MermaidEdge *other = &g->edges[o];
            bool same = (other->from == edge->from && other->to == edge->to) ||
                        (other->from == edge->to && other->to == edge->from);
            index += same && o < e;
            count += same;
        }
        edge->label_y += ((f32)index - (f32)(count - 1) * 0.5f) * m.line_h * 1.1f;
    }
#undef A_OF
#undef L_OF
}

bool mermaid_draw_er(MermaidScene *s, const MermaidSource *src) {
    if (src->head.len) {
        return false; // mutate: ignore: a picture of nothing is refused
    }
    Reader r = {.arena = s->arena, .body = -1, .title = src->title};
    mermaid_graph_init(s->arena, &r.g);
    r.info = arena_alloc_n(s->arena, Info, MERMAID_MAX_NODES);
    r.rel = arena_alloc_n(s->arena, Rel, MERMAID_MAX_EDGES);
    r.attrs = arena_alloc_n(s->arena, Attr, MAX_ATTRS);
    for (u32 i = 0; i < src->count; i++)
        if (!read_line(&r, src->lines[i].text))
            return false; // mutate: ignore: a picture of nothing is refused
    if (r.body >= 0 || !r.g.node_count) return false;
    MermaidMetrics m = s->m;
    for (u32 i = 0; i < r.g.node_count; i++) measure(&r, i, m);
    mermaid_place(&r.g, layer_gap(&r.g, m));
    spread_ends(&r.g, m);
    f32 thin = MAX(1, roundf(m.line_h / 13));
    MermaidPaint dim = mermaid_paint(MERMAID_TONE_DIM);
    for (u32 i = 0; i < r.g.edge_count; i++) {
        MermaidPoint p[MERMAID_POINTS];
        u32 n = mermaid_edge_points(&r.g.edges[i], p);
        mermaid_link(s, p, n, r.rel[i].from_mark, r.rel[i].to_mark, dim, thin,
                     r.rel[i].dashed ? MERMAID_DASHED : MERMAID_DASH_NONE);
    }
    for (u32 i = 0; i < r.g.node_count; i++) draw_entity(s, &r, i, thin);
    for (u32 i = 0; i < r.g.edge_count; i++)
        mermaid_label_patch(s, r.g.edges[i].label_x, r.g.edges[i].label_y, r.g.edges[i].label,
                            mermaid_paint(MERMAID_TONE_TEXT));
    mermaid_finish(s, r.title);
    return true;
}
