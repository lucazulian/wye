// Requirement diagrams ("requirementDiagram"), as Mermaid v11 writes them.
//
// Understood: requirements of the six kinds (requirement, functionalRequirement,
// interfaceRequirement, performanceRequirement, physicalRequirement, designConstraint) with
// their fields `id:`, `text:`, `risk:` (low, medium, high) and `verifymethod:` (analysis,
// inspection, test, demonstration), elements with `type:` and `docref:`, the fields' values
// quoted or not, the keywords in any case; names quoted or not, with `:::name` after them;
// relations `a - satisfies -> b` and `b <- satisfies - a` of the seven kinds (contains,
// copies, derives, satisfies, verifies, refines, traces); `direction TB|BT|LR|RL`;
// `classDef a,b css`, `class a,b name`, `name:::name`, `style a,b css`. Title and
// accessibility lines are passed over. A name used by a relation and defined nowhere is a
// box with only its name.
//
// Not understood (refused): fields that are not those of their kind, risks and verification
// methods other than the above, relations of other kinds, a definition without its `{`.
//
// Layout: each requirement or element is a box, as Mermaid draws it: its kind in guillemets
// (<<Requirement>>) and its name in bold, centred, then a line and its fields, one a line,
// long texts wrapped. The boxes are placed in layers by mermaid_place. A relation is a dashed
// line from its source to an open arrow at its destination with its kind (<<satisfies>>) in
// the middle; `contains` is a solid line with a circled plus at the container.
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

#define MAX_FIELDS 6
#define MAX_REFS 4
#define MAX_DEFS 64
#define MAX_JOINED 4096
#define WRAP_CELLS 40

typedef struct Info {
    Str kind; // "Requirement", "Element"...; empty for a name defined nowhere
    Str fields[MAX_FIELDS];
    u32 field_count;
    Str refs[MAX_REFS];
    u32 ref_count;
    Str css;
    f32 head;
} Info;

typedef struct StyleDef {
    Str name, css;
} StyleDef;

typedef struct Reader {
    Arena *arena;
    MermaidGraph g;
    Info *info;
    bool *contains; // per link: a `contains`
    StyleDef defs[MAX_DEFS];
    u32 def_count;
    i32 body;     // the box whose { } is being read, or -1
    bool element; // it is an element
    Str title;
} Reader;

static const struct {
    const char *word, *shown;
} k_kinds[] = {
    {"requirement", "Requirement"},
    {"functionalRequirement", "Functional Requirement"},
    {"interfaceRequirement", "Interface Requirement"},
    {"performanceRequirement", "Performance Requirement"},
    {"physicalRequirement", "Physical Requirement"},
    {"designConstraint", "Design Constraint"},
    {"element", "Element"},
};

static const char *const k_relations[] = {"contains", "copies",  "derives", "satisfies",
                                          "verifies", "refines", "traces"};

// Whether `a` is the word `b`, written in lower case, in any case.
static bool same_word(Str a, const char *b) {
    usize n = strlen(b);
    if (a.len != n) return false;
    for (usize i = 0; i < n; i++) {
        char c = a.ptr[i] >= 'A' && a.ptr[i] <= 'Z' ? (char)(a.ptr[i] + 32) : a.ptr[i];
        if (c != b[i]) return false;
    }
    return true;
}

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

static Str unquote(Str s) {
    s = str_trim(s);
    if (s.len >= 2 && s.ptr[0] == '"' && s.ptr[s.len - 1] == '"')
        s = str_trim(str_sub(s, 1, s.len - 1));
    return s;
}

static i32 box_of(Reader *r, Str name) {
    u32 before = r->g.node_count;
    i32 at = mermaid_graph_node(r->arena, &r->g, name);
    if ((u32)at == before) r->g.nodes[at].label = mermaid_label(r->arena, name);
    return at;
}

static void add_ref(Reader *r, u32 node, Str name) {
    Info *info = &r->info[node];
    if (name.len && info->ref_count < MAX_REFS) info->refs[info->ref_count++] = name;
}

// A name, and the `:::name` after it: its box, or -1.
static i32 named(Reader *r, Str text) {
    text = str_trim(text);
    Str style = {0};
    usize at = str_find(text, S(":::"));
    if (at != STR_NPOS) {
        style = str_trim(str_sub(text, at + 3, text.len));
        text = str_trim(str_sub(text, 0, at));
        for (usize i = 0; i < style.len; i++)
            if (!is_alnum(style.ptr[i]) && style.ptr[i] != '-') return -1;
        if (!style.len) return -1;
    }
    Str name = unquote(text);
    if (!name.len) return -1;
    i32 node = box_of(r, name);
    if (node >= 0) add_ref(r, (u32)node, style);
    return node;
}

