// State diagrams ("stateDiagram", "stateDiagram-v2"), as Mermaid v11 writes them.
//
// Understood: states named by use, `state id`, `state "Description" as id`, descriptions
// added with `id : text` (each one a line under the name); transitions `a --> b` with a label
// after a colon; `[*]`, a start where a transition leaves it and an end where one reaches it,
// one start and one end for each composite state and each of its regions; composite states
// `state id { ... }` (also `state "Name" as id { ... }`), nested; `--` dividing a composite
// state into concurrent regions; `state id <<fork>>`, `<<join>>`, `<<choice>>` (also written
// [[fork]], [[join]], [[choice]]); notes `note left of id : text`, `note right of id : text`
// and the same over several lines up to `end note`; `direction TB|BT|LR|RL` for the diagram
// and inside a composite state; `classDef name css`, `class a,b name`, `id:::name` (alone or
// on either side of a transition), `style a,b css`. Title and accessibility lines are passed
// over.
//
// Not understood (refused): `--` outside a composite state, more than 10 composite states one
// inside another, a `}` without its `{`, notes over a state or floating notes, anything else.
// A state belongs to the composite state where it is named first: naming it again inside
// another does not move it.
//
// Layout: each composite state, region and note's group is laid out on its own, innermost
// first, by mermaid_place, and becomes one box in the one around it: a frame with its name
// above what it holds, or, for regions, side by side with dashed lines between them. A note
// is set beside its state, with a dashed line to it. A transition to or from a composite
// state ends on its frame; one to a state inside a composite state from outside it is routed
// to the frame and then goes in straight, and may cross what lies in the way.
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

#define MAX_BOXES 256
#define MAX_SCOPES 96
#define MAX_LINKS 256
#define MAX_NEST 10 // composite states one inside another
#define MAX_REFS 4
#define MAX_DEFS 64
#define MAX_JOINED 4096
#define LINK_POINTS (MERMAID_POINTS + 4)

typedef enum BoxKind {
    BOX_STATE,
    BOX_START,
    BOX_END,
    BOX_FORK,
    BOX_JOIN,
    BOX_CHOICE,
    BOX_NOTE,
    BOX_COMPOSITE, // holds a scope, drawn as a frame with its name
    BOX_REGION,    // one of the concurrent parts of a composite state
    BOX_GROUP,     // a state and its notes, side by side
} BoxKind;

typedef struct Box {
    Str id, label, desc;
    u8 kind;
    i32 scope; // the scope it is in
    i32 inner; // the scope it holds, or -1
    Str refs[MAX_REFS];
    u32 ref_count;
    Str css;
    f32 x, y, w, h;
} Box;

typedef struct Scope {
    i32 owner; // its box, or -1 for the diagram
    i32 start, end;
    bool has_direction, across, reversed;
    bool flow_across, flow_reversed; // the way states flow in it: a group's is its parent's
    u32 depth;
    f32 w, h;   // what its content covers
    f32 ox, oy; // where its content starts, in the picture
} Scope;

typedef struct Link {
    u32 from, to;
    Str label;
    bool note;  // a dashed line between a note and its state
    i32 lca;    // the scope it is laid out in
    u32 ra, rb; // the boxes of that scope it goes between
    MermaidPoint p[LINK_POINTS];
    u32 n;
    f32 label_x, label_y;
} Link;

typedef struct StyleDef {
    Str name, css;
} StyleDef;

typedef struct Reader {
    Arena *arena;
    Box *boxes;
    Scope *scopes;
    Link *links;
    u32 box_count, scope_count, link_count;
    StyleDef defs[MAX_DEFS];
    u32 def_count;
    i32 stack[MAX_NEST]; // the composite states being read
    u32 depth;
    i32 scope;      // the scope being read
    i32 note;       // the note being read up to `end note`, or -1
    f32 across_gap; // the gap of scopes laid out across
    f32 down_gap;   // and down
    Str title;
} Reader;

// --- the model --------------------------------------------------------------------------------

static i32 new_scope(Reader *r, i32 owner) {
    if (r->scope_count >= MAX_SCOPES) return -1;
    r->scopes[r->scope_count] = (Scope){.owner = owner, .start = -1, .end = -1};
    return (i32)r->scope_count++;
}

static i32 new_box(Reader *r, Str id, u8 kind, i32 scope) {
    if (r->box_count >= MAX_BOXES) return -1;
    r->boxes[r->box_count] =
        (Box){.id = id, .label = id, .kind = kind, .scope = scope, .inner = -1};
    return (i32)r->box_count++;
}

// The box that holds a scope's box, and so on: a box's scope's owner.
static i32 parent_scope(const Reader *r, i32 scope) {
    i32 owner = r->scopes[scope].owner;
    return owner < 0 ? -1 : r->boxes[owner].scope;
}

static i32 find_state(const Reader *r, Str id) {
    for (u32 i = 0; i < r->box_count; i++) {
        const Box *b = &r->boxes[i];
        if (b->kind != BOX_START && b->kind != BOX_END && b->kind != BOX_NOTE &&
            b->kind != BOX_REGION && b->kind != BOX_GROUP && str_eq(b->id, id))
            return (i32)i;
    }
    return -1;
}

