// C4 diagrams ("C4Context", "C4Container", "C4Component", "C4Dynamic", "C4Deployment"):
// people, systems, containers and components, in boundaries, and the relations between them.
//
// Understood: `title`; the elements Person, System, SystemDb, SystemQueue, Container,
// ContainerDb, ContainerQueue, Component, ComponentDb, ComponentQueue and each one's _Ext,
// with their arguments in order (alias, label, then descr for people and systems, techn and
// descr for containers and components, then sprite, tags, link) or named (`$descr="..."`,
// `$techn=`, `$sprite=`, `$tags=`, `$link=`; sprites, tags and links are read and not shown);
// the boundaries Boundary(alias, label, type), Enterprise_Boundary, System_Boundary,
// Container_Boundary(alias, label) and the deployment nodes Deployment_Node, Node, Node_L,
// Node_R(alias, label, type, descr), each opening a `{ ... }` on its line or the next;
// the relations Rel, BiRel, Rel_Up/Rel_U, Rel_Down/Rel_D, Rel_Left/Rel_L, Rel_Right/Rel_R
// (drawn as Rel: Mermaid does not use the direction either), Rel_Back (the arrow at its
// start) with (from, to, label, techn), and RelIndex(index, from, to, label, techn), whose
// index is not shown, as in Mermaid; UpdateElementStyle (and UpdateBoundaryStyle) with
// $bgColor, $fontColor and $borderColor, UpdateRelStyle with $textColor, $lineColor,
// $offsetX and $offsetY, UpdateLayoutConfig with $c4ShapeInRow and $c4BoundaryInRow. The
// layout and legend statements of C4-PlantUML (LAYOUT_TOP_DOWN(), SHOW_LEGEND()...) and the
// tag statements (AddElementTag...) are passed over, as are the other arguments of the style
// statements (shadowing, shape, sprites, legends). Refused: an unknown statement, a relation
// or style naming an alias that is not declared, aliases declared twice, more arguments than
// a statement has, a `}` without a boundary or a boundary left open, nesting deeper than 16,
// more than 300 elements, boundaries or relations.
//
// Layout as Mermaid's: in each boundary (and in the diagram itself) its elements first, in
// rows of c4ShapeInRow (4), then its boundaries under them, in rows of c4BoundaryInRow (2),
// each boundary as large as what it holds. Elements are all as wide; their texts are wrapped:
// the stereotype (<<container>>...), the label in bold, the technology in brackets and the
// description. People have a head and shoulders, databases are cylinders, queues lie on their
// side. Relations are straight lines from the edge of one box to the edge of the other, their
// label and technology at the middle.
#include "text/mermaid_draw.h"

#include "base/grapheme.h"

#include <math.h>
#include <string.h>

#define MAX_ELEMENTS 300
#define MAX_BOUNDARIES 300
#define MAX_RELS 300
#define MAX_DEPTH 16
#define MAX_ARGS 12
#define MAX_LINES 10
#define PI_F 3.14159265f

typedef enum Base { BASE_PERSON, BASE_SYSTEM, BASE_CONTAINER, BASE_COMPONENT } Base;
typedef enum Form { FORM_PLAIN, FORM_DB, FORM_QUEUE } Form;
typedef enum RelKind { REL_FORWARD, REL_BOTH, REL_BACK } RelKind;

// Colors a style statement gave: bit 1 background, 2 text, 4 border.
typedef struct Colors {
    u8 set;
    u32 bg, font, border;
} Colors;

typedef struct Element {
    Str alias, label, techn, descr;
    u8 base, form;
    bool ext;
    i32 boundary; // -1: the diagram itself
    Colors colors;
    f32 x, y, w, h;
} Element;

typedef struct Boundary {
    Str alias, label, type, descr;
    i32 parent;
    Colors colors;
    f32 x, y, w, h;
    f32 head, head_w; // the height of its head, and the width its texts are wrapped at
} Boundary;

// An end of a relation: an element (index >= 0) or a boundary (-1 - index).
typedef struct Rel {
    Str from_alias, to_alias, label, techn;
    i32 from, to;
    u8 kind; // RelKind
    bool has_text, has_line;
    u32 text, line;
    f32 dx, dy;
} Rel;

typedef struct C4 {
    Element elements[MAX_ELEMENTS];
    Boundary boundaries[MAX_BOUNDARIES];
    Rel rels[MAX_RELS];
    u32 element_count, boundary_count, rel_count;
    u32 shapes_in_row, boundaries_in_row;
    Str title;
} C4;

// The arguments of a statement: in order, and named ($key=value).
typedef struct Args {
    Str pos[MAX_ARGS], keys[MAX_ARGS], values[MAX_ARGS];
    u32 npos, nnamed;
} Args;

static const char *const k_person_fields[] = {"alias", "label", "descr", "sprite",
                                              "tags",  "link",  NULL};
static const char *const k_container_fields[] = {"alias",  "label", "techn", "descr",
                                                 "sprite", "tags",  "link",  NULL};
static const char *const k_boundary_fields[] = {"alias", "label", "type", "tags", "link", NULL};
static const char *const k_named_boundary_fields[] = {"alias", "label", "tags", "link", NULL};
static const char *const k_node_fields[] = {"alias",  "label", "type", "descr",
                                            "sprite", "tags",  "link", NULL};