// The words of a text broken into lines of about WRAP_CELLS columns.
static Str wrap(Arena *arena, Str text, MermaidMetrics m) {
    f32 limit = WRAP_CELLS * m.cell_w, line = 0;
    char *out = arena_push(arena, text.len + 1, 1);
    usize n = 0;
    for (usize at = 0; at < text.len;) {
        usize end = at;
        while (end < text.len && text.ptr[end] != ' ' && text.ptr[end] != '\n') end++;
        Str word = str_sub(text, at, end);
        f32 w = mermaid_text_width(m, word);
        if (n && out[n - 1] != '\n') {
            if (line + m.cell_w + w > limit)
                out[n++] = '\n', line = 0;
            else
                out[n++] = ' ', line += m.cell_w;
        }
        memcpy(out + n, word.ptr, word.len);
        n += word.len;
        line += w;
        if (end < text.len && text.ptr[end] == '\n') out[n++] = '\n', line = 0;
        at = end + 1;
    }
    return (Str){out, n};
}

static bool add_field(Reader *r, const char *key, Str value) {
    Info *info = &r->info[r->body];
    if (info->field_count >= MAX_FIELDS) return false;
    info->fields[info->field_count++] = str_fmt(r->arena, "%s: %.*s", key, STR_ARG(value));
    return true;
}

// One of the words in `options`, shown capitalised: false when it is none of them.
static bool add_choice(Reader *r, const char *key, Str value, const char *const *options, u32 n) {
    for (u32 i = 0; i < n; i++) {
        if (!same_word(value, options[i])) continue;
        Str shown = str_dup(r->arena, str_from_cstr(options[i]));
        ((char *)shown.ptr)[0] = (char)(shown.ptr[0] - 32);
        return add_field(r, key, shown);
    }
    return false;
}

static bool read_field(Reader *r, Str line) {
    usize colon = str_find_char(line, ':');
    if (colon == STR_NPOS) return false;
    Str key = str_trim(str_sub(line, 0, colon));
    Str value = mermaid_label(r->arena, mermaid_rest(line, colon + 1));
    if (r->element) {
        if (same_word(key, "type")) return add_field(r, "Type", value);
        if (same_word(key, "docref")) return add_field(r, "Doc Ref", value);
        return false;
    }
    static const char *const k_risks[] = {"low", "medium", "high"};
    static const char *const k_methods[] = {"analysis", "inspection", "test", "demonstration"};
    if (same_word(key, "id")) return add_field(r, "Id", value);
    if (same_word(key, "text")) return add_field(r, "Text", value);
    if (same_word(key, "risk")) return add_choice(r, "Risk", value, k_risks, ARRAY_LEN(k_risks));
    if (same_word(key, "verifymethod"))
        return add_choice(r, "Verification", value, k_methods, ARRAY_LEN(k_methods));
    return false;
}

// `requirement name {` and the like: false when the line is none.
static bool read_definition(Reader *r, Str line, bool *ok) {
    for (usize k = 0; k < ARRAY_LEN(k_kinds); k++) {
        if (!mermaid_word(line, k_kinds[k].word, NULL)) continue;
        Str rest = mermaid_rest(line, strlen(k_kinds[k].word));
        *ok = false;
        if (!str_ends_with(rest, S("{"))) return true;
        i32 node = named(r, str_sub(rest, 0, rest.len - 1));
        if (node < 0) return true;
        r->info[node].kind = str_fmt(r->arena, "<<%s>>", k_kinds[k].shown);
        r->info[node].field_count = 0;
        r->body = node;
        r->element = str_eq(str_from_cstr(k_kinds[k].word), S("element"));
        *ok = true;
        return true;
    }
    return false;
}

static i32 relation_kind(Str word) {
    for (u32 i = 0; i < ARRAY_LEN(k_relations); i++)
        if (same_word(word, k_relations[i])) return (i32)i;
    return -1;
}