static i32 state_of(Reader *r, Str id) {
    i32 at = find_state(r, id);
    return at >= 0 ? at : new_box(r, str_dup(r->arena, id), BOX_STATE, r->scope);
}

// [*] in the scope being read: its start when a transition leaves it, else its end.
static i32 terminal(Reader *r, bool start) {
    Scope *sc = &r->scopes[r->scope];
    i32 *at = start ? &sc->start : &sc->end;
    if (*at < 0)
        *at =
            new_box(r, start ? S("[*]start") : S("[*]end"), start ? BOX_START : BOX_END, r->scope);
    return *at;
}

static bool add_link(Reader *r, i32 from, i32 to, Str label, bool note) {
    if (from < 0 || to < 0 || r->link_count >= MAX_LINKS) return false;
    r->links[r->link_count++] =
        (Link){.from = (u32)from, .to = (u32)to, .label = label, .note = note};
    return true;
}

// --- names ------------------------------------------------------------------------------------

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

// The length of a state's id at the start of `s`: letters, digits, _, and - or . between them.
static usize name_len(Str s) {
    usize i = 0;
    while (i < s.len) {
        char c = s.ptr[i];
        bool joiner = (c == '-' || c == '.') && i > 0 && i + 1 < s.len && is_alnum(s.ptr[i + 1]);
        if (!is_alnum(c) && !joiner) break;
        i++;
    }
    return i;
}

static bool is_name(Str s) {
    return s.len && name_len(s) == s.len;
}

static void add_ref(Box *b, Str name) {
    if (name.len && b->ref_count < MAX_REFS) b->refs[b->ref_count++] = name;
}

// `id`, `id:::style` or `[*]`, as one side of a transition: its box, or -1.
static i32 endpoint(Reader *r, Str text, bool start) {
    if (str_eq(text, S("[*]"))) return terminal(r, start);
    usize n = name_len(text);
    if (!n) return -1;
    Str style = {0};
    if (n < text.len) {
        if (!str_starts_with(str_sub(text, n, text.len), S(":::"))) return -1;
        style = str_sub(text, n + 3, text.len);
        if (!is_name(style)) return -1;
    }
    i32 box = state_of(r, str_sub(text, 0, n));
    if (box >= 0) add_ref(&r->boxes[box], style);
    return box;
}

static bool give_names(Reader *r, Str list, Str value, bool css) {
    while (list.len) {
        usize comma = str_find_char(list, ',');
        Str id = str_trim(comma == STR_NPOS ? list : str_sub(list, 0, comma));
        list = comma == STR_NPOS ? (Str){0} : str_sub(list, comma + 1, list.len);
        if (!id.len) continue;
        if (!is_name(id)) return false;
        i32 box = state_of(r, id);
        if (box < 0) return false;
        Box *b = &r->boxes[box];
        if (!css)
            add_ref(b, value);
        else
            b->css = join(r->arena, b->css, ',', value);
    }
    return true;
}

// --- statements -------------------------------------------------------------------------------

// The colon before a label or a description: the first that does not start a `:::`.
static usize label_colon(Str s) {
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] != ':') continue;
        if (i + 2 < s.len && s.ptr[i + 1] == ':' && s.ptr[i + 2] == ':') {
            i += 2;
            continue;
        }
        return i;
    }
    return STR_NPOS;
}

static bool read_transition(Reader *r, Str line, usize arrow) {
    Str left = str_trim(str_sub(line, 0, arrow)),
        right = str_trim(str_sub(line, arrow + 3, line.len));
    Str label = {0};
    usize colon = label_colon(right);
    if (colon != STR_NPOS) {
        label = mermaid_label(r->arena, mermaid_rest(right, colon + 1));
        right = str_trim(str_sub(right, 0, colon));
    }
    i32 from = endpoint(r, left, true), to = endpoint(r, right, false);
    return add_link(r, from, to, label, false);
}

// A composite state's scope, made when it is first opened.
static bool open_composite(Reader *r, i32 box) {
    Box *b = &r->boxes[box];
    if (r->depth >= MAX_NEST) return false;
    if (b->inner < 0) { // mutate: ignore: a composite state's scope is never the diagram's, 0
        i32 inner = new_scope(r, box);
        if (inner < 0) return false;
        b = &r->boxes[box];
        b->inner = inner;
    }
    if (b->kind != BOX_STATE && b->kind != BOX_COMPOSITE) return false;
    b->kind = BOX_COMPOSITE;
    r->stack[r->depth++] = box;
    r->scope = b->inner;
    return true;
}

