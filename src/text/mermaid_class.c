// Class diagrams ("classDiagram", "classDiagram-v2"), as Mermaid v11 writes them.
//
// Understood: classes declared with `class Name`, with a body `class Name { ... }` (members
// one per line, `<<annotation>>` lines among them), with a label `class Name["Label"]`, with
// generics `class Name~T~` (shown as Name<T>, nested ones too) and with `:::style`; members
// added with `Name : member`; annotations also as `<<interface>> Name`; a bare `Name`.
// Members keep their visibility (+ - # ~) as written; a member with parentheses is a method,
// shown as `name(params) : ReturnType`; a trailing `$` underlines it (static), a trailing `*`
// sets it in italics (abstract). Relations `A <|-- B`, with every end (<| |> * o < > and the
// lollipop ()) on either side or both, solid `--` or dotted `..`, cardinalities in quotes
// before and after the arrow ("1" --> "*"), a label after a colon. `namespace X { ... }`
// draws a frame around the classes declared in it. `note "text"` and `note for Name "text"`
// (a dashed link to the class), with `\n` or <br> breaking lines. `direction TB|BT|LR|RL`.
// `style Name css`, `classDef a,b css` (also `classDef default`), `cssClass "a,b" name`,
// `class Name:::name`. `click`, `link` and `callback` lines are passed over, as are the
// common title and accessibility lines.
//
// Not understood (refused): namespaces inside namespaces, relations whose ends are not one of
// the above, notes without quotes. Not drawn: the tooltips and links of `click`, which a
// picture cannot follow.
//
// Layout: each class is a box of three compartments, as Mermaid draws it: its annotations
// and its name, bold, centred; its attributes; its methods, left aligned, divided by lines.
// Notes are boxes of their own. The boxes are placed in layers by mermaid_place: each
// namespace's classes on their own, then the diagram with each namespace as one box, its frame.
// Links are drawn along the routes with the marks of their ends; one to a class in a
// namespace from outside it is routed to the frame and then goes in straight, and may cross
// a class in the way. Links between the same two classes are drawn side by side.
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

#define MAX_MEMBERS 1024
#define MAX_ANNOTATIONS 4
#define MAX_REFS 4
#define MAX_DEFS 64
#define MAX_JOINED 4096

enum { BOX_CLASS, BOX_NOTE };

typedef struct Member {
    u32 owner;
    Str text;
    u8 font;
    bool method;
} Member;

// What a node of the graph is, beyond its MermaidNode.
typedef struct Info {
    u8 kind;
    bool labelled; // `class A["Label"]`: generics no longer change the label
    Str annotations[MAX_ANNOTATIONS];
    u32 annotation_count;
    Str refs[MAX_REFS]; // the classDef names given to it
    u32 ref_count;
    Str css; // its style lines, joined
} Info;

typedef struct Rel {
    u8 from_mark, to_mark;
    bool dashed;
    Str from_card, to_card;
} Rel;

typedef struct StyleDef {
    Str name, css;
} StyleDef;

typedef struct Reader {
    Arena *arena;
    MermaidGraph g;
    Info *info;
    Rel *rel;
    Member *members;
    u32 member_count;
    StyleDef defs[MAX_DEFS];
    u32 def_count;
    i32 ns;   // the namespace being read, or -1
    i32 body; // the class whose { } is being read, or -1
    Str title;
} Reader;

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

static void skip_blanks(Str s, usize *at) {
    while (*at < s.len && (s.ptr[*at] == ' ' || s.ptr[*at] == '\t')) (*at)++;
}

static bool starts_at(Str s, usize at, const char *text) {
    usize n = strlen(text);
    // Each of these marks is followed by more on its line: one at its very end is refused
    // whether it is found or not.
    return at + n <= s.len && !memcmp(s.ptr + at, text, n); // mutate: ignore: see above
}

// `~` opens a generic when a name follows it, and closes one otherwise: List~List~int~~ is
// List<List<int>>.
static Str generics(Arena *arena, Str text) {
    if (str_find_char(text, '~') == STR_NPOS) return text;
    char *out = arena_push(arena, text.len, 1);
    for (usize i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (c == '~') c = i + 1 < text.len && is_alnum(text.ptr[i + 1]) ? '<' : '>';
        out[i] = c;
    }
    return (Str){out, text.len};
}

// The end of a generic that starts with the `~` at `at`, past its closing `~`; 0 when it
// does not close on the line.
static usize generic_end(Str s, usize at) {
    i32 open = 0;
    for (usize i = at; i < s.len; i++) {
        if (s.ptr[i] != '~') continue;
        if (i + 1 < s.len && is_alnum(s.ptr[i + 1]))
            open++;
        else if (--open == 0)
            return i + 1;
        if (open <= 0) return 0;
    }
    return 0;
}