static const char *const k_rel_fields[] = {"from",   "to",   "label", "techn", "descr",
                                           "sprite", "tags", "link",  NULL};
static const char *const k_rel_index_fields[] = {"index", "from", "to",   "label",
                                                 "techn", "tags", "link", NULL};
static const char *const k_element_style_fields[] = {
    "elementName", "bgColor", "fontColor",  "borderColor",  "shadowing", "shape",
    "sprite",      "techn",   "legendText", "legendSprite", NULL};
static const char *const k_rel_style_fields[] = {"from",    "to",      "textColor", "lineColor",
                                                 "offsetX", "offsetY", NULL};
static const char *const k_layout_fields[] = {"c4ShapeInRow", "c4BoundaryInRow", NULL};

static const struct {
    const char *name;
    Base base;
    Form form;
    bool ext;
} k_elements[] = {
    {"Person", BASE_PERSON, FORM_PLAIN, false},
    {"Person_Ext", BASE_PERSON, FORM_PLAIN, true},
    {"System", BASE_SYSTEM, FORM_PLAIN, false},
    {"System_Ext", BASE_SYSTEM, FORM_PLAIN, true},
    {"SystemDb", BASE_SYSTEM, FORM_DB, false},
    {"SystemDb_Ext", BASE_SYSTEM, FORM_DB, true},
    {"SystemQueue", BASE_SYSTEM, FORM_QUEUE, false},
    {"SystemQueue_Ext", BASE_SYSTEM, FORM_QUEUE, true},
    {"Container", BASE_CONTAINER, FORM_PLAIN, false},
    {"Container_Ext", BASE_CONTAINER, FORM_PLAIN, true},
    {"ContainerDb", BASE_CONTAINER, FORM_DB, false},
    {"ContainerDb_Ext", BASE_CONTAINER, FORM_DB, true},
    {"ContainerQueue", BASE_CONTAINER, FORM_QUEUE, false},
    {"ContainerQueue_Ext", BASE_CONTAINER, FORM_QUEUE, true},
    {"Component", BASE_COMPONENT, FORM_PLAIN, false},
    {"Component_Ext", BASE_COMPONENT, FORM_PLAIN, true},
    {"ComponentDb", BASE_COMPONENT, FORM_DB, false},
    {"ComponentDb_Ext", BASE_COMPONENT, FORM_DB, true},
    {"ComponentQueue", BASE_COMPONENT, FORM_QUEUE, false},
    {"ComponentQueue_Ext", BASE_COMPONENT, FORM_QUEUE, true},
};

// The boundaries: their fields, and the type shown when the statement sets it.
static const struct {
    const char *name, *type;
    const char *const *fields;
} k_boundaries[] = {
    {"Boundary", "system", k_boundary_fields},
    {"Enterprise_Boundary", "ENTERPRISE", k_named_boundary_fields},
    {"System_Boundary", "SYSTEM", k_named_boundary_fields},
    {"Container_Boundary", "CONTAINER", k_named_boundary_fields},
    {"Deployment_Node", "", k_node_fields},
    {"Node", "", k_node_fields},
    {"Node_L", "", k_node_fields},
    {"Node_R", "", k_node_fields},
};

static const struct {
    const char *name;
    RelKind kind;
} k_rels[] = {
    {"Rel", REL_FORWARD},      {"BiRel", REL_BOTH},       {"Rel_Up", REL_FORWARD},
    {"Rel_U", REL_FORWARD},    {"Rel_Down", REL_FORWARD}, {"Rel_D", REL_FORWARD},
    {"Rel_Left", REL_FORWARD}, {"Rel_L", REL_FORWARD},    {"Rel_Right", REL_FORWARD},
    {"Rel_R", REL_FORWARD},    {"Rel_Back", REL_BACK},
};

// Statements of C4-PlantUML that Mermaid does not draw either.
static const char *const k_passed_over[] = {
    "LAYOUT_TOP_DOWN",      "LAYOUT_LEFT_RIGHT",
    "LAYOUT_LANDSCAPE",     "LAYOUT_WITH_LEGEND",
    "LAYOUT_AS_SKETCH",     "SHOW_LEGEND",
    "SHOW_FLOATING_LEGEND", "HIDE_STEREOTYPE",
    "HIDE_PERSON_SPRITE",   "SHOW_PERSON_SPRITE",
    "SHOW_PERSON_PORTRAIT", "SHOW_PERSON_OUTLINE",
    "AddElementTag",        "AddRelTag",
    "AddBoundaryTag",       "AddPersonTag",
    "AddSystemTag",         "AddContainerTag",
    "AddComponentTag",      "AddNodeTag",
    "SetPropertyHeader",    "WithoutPropertyHeader",
    "AddProperty",
};

// --- reading --------------------------------------------------------------------------------

static Str unquote(Str v) {
    v = str_trim(v);
    if (v.len >= 2 && v.ptr[0] == '"' && v.ptr[v.len - 1] == '"') v = str_sub(v, 1, v.len - 1);
    return v;
}