// `a - satisfies -> b` or `b <- satisfies - a`. 0 when the line is no relation, -1 when it is
// a broken one.
static int read_relation(Reader *r, Str line) {
    Str src, dst, kind, left, right;
    if (mermaid_split(line, S("->"), &left, &right)) {
        usize dash = STR_NPOS;
        for (usize i = left.len; i-- > 0;)
            if (left.ptr[i] == '-') {
                dash = i;
                break;
            }
        if (dash == STR_NPOS) return 0;
        src = str_sub(left, 0, dash), kind = str_trim(str_sub(left, dash + 1, left.len)),
        dst = right;
    } else if (mermaid_split(line, S("<-"), &left, &right)) {
        usize dash = str_find_char(right, '-');
        if (dash == STR_NPOS) return 0;
        dst = left, kind = str_trim(str_sub(right, 0, dash)),
        src = str_sub(right, dash + 1, right.len);
    } else {
        return 0;
    }
    i32 type = relation_kind(kind);
    if (type < 0) return -1;
    i32 from = named(r, src), to = named(r, dst);
    // -1 reaches the graph as an index past every node, which it refuses as well.
    if (from < 0 || to < 0 || !mermaid_graph_edge(&r->g, (u32)from, (u32)to)) { // mutate: ignore
        return -1;
    }
    MermaidEdge *e = &r->g.edges[r->g.edge_count - 1];
    e->head = MERMAID_END_NONE;
    e->label = str_fmt(r->arena, "<<%s>>", k_relations[type]);
    r->contains[r->g.edge_count - 1] = type == 0;
    return 1;
}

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
        Str id = unquote(comma == STR_NPOS ? list : str_sub(list, 0, comma));
        list = comma == STR_NPOS ? (Str){0} : str_sub(list, comma + 1, list.len);
        if (!id.len) continue;
        i32 node = box_of(r, id);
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
        return read_field(r, line);
    }
    if (mermaid_common_line(line, &r->title)) return true;
    if (mermaid_word(line, "direction", NULL)) return read_direction(&r->g, mermaid_rest(line, 9));
    if (mermaid_word(line, "classDef", NULL)) {
        Str names, css;
        return mermaid_split(mermaid_rest(line, 8), S(" "), &names, &css) && add_def(r, names, css);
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
    bool ok;
    if (read_definition(r, line, &ok)) return ok;
    int rel = read_relation(r, line);
    if (rel) return rel > 0;
    // `name:::style` alone.
    return str_find(line, S(":::")) != STR_NPOS && named(r, line) >= 0;
}

// --- the picture ------------------------------------------------------------------------------