// A class name where `at` is: letters, digits, _, and - or . between them, or a name in
// backquotes; then a generic. False when there is none.
static bool read_name(Str s, usize *at, Str *id, Str *generic) {
    skip_blanks(s, at);
    usize i = *at;
    *generic = (Str){0};
    if (i < s.len && s.ptr[i] == '`') {
        usize close = str_find_char(str_sub(s, i + 1, s.len), '`');
        if (close == STR_NPOS || close == 0) return false;
        *id = str_sub(s, i + 1, i + 1 + close);
        *at = i + close + 2;
        return true;
    }
    while (i < s.len) {
        char c = s.ptr[i];
        bool joiner = (c == '-' || c == '.') && i > *at && i + 1 < s.len && is_alnum(s.ptr[i + 1]);
        if (!is_alnum(c) && !joiner) break;
        i++;
    }
    if (i == *at) return false;
    *id = str_sub(s, *at, i);
    if (i < s.len && s.ptr[i] == '~') {
        usize end = generic_end(s, i);
        if (!end) return false;
        *generic = str_sub(s, i, end);
        i = end;
    }
    *at = i;
    return true;
}

static i32 class_node(Reader *r, Str id) {
    u32 before = r->g.node_count;
    i32 at = mermaid_graph_node(r->arena, &r->g, id);
    if ((u32)at == before) {
        r->g.nodes[at].cluster = r->ns;
        r->info[at] = (Info){.kind = BOX_CLASS};
    }
    return at;
}

// A class named in a statement: made if new, and its generic shown when it has no label.
static i32 named_class(Reader *r, Str id, Str generic) {
    i32 at = class_node(r, id);
    if (at >= 0 && generic.len && !r->info[at].labelled)
        r->g.nodes[at].label = generics(r->arena, str_concat(r->arena, id, generic));
    return at;
}

// --- members ----------------------------------------------------------------------------------

static bool add_annotation(Reader *r, u32 node, Str text) {
    Info *info = &r->info[node];
    Str inner = str_trim(str_sub(text, 2, text.len - 2));
    if (!inner.len) return false;
    if (info->annotation_count < MAX_ANNOTATIONS)
        info->annotations[info->annotation_count++] =
            str_fmt(r->arena, "«%.*s»", STR_ARG(mermaid_label(r->arena, inner)));
    return true;
}

static bool is_annotation(Str text) {
    return text.len > 4 && str_starts_with(text, S("<<")) && str_ends_with(text, S(">>"));
}

// One member of a class as written: an attribute, or a method when it has parentheses.
static bool add_member(Reader *r, u32 node, Str raw) {
    raw = str_trim(raw);
    if (!raw.len) return true;
    if (is_annotation(raw)) return add_annotation(r, node, raw);
    if (r->member_count >= MAX_MEMBERS) return false;
    Member m = {.owner = node};
    char last = raw.ptr[raw.len - 1];
    if (last == '$' || last == '*') {
        m.font = last == '$' ? MERMAID_UNDERLINE : MERMAID_ITALIC;
        raw = str_trim(str_sub(raw, 0, raw.len - 1));
    }
    // The visibility stays as written, and is no generic.
    Str vis = {0};
    if (raw.len && strchr("+-#~", raw.ptr[0])) {
        vis = str_sub(raw, 0, 1);
        raw = str_sub(raw, 1, raw.len);
    }
    // A method: the first `(` and the last `)` after it.
    usize open = str_find_char(raw, '('), close = STR_NPOS;
    for (usize i = raw.len; open != STR_NPOS && i-- > open;)
        if (raw.ptr[i] == ')') {
            close = i;
            break;
        }
    Str text;
    if (close != STR_NPOS) {
        m.method = true;
        Str name = str_sub(raw, 0, open), params = str_sub(raw, open + 1, close);
        Str ret = str_sub(raw, close + 1, raw.len);
        // The classifier may also come right after the parentheses: `count()$ int`.
        if (ret.len && (ret.ptr[0] == '$' || ret.ptr[0] == '*')) {
            m.font = ret.ptr[0] == '$' ? MERMAID_UNDERLINE : MERMAID_ITALIC;
            ret = str_sub(ret, 1, ret.len);
        }
        ret = str_trim(ret);
        text = ret.len ? str_fmt(r->arena, "%.*s(%.*s) : %.*s", STR_ARG(name), STR_ARG(params),
                                 STR_ARG(ret))
                       : str_fmt(r->arena, "%.*s(%.*s)", STR_ARG(name), STR_ARG(params));
    } else {
        text = raw;
    }
    Str shown = str_concat(r->arena, vis, generics(r->arena, mermaid_label(r->arena, text)));
    // A member is one line.
    for (usize i = 0; i < shown.len; i++)
        if (shown.ptr[i] == '\n') ((char *)shown.ptr)[i] = ' ';
    m.text = shown;
    r->members[r->member_count++] = m;
    return true;
}