// The arguments between the parentheses of `inner`, split at commas outside quotes.
static bool read_args(Str inner, Args *args) {
    *args = (Args){0};
    if (!str_trim(inner).len) return true;
    usize at = 0;
    for (;;) {
        usize end = at;
        bool quoted = false;
        while (end < inner.len && (quoted || inner.ptr[end] != ',')) {
            if (inner.ptr[end] == '"') quoted = !quoted;
            end++;
        }
        if (quoted) return false;
        Str arg = str_trim(str_sub(inner, at, end));
        if (arg.len && arg.ptr[0] == '$') {
            Str key, value;
            if (!mermaid_split(str_sub(arg, 1, arg.len), S("="), &key, &value) || !key.len ||
                args->nnamed >= MAX_ARGS)
                return false;
            args->keys[args->nnamed] = key;
            args->values[args->nnamed++] = unquote(value);
        } else {
            if (args->npos >= MAX_ARGS) return false;
            args->pos[args->npos++] = unquote(arg);
        }
        if (end >= inner.len) return true;
        at = end + 1;
    }
}

static u32 field_count(const char *const *fields) {
    u32 n = 0;
    while (fields[n]) n++;
    return n;
}

// The argument a statement with these fields was given for `name`, by place or by name.
static Str arg(const Args *args, const char *const *fields, const char *name) {
    Str key = str_from_cstr(name), value = {0};
    for (u32 i = 0; fields[i]; i++)
        if (!strcmp(fields[i], name) && i < args->npos) value = args->pos[i];
    for (u32 i = 0; i < args->nnamed; i++)
        if (str_eq(args->keys[i], key)) value = args->values[i];
    return value;
}

static i32 find_alias(const C4 *c, Str alias) {
    for (u32 i = 0; i < c->element_count; i++)
        if (str_eq(c->elements[i].alias, alias)) return (i32)i;
    for (u32 i = 0; i < c->boundary_count; i++)
        if (str_eq(c->boundaries[i].alias, alias)) return -1 - (i32)i;
    return INT32_MIN;
}

static void read_colors(const Args *args, const char *const *fields, Colors *colors) {
    static const char *const k_keys[] = {"bgColor", "fontColor", "borderColor"};
    u32 *slots[3] = {&colors->bg, &colors->font, &colors->border};
    for (u32 k = 0; k < 3; k++) {
        u32 rgb;
        if (mermaid_color(arg(args, fields, k_keys[k]), &rgb)) {
            *slots[k] = rgb;
            colors->set |= (u8)(1u << k);
        }
    }
}

static f32 read_offset(Str v) {
    f64 n = 0; // mutate: ignore: set when read
    if (!mermaid_number(v, &n)) return 0;
    return (f32)CLAMP(n, -1000, 1000);
}

typedef struct Reader {
    Arena *arena;
    C4 *c;
    i32 open[MAX_DEPTH];
    u32 depth;
    i32 pending; // a boundary whose `{` may come on the next line, or -1
    // Style statements name aliases that may come later: kept, applied at the end.
    Args styles[MAX_RELS];
    u8 style_kinds[MAX_RELS]; // 0 element, 1 relation, 2 layout
    u32 style_count;
} Reader;

static bool alias_free(const C4 *c, Str alias) {
    return alias.len && find_alias(c, alias) == INT32_MIN;
}

static bool read_element(Reader *r, u32 k, const Args *args) {
    C4 *c = r->c;
    const char *const *fields =
        k_elements[k].base <= BASE_SYSTEM ? k_person_fields : k_container_fields;
    if (args->npos > field_count(fields) || c->element_count >= MAX_ELEMENTS) return false;
    Str alias = arg(args, fields, "alias");
    if (!alias_free(c, alias)) return false;
    Element *e = &c->elements[c->element_count++];
    *e = (Element){.alias = alias,
                   .label = mermaid_label(r->arena, arg(args, fields, "label")),
                   .techn = mermaid_label(r->arena, arg(args, fields, "techn")),
                   .descr = mermaid_label(r->arena, arg(args, fields, "descr")),
                   .base = (u8)k_elements[k].base,
                   .form = (u8)k_elements[k].form,
                   .ext = k_elements[k].ext,
                   .boundary = r->depth ? r->open[r->depth - 1] : -1};
    return true;
}

static bool read_boundary(Reader *r, u32 k, const Args *args) {
    C4 *c = r->c;
    const char *const *fields = k_boundaries[k].fields;
    if (args->npos > field_count(fields) || c->boundary_count >= MAX_BOUNDARIES) return false;
    Str alias = arg(args, fields, "alias");
    if (!alias_free(c, alias)) return false;
    Str type = fields == k_named_boundary_fields ? str_from_cstr(k_boundaries[k].type)
                                                 : arg(args, fields, "type");
    if (fields == k_boundary_fields && !type.len) type = str_from_cstr(k_boundaries[k].type);
    Boundary *b = &c->boundaries[c->boundary_count];
    *b = (Boundary){.alias = alias,
                    .label = mermaid_label(r->arena, arg(args, fields, "label")),
                    .type = mermaid_label(r->arena, type),
                    .descr = mermaid_label(r->arena, arg(args, fields, "descr")),
                    .parent = r->depth ? r->open[r->depth - 1] : -1};
    r->pending = (i32)c->boundary_count++;
    return true;
}