// `state id`, `state "Description" as id`, then `{`, `<<fork>>` and the like, or `:::name`.
static bool read_state(Reader *r, Str rest) {
    Str label = {0};
    if (rest.len && rest.ptr[0] == '"') {
        usize close = str_find_char(str_sub(rest, 1, rest.len), '"');
        if (close == STR_NPOS) return false;
        label = mermaid_label(r->arena, str_sub(rest, 1, close + 1));
        rest = mermaid_rest(rest, close + 2);
        if (!mermaid_word(rest, "as", NULL)) return false;
        rest = mermaid_rest(rest, 2);
    }
    usize n = name_len(rest);
    if (!n) return false;
    i32 box = state_of(r, str_sub(rest, 0, n));
    if (box < 0) return false;
    if (label.len) r->boxes[box].label = label;
    rest = mermaid_rest(rest, n);
    if (str_starts_with(rest, S(":::"))) {
        usize len = name_len(str_sub(rest, 3, rest.len));
        if (!len) return false;
        add_ref(&r->boxes[box], str_sub(rest, 3, 3 + len));
        rest = mermaid_rest(rest, 3 + len);
    }
    if (!rest.len) return true;
    if (str_eq(rest, S("{"))) return open_composite(r, box);
    static const struct {
        const char *a, *b;
        u8 kind;
    } k_kinds[] = {{"<<fork>>", "[[fork]]", BOX_FORK},
                   {"<<join>>", "[[join]]", BOX_JOIN},
                   {"<<choice>>", "[[choice]]", BOX_CHOICE}};
    for (usize k = 0; k < ARRAY_LEN(k_kinds); k++) {
        if (!str_eq(rest, str_from_cstr(k_kinds[k].a)) &&
            !str_eq(rest, str_from_cstr(k_kinds[k].b)))
            continue;
        if (r->boxes[box].inner >= 0) return false;
        r->boxes[box].kind = k_kinds[k].kind;
        return true;
    }
    if (rest.ptr[0] == ':') {
        Box *b = &r->boxes[box];
        Str desc = mermaid_label(r->arena, mermaid_rest(rest, 1));
        b->desc = join(r->arena, b->desc, '\n', desc);
        return true;
    }
    return false;
}

// `--` in a composite state: the regions are scopes of their own, side by side in it.
static bool divide(Reader *r) {
    if (!r->depth) return false;
    i32 composite = r->stack[r->depth - 1];
    i32 inner = r->boxes[composite].inner;
    if (r->scope == inner) {
        // The first divider: what was read so far is the first region.
        i32 first = new_box(r, S("--"), BOX_REGION, inner);
        i32 scope = first >= 0 ? new_scope(r, first) : -1;
        if (scope < 0) return false;
        r->boxes[first].inner = scope;
        for (u32 i = 0; i < r->box_count; i++)
            if (r->boxes[i].scope == inner && (i32)i != first) r->boxes[i].scope = scope;
        Scope *from = &r->scopes[inner], *to = &r->scopes[scope];
        to->start = from->start, to->end = from->end;
        from->start = from->end = -1;
    }
    i32 region = new_box(r, S("--"), BOX_REGION, inner);
    i32 scope = region >= 0 ? new_scope(r, region) : -1;
    if (scope < 0) return false;
    r->boxes[region].inner = scope;
    r->scope = scope;
    return true;
}

// `note left of id : text`, or the first line of one that goes on to `end note`.
static bool read_note(Reader *r, Str rest) {
    bool left = mermaid_word(rest, "left", NULL);
    if (!left && !mermaid_word(rest, "right", NULL)) return false;
    rest = mermaid_rest(rest, left ? 4 : 5);
    if (!mermaid_word(rest, "of", NULL)) return false;
    rest = mermaid_rest(rest, 2);
    Str text = {0};
    bool open = true;
    usize colon = str_find_char(rest, ':');
    if (colon != STR_NPOS) {
        text = mermaid_label(r->arena, mermaid_rest(rest, colon + 1));
        rest = str_trim(str_sub(rest, 0, colon));
        open = false;
    }
    if (!is_name(rest)) return false;
    i32 target = state_of(r, rest);
    if (target < 0) return false;
    // The state and its notes go in a group of their own, laid out across.
    i32 home = r->boxes[target].scope;
    i32 owner = r->scopes[home].owner;
    if (owner < 0 || r->boxes[owner].kind != BOX_GROUP) {
        i32 group = new_box(r, S("note group"), BOX_GROUP, home);
        i32 scope = group >= 0 ? new_scope(r, group) : -1;
        if (scope < 0) return false;
        r->boxes[group].inner = scope;
        Scope *sc = &r->scopes[scope];
        sc->has_direction = sc->across = true;
        r->boxes[target].scope = scope;
        home = scope;
    }
    i32 note = new_box(r, S("note"), BOX_NOTE, home);
    if (note < 0) return false;
    r->boxes[note].label = text;
    if (open) r->note = note;
    return left ? add_link(r, note, target, (Str){0}, true)
                : add_link(r, target, note, (Str){0}, true);
}

static bool read_direction(Scope *sc, Str way) {
    sc->has_direction = true;
    sc->across = str_eq(way, S("LR")) || str_eq(way, S("RL"));
    sc->reversed = str_eq(way, S("BT")) || str_eq(way, S("RL"));
    return sc->across || str_eq(way, S("TB")) || str_eq(way, S("TD")) || str_eq(way, S("BT"));
}