static void measure(Reader *r, u32 node, MermaidMetrics m) {
    MermaidNode *n = &r->g.nodes[node];
    Info *info = &r->info[node];
    f32 pad_x = m.cell_w * 1.2f, pad_y = m.line_h * 0.35f;
    MermaidSize name = mermaid_label_size(m, n->label);
    f32 w = MAX(name.w, mermaid_text_width(m, info->kind));
    info->head = name.h + (info->kind.len ? m.line_h : 0) + 2 * pad_y;
    f32 h = info->head;
    for (u32 i = 0; i < info->field_count; i++) {
        info->fields[i] = wrap(r->arena, info->fields[i], m);
        MermaidSize size = mermaid_label_size(m, info->fields[i]);
        w = MAX(w, size.w);
        h += size.h;
    }
    if (info->field_count) h += 2 * pad_y;
    n->w = MAX(w, m.cell_w * 8) + 2 * pad_x;
    n->h = h;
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

static void draw_box(MermaidScene *s, const Reader *r, u32 node, f32 thin) {
    MermaidMetrics m = s->m;
    const MermaidNode *n = &r->g.nodes[node];
    const Info *info = &r->info[node];
    MermaidStyle style = style_of(r, node);
    f32 x = n->x, y = n->y, w = n->w, pad_x = m.cell_w * 1.2f, pad_y = m.line_h * 0.35f;
    MermaidPaint none = mermaid_paint(MERMAID_TONE_NONE), edge = mermaid_paint(MERMAID_TONE_EDGE);
    MermaidPaint text =
        style.has_color ? mermaid_rgb(style.color) : mermaid_paint(MERMAID_TONE_TEXT);
    mermaid_rect(s, x, y, w, n->h, mermaid_paint(MERMAID_TONE_PAGE), none, 0, 0);
    MermaidItem *box =
        mermaid_rect(s, x, y, w, n->h, mermaid_paint(MERMAID_TONE_NODE), edge, MAX(thin, 1.25f), 0);
    mermaid_style_apply(&style, box);
    f32 pen = y + pad_y;
    if (info->kind.len) {
        mermaid_text(s, x + w * 0.5f, pen, info->kind, MERMAID_CENTER, 0, text);
        pen += m.line_h;
    }
    MermaidSize name = mermaid_label_size(m, n->label);
    mermaid_label_at(s, x + w * 0.5f, pen + name.h * 0.5f, n->label, MERMAID_CENTER, MERMAID_BOLD,
                     text);
    if (!info->field_count) return;
    pen = y + info->head;
    mermaid_segment(s, x, pen, x + w, pen, box ? box->stroke : edge, thin, MERMAID_DASH_NONE);
    pen += pad_y;
    for (u32 i = 0; i < info->field_count; i++) {
        MermaidSize size = mermaid_label_size(m, info->fields[i]);
        mermaid_label_at(s, x + pad_x, pen + size.h * 0.5f, info->fields[i], MERMAID_LEFT, 0, text);
        pen += size.h;
    }
}

// The room between layers holds the links' marks and, across the page, their labels side by
// side with the marks: the gap is widened for the widest label, a relation's short name.
static f32 layer_gap(const MermaidGraph *g, MermaidMetrics m) {
    f32 gap = m.gap * 1.5f;
    if (!g->across) return gap;
    f32 widest = 0;
    for (u32 e = 0; e < g->edge_count; e++)
        widest = MAX(widest, mermaid_label_size(m, g->edges[e].label).w);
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

// A `contains`: a solid line with a circle holding a plus at the container's end.
static void draw_contains(MermaidScene *s, MermaidPoint *p, u32 n, MermaidPaint paint, f32 thin) {
    f32 dx = p[1].x - p[0].x, dy = p[1].y - p[0].y, len = sqrtf(dx * dx + dy * dy);
    f32 radius = s->m.line_h * 0.4f;
    if (len > 2 * radius) {
        dx /= len, dy /= len;
        MermaidPoint c = {p[0].x + dx * radius, p[0].y + dy * radius};
        mermaid_rect(s, c.x - radius, c.y - radius, 2 * radius, 2 * radius,
                     mermaid_paint(MERMAID_TONE_PAGE), paint, thin, radius);
        mermaid_segment(s, c.x - radius, c.y, c.x + radius, c.y, paint, thin, MERMAID_DASH_NONE);
        mermaid_segment(s, c.x, c.y - radius, c.x, c.y + radius, paint, thin, MERMAID_DASH_NONE);
        p[0] = (MermaidPoint){p[0].x + dx * 2 * radius, p[0].y + dy * 2 * radius};
    }
    mermaid_link(s, p, n, MERMAID_MARK_NONE, MERMAID_MARK_NONE, paint, thin, MERMAID_DASH_NONE);
}

bool mermaid_draw_requirement(MermaidScene *s, const MermaidSource *src) {
    if (src->head.len) {
        return false; // mutate: ignore: a picture of nothing is refused
    }
    Reader r = {.arena = s->arena, .body = -1, .title = src->title};
    mermaid_graph_init(s->arena, &r.g);
    r.info = arena_alloc_n(s->arena, Info, MERMAID_MAX_NODES);
    r.contains = arena_alloc_n(s->arena, bool, MERMAID_MAX_EDGES);
    for (u32 i = 0; i < src->count; i++)
        if (!read_line(&r, src->lines[i].text))
            return false; // mutate: ignore: a picture of nothing is refused
    if (r.body >= 0 || !r.g.node_count) {
        return false; // mutate: ignore: a picture of nothing is refused
    }
    MermaidMetrics m = s->m;
    for (u32 i = 0; i < r.g.node_count; i++) measure(&r, i, m);
    mermaid_place(&r.g, layer_gap(&r.g, m));
    spread_ends(&r.g, m);
    f32 thin = MAX(1, roundf(m.line_h / 13));
    MermaidPaint dim = mermaid_paint(MERMAID_TONE_DIM);
    for (u32 i = 0; i < r.g.edge_count; i++) {
        MermaidPoint p[MERMAID_POINTS];
        u32 n = mermaid_edge_points(&r.g.edges[i], p);
        // A route has three points at least, its room's among them: this guards draw_contains.
        if (n < 2) continue; // mutate: ignore: see above
        if (r.contains[i])
            draw_contains(s, p, n, dim, thin);
        else
            mermaid_link(s, p, n, MERMAID_MARK_NONE, MERMAID_MARK_OPEN, dim, thin, MERMAID_DASHED);
    }
    for (u32 i = 0; i < r.g.node_count; i++) draw_box(s, &r, i, thin);
    for (u32 i = 0; i < r.g.edge_count; i++)
        mermaid_label_patch(s, r.g.edges[i].label_x, r.g.edges[i].label_y, r.g.edges[i].label,
                            mermaid_paint(MERMAID_TONE_TEXT));
    mermaid_finish(s, r.title);
    return true;
}