static bool read_rel(Reader *r, RelKind kind, const Args *args, bool indexed) {
    C4 *c = r->c;
    const char *const *fields = indexed ? k_rel_index_fields : k_rel_fields;
    if (args->npos > field_count(fields) || c->rel_count >= MAX_RELS) return false;
    Rel *rel = &c->rels[c->rel_count++];
    *rel = (Rel){.from_alias = arg(args, fields, "from"),
                 .to_alias = arg(args, fields, "to"),
                 .label = mermaid_label(r->arena, arg(args, fields, "label")),
                 .techn = mermaid_label(r->arena, arg(args, fields, "techn")),
                 .kind = (u8)kind};
    return true;
}

static bool open_pending(Reader *r) {
    if (r->pending < 0 || r->depth >= MAX_DEPTH) return false;
    r->open[r->depth++] = r->pending;
    r->pending = -1;
    return true;
}

// One statement: `Name(arguments)`, maybe followed by `{`.
static bool read_statement(Reader *r, Str line) {
    usize paren = str_find_char(line, '(');
    Str name = str_trim(str_sub(line, 0, paren == STR_NPOS ? line.len : paren));
    for (u32 k = 0; k < ARRAY_LEN(k_passed_over); k++)
        if (str_eq(name, str_from_cstr(k_passed_over[k]))) return true;
    if (paren == STR_NPOS) return false;
    // The closing parenthesis is the last one outside quotes.
    usize close = STR_NPOS;
    bool quoted = false;
    for (usize i = paren + 1; i < line.len; i++) {
        if (line.ptr[i] == '"')
            quoted = !quoted;
        else if (!quoted && line.ptr[i] == ')')
            close = i;
    }
    if (close == STR_NPOS) return false;
    Str after = mermaid_rest(line, close + 1);
    bool brace = str_eq(after, S("{"));
    if (after.len && !brace) return false;
    Args args;
    if (!read_args(str_sub(line, paren + 1, close), &args)) return false;
    for (u32 k = 0; k < ARRAY_LEN(k_elements); k++)
        if (str_eq(name, str_from_cstr(k_elements[k].name)))
            return !brace && read_element(r, k, &args);
    for (u32 k = 0; k < ARRAY_LEN(k_boundaries); k++)
        if (str_eq(name, str_from_cstr(k_boundaries[k].name)))
            return read_boundary(r, k, &args) && (!brace || open_pending(r));
    if (brace) return false;
    for (u32 k = 0; k < ARRAY_LEN(k_rels); k++)
        if (str_eq(name, str_from_cstr(k_rels[k].name)))
            return read_rel(r, k_rels[k].kind, &args, false);
    if (str_eq(name, S("RelIndex"))) return read_rel(r, REL_FORWARD, &args, true);
    u8 kind = str_eq(name, S("UpdateElementStyle")) || str_eq(name, S("UpdateBoundaryStyle")) ? 0
              : str_eq(name, S("UpdateRelStyle"))                                             ? 1
              : str_eq(name, S("UpdateLayoutConfig"))                                         ? 2
                                                                                              : 3;
    if (kind == 3 || r->style_count >= MAX_RELS) return false;
    r->styles[r->style_count] = args;
    r->style_kinds[r->style_count++] = kind;
    return true;
}

static u32 in_row(Str v, u32 fallback) {
    f64 n;
    if (!mermaid_number(v, &n)) return fallback;
    return (u32)CLAMP(n, 1, 16);
}

static bool apply_styles(Reader *r) {
    C4 *c = r->c;
    for (u32 i = 0; i < r->style_count; i++) {
        const Args *a = &r->styles[i];
        if (r->style_kinds[i] == 2) {
            if (a->npos > 2) return false;
            c->shapes_in_row = in_row(arg(a, k_layout_fields, "c4ShapeInRow"), c->shapes_in_row);
            c->boundaries_in_row =
                in_row(arg(a, k_layout_fields, "c4BoundaryInRow"), c->boundaries_in_row);
        } else if (r->style_kinds[i] == 0) {
            if (a->npos > field_count(k_element_style_fields)) return false;
            i32 at = find_alias(c, arg(a, k_element_style_fields, "elementName"));
            if (at == INT32_MIN) return false;
            Colors *colors = at >= 0 ? &c->elements[at].colors : &c->boundaries[-1 - at].colors;
            read_colors(a, k_element_style_fields, colors);
        } else {
            if (a->npos > field_count(k_rel_style_fields)) return false;
            Str from = arg(a, k_rel_style_fields, "from"), to = arg(a, k_rel_style_fields, "to");
            bool found = false;
            for (u32 k = 0; k < c->rel_count; k++) {
                Rel *rel = &c->rels[k];
                if (!str_eq(rel->from_alias, from) || !str_eq(rel->to_alias, to)) continue;
                found = true;
                rel->has_text =
                    mermaid_color(arg(a, k_rel_style_fields, "textColor"), &rel->text) ||
                    rel->has_text;
                rel->has_line =
                    mermaid_color(arg(a, k_rel_style_fields, "lineColor"), &rel->line) ||
                    rel->has_line;
                rel->dx = read_offset(arg(a, k_rel_style_fields, "offsetX"));
                rel->dy = read_offset(arg(a, k_rel_style_fields, "offsetY"));
            }
            if (!found) return false;
        }
    }
    return true;
}