static bool read_line(Reader *r, Str line) {
    if (r->note >= 0) {
        Box *b = &r->boxes[r->note];
        if (str_eq(line, S("end note"))) {
            r->note = -1;
            return true;
        }
        Str text = mermaid_label(r->arena, line);
        b->label = join(r->arena, b->label, '\n', text);
        return true;
    }
    if (str_eq(line, S("}"))) {
        if (!r->depth) return false;
        r->scope = r->boxes[r->stack[--r->depth]].scope;
        return true;
    }
    if (str_eq(line, S("--"))) return divide(r);
    if (mermaid_common_line(line, &r->title)) return true;
    if (mermaid_word(line, "direction", NULL)) {
        // In a region it is the composite state's.
        i32 scope = r->depth ? r->boxes[r->stack[r->depth - 1]].inner : 0;
        return read_direction(&r->scopes[scope], mermaid_rest(line, 9));
    }
    if (mermaid_word(line, "note", NULL)) return read_note(r, mermaid_rest(line, 4));
    if (mermaid_word(line, "classDef", NULL)) {
        Str names, css;
        if (!mermaid_split(mermaid_rest(line, 8), S(" "), &names, &css)) return false;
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
    if (mermaid_word(line, "class", NULL)) {
        Str list, name;
        if (!mermaid_split(mermaid_rest(line, 5), S(" "), &list, &name) || !is_name(name))
            return false;
        return give_names(r, list, name, false);
    }
    if (mermaid_word(line, "style", NULL)) {
        Str list, css;
        if (!mermaid_split(mermaid_rest(line, 5), S(" "), &list, &css)) return false;
        return give_names(r, list, css, true);
    }
    if (mermaid_word(line, "state", NULL)) return read_state(r, mermaid_rest(line, 5));
    usize arrow = str_find(line, S("-->")), colon = label_colon(line);
    if (arrow != STR_NPOS && (colon == STR_NPOS || colon > arrow))
        return read_transition(r, line, arrow);
    // `id`, `id:::name` or `id : description`.
    usize n = name_len(line);
    if (!n) return false;
    Str rest = mermaid_rest(line, n);
    if (rest.len && rest.ptr[0] != ':') return false;
    if (str_starts_with(rest, S(":::"))) return endpoint(r, line, true) >= 0;
    return read_state(r, line);
}

// --- layout -----------------------------------------------------------------------------------

// Room around what a box holds: at the sides and below, and above (with its name).
static f32 inset_side(const Box *b, MermaidMetrics m) {
    return b->kind == BOX_COMPOSITE ? m.gap * 0.6f : b->kind == BOX_REGION ? m.gap * 0.4f : 0;
}

static f32 inset_top(const Box *b, MermaidMetrics m) {
    if (b->kind == BOX_COMPOSITE)
        return mermaid_label_size(m, b->label).h + m.line_h * 0.5f + m.gap * 0.5f;
    return inset_side(b, m);
}

static void size_box(Box *b, const Scope *home, const Scope *inner, MermaidMetrics m) {
    f32 pad_x = m.cell_w * 1.5f, pad_y = m.line_h * 0.4f, dot = m.line_h * 0.9f;
    MermaidSize label = mermaid_label_size(m, b->label);
    switch (b->kind) {
    case BOX_START:
        b->w = b->h = dot;
        break;
    case BOX_END:
        b->w = b->h = dot * 1.15f;
        break;
    case BOX_FORK:
    case BOX_JOIN:
        b->w = home->flow_across ? m.line_h * 0.45f : m.line_h * 4.5f;
        b->h = home->flow_across ? m.line_h * 4.5f : m.line_h * 0.45f;
        break;
    case BOX_CHOICE:
        b->w = b->h = m.line_h * 1.7f;
        break;
    case BOX_NOTE:
        b->w = MAX(label.w, m.cell_w * 4) + 2 * pad_x;
        b->h = MAX(label.h, m.line_h) + 2 * pad_y;
        break;
    case BOX_COMPOSITE:
    case BOX_REGION:
    case BOX_GROUP: {
        f32 side = inset_side(b, m), top = inset_top(b, m);
        f32 w = inner->w, h = inner->h;
        if (b->kind == BOX_COMPOSITE) w = MAX(w, label.w + m.cell_w * 2), h = MAX(h, m.line_h);
        b->w = w + 2 * side;
        b->h = h + top + side;
        break;
    }
    default: {
        MermaidSize desc = mermaid_label_size(m, b->desc);
        b->w = MAX(MAX(label.w, desc.w), m.cell_w * 6) + 2 * pad_x;
        b->h = label.h + 2 * pad_y + (b->desc.len ? desc.h + pad_y * 2 : 0);
        break;
    }
    }
}

// The box of `scope` that holds `box` (the box itself when it is in that scope).
static u32 rep_at(const Reader *r, u32 box, i32 scope) {
    for (u32 guard = 0; guard < MAX_SCOPES && r->boxes[box].scope != scope; guard++) {
        i32 owner = r->scopes[r->boxes[box].scope].owner;
        if (owner < 0) break;
        box = (u32)owner;
    }
    return box;
}

// Whether `scope` is `outer` or inside it. The walk out ends at the diagram's scope, which is
// never `outer`, within MAX_NEST steps: the guard only bounds it.
static bool holds(const Reader *r, i32 outer, i32 scope) {
    for (u32 guard = 0; scope >= 0 && guard < MAX_SCOPES; guard++) { // mutate: ignore: see above
        if (scope == outer) return true;
        scope = parent_scope(r, scope);
    }
    return false;
}

// The scope a link is laid out in: the innermost that holds both its ends.
static void find_lca(const Reader *r, Link *l) {
    i32 s = r->boxes[l->from].scope;
    // The diagram's scope, 0, holds every other.
    while (s > 0 && !holds(r, s, r->boxes[l->to].scope)) // mutate: ignore: see above
        s = parent_scope(r, s);
    l->lca = MAX(s, 0);
    l->ra = rep_at(r, l->from, l->lca);
    l->rb = rep_at(r, l->to, l->lca);
}

// Whether nothing lies between the lines `a` and `b` down the layers (across them when the
// graph goes across): the two are the sides of neighbouring layers.
static bool neighbours(const MermaidGraph *g, f32 a, f32 b) {
    f32 lo = MIN(a, b), hi = MAX(a, b);
    for (u32 i = 0; i < g->node_count; i++) {
        const MermaidNode *n = &g->nodes[i];
        f32 n_lo = g->across ? n->x : n->y, n_hi = n_lo + (g->across ? n->w : n->h);
        if (n_lo < hi && n_hi > lo) return false;
    }
    return true;
}

// The ends of the links on one side of a box are spread along it, in the order of where
// their other ends are, so that marks and arrows do not fall on one another, and the links
// from one side to the next layer cross the room between on lines of their own. Labels go on
// the middle of their link's longest piece between rooms; across the page, those of links
// between the same two boxes one under the other (down it, labels_side_by_side places them).
static void spread_ends(MermaidGraph *g, MermaidMetrics m) {
#define A_OF(e, c) (g->across ? (e)->py[c] : (e)->px[c])
#define L_OF(e, c) (g->across ? (e)->px[c] : (e)->py[c])
    enum { LAST = MERMAID_POINTS - 1 };
    // Where each link's end on its box turns into the room: 1 at its start, and at its end
    // the last corner before those that repeat the end.
    u32 turn[MERMAID_MAX_EDGES];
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
    // A link back to the layer before goes round its own box; spread on the sides like the
    // others, it can cross the room straight, as they do.
    for (u32 e = 0; e < g->edge_count; e++) {
        MermaidEdge *edge = &g->edges[e];
        f32 from_l = L_OF(edge, 0), to_l = L_OF(edge, LAST);
        if (turn[e] == 2 || !neighbours(g, from_l, to_l)) continue;
        f32 mid = (from_l + to_l) * 0.5f, from_a = A_OF(edge, 0), to_a = A_OF(edge, LAST);
        for (u32 c = 1; c < LAST; c++) {
            f32 a = c == 1 ? from_a : to_a, l = c <= 2 ? mid : to_l;
            edge->px[c] = g->across ? l : a;
            edge->py[c] = g->across ? a : l;
        }
        turn[e] = 2;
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
        if (!g->across) continue;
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

// Down the page, the labels of the links between the same two boxes sit side by side across
// the room, in the order of their links, around the middle of them.
static void labels_side_by_side(const Reader *r, MermaidGraph *g, const u32 *edge_link,
                                MermaidMetrics m) {
    if (g->across) return;
    bool done[MERMAID_MAX_EDGES] = {false};
    for (u32 e = 0; e < g->edge_count; e++) {
        if (done[e]) continue;
        const MermaidEdge *edge = &g->edges[e];
        u32 pair[MERMAID_MAX_EDGES], count = 0;
        f32 width = 0, mid_x = 0, mid_y = 0;
        for (u32 o = e; o < g->edge_count; o++) {
            const MermaidEdge *other = &g->edges[o];
            bool same = (other->from == edge->from && other->to == edge->to) ||
                        (other->from == edge->to && other->to == edge->from);
            Str label = r->links[edge_link[o]].label;
            if (!same || !label.len) continue;
            done[o] = true;
            u32 j = count++;
            while (j > 0 && g->edges[pair[j - 1]].label_x > other->label_x) {
                pair[j] = pair[j - 1];
                j--;
            }
            pair[j] = o;
            width += mermaid_label_size(m, label).w;
            mid_x += other->label_x, mid_y += other->label_y;
        }
        if (count < 2) continue;
        f32 space = m.cell_w * 2;
        f32 x = mid_x / (f32)count - (width + space * (f32)(count - 1)) * 0.5f;
        for (u32 i = 0; i < count; i++) {
            MermaidEdge *at = &g->edges[pair[i]];
            f32 w = mermaid_label_size(m, r->links[edge_link[pair[i]]].label).w;
            at->label_x = x + w * 0.5f, at->label_y = mid_y / (f32)count;
            x += w + space;
        }
    }
}

static void place_scope(Reader *r, i32 scope, MermaidGraph *g, MermaidMetrics m, u32 *node_of) {
    Scope *sc = &r->scopes[scope];
    g->node_count = g->edge_count = 0;
    g->across = sc->across, g->reversed = sc->reversed;
    for (u32 i = 0; i < r->box_count; i++) {
        Box *b = &r->boxes[i];
        if (b->scope != scope || g->node_count >= MERMAID_MAX_NODES) continue;
        node_of[i] = g->node_count;
        g->nodes[g->node_count++] = (MermaidNode){.w = b->w, .h = b->h, .cluster = -1};
    }
    u32 edge_link[MERMAID_MAX_EDGES];
    for (u32 i = 0; i < r->link_count && g->edge_count < MERMAID_MAX_EDGES; i++) {
        Link *l = &r->links[i];
        if (l->lca != scope) continue;
        edge_link[g->edge_count] = i;
        g->edges[g->edge_count++] =
            (MermaidEdge){.from = node_of[l->ra], .to = node_of[l->rb], .span = 1};
    }
    sc->w = sc->h = 0;
    if (!g->node_count) return;
    // Across, the room between layers holds the labels side by side with the arrows.
    mermaid_place(g, g->across ? r->across_gap : r->down_gap);
    spread_ends(g, m);
    labels_side_by_side(r, g, edge_link, m);
    // The labels of the links, which the layout does not make room for, stay inside the
    // scope, so that a frame holds them.
    f32 x0 = 0, y0 = 0, x1 = g->width, y1 = g->height;
    for (u32 e = 0; e < g->edge_count; e++) {
        Str label = r->links[edge_link[e]].label;
        if (!label.len) continue;
        MermaidSize size = mermaid_label_size(m, label);
        f32 half_w = size.w * 0.5f + m.cell_w, half_h = size.h * 0.5f;
        x0 = MIN(x0, g->edges[e].label_x - half_w), x1 = MAX(x1, g->edges[e].label_x + half_w);
        y0 = MIN(y0, g->edges[e].label_y - half_h), y1 = MAX(y1, g->edges[e].label_y + half_h);
    }
    sc->w = x1 - x0, sc->h = y1 - y0;
    for (u32 i = 0; i < r->box_count; i++) {
        Box *b = &r->boxes[i];
        if (b->scope != scope) continue;
        b->x = g->nodes[node_of[i]].x - x0, b->y = g->nodes[node_of[i]].y - y0;
    }
    for (u32 e = 0; e < g->edge_count; e++) {
        Link *l = &r->links[edge_link[e]];
        l->n = mermaid_edge_points(&g->edges[e], l->p);
        for (u32 k = 0; k < l->n; k++) l->p[k].x -= x0, l->p[k].y -= y0;
        l->label_x = g->edges[e].label_x - x0, l->label_y = g->edges[e].label_y - y0;
    }
}

// A link laid out to the box that holds its end goes on, straight, to the end itself: from
// the room it comes through, across to the end's middle and into its side.
static void go_inside(Link *l, const Box *end, bool across, bool at_start) {
    if (l->n < 2 || l->n + 2 > LINK_POINTS) return;
    MermaidPoint *p = l->p;
    u32 n = l->n;
    MermaidPoint room = at_start ? p[1] : p[n - 2], edge = at_start ? p[0] : p[n - 1];
    f32 room_l = across ? room.x : room.y, edge_l = across ? edge.x : edge.y;
    f32 mid = across ? end->y + end->h * 0.5f : end->x + end->w * 0.5f;
    f32 lo = across ? end->x : end->y, hi = lo + (across ? end->w : end->h);
    f32 side = room_l < edge_l ? lo : hi;
    MermaidPoint turn = across ? (MermaidPoint){room_l, mid} : (MermaidPoint){mid, room_l};
    MermaidPoint into = across ? (MermaidPoint){side, mid} : (MermaidPoint){mid, side};
    if (at_start) {
        memmove(p + 2, p + 1, (n - 1) * sizeof *p);
        p[0] = into, p[1] = turn;
    } else {
        p[n - 1] = turn;
        p[n] = into;
    }
    l->n = n + 1;
}

static bool lay_out(Reader *r, MermaidMetrics m) {
    // Depths, and directions: a group of notes runs across, and the states in it flow the way
    // of what holds it; a scope without a direction takes the way its parent flows.
    u32 deepest = 0;
    for (u32 s = 0; s < r->scope_count; s++) {
        u32 depth = 0;
        for (i32 p = parent_scope(r, (i32)s); p >= 0 && depth < MAX_SCOPES; p = parent_scope(r, p))
            depth++;
        r->scopes[s].depth = depth;
        deepest = MAX(deepest, depth);
    }
    for (u32 d = 0; d <= deepest; d++)
        for (u32 s = 0; s < r->scope_count; s++) {
            Scope *sc = &r->scopes[s];
            if (sc->depth != d) continue;
            const Scope *parent = d ? &r->scopes[parent_scope(r, (i32)s)] : sc;
            if (!sc->has_direction)
                sc->across = parent->flow_across, sc->reversed = parent->flow_reversed;
            bool group = sc->owner >= 0 && r->boxes[sc->owner].kind == BOX_GROUP;
            sc->flow_across = group ? parent->flow_across : sc->across;
            sc->flow_reversed = group ? parent->flow_reversed : sc->reversed;
        }
    for (u32 i = 0; i < r->link_count; i++) find_lca(r, &r->links[i]);
    f32 widest = 0;
    for (u32 i = 0; i < r->link_count; i++)
        widest = MAX(widest, mermaid_label_size(m, r->links[i].label).w);
    widest = MIN(widest, m.cell_w * 24);
    r->across_gap = MAX(m.gap, (widest + m.cell_w * 2 + m.line_h * 1.5f) / 1.6f);
    // Down, a label sits in the room between the arrows' marks.
    r->down_gap = widest > 0 ? m.gap * 1.5f : m.gap;
    MermaidGraph g;
    mermaid_graph_init(r->arena, &g);
    u32 *node_of = arena_alloc_n(r->arena, u32, MAX_BOXES);
    // Innermost first, so that each box's size is known when its scope is placed.
    for (u32 d = deepest + 1; d-- > 0;)
        for (u32 s = 0; s < r->scope_count; s++) {
            if (r->scopes[s].depth != d) continue;
            u32 count = 0;
            for (u32 i = 0; i < r->box_count; i++) {
                Box *b = &r->boxes[i];
                if (b->scope != (i32)s) continue;
                count++;
                size_box(b, &r->scopes[s], b->inner >= 0 ? &r->scopes[b->inner] : NULL, m);
            }
            if (count > MERMAID_MAX_NODES) return false;
            place_scope(r, (i32)s, &g, m, node_of);
        }
    // Outermost first: where each scope's content starts, and so where its boxes are.
    for (u32 d = 0; d <= deepest; d++)
        for (u32 s = 0; s < r->scope_count; s++) {
            Scope *sc = &r->scopes[s];
            if (sc->depth != d) continue;
            if (sc->owner >= 0) {
                const Box *o = &r->boxes[sc->owner];
                f32 side = inset_side(o, m);
                sc->ox = o->x + side + (o->w - 2 * side - sc->w) * 0.5f;
                sc->oy = o->y + inset_top(o, m);
            }
            for (u32 i = 0; i < r->box_count; i++)
                if (r->boxes[i].scope == (i32)s) r->boxes[i].x += sc->ox, r->boxes[i].y += sc->oy;
        }
    for (u32 i = 0; i < r->link_count; i++) {
        Link *l = &r->links[i];
        const Scope *sc = &r->scopes[l->lca];
        for (u32 k = 0; k < l->n; k++) l->p[k].x += sc->ox, l->p[k].y += sc->oy;
        l->label_x += sc->ox, l->label_y += sc->oy;
        if (l->ra != l->from) go_inside(l, &r->boxes[l->from], sc->across, true);
        if (l->rb != l->to) go_inside(l, &r->boxes[l->to], sc->across, false);
    }
    return true;
}

// --- the picture ------------------------------------------------------------------------------

static MermaidStyle style_of(const Reader *r, const Box *b) {
    MermaidStyle style = {0};
    for (u32 k = 0; k <= b->ref_count; k++) {
        Str name = k == 0 ? S("default") : b->refs[k - 1];
        for (u32 i = 0; i < r->def_count; i++)
            if (str_eq(r->defs[i].name, name)) mermaid_style_read(r->defs[i].css, &style);
    }
    mermaid_style_read(b->css, &style);
    return style;
}

// The frames of composite states, outermost first, with dashed lines between regions.
static void draw_frames(MermaidScene *s, const Reader *r, u32 deepest, f32 thin) {
    MermaidMetrics m = s->m;
    MermaidPaint none = mermaid_paint(MERMAID_TONE_NONE), edge = mermaid_paint(MERMAID_TONE_EDGE);
    for (u32 d = 0; d <= deepest; d++)
        for (u32 i = 0; i < r->box_count; i++) {
            const Box *b = &r->boxes[i];
            if (b->kind != BOX_COMPOSITE || r->scopes[b->scope].depth != d) continue;
            MermaidStyle style = style_of(r, b);
            f32 radius = m.line_h * 0.35f;
            mermaid_rect(s, b->x, b->y, b->w, b->h, mermaid_paint(MERMAID_TONE_PAGE), none, 0,
                         radius);
            MermaidItem *frame =
                mermaid_rect(s, b->x, b->y, b->w, b->h, mermaid_paint(MERMAID_TONE_GROUP), edge,
                             MAX(thin, 1.25f), radius);
            mermaid_style_apply(&style, frame);
            f32 head = mermaid_label_size(m, b->label).h + m.line_h * 0.5f;
            mermaid_segment(s, b->x, b->y + head, b->x + b->w, b->y + head,
                            frame ? frame->stroke : edge, thin, MERMAID_DASH_NONE);
            MermaidPaint text =
                style.has_color ? mermaid_rgb(style.color) : mermaid_paint(MERMAID_TONE_TEXT);
            mermaid_label_at(s, b->x + b->w * 0.5f, b->y + head * 0.5f, b->label, MERMAID_CENTER,
                             MERMAID_BOLD, text);
            // Regions follow one another along the layers of the composite state.
            const Scope *inner = &r->scopes[b->inner];
            f32 prev_end = -1;
            for (u32 k = 0; k < r->box_count; k++) {
                const Box *region = &r->boxes[k];
                if (region->kind != BOX_REGION || region->scope != b->inner) continue;
                f32 at = inner->across ? region->y : region->x;
                f32 size = inner->across ? region->h : region->w;
                if (prev_end >= 0) {
                    f32 mid = (prev_end + at) * 0.5f;
                    if (inner->across)
                        mermaid_segment(s, b->x, mid, b->x + b->w, mid, edge, thin, MERMAID_DASHED);
                    else
                        mermaid_segment(s, mid, b->y + head, mid, b->y + b->h, edge, thin,
                                        MERMAID_DASHED);
                }
                prev_end = at + size;
            }
        }
}

static void draw_box(MermaidScene *s, const Reader *r, const Box *b, f32 thin) {
    MermaidMetrics m = s->m;
    f32 x = b->x, y = b->y, w = b->w, h = b->h, sw = MAX(thin, 1.25f);
    MermaidPaint page = mermaid_paint(MERMAID_TONE_PAGE), none = mermaid_paint(MERMAID_TONE_NONE);
    MermaidPaint ink = mermaid_paint(MERMAID_TONE_TEXT), edge = mermaid_paint(MERMAID_TONE_EDGE);
    MermaidStyle style = style_of(r, b);
    MermaidPaint text = style.has_color ? mermaid_rgb(style.color) : ink;
    switch (b->kind) {
    case BOX_START:
        mermaid_rect(s, x, y, w, h, ink, none, 0, w * 0.5f);
        break;
    case BOX_END:
        mermaid_rect(s, x, y, w, h, page, ink, sw, w * 0.5f);
        mermaid_rect(s, x + w * 0.22f, y + h * 0.22f, w * 0.56f, h * 0.56f, ink, none, 0,
                     w * 0.28f);
        break;
    case BOX_FORK:
    case BOX_JOIN:
        mermaid_style_apply(&style, mermaid_rect(s, x, y, w, h, ink, none, 0, 1));
        break;
    case BOX_CHOICE: {
        MermaidPoint p[4] = {
            {x + w * 0.5f, y}, {x + w, y + h * 0.5f}, {x + w * 0.5f, y + h}, {x, y + h * 0.5f}};
        mermaid_polygon(s, p, 4, page, none, 0);
        mermaid_style_apply(&style,
                            mermaid_polygon(s, p, 4, mermaid_paint(MERMAID_TONE_NODE), edge, sw));
        break;
    }
    case BOX_NOTE:
        mermaid_rect(s, x, y, w, h, page, none, 0, 0);
        mermaid_rect(s, x, y, w, h, mermaid_paint(MERMAID_TONE_NOTE),
                     mermaid_paint(MERMAID_TONE_DIM), thin, m.line_h * 0.15f);
        mermaid_label_at(s, x + w * 0.5f, y + h * 0.5f, b->label, MERMAID_CENTER, 0, ink);
        break;
    case BOX_STATE: {
        f32 radius = m.line_h * 0.35f;
        mermaid_rect(s, x, y, w, h, page, none, 0, radius);
        MermaidItem *box =
            mermaid_rect(s, x, y, w, h, mermaid_paint(MERMAID_TONE_NODE), edge, sw, radius);
        mermaid_style_apply(&style, box);
        u8 font = style.bold ? MERMAID_BOLD : 0;
        font |= style.italic ? MERMAID_ITALIC : 0;
        if (!b->desc.len) {
            mermaid_label_at(s, x + w * 0.5f, y + h * 0.5f, b->label, MERMAID_CENTER, font, text);
            break;
        }
        f32 pad_y = m.line_h * 0.4f, head = mermaid_label_size(m, b->label).h + 2 * pad_y;
        mermaid_label_at(s, x + w * 0.5f, y + head * 0.5f, b->label, MERMAID_CENTER, font, text);
        mermaid_segment(s, x, y + head, x + w, y + head, box ? box->stroke : edge, thin,
                        MERMAID_DASH_NONE);
        mermaid_label_at(s, x + w * 0.5f, y + (head + h) * 0.5f, b->desc, MERMAID_CENTER, 0, text);
        break;
    }
    default:
        break;
    }
}

bool mermaid_draw_state(MermaidScene *s, const MermaidSource *src) {
    if (src->head.len) {
        return false; // mutate: ignore: a picture of nothing is refused
    }
    Reader r = {.arena = s->arena, .note = -1, .title = src->title};
    r.boxes = arena_alloc_n(s->arena, Box, MAX_BOXES);
    r.scopes = arena_alloc_n(s->arena, Scope, MAX_SCOPES);
    r.links = arena_alloc_n(s->arena, Link, MAX_LINKS);
    r.scope = new_scope(&r, -1);
    for (u32 i = 0; i < src->count; i++)
        if (!read_line(&r, src->lines[i].text))
            return false; // mutate: ignore: a picture of nothing is refused
    if (r.depth || r.note >= 0 || !r.box_count) return false;
    MermaidMetrics m = s->m;
    if (!lay_out(&r, m)) return false;
    f32 thin = MAX(1, roundf(m.line_h / 13));
    u32 deepest = 0;
    for (u32 i = 0; i < r.scope_count; i++) deepest = MAX(deepest, r.scopes[i].depth);
    draw_frames(s, &r, deepest, thin);
    MermaidPaint dim = mermaid_paint(MERMAID_TONE_DIM);
    for (u32 i = 0; i < r.link_count; i++) {
        const Link *l = &r.links[i];
        if (l->n < 2) continue;
        mermaid_link(s, l->p, l->n, MERMAID_MARK_NONE,
                     l->note ? MERMAID_MARK_NONE : MERMAID_MARK_ARROW, dim, thin,
                     l->note ? MERMAID_DASHED : MERMAID_DASH_NONE);
    }
    for (u32 i = 0; i < r.box_count; i++) draw_box(s, &r, &r.boxes[i], thin);
    for (u32 i = 0; i < r.link_count; i++)
        mermaid_label_patch(s, r.links[i].label_x, r.links[i].label_y, r.links[i].label,
                            mermaid_paint(MERMAID_TONE_TEXT));
    mermaid_finish(s, r.title);
    return true;
}