// --- styles -----------------------------------------------------------------------------------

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

static void add_ref(Reader *r, u32 node, Str name) {
    Info *info = &r->info[node];
    if (name.len && info->ref_count < MAX_REFS) info->refs[info->ref_count++] = name;
}

static void read_def(const Reader *r, Str name, MermaidStyle *style) {
    for (u32 i = 0; i < r->def_count; i++)
        if (str_eq(r->defs[i].name, name)) mermaid_style_read(r->defs[i].css, style);
}

static MermaidStyle style_of(const Reader *r, u32 node) {
    MermaidStyle style = {0};
    read_def(r, S("default"), &style);
    const Info *info = &r->info[node];
    for (u32 i = 0; i < info->ref_count; i++) read_def(r, info->refs[i], &style);
    mermaid_style_read(info->css, &style);
    return style;
}

// --- statements -------------------------------------------------------------------------------

// The end of a relation where `at` is: <| * o < () before the line, |> * o > () after it.
static u8 left_end(Str s, usize *at) {
    static const struct {
        const char *text;
        u8 mark;
    } k_left[] = {{"<|", MERMAID_MARK_TRIANGLE},
                  {"()", MERMAID_MARK_CIRCLE},
                  {"*", MERMAID_MARK_DIAMOND},
                  {"o", MERMAID_MARK_DIAMOND_OPEN},
                  {"<", MERMAID_MARK_ARROW}};
    for (usize k = 0; k < ARRAY_LEN(k_left); k++)
        if (starts_at(s, *at, k_left[k].text)) {
            *at += strlen(k_left[k].text);
            return k_left[k].mark;
        }
    return MERMAID_MARK_NONE; // mutate: ignore: which is 0
}

static u8 right_end(Str s, usize *at) {
    static const struct {
        const char *text;
        u8 mark;
    } k_right[] = {{"|>", MERMAID_MARK_TRIANGLE},
                   {"()", MERMAID_MARK_CIRCLE},
                   {"*", MERMAID_MARK_DIAMOND},
                   {"o", MERMAID_MARK_DIAMOND_OPEN},
                   {">", MERMAID_MARK_ARROW}};
    for (usize k = 0; k < ARRAY_LEN(k_right); k++) {
        usize n = strlen(k_right[k].text);
        // An o followed by a name is the name's.
        if (k == 3 && *at + 1 < s.len && is_alnum(s.ptr[*at + 1])) continue;
        if (starts_at(s, *at, k_right[k].text)) {
            *at += n;
            return k_right[k].mark;
        }
    }
    return MERMAID_MARK_NONE;
}

static bool read_arrow(Str s, usize *at, Rel *rel) {
    usize i = *at;
    rel->from_mark = left_end(s, &i);
    if (starts_at(s, i, "--"))
        rel->dashed = false;
    else if (starts_at(s, i, ".."))
        rel->dashed = true;
    else
        return false;
    i += 2;
    rel->to_mark = right_end(s, &i);
    *at = i;
    return true;
}

// A cardinality in quotes where `at` is, or nothing.
static bool read_card(Reader *r, Str s, usize *at, Str *card) {
    skip_blanks(s, at);
    if (*at >= s.len || s.ptr[*at] != '"') return true;
    usize close = str_find_char(str_sub(s, *at + 1, s.len), '"');
    if (close == STR_NPOS) return false;
    *card = mermaid_label(r->arena, str_sub(s, *at + 1, *at + 1 + close));
    *at += close + 2;
    return true;
}

// `A "1" *-- "many" B : label`. 0 when the line is no relation, -1 when it is a broken one.
static int read_relation(Reader *r, Str line) {
    usize at = 0;
    Str a, b, ga, gb;
    if (!read_name(line, &at, &a, &ga)) return 0;
    Rel rel = {0}; // mutate: ignore: the marks are read into, the cardinalities stay empty
    if (!read_card(r, line, &at, &rel.from_card)) return 0;
    skip_blanks(line, &at);
    if (!read_arrow(line, &at, &rel)) return 0;
    if (!read_card(r, line, &at, &rel.to_card)) return -1;
    if (!read_name(line, &at, &b, &gb)) return -1;
    skip_blanks(line, &at);
    Str label = {0};
    if (at < line.len) {
        if (line.ptr[at] != ':') return -1;
        label = mermaid_label(r->arena, mermaid_rest(line, at + 1));
    }
    i32 from = named_class(r, a, ga), to = named_class(r, b, gb);
    // -1 reaches the graph as an index past every node, which it refuses as well.
    if (from < 0 || to < 0 || !mermaid_graph_edge(&r->g, (u32)from, (u32)to)) { // mutate: ignore
        return -1;
    }
    MermaidEdge *e = &r->g.edges[r->g.edge_count - 1];
    e->head = e->tail = MERMAID_END_NONE;
    e->label = label;
    r->rel[r->g.edge_count - 1] = rel;
    return 1;
}