static bool read_c4(Reader *r, const MermaidSource *src) {
    C4 *c = r->c;
    if (src->head.len) return false;
    c->shapes_in_row = 4, c->boundaries_in_row = 2;
    c->title = src->title;
    r->pending = -1;
    for (u32 i = 0; i < src->count; i++) {
        Str line = src->lines[i].text, title = {0};
        if (line.len && line.ptr[line.len - 1] == ';')
            line = str_trim(str_sub(line, 0, line.len - 1));
        if (mermaid_common_line(line, &title)) {
            if (title.len && !src->title.len) c->title = mermaid_label(r->arena, title);
            continue;
        }
        if (str_eq(line, S("{"))) {
            if (!open_pending(r)) return false;
            continue;
        }
        r->pending = -1;
        // A `}` may close several boundaries, and a statement may follow it.
        while (line.len && line.ptr[0] == '}') {
            if (!r->depth) return false;
            r->depth--;
            line = mermaid_rest(line, 1);
        }
        if (line.len && !read_statement(r, line)) return false;
    }
    if (r->depth) return false;
    for (u32 i = 0; i < c->rel_count; i++) {
        Rel *rel = &c->rels[i];
        rel->from = find_alias(c, rel->from_alias);
        rel->to = find_alias(c, rel->to_alias);
        if (rel->from == INT32_MIN || rel->to == INT32_MIN) return false;
    }
    if (!apply_styles(r)) return false;
    return c->element_count + c->boundary_count > 0;
}

// --- layout ---------------------------------------------------------------------------------

typedef struct Geometry {
    f32 shape_w, pad, gap_x, gap_y, text_w;
} Geometry;

// The lines of a label wrapped at `max_w` pixels, between words; a word wider than that is
// cut between characters. The lines point into the label.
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

static Str stereotype(Arena *arena, const Element *e) {
    static const char *const k_bases[] = {"person", "system", "container", "component"};
    static const char *const k_forms[] = {"", "_db", "_queue"};
    return str_fmt(arena, "<<%s%s%s>>", e->ext ? "external_" : "", k_bases[e->base],
                   k_forms[e->form]);
}

// What an element shows, top down, and how it is drawn.
typedef struct Text {
    Str line;
    u8 font;
} Text;

static u32 element_texts(Arena *arena, MermaidMetrics m, const Geometry *g, const Element *e,
                         Text *out, u32 cap) {
    u32 n = 0;
    Str lines[MAX_LINES];
    out[n++] = (Text){stereotype(arena, e), MERMAID_ITALIC};
    u32 k = wrap_label(m, e->label, g->text_w, lines, MAX_LINES);
    for (u32 i = 0; i < k && n < cap; i++) out[n++] = (Text){lines[i], MERMAID_BOLD};
    if (e->techn.len) {
        Str techn = str_fmt(arena, "[%.*s]", STR_ARG(e->techn));
        k = wrap_label(m, techn, g->text_w, lines, MAX_LINES);
        for (u32 i = 0; i < k && n < cap; i++) out[n++] = (Text){lines[i], MERMAID_ITALIC};
    }
    if (e->descr.len && n < cap) {
        out[n++] = (Text){{0}, 0}; // a gap
        k = wrap_label(m, e->descr, g->text_w, lines, MAX_LINES);
        for (u32 i = 0; i < k && n < cap; i++) out[n++] = (Text){lines[i], 0};
    }
    return n;
}

// Room an element's outline takes from its text: a person's head, a cylinder's ends.
static f32 top_room(MermaidMetrics m, const Element *e) {
    if (e->base == BASE_PERSON) return m.line_h * 2.2f;
    if (e->form == FORM_DB) return m.line_h * 0.8f;
    return 0;
}

static void size_element(Arena *arena, MermaidMetrics m, const Geometry *g, Element *e) {
    Text texts[3 * MAX_LINES + 2]; // mutate: ignore: a size
    u32 n = element_texts(arena, m, g, e, texts, ARRAY_LEN(texts));
    e->w = g->shape_w;
    e->h = MAX((f32)n * m.line_h + 2 * g->pad + top_room(m, e), m.line_h * 4);
}

// The lines a boundary's head shows: its label, its [type], its description.
static u32 boundary_texts(Arena *arena, MermaidMetrics m, f32 width, const Boundary *b, Text *out,
                          u32 cap) {
    u32 n = 0;
    Str lines[MAX_LINES];
    u32 k = wrap_label(m, b->label, width, lines, MAX_LINES);
    for (u32 i = 0; i < k && n < cap; i++) out[n++] = (Text){lines[i], MERMAID_BOLD};
    Str type = b->type.len ? str_fmt(arena, "[%.*s]", STR_ARG(b->type)) : (Str){0};
    k = type.len ? wrap_label(m, type, width, lines, MAX_LINES) : 0;
    for (u32 i = 0; i < k && n < cap; i++) out[n++] = (Text){lines[i], 0};
    k = b->descr.len ? wrap_label(m, b->descr, width, lines, MAX_LINES) : 0;
    for (u32 i = 0; i < k && n < cap; i++) out[n++] = (Text){lines[i], MERMAID_ITALIC};
    return n;
}

// Places what a boundary (or the diagram, -1) holds, relative to the top left of its inside,
// and returns the size of that inside. Boundaries nest at most MAX_DEPTH deep.
static void layout_inside(Arena *arena, C4 *c, MermaidMetrics m, const Geometry *g, i32 owner,
                          f32 *out_w, f32 *out_h) {
    f32 w = 0, y = 0, row_h = 0;
    u32 col = 0;
    for (u32 i = 0; i < c->element_count; i++) {
        Element *e = &c->elements[i];
        if (e->boundary != owner) continue;
        if (col == c->shapes_in_row) col = 0, y += row_h + g->gap_y, row_h = 0;
        size_element(arena, m, g, e);
        e->x = (f32)col * (g->shape_w + g->gap_x), e->y = y;
        w = MAX(w, e->x + e->w);
        row_h = MAX(row_h, e->h);
        col++;
    }
    f32 top = row_h > 0 ? y + row_h + g->gap_y : 0;
    f32 x = 0, h = row_h > 0 ? y + row_h : 0;
    y = top, row_h = 0, col = 0;
    for (u32 i = 0; i < c->boundary_count; i++) {
        Boundary *b = &c->boundaries[i];
        if (b->parent != owner) continue;
        if (col == c->boundaries_in_row) col = 0, x = 0, y += row_h + g->gap_y, row_h = 0;
        f32 iw, ih;
        layout_inside(arena, c, m, g, (i32)i, &iw, &ih);
        Text texts[2 * MAX_LINES + 1]; // mutate: ignore: a size
        b->head_w = MAX(iw, g->text_w);
        u32 n = boundary_texts(arena, m, b->head_w, b, texts, ARRAY_LEN(texts));
        b->head = (f32)n * m.line_h + g->pad * 1.5f;
        b->w = MAX(iw, m.cell_w * 12) + 2 * g->pad;
        for (u32 k = 0; k < n; k++)
            b->w = MAX(b->w, mermaid_text_width(m, texts[k].line) + 2 * g->pad);
        b->h = b->head + ih + g->pad;
        b->x = x, b->y = y;
        x += b->w + g->gap_x;
        w = MAX(w, b->x + b->w);
        h = MAX(h, b->y + b->h);
        row_h = MAX(row_h, b->h);
        col++;
    }
    *out_w = w, *out_h = h;
}

// The positions layout_inside gave, made absolute: a boundary comes after the one it is in.
static void make_absolute(C4 *c, const Geometry *g, Arena *arena) {
    f32 *inside_x = arena_alloc_n(arena, f32, MAX(c->boundary_count, 1u)); // mutate: ignore: a size
    f32 *inside_y = arena_alloc_n(arena, f32, MAX(c->boundary_count, 1u)); // mutate: ignore: a size
    for (u32 i = 0; i < c->boundary_count; i++) {
        Boundary *b = &c->boundaries[i];
        if (b->parent >= 0) b->x += inside_x[b->parent], b->y += inside_y[b->parent];
        inside_x[i] = b->x + g->pad;
        inside_y[i] = b->y + b->head;
    }
    for (u32 i = 0; i < c->element_count; i++) {
        Element *e = &c->elements[i];
        if (e->boundary >= 0) e->x += inside_x[e->boundary], e->y += inside_y[e->boundary];
    }
}

// --- painting -------------------------------------------------------------------------------

static f32 strength(const Element *e) {
    static const f32 k_alpha[] = {1.0f, 0.9f, 0.72f, 0.45f};
    return k_alpha[e->base];
}