// `class Name~T~["Label"]:::style {`.
static bool read_class(Reader *r, Str line) {
    usize at = 0;
    Str id, generic;
    if (!read_name(line, &at, &id, &generic)) return false;
    i32 node = named_class(r, id, generic);
    if (node < 0) return false;
    // Declared in a namespace: it belongs there, wherever it was named first.
    if (r->ns >= 0) r->g.nodes[node].cluster = r->ns;
    if (starts_at(line, at, "[\"")) {
        usize close = str_find(str_sub(line, at + 2, line.len), S("\"]"));
        if (close == STR_NPOS) return false;
        r->g.nodes[node].label = mermaid_label(r->arena, str_sub(line, at + 2, at + 2 + close));
        r->info[node].labelled = true;
        at += close + 4;
    }
    if (starts_at(line, at, ":::")) {
        at += 3;
        Str name, unused;
        if (!read_name(line, &at, &name, &unused)) return false;
        add_ref(r, (u32)node, name);
    }
    Str rest = mermaid_rest(line, at);
    if (!rest.len) return true;
    if (rest.ptr[0] != '{') return false;
    rest = mermaid_rest(rest, 1);
    bool closed = rest.len && rest.ptr[rest.len - 1] == '}';
    if (closed) rest = str_trim(str_sub(rest, 0, rest.len - 1));
    if (!add_member(r, (u32)node, rest)) return false;
    if (!closed) r->body = node;
    return true;
}

// A note's text, in quotes; `\n` breaks it as <br> does.
static bool note_text(Reader *r, Str quoted, Str *out) {
    if (quoted.len < 2 || quoted.ptr[0] != '"' || quoted.ptr[quoted.len - 1] != '"') return false;
    Str inner = str_sub(quoted, 1, quoted.len - 1);
    char *buf = arena_push(r->arena, inner.len * 2 + 1, 1);
    usize n = 0;
    for (usize i = 0; i < inner.len; i++) {
        if (inner.ptr[i] == '\\' && i + 1 < inner.len && inner.ptr[i + 1] == 'n') {
            memcpy(buf + n, "<br>", 4);
            n += 4;
            i++;
            continue;
        }
        buf[n++] = inner.ptr[i];
    }
    *out = mermaid_label(r->arena, (Str){buf, n});
    return true;
}

static bool read_note(Reader *r, Str rest) {
    Str target = {0};
    if (mermaid_word(rest, "for", NULL)) {
        usize at = 3;
        Str generic;
        if (!read_name(rest, &at, &target, &generic)) return false;
        rest = mermaid_rest(rest, at);
    }
    Str text;
    if (!note_text(r, rest, &text)) return false;
    Str id = str_fmt(r->arena, "\x01note%u", r->g.node_count);
    i32 note = mermaid_graph_node(r->arena, &r->g, id);
    if (note < 0) return false;
    r->g.nodes[note].label = text;
    r->g.nodes[note].cluster = -1;
    r->info[note] = (Info){.kind = BOX_NOTE};
    if (!target.len) return true;
    i32 to = class_node(r, target);
    if (to < 0 || !mermaid_graph_edge(&r->g, (u32)note, (u32)to)) return false;
    MermaidEdge *e = &r->g.edges[r->g.edge_count - 1];
    e->head = MERMAID_END_NONE;
    r->rel[r->g.edge_count - 1] = (Rel){.dashed = true};
    return true;
}

// "a,b" or a,b: the classes named, each given a classDef name.
static bool give_class(Reader *r, Str list, Str name) {
    if (list.len >= 2 && list.ptr[0] == '"' && list.ptr[list.len - 1] == '"')
        list = str_sub(list, 1, list.len - 1);
    while (list.len) {
        usize comma = str_find_char(list, ',');
        Str id = str_trim(comma == STR_NPOS ? list : str_sub(list, 0, comma));
        list = comma == STR_NPOS ? (Str){0} : str_sub(list, comma + 1, list.len);
        if (!id.len) continue;
        i32 node = class_node(r, id);
        if (node < 0) return false;
        add_ref(r, (u32)node, name);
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
        return add_member(r, (u32)r->body, line);
    }
    if (str_eq(line, S("}"))) {
        if (r->ns < 0) return false;
        r->ns = -1;
        return true;
    }
    if (mermaid_common_line(line, &r->title)) return true;
    if (mermaid_word(line, "direction", NULL)) return read_direction(&r->g, mermaid_rest(line, 9));
    if (mermaid_word(line, "click", NULL) || mermaid_word(line, "link", NULL) ||
        mermaid_word(line, "callback", NULL))
        return true;
    if (mermaid_word(line, "namespace", NULL)) {
        Str rest = mermaid_rest(line, 9);
        if (r->ns >= 0 || !str_ends_with(rest, S("{")) ||
            r->g.cluster_count >= MERMAID_MAX_CLUSTERS)
            return false;
        Str name = str_trim(str_sub(rest, 0, rest.len - 1));
        if (!name.len) return false;
        name = mermaid_label(r->arena, name);
        r->g.clusters[r->g.cluster_count] = (MermaidCluster){name, name, -1};
        r->ns = (i32)r->g.cluster_count++;
        return true;
    }
    if (mermaid_word(line, "note", NULL)) return read_note(r, mermaid_rest(line, 4));
    if (mermaid_word(line, "classDef", NULL)) {
        Str names, css;
        if (!mermaid_split(mermaid_rest(line, 8), S(" "), &names, &css)) return false;
        return add_def(r, names, css);
    }
    if (mermaid_word(line, "cssClass", NULL)) {
        Str rest = mermaid_rest(line, 8), list, name;
        usize at = rest.len && rest.ptr[0] == '"' ? str_find_char(str_sub(rest, 1, rest.len), '"')
                                                  : str_find_char(rest, ' ');
        if (at == STR_NPOS) return false;
        if (rest.ptr[0] == '"') at += 2;
        list = str_sub(rest, 0, at), name = mermaid_rest(rest, at);
        if (!name.len) return false;
        return give_class(r, list, name);
    }
    if (mermaid_word(line, "style", NULL)) {
        Str id, css;
        if (!mermaid_split(mermaid_rest(line, 5), S(" "), &id, &css)) return false;
        i32 node = class_node(r, id);
        if (node < 0) return false;
        Info *info = &r->info[node];
        info->css = join(r->arena, info->css, ',', css);
        return true;
    }
    if (mermaid_word(line, "class", NULL)) return read_class(r, mermaid_rest(line, 5));
    usize close = str_starts_with(line, S("<<")) ? str_find(line, S(">>")) : STR_NPOS;
    if (close != STR_NPOS) {
        Str id = mermaid_rest(line, close + 2);
        i32 node = id.len ? class_node(r, id) : -1;
        return node >= 0 && add_annotation(r, (u32)node, str_sub(line, 0, close + 2));
    }
    int rel = read_relation(r, line);
    if (rel) return rel > 0;
    // `Name : member`, or a class alone.
    usize at = 0;
    Str id, generic;
    if (!read_name(line, &at, &id, &generic)) return false;
    i32 node = named_class(r, id, generic);
    if (node < 0) return false;
    Str rest = mermaid_rest(line, at);
    if (!rest.len) return true;
    if (str_starts_with(rest, S(":::"))) {
        at = 3;
        Str name, unused;
        if (!read_name(rest, &at, &name, &unused) || at != rest.len) return false;
        add_ref(r, (u32)node, name);
        return true;
    }
    if (rest.ptr[0] != ':') return false;
    return add_member(r, (u32)node, mermaid_rest(rest, 1));
}

// --- the picture ------------------------------------------------------------------------------

typedef struct Parts {
    f32 head, attrs, methods; // the heights of the three compartments
} Parts;

static Parts measure(Reader *r, u32 node, MermaidMetrics m) {
    MermaidNode *n = &r->g.nodes[node];
    const Info *info = &r->info[node];
    f32 pad_x = m.cell_w * 1.2f, pad_y = m.line_h * 0.3f;
    MermaidSize name = mermaid_label_size(m, n->label);
    f32 w = name.w;
    if (info->kind == BOX_NOTE) {
        n->w = MAX(name.w, m.cell_w * 4) + 2 * pad_x;
        n->h = name.h + 2 * pad_y;
        return (Parts){n->h, 0, 0}; // mutate: ignore: a note has no compartments to draw
    }
    for (u32 i = 0; i < info->annotation_count; i++)
        w = MAX(w, mermaid_text_width(m, info->annotations[i]));
    u32 attrs = 0, methods = 0;
    for (u32 i = 0; i < r->member_count; i++) {
        if (r->members[i].owner != node) continue;
        w = MAX(w, mermaid_text_width(m, r->members[i].text));
        attrs += !r->members[i].method;
        methods += r->members[i].method;
    }
    Parts p = {(f32)info->annotation_count * m.line_h + name.h + 2 * pad_y,
               (f32)attrs * m.line_h + 2 * pad_y, (f32)methods * m.line_h + 2 * pad_y};
    n->w = MAX(w, m.cell_w * 6) + 2 * pad_x;
    n->h = p.head + p.attrs + p.methods;
    return p;
}