static void draw_element(MermaidScene *s, const Geometry *g, const Element *e, f32 thin) {
    MermaidMetrics m = s->m;
    f32 alpha = strength(e), x = e->x, y = e->y, w = e->w, h = e->h;
    u8 tone = e->ext ? MERMAID_TONE_DIM : MERMAID_TONE_EDGE;
    MermaidPaint fill = mermaid_paint_alpha(tone, alpha), stroke = mermaid_paint(tone);
    bool dark = alpha >= 0.7f; // mutate: ignore: no strength is 0.7
    MermaidPaint ink = mermaid_paint(dark ? MERMAID_TONE_PAGE : MERMAID_TONE_TEXT);
    MermaidPaint page = mermaid_paint(MERMAID_TONE_PAGE), none = mermaid_paint(MERMAID_TONE_NONE);
    if (e->colors.set & 1) fill = mermaid_rgb(e->colors.bg);
    if (e->colors.set & 2) ink = mermaid_rgb(e->colors.font);
    if (e->colors.set & 4) stroke = mermaid_rgb(e->colors.border);
    if (e->form == FORM_PLAIN) {
        f32 r = roundf(m.line_h * 0.2f);
        mermaid_rect(s, x, y, w, h, page, none, 0, r);
        mermaid_rect(s, x, y, w, h, fill, stroke, thin, r);
    } else {
        // A cylinder, upright or on its side: a convex outline, then the near rim of one end.
        enum { N = 24 };
        bool side = e->form == FORM_QUEUE;
        f32 rr = side ? MIN(w * 0.08f, m.line_h * 0.6f) : MIN(h * 0.12f, m.line_h * 0.4f);
        MermaidPoint p[2 * N + 2], rim[N + 1]; // mutate: ignore: sizes
        u32 n = 0;
        for (u32 i = 0; i <= N; i++) {
            f32 a = PI_F * (f32)i / N, c = cosf(a), sn = sinf(a);
            p[n++] = side ? (MermaidPoint){x + rr - rr * sn, y + h * 0.5f - h * 0.5f * c}
                          : (MermaidPoint){x + w * 0.5f - w * 0.5f * c, y + h - rr + rr * sn};
        }
        for (u32 i = 0; i <= N; i++) {
            f32 a = PI_F * (f32)i / N, c = cosf(a), sn = sinf(a);
            p[n++] = side ? (MermaidPoint){x + w - rr + rr * sn, y + h * 0.5f + h * 0.5f * c}
                          : (MermaidPoint){x + w * 0.5f + w * 0.5f * c, y + rr - rr * sn};
            rim[i] = side ? (MermaidPoint){x + w - rr - rr * sn, y + h * 0.5f + h * 0.5f * c}
                          : (MermaidPoint){x + w * 0.5f + w * 0.5f * c, y + rr + rr * sn};
        }
        mermaid_polygon(s, p, n, page, none, 0);
        mermaid_polygon(s, p, n, fill, stroke, thin);
        mermaid_line(s, rim, N + 1, stroke, thin, MERMAID_DASH_NONE);
    }
    f32 top = y + g->pad + top_room(m, e);
    if (e->base == BASE_PERSON) {
        // Head and shoulders, in the color of the text.
        f32 cx = x + w * 0.5f, r = m.line_h * 0.45f, hy = y + g->pad;
        mermaid_rect(s, cx - r, hy, 2 * r, 2 * r, ink, none, 0, r);
        enum { N = 16 };
        MermaidPoint p[N + 2]; // mutate: ignore: a size
        f32 sw = r * 1.8f, sy = hy + 2 * r + m.line_h * 0.85f;
        p[0] = (MermaidPoint){cx, sy};
        for (u32 i = 0; i <= N; i++) {
            f32 a = PI_F * (f32)i / N;
            p[i + 1] = (MermaidPoint){cx - sw * cosf(a), sy - m.line_h * 0.7f * sinf(a)};
        }
        mermaid_polygon(s, p, N + 2, ink, none, 0);
    }
    Text texts[3 * MAX_LINES + 2]; // mutate: ignore: a size
    u32 n = element_texts(s->arena, m, g, e, texts, ARRAY_LEN(texts));
    for (u32 i = 0; i < n; i++)
        mermaid_text(s, x + w * 0.5f, top + (f32)i * m.line_h, texts[i].line, MERMAID_CENTER,
                     texts[i].font, ink);
}

static void draw_boundary(MermaidScene *s, const Geometry *g, const Boundary *b, f32 thin) {
    MermaidMetrics m = s->m;
    MermaidPaint fill = mermaid_paint(MERMAID_TONE_NONE), stroke = mermaid_paint(MERMAID_TONE_DIM);
    MermaidPaint ink = mermaid_paint(MERMAID_TONE_TEXT);
    if (b->colors.set & 1) fill = mermaid_rgb(b->colors.bg);
    if (b->colors.set & 2) ink = mermaid_rgb(b->colors.font);
    if (b->colors.set & 4) stroke = mermaid_rgb(b->colors.border);
    MermaidItem *frame =
        mermaid_rect(s, b->x, b->y, b->w, b->h, fill, stroke, thin, m.line_h * 0.3f);
    if (frame) frame->dash = MERMAID_DASHED;
    Text texts[2 * MAX_LINES + 1]; // mutate: ignore: a size
    u32 n = boundary_texts(s->arena, m, b->head_w, b, texts, ARRAY_LEN(texts));
    for (u32 i = 0; i < n; i++)
        mermaid_text(s, b->x + g->pad, b->y + g->pad * 0.75f + (f32)i * m.line_h, texts[i].line,
                     MERMAID_LEFT, texts[i].font,
                     texts[i].font & MERMAID_BOLD ? ink : mermaid_paint(MERMAID_TONE_DIM));
}

// The box of an end of a relation.
static void end_box(const C4 *c, i32 end, f32 *x, f32 *y, f32 *w, f32 *h) {
    if (end >= 0) {
        const Element *e = &c->elements[end];
        *x = e->x, *y = e->y, *w = e->w, *h = e->h;
    } else {
        const Boundary *b = &c->boundaries[-1 - end];
        *x = b->x, *y = b->y, *w = b->w, *h = b->h;
    }
}