static void draw_class(MermaidScene *s, Reader *r, u32 node, Parts parts, f32 thin) {
    MermaidMetrics m = s->m;
    const MermaidNode *n = &r->g.nodes[node];
    const Info *info = &r->info[node];
    MermaidStyle style = style_of(r, node);
    f32 x = n->x, y = n->y, w = n->w, sw = MAX(thin, 1.25f);
    f32 pad_x = m.cell_w * 1.2f, pad_y = m.line_h * 0.3f;
    MermaidPaint none = mermaid_paint(MERMAID_TONE_NONE);
    MermaidPaint text =
        style.has_color ? mermaid_rgb(style.color) : mermaid_paint(MERMAID_TONE_TEXT);
    bool note = info->kind == BOX_NOTE;
    mermaid_rect(s, x, y, w, n->h, mermaid_paint(MERMAID_TONE_PAGE), none, 0, 0);
    MermaidItem *box =
        mermaid_rect(s, x, y, w, n->h, mermaid_paint(note ? MERMAID_TONE_NOTE : MERMAID_TONE_NODE),
                     mermaid_paint(note ? MERMAID_TONE_DIM : MERMAID_TONE_EDGE), sw,
                     note ? m.line_h * 0.15f : 0);
    mermaid_style_apply(&style, box);
    MermaidPaint stroke = box ? box->stroke : mermaid_paint(MERMAID_TONE_EDGE);
    if (note) {
        mermaid_label_at(s, x + w * 0.5f, y + n->h * 0.5f, n->label, MERMAID_CENTER, 0, text);
        return;
    }
    f32 pen = y + pad_y;
    for (u32 i = 0; i < info->annotation_count; i++, pen += m.line_h)
        mermaid_text(s, x + w * 0.5f, pen, info->annotations[i], MERMAID_CENTER, 0, text);
    MermaidSize name = mermaid_label_size(m, n->label);
    mermaid_label_at(s, x + w * 0.5f, pen + name.h * 0.5f, n->label, MERMAID_CENTER,
                     MERMAID_BOLD | (style.italic ? MERMAID_ITALIC : 0), text);
    f32 attrs_y = y + parts.head, methods_y = attrs_y + parts.attrs;
    mermaid_segment(s, x, attrs_y, x + w, attrs_y, stroke, thin, MERMAID_DASH_NONE);
    mermaid_segment(s, x, methods_y, x + w, methods_y, stroke, thin, MERMAID_DASH_NONE);
    f32 attr_pen = attrs_y + pad_y, method_pen = methods_y + pad_y;
    for (u32 i = 0; i < r->member_count; i++) {
        const Member *mb = &r->members[i];
        if (mb->owner != node) continue;
        f32 *at = mb->method ? &method_pen : &attr_pen;
        mermaid_text(s, x + pad_x, *at, mb->text, MERMAID_LEFT, mb->font, text);
        *at += m.line_h;
    }
}