// Where the line from the middle of a box toward (tx, ty) leaves it.
static MermaidPoint box_edge(f32 x, f32 y, f32 w, f32 h, f32 tx, f32 ty) {
    f32 cx = x + w * 0.5f, cy = y + h * 0.5f, dx = tx - cx, dy = ty - cy;
    f32 sx = fabsf(dx) > 1e-3f ? w * 0.5f / fabsf(dx) : 1e9f;
    f32 sy = fabsf(dy) > 1e-3f ? h * 0.5f / fabsf(dy) : 1e9f;
    f32 t = MIN(1, MIN(sx, sy));
    return (MermaidPoint){cx + dx * t, cy + dy * t};
}

static void rel_ends(const C4 *c, const Rel *rel, MermaidPoint *a, MermaidPoint *b) {
    f32 ax, ay, aw, ah, bx, by, bw, bh;
    end_box(c, rel->from, &ax, &ay, &aw, &ah);
    end_box(c, rel->to, &bx, &by, &bw, &bh);
    *a = box_edge(ax, ay, aw, ah, bx + bw * 0.5f, by + bh * 0.5f);
    *b = box_edge(bx, by, bw, bh, ax + aw * 0.5f, ay + ah * 0.5f);
}

static void draw_rel_label(MermaidScene *s, const Rel *rel, MermaidPoint a, MermaidPoint b) {
    MermaidMetrics m = s->m;
    Str techn = rel->techn.len ? str_fmt(s->arena, "[%.*s]", STR_ARG(rel->techn)) : (Str){0};
    MermaidSize ls = mermaid_label_size(m, rel->label), ts = mermaid_label_size(m, techn);
    if (!rel->label.len) ls.h = 0;
    if (!techn.len) ts.h = 0;
    f32 w = MAX(ls.w, ts.w), h = ls.h + ts.h;
    if (h <= 0) return;
    f32 cx = (a.x + b.x) * 0.5f + rel->dx, cy = (a.y + b.y) * 0.5f + rel->dy, pad = m.cell_w * 0.5f;
    mermaid_rect(s, cx - w * 0.5f - pad, cy - h * 0.5f, w + 2 * pad, h,
                 mermaid_paint_alpha(MERMAID_TONE_PAGE, 0.85f), mermaid_paint(MERMAID_TONE_NONE), 0,
                 2);
    MermaidPaint ink = rel->has_text ? mermaid_rgb(rel->text) : mermaid_paint(MERMAID_TONE_TEXT);
    if (ls.h > 0)
        mermaid_label_at(s, cx, cy - h * 0.5f + ls.h * 0.5f, rel->label, MERMAID_CENTER, 0, ink);
    if (ts.h > 0)
        mermaid_label_at(s, cx, cy + h * 0.5f - ts.h * 0.5f, techn, MERMAID_CENTER, MERMAID_ITALIC,
                         rel->has_text ? ink : mermaid_paint(MERMAID_TONE_DIM));
}

bool mermaid_draw_c4(MermaidScene *s, const MermaidSource *src, Str kind) {
    UNUSED(kind); // the five kinds are read and drawn alike
    Reader *r = arena_push_zero(s->arena, sizeof *r, _Alignof(Reader));
    r->arena = s->arena;
    r->c = arena_push_zero(s->arena, sizeof *r->c, _Alignof(C4));
    if (!read_c4(r, src)) return false;
    C4 *c = r->c;
    MermaidMetrics m = s->m;
    Geometry g = {.shape_w = roundf(27 * m.cell_w), .pad = roundf(m.cell_w * 1.25f)};
    g.text_w = g.shape_w - 2 * g.pad;
    g.gap_x = roundf(MAX(m.gap * 1.7f, 6 * m.cell_w));
    g.gap_y = roundf(MAX(m.gap * 1.7f, 3 * m.line_h));
    f32 w, h;
    layout_inside(s->arena, c, m, &g, -1, &w, &h);
    make_absolute(c, &g, s->arena);
    f32 thin = MAX(1, roundf(m.line_h / 13));
    for (u32 i = 0; i < c->boundary_count; i++) draw_boundary(s, &g, &c->boundaries[i], thin);
    for (u32 i = 0; i < c->element_count; i++) draw_element(s, &g, &c->elements[i], thin);
    for (u32 i = 0; i < c->rel_count; i++) {
        const Rel *rel = &c->rels[i];
        if (rel->from == rel->to) continue;
        MermaidPoint p[2];
        rel_ends(c, rel, &p[0], &p[1]);
        u8 head = rel->kind == REL_BACK ? MERMAID_MARK_NONE : MERMAID_MARK_ARROW;
        u8 tail = rel->kind == REL_FORWARD ? MERMAID_MARK_NONE : MERMAID_MARK_ARROW;
        mermaid_link(s, p, 2, tail, head,
                     rel->has_line ? mermaid_rgb(rel->line) : mermaid_paint(MERMAID_TONE_DIM), thin,
                     MERMAID_DASH_NONE);
    }
    for (u32 i = 0; i < c->rel_count; i++) {
        const Rel *rel = &c->rels[i];
        if (rel->from == rel->to) continue;
        MermaidPoint a, b;
        rel_ends(c, rel, &a, &b);
        draw_rel_label(s, rel, a, b);
    }
    mermaid_finish(s, c->title);
    return true;
}