// A cardinality beside the end of a link at p[0], coming from p[1]: past the mark, to the side.
static void draw_card(MermaidScene *s, MermaidPoint end, MermaidPoint toward, Str card) {
    if (!card.len) return;
    MermaidMetrics m = s->m;
    f32 dx = toward.x - end.x, dy = toward.y - end.y, len = sqrtf(dx * dx + dy * dy);
    if (len < 1e-3f) return;
    dx /= len, dy /= len;
    MermaidSize size = mermaid_label_size(m, card);
    f32 along = MIN(m.line_h * 1.6f, len * 0.5f);
    f32 nx = -dy, ny = dx;
    f32 side = fabsf(nx) * (size.w * 0.5f + m.cell_w * 0.6f) + fabsf(ny) * (size.h * 0.5f + 2);
    f32 cx = end.x + dx * along + nx * side, cy = end.y + dy * along + ny * side;
    mermaid_label_at(s, cx, cy, card, MERMAID_CENTER, 0, mermaid_paint(MERMAID_TONE_TEXT));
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

// --- layout -----------------------------------------------------------------------------------

#define ROUTE_POINTS (MERMAID_POINTS + 2)

// A link as drawn: its corners and where its label goes.
typedef struct Route {
    MermaidPoint p[ROUTE_POINTS];
    u32 n;
    f32 label_x, label_y;
} Route;

// A namespace's frame, which is a box of the graph around it.
typedef struct Frame {
    f32 x, y, w, h;
    f32 content_x, content_y; // where what it holds starts, from x and y
    bool any;
} Frame;

// Places the boxes of a namespace, or of the diagram (cluster -1), with the links between
// them, and keeps the routes of those links. Each box's place in `sub` goes in `local`.
static void place_part(const Reader *r, MermaidGraph *sub, i32 cluster, MermaidMetrics m,
                       const Frame *frames, Route *routes, u32 *local) {
    const MermaidGraph *g = &r->g;
    sub->node_count = sub->edge_count = 0;
    sub->across = g->across, sub->reversed = g->reversed;
    // A namespace's own boxes, or, for the diagram, the boxes outside namespaces and one box
    // for each namespace.
    for (u32 i = 0; i < g->node_count; i++) {
        const MermaidNode *n = &g->nodes[i];
        if (n->cluster != cluster) continue;
        local[i] = sub->node_count;
        sub->nodes[sub->node_count++] = (MermaidNode){.w = n->w, .h = n->h, .cluster = -1};
    }
    if (cluster < 0)
        for (u32 c = 0; c < g->cluster_count; c++) {
            if (!frames[c].any) continue;
            for (u32 i = 0; i < g->node_count; i++)
                if (g->nodes[i].cluster == (i32)c) local[i] = sub->node_count;
            sub->nodes[sub->node_count++] =
                (MermaidNode){.w = frames[c].w, .h = frames[c].h, .cluster = -1};
        }
    if (!sub->node_count) return;
    u32 edge_of[MERMAID_MAX_EDGES];
    for (u32 e = 0; e < g->edge_count; e++) {
        const MermaidEdge *edge = &g->edges[e];
        i32 a = g->nodes[edge->from].cluster, b = g->nodes[edge->to].cluster;
        // Inside a namespace when both ends are in it, else in the diagram.
        bool here = cluster >= 0 ? a == cluster && b == cluster : a < 0 || a != b;
        if (!here) continue;
        edge_of[sub->edge_count] = e;
        sub->edges[sub->edge_count++] =
            (MermaidEdge){.from = local[edge->from], .to = local[edge->to], .span = 1};
    }
    mermaid_place(sub, layer_gap(&r->g, m));
    spread_ends(sub, m);
    for (u32 e = 0; e < sub->edge_count; e++) {
        Route *route = &routes[edge_of[e]];
        route->n = mermaid_edge_points(&sub->edges[e], route->p);
        route->label_x = sub->edges[e].label_x, route->label_y = sub->edges[e].label_y;
    }
}

// A link laid out to a namespace's frame goes on, straight, to its class: from the room it
// comes through, across to the class's middle and into its side.
static void go_inside(Route *route, const MermaidNode *end, bool across, bool at_start) {
    if (route->n < 2 || route->n + 1 > ROUTE_POINTS) return;
    MermaidPoint *p = route->p;
    u32 n = route->n;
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
    route->n = n + 1;
}

// Each namespace laid out on its own, then the diagram with each namespace as one box; what
// a namespace holds is then moved into its frame.
static void lay_out(Reader *r, MermaidMetrics m, Frame *frames, Route *routes) {
    MermaidGraph *g = &r->g;
    MermaidGraph sub;
    mermaid_graph_init(r->arena, &sub);
    u32 *local = arena_alloc_n(r->arena, u32, MERMAID_MAX_NODES);
    f32 pad = m.gap * 0.5f, title = m.line_h * 1.4f;
    for (u32 c = 0; c < g->cluster_count; c++) {
        Frame *f = &frames[c];
        place_part(r, &sub, (i32)c, m, frames, routes, local);
        *f = (Frame){0};
        if (!sub.node_count) continue;
        f->any = true;
        f32 title_w = mermaid_text_width(m, g->clusters[c].title) + 2 * pad;
        f->w = MAX(sub.width + 2 * pad, title_w);
        f->h = sub.height + 2 * pad + title;
        f->content_x = (f->w - sub.width) * 0.5f, f->content_y = pad + title;
        for (u32 i = 0; i < g->node_count; i++)
            if (g->nodes[i].cluster == (i32)c)
                g->nodes[i].x = sub.nodes[local[i]].x, g->nodes[i].y = sub.nodes[local[i]].y;
    }
    place_part(r, &sub, -1, m, frames, routes, local);
    for (u32 i = 0; i < g->node_count; i++) {
        MermaidNode *n = &g->nodes[i];
        const MermaidNode *placed = &sub.nodes[local[i]];
        if (n->cluster < 0) {
            n->x = placed->x, n->y = placed->y;
            continue;
        }
        Frame *f = &frames[n->cluster];
        f->x = placed->x, f->y = placed->y;
        n->x += f->x + f->content_x, n->y += f->y + f->content_y;
    }
    for (u32 e = 0; e < g->edge_count; e++) {
        const MermaidEdge *edge = &g->edges[e];
        i32 a = g->nodes[edge->from].cluster, b = g->nodes[edge->to].cluster;
        Route *route = &routes[e];
        if (a >= 0 && a == b) {
            const Frame *f = &frames[a];
            for (u32 k = 0; k < route->n; k++)
                route->p[k].x += f->x + f->content_x, route->p[k].y += f->y + f->content_y;
            route->label_x += f->x + f->content_x, route->label_y += f->y + f->content_y;
            continue;
        }
        if (a >= 0) go_inside(route, &g->nodes[edge->from], g->across, true);
        if (b >= 0) go_inside(route, &g->nodes[edge->to], g->across, false);
    }
}

static void draw_frames(MermaidScene *s, const MermaidGraph *g, const Frame *frames, f32 thin) {
    MermaidMetrics m = s->m;
    for (u32 c = 0; c < g->cluster_count; c++) {
        const Frame *f = &frames[c];
        if (!f->any) continue;
        mermaid_rect(s, f->x, f->y, f->w, f->h, mermaid_paint(MERMAID_TONE_GROUP),
                     mermaid_paint(MERMAID_TONE_GRID), thin, m.line_h * 0.2f);
        mermaid_text(s, f->x + f->w * 0.5f, f->y + m.gap * 0.5f, g->clusters[c].title,
                     MERMAID_CENTER, MERMAID_BOLD, mermaid_paint(MERMAID_TONE_TEXT));
    }
}

bool mermaid_draw_class(MermaidScene *s, const MermaidSource *src) {
    if (src->head.len) {
        return false; // mutate: ignore: a picture of nothing is refused
    }
    Reader r = {.arena = s->arena, .ns = -1, .body = -1, .title = src->title};
    mermaid_graph_init(s->arena, &r.g);
    r.g.clusters = arena_alloc_n(s->arena, MermaidCluster, MERMAID_MAX_CLUSTERS);
    r.info = arena_alloc_n(s->arena, Info, MERMAID_MAX_NODES);
    r.rel = arena_alloc_n(s->arena, Rel, MERMAID_MAX_EDGES);
    r.members = arena_alloc_n(s->arena, Member, MAX_MEMBERS);
    for (u32 i = 0; i < src->count; i++)
        if (!read_line(&r, src->lines[i].text))
            return false; // mutate: ignore: a picture of nothing is refused
    if (r.body >= 0 || r.ns >= 0 || !r.g.node_count) {
        return false; // mutate: ignore: a picture of nothing is refused
    }
    MermaidMetrics m = s->m;
    Parts *parts = arena_alloc_n(s->arena, Parts, r.g.node_count);
    for (u32 i = 0; i < r.g.node_count; i++) parts[i] = measure(&r, i, m);
    Frame frames[MERMAID_MAX_CLUSTERS];
    Route *routes = arena_alloc_n(s->arena, Route, MERMAID_MAX_EDGES);
    lay_out(&r, m, frames, routes);
    f32 thin = MAX(1, roundf(m.line_h / 13));
    draw_frames(s, &r.g, frames, thin);
    MermaidPaint dim = mermaid_paint(MERMAID_TONE_DIM);
    for (u32 i = 0; i < r.g.edge_count; i++) {
        const Rel *rel = &r.rel[i];
        mermaid_link(s, routes[i].p, routes[i].n, rel->from_mark, rel->to_mark, dim, thin,
                     rel->dashed ? MERMAID_DASHED : MERMAID_DASH_NONE);
    }
    for (u32 i = 0; i < r.g.node_count; i++) draw_class(s, &r, i, parts[i], thin);
    MermaidPaint text = mermaid_paint(MERMAID_TONE_TEXT);
    for (u32 i = 0; i < r.g.edge_count; i++) {
        const Route *route = &routes[i];
        if (route->n < 2) continue;
        draw_card(s, route->p[0], route->p[1], r.rel[i].from_card);
        draw_card(s, route->p[route->n - 1], route->p[route->n - 2], r.rel[i].to_card);
        mermaid_label_patch(s, route->label_x, route->label_y, r.g.edges[i].label, text);
    }
    mermaid_finish(s, r.title);
    return true;
}
