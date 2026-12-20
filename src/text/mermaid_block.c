// Block diagrams ("block-beta", "block"): blocks on a grid whose columns the author sets, and
// links between them.
//
// Understood: `columns N` and `columns auto` (the default: every block of a row in one row),
// blocks `a`, `a["label"]` with the shapes of a flowchart (`[]`, `()`, `([])`, `[[]]`, `[()]`,
// `(())`, `((()))`, `>]`, `{}`, `{{}}`, `[/ /]`, `[\ \]`, `[/ \]`, `[\ /]`), several on a line,
// a width in columns `a:3` (also after a label, `a["x"]:3`), `space` and `space:N`, nested
// `block` ... `end`, `block:id` and `block:id:N` with columns of their own, block arrows
// `id<["label"]>(right)` with `left`, `up`, `down`, `x`, `y` or several of them, links `a --> b`,
// `a --- b`, `a -.-> b`, `a ==> b`, `a --x b`, `a --o b`, `a <--> b`, with a label as
// `a -- "label" --> b` or `a -->|label| b`, chained, an id in a link that is not yet a block
// being added as one where the link is, `style id css`, `classDef name css` and
// `class id1,id2 name`. accTitle, accDescr and title lines are passed over; the title shown is
// the front matter's. Refused: `end` without a block, a block left open, brackets that do not
// close, unknown arrow directions, more than 300 blocks or 300 links, nesting deeper than 16.
// Not done: links are straight lines between the edges of their blocks, without routing round
// what is between; a composite block has no label.
//
// Layout as Mermaid's: in each container every cell is as wide as the widest block wants per
// column it spans and as tall as the tallest, blocks fill the cells row after row in order,
// a block as wide as its columns and the room between them; a composite block is sized from
// its own grid first, then stretched to its cell with its blocks.
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

#define MAX_BLOCKS 300
#define MAX_LINKS 300
#define MAX_DEPTH 16
#define MAX_SPAN 64

typedef enum Shape {
    SHAPE_BOX,
    SHAPE_ROUND,
    SHAPE_STADIUM,
    SHAPE_SUBROUTINE,
    SHAPE_CYLINDER,
    SHAPE_CIRCLE,
    SHAPE_DOUBLE_CIRCLE,
    SHAPE_ASYMMETRIC,
    SHAPE_DIAMOND,
    SHAPE_HEXAGON,
    SHAPE_LEAN_RIGHT,
    SHAPE_LEAN_LEFT,
    SHAPE_TRAPEZOID,
    SHAPE_TRAPEZOID_ALT,
    SHAPE_ARROW,
    SHAPE_SPACE,
    SHAPE_GROUP,
} Shape;

enum { DIR_RIGHT = 1, DIR_LEFT = 2, DIR_UP = 4, DIR_DOWN = 8 };

typedef struct Block {
    Str id, label, cls, css;  // css: what style lines said, joined
    u8 shape, dirs;           // Shape; DIR_... of an arrow
    u32 span, columns;        // columns: of a composite block, 0 for auto
    i32 parent;               // the composite block it is in, or -1
    u32 col, row, rows, cols; // its cell; for a composite block, its grid
    f32 cw, ch;               // a composite block's cell
    f32 x, y, w, h;
} Block;

typedef struct Link {
    u32 from, to;
    Str label;
    u8 head, tail; // MermaidMark
    u8 dash;
    bool thick;
} Link;

typedef struct ClassDef {
    Str name, css;
} ClassDef;

typedef struct Diagram {
    Block blocks[MAX_BLOCKS];
    Link links[MAX_LINKS];
    ClassDef classes[64];
    u32 block_count, link_count, class_count, root_columns;
} Diagram;

// What a node written in a line says.
typedef struct Spec {
    Str id, label;
    u8 shape, dirs;
    u32 span;
    bool has_shape;
} Spec;

typedef struct Reader {
    Arena *arena;
    Diagram *d;
    i32 open[MAX_DEPTH + 1]; // the composite blocks open, innermost last
    u32 depth;
} Reader;

static bool is_space(char c) {
    return c == ' ' || c == '\t';
}

static void skip_spaces(Str t, usize *at) {
    while (*at < t.len && is_space(t.ptr[*at])) (*at)++;
}

static i32 find_block(const Diagram *d, Str id) {
    for (u32 i = 0; i < d->block_count; i++)
        if (d->blocks[i].shape != SHAPE_SPACE && str_eq(d->blocks[i].id, id)) return (i32)i;
    return -1;
}

static i32 add_block(Reader *r, Block b) {
    Diagram *d = r->d;
    if (d->block_count >= MAX_BLOCKS) return -1;
    b.parent = r->depth ? r->open[r->depth - 1] : -1;
    d->blocks[d->block_count] = b;
    return (i32)d->block_count++;
}

// A count written after a colon, 1 to `max`; false when it is not one.
static bool read_count(Str t, usize *at, u32 max, u32 *out) {
    u32 v = 0;
    usize start = *at;
    while (*at < t.len && t.ptr[*at] >= '0' && t.ptr[*at] <= '9' && *at - start < 4)
        v = v * 10 + (u32)(t.ptr[(*at)++] - '0');
    if (*at == start || v < 1 || v > max) return false;
    *out = v;
    return true;
}

static bool id_char(char c) {
    return !is_space(c) && !strchr("[](){}<>:-=.|\"", c);
}

// The directions of a block arrow, "(right)", "(x, down)"... at *at.
static bool read_dirs(Str t, usize *at, u8 *dirs) {
    if (*at >= t.len || t.ptr[*at] != '(') return false;
    usize close = str_find_char(str_sub(t, *at, t.len), ')');
    if (close == STR_NPOS) return false;
    Str inner = str_sub(t, *at + 1, *at + close);
    *at += close + 1;
    *dirs = 0;
    usize from = 0;
    while (from <= inner.len) {
        usize comma = str_find_char(str_sub(inner, from, inner.len), ',');
        usize end = comma == STR_NPOS ? inner.len : from + comma;
        Str w = str_trim(str_sub(inner, from, end));
        if (str_eq(w, S("right")))
            *dirs |= DIR_RIGHT;
        else if (str_eq(w, S("left")))
            *dirs |= DIR_LEFT;
        else if (str_eq(w, S("up")))
            *dirs |= DIR_UP;
        else if (str_eq(w, S("down")))
            *dirs |= DIR_DOWN;
        else if (str_eq(w, S("x")))
            *dirs |= DIR_RIGHT | DIR_LEFT;
        else if (str_eq(w, S("y")))
            *dirs |= DIR_UP | DIR_DOWN;
        else
            return false;
        from = end + 1;
    }
    return true;
}

// A node at *at: its id, then maybe a shape with its label, then maybe `:N`.
static bool read_spec(Str t, usize *at, Spec *spec) {
    static const struct {
        const char *open, *close;
        Shape shape;
    } k_shapes[] = {
        {"(((", ")))", SHAPE_DOUBLE_CIRCLE},
        {"((", "))", SHAPE_CIRCLE},
        {"([", "])", SHAPE_STADIUM},
        {"[[", "]]", SHAPE_SUBROUTINE},
        {"[(", ")]", SHAPE_CYLINDER},
        {"[/", "/]", SHAPE_LEAN_RIGHT},
        {"[/", "\\]", SHAPE_TRAPEZOID},
        {"[\\", "\\]", SHAPE_LEAN_LEFT},
        {"[\\", "/]", SHAPE_TRAPEZOID_ALT},
        {"{{", "}}", SHAPE_HEXAGON},
        {"<[", "]>", SHAPE_ARROW},
        {"{", "}", SHAPE_DIAMOND},
        {">", "]", SHAPE_ASYMMETRIC},
        {"(", ")", SHAPE_ROUND},
        {"[", "]", SHAPE_BOX},
    };
    *spec = (Spec){.span = 1};
    usize start = *at;
    while (*at < t.len && id_char(t.ptr[*at])) (*at)++;
    spec->id = str_sub(t, start, *at);
    if (!spec->id.len) return false;
    Str rest = str_sub(t, *at, t.len);
    // The longest opening that matches, then the closing that comes first.
    i32 best = -1;
    usize best_open = 0, best_end = STR_NPOS; // mutate: ignore: no opening is empty
    usize best_label = 0, best_label_end = 0; // mutate: ignore: set with best
    for (u32 k = 0; k < ARRAY_LEN(k_shapes); k++) {
        Str open = str_from_cstr(k_shapes[k].open), close = str_from_cstr(k_shapes[k].close);
        if (!str_starts_with(rest, open) || open.len < best_open) continue;
        usize label = open.len, label_end, end;
        if (label < rest.len && rest.ptr[label] == '"') {
            usize q = str_find_char(str_sub(rest, label + 1, rest.len), '"');
            if (q == STR_NPOS) continue;
            label_end = label + 1 + q + 1;
            usize after = label_end;
            while (after < rest.len && is_space(rest.ptr[after])) after++;
            if (!str_starts_with(str_sub(rest, after, rest.len), close)) continue;
            end = after + close.len;
        } else {
            usize c = str_find(str_sub(rest, label, rest.len), close);
            if (c == STR_NPOS) continue;
            label_end = label + c;
            end = label_end + close.len;
        }
        if (open.len > best_open || end < best_end) { // mutate: ignore: no two shapes alike
            best = (i32)k, best_open = open.len, best_end = end;
            best_label = label, best_label_end = label_end;
        }
    }
    if (best >= 0) {
        spec->has_shape = true;
        spec->shape = (u8)k_shapes[best].shape;
        spec->label = str_sub(rest, best_label, best_label_end);
        *at += best_end;
        if (spec->shape == SHAPE_ARROW && !read_dirs(t, at, &spec->dirs)) return false;
    } else if (*at < t.len && strchr("[({<>", t.ptr[*at])) {
        return false; // mutate: ignore: the bracket starts no id
    }
    if (*at < t.len && t.ptr[*at] == ':') {
        (*at)++;
        if (!read_count(t, at, MAX_SPAN, &spec->span)) return false;
    }
    return *at >= t.len || is_space(t.ptr[*at]) || strchr("-=.<|", t.ptr[*at]);
}

// The block a spec names: the one with its id, or a new one in the open container.
static i32 block_of(Reader *r, const Spec *spec) {
    i32 i = find_block(r->d, spec->id);
    Str label = spec->has_shape ? mermaid_label(r->arena, spec->label) : spec->id;
    if (i < 0) {
        Block b = {.id = spec->id,
                   .label = label,
                   .shape = spec->shape,
                   .dirs = spec->dirs,
                   .span = spec->span};
        return add_block(r, b);
    }
    Block *b = &r->d->blocks[i];
    if (spec->has_shape && b->shape != SHAPE_GROUP) {
        b->label = label, b->shape = spec->shape, b->dirs = spec->dirs;
    }
    return i;
}

// A link at *at: `-->`, `-- label -->`, `-->|label|`... False when there is none.
static bool read_link(Arena *arena, Str t, usize *at, Link *link) {
    usize p = *at;
    *link = (Link){0}; // mutate: ignore: its ends are set by the caller
    if (p < t.len && t.ptr[p] == '<') link->tail = MERMAID_MARK_ARROW, p++;
    usize body = p;
    while (p < t.len && (t.ptr[p] == '-' || t.ptr[p] == '=' || t.ptr[p] == '.')) p++;
    Str first = str_sub(t, body, p);
    if (first.len < 2) return false;
    Str label = {0};
    if ((str_eq(first, S("--")) || str_eq(first, S("==")) || str_eq(first, S("-."))) && p < t.len &&
        (is_space(t.ptr[p]) || t.ptr[p] == '"')) {
        // `-- label -->`: the label runs to the second half of the link.
        Str rest = str_sub(t, p, t.len);
        usize second = STR_NPOS;
        const char *k_halves[] = {"--", "==", ".-"};
        for (u32 k = 0; k < 3; k++)
            second = MIN(second, str_find(rest, str_from_cstr(k_halves[k])));
        if (second == STR_NPOS) return false;
        label = str_sub(rest, 0, second);
        p += second;
        body = p;
        while (p < t.len && (t.ptr[p] == '-' || t.ptr[p] == '=' || t.ptr[p] == '.')) p++;
        first = str_concat(arena, first, str_sub(t, body, p));
    }
    if (p < t.len && t.ptr[p] == '>')
        link->head = MERMAID_MARK_ARROW, p++;
    else if (p < t.len && (t.ptr[p] == 'x' || t.ptr[p] == 'o') &&
             (p + 1 >= t.len || !id_char(t.ptr[p + 1])))
        link->head = t.ptr[p] == 'x' ? MERMAID_MARK_CROSS : MERMAID_MARK_CIRCLE, p++;
    link->dash = str_find_char(first, '.') != STR_NPOS ? MERMAID_DASHED : MERMAID_DASH_NONE;
    link->thick = str_find_char(first, '=') != STR_NPOS;
    if (p < t.len && t.ptr[p] == '|') {
        usize close = str_find_char(str_sub(t, p + 1, t.len), '|');
        if (close == STR_NPOS) return false;
        label = str_sub(t, p + 1, p + 1 + close);
        p += close + 2;
    }
    link->label = mermaid_label(arena, label);
    *at = p;
    return true;
}

// Blocks, spaces, composite blocks and links, as many as the line holds.
static bool read_statements(Reader *r, Str t) {
    Diagram *d = r->d;
    usize at = 0;
    for (;;) {
        skip_spaces(t, &at);
        if (at >= t.len) return true;
        Str rest = str_sub(t, at, t.len);
        if (mermaid_word(rest, "end", NULL)) {
            if (!r->depth) return false;
            r->depth--;
            at += 3; // mutate: ignore: a blank or the end follows
            continue;
        }
        if (mermaid_word(rest, "block", ":")) {
            at += 5;
            Block b = {.shape = SHAPE_GROUP, .span = 1};
            if (at < t.len && t.ptr[at] == ':') {
                usize start = ++at;
                while (at < t.len && id_char(t.ptr[at])) at++;
                b.id = str_sub(t, start, at);
                if (!b.id.len) return false;
                if (at < t.len && t.ptr[at] == ':' &&
                    (at++, !read_count(t, &at, MAX_SPAN, &b.span)))
                    return false;
            }
            if (at < t.len && !is_space(t.ptr[at])) return false;
            if (r->depth >= MAX_DEPTH) return false;
            if (b.id.len && find_block(d, b.id) >= 0) return false;
            i32 i = add_block(r, b);
            if (i < 0) return false;
            r->open[r->depth++] = i;
            continue;
        }
        if (mermaid_word(rest, "space", ":")) {
            at += 5;
            Block b = {.shape = SHAPE_SPACE, .span = 1};
            if (at < t.len && t.ptr[at] == ':' && (at++, !read_count(t, &at, MAX_SPAN, &b.span)))
                return false;
            if ((at < t.len && !is_space(t.ptr[at])) || add_block(r, b) < 0) return false;
            continue;
        }
        Spec spec;
        if (!read_spec(t, &at, &spec)) return false;
        i32 from = block_of(r, &spec);
        if (from < 0) return false;
        for (;;) {
            usize save = at;
            skip_spaces(t, &at);
            Link link;
            if (!read_link(r->arena, t, &at, &link)) {
                at = save; // mutate: ignore: spaces are skipped next
                break;
            }
            skip_spaces(t, &at);
            if (!read_spec(t, &at, &spec)) return false;
            i32 to = block_of(r, &spec);
            if (to < 0 || d->link_count >= MAX_LINKS) return false;
            link.from = (u32)from, link.to = (u32)to;
            d->links[d->link_count++] = link;
            from = to;
        }
    }
}

static bool read_columns(Reader *r, Str value) {
    u32 n = 0;
    if (!str_eq(value, S("auto"))) {
        usize at = 0;
        if (!read_count(value, &at, MAX_SPAN, &n) || at != value.len) return false;
    }
    if (r->depth)
        r->d->blocks[r->open[r->depth - 1]].columns = n;
    else
        r->d->root_columns = n;
    return true;
}

static bool read_diagram(Reader *r, const MermaidSource *src) {
    Diagram *d = r->d;
    if (src->head.len) return false;
    // Styles name blocks that may come later: they are kept and resolved at the end.
    Str styles[MAX_BLOCKS];
    Str style_ids[MAX_BLOCKS];
    Str class_lists[MAX_BLOCKS], class_names[MAX_BLOCKS];
    u32 style_count = 0, class_count = 0;
    for (u32 i = 0; i < src->count; i++) {
        Str line = src->lines[i].text, a, b;
        if (line.len && line.ptr[line.len - 1] == ';')
            line = str_trim(str_sub(line, 0, line.len - 1));
        if (mermaid_common_line(line, NULL)) continue;
        if (mermaid_word(line, "columns", NULL)) {
            if (!read_columns(r, mermaid_rest(line, 7))) // mutate: ignore: a blank follows
                return false;
        } else if (mermaid_word(line, "classDef", NULL)) {
            if (!mermaid_split(mermaid_rest(line, 8), S(" "), &a, &b) || d->class_count >= 64)
                return false;
            d->classes[d->class_count++] = (ClassDef){a, b};
        } else if (mermaid_word(line, "class", NULL)) {
            if (!mermaid_split(mermaid_rest(line, 5), S(" "), &a, &b) || class_count >= MAX_BLOCKS)
                return false;
            class_lists[class_count] = a, class_names[class_count++] = b;
        } else if (mermaid_word(line, "style", NULL)) {
            if (!mermaid_split(mermaid_rest(line, 5), S(" "), &a, &b) || style_count >= MAX_BLOCKS)
                return false;
            style_ids[style_count] = a, styles[style_count++] = b;
        } else if (!read_statements(r, line)) {
            return false;
        }
    }
    if (r->depth) return false;
    for (u32 i = 0; i < style_count; i++) {
        i32 k = find_block(d, style_ids[i]);
        if (k < 0) continue;
        Block *b = &d->blocks[k];
        b->css = b->css.len ? str_fmt(r->arena, "%.*s,%.*s", STR_ARG(b->css), STR_ARG(styles[i]))
                            : styles[i];
    }
    for (u32 i = 0; i < class_count; i++) {
        Str list = class_lists[i];
        while (list.len) {
            Str id = list, more = {0};
            mermaid_split(list, S(","), &id, &more);
            i32 k = find_block(d, id);
            if (k >= 0) d->blocks[k].cls = class_names[i];
            list = more;
        }
    }
    return d->block_count > 0;
}

// --- layout ---------------------------------------------------------------------------------

static void natural_size(Block *b, MermaidMetrics m) {
    MermaidSize t = mermaid_label_size(m, b->label);
    f32 w = t.w + 3 * m.cell_w, h = t.h + m.line_h;
    switch (b->shape) {
    case SHAPE_SPACE:
        w = h = 0; // mutate: ignore: cells are as large as the largest
        break;
    case SHAPE_CIRCLE:
    case SHAPE_DOUBLE_CIRCLE:
        w = h = sqrtf(t.w * t.w + t.h * t.h) + 2 * m.cell_w;
        break;
    case SHAPE_DIAMOND:
        w = t.w * 1.5f + 3 * m.cell_w, h = t.h * 1.5f + 1.5f * m.line_h;
        break;
    case SHAPE_HEXAGON:
    case SHAPE_LEAN_RIGHT:
    case SHAPE_LEAN_LEFT:
    case SHAPE_TRAPEZOID:
    case SHAPE_TRAPEZOID_ALT:
        w += h;
        break;
    case SHAPE_SUBROUTINE:
        w += 2 * m.cell_w;
        break;
    case SHAPE_CYLINDER:
        h += m.line_h * 0.8f;
        break;
    case SHAPE_ARROW:
        h = t.h + 2 * m.line_h;
        w = t.w + 2 * m.cell_w + ((b->dirs & (DIR_LEFT | DIR_RIGHT)) ? h : 0);
        if (b->dirs & (DIR_UP | DIR_DOWN)) h += w * 0.5f;
        break;
    default:
        break;
    }
    b->w = w, b->h = h;
}

// The cells of a container's blocks, row after row; its count of columns and of rows.
static void grid(Diagram *d, i32 container, u32 columns, u32 *cols, u32 *rows) {
    u32 n = columns;
    if (!n) {
        n = 0;
        for (u32 i = 0; i < d->block_count; i++)
            if (d->blocks[i].parent == container) n += d->blocks[i].span;
        n = MAX(n, 1u); // mutate: ignore: an empty container is 4 pads wide
    }
    u32 col = 0, row = 0;
    bool any = false; // mutate: ignore: an empty one is as tall with a row
    for (u32 i = 0; i < d->block_count; i++) {
        Block *b = &d->blocks[i];
        if (b->parent != container) continue;
        b->span = MIN(b->span, n);
        if (col + b->span > n) col = 0, row++;
        b->col = col, b->row = row;
        col += b->span;
        any = true;
    }
    *cols = n;
    *rows = any ? row + 1 : 0; // mutate: ignore: as above
}

// The cell of a container that holds every block it has at its natural size.
static void cell_size(const Diagram *d, i32 container, f32 pad, f32 *cw, f32 *ch) {
    *cw = *ch = 0; // mutate: ignore: an empty container is 4 pads wide
    for (u32 i = 0; i < d->block_count; i++) {
        const Block *b = &d->blocks[i];
        if (b->parent != container) continue;
        *cw = MAX(*cw, (b->w - pad * (f32)(b->span - 1)) / (f32)b->span);
        *ch = MAX(*ch, b->h);
    }
}

// Places the blocks of a container in the box it was given, cells stretched to fill it.
static void place(Diagram *d, i32 container, f32 x, f32 y, f32 w, f32 h, u32 cols, u32 rows,
                  f32 pad) {
    f32 cw = (w - pad * (f32)(cols - 1)) / (f32)cols;
    f32 ch = rows ? (h - pad * (f32)(rows - 1)) / (f32)rows : 0; // mutate: ignore: rows is never 0
    for (u32 i = 0; i < d->block_count; i++) {
        Block *b = &d->blocks[i];
        if (b->parent != container) continue;
        b->x = x + (f32)b->col * (cw + pad);
        b->y = y + (f32)b->row * (ch + pad);
        b->w = cw * (f32)b->span + pad * (f32)(b->span - 1);
        b->h = ch;
    }
}

static void layout(Diagram *d, MermaidMetrics m, f32 *width, f32 *height) {
    f32 pad = roundf(MAX(m.cell_w, m.gap * 0.3f));
    for (u32 i = 0; i < d->block_count; i++)
        if (d->blocks[i].shape != SHAPE_GROUP) natural_size(&d->blocks[i], m);
    // Composite blocks from the innermost out: one is always after the one it is in.
    for (u32 i = d->block_count; i-- > 0;) {
        Block *b = &d->blocks[i];
        if (b->shape != SHAPE_GROUP) continue;
        grid(d, (i32)i, b->columns, &b->cols, &b->rows);
        cell_size(d, (i32)i, pad, &b->cw, &b->ch);
        b->w = (f32)b->cols * b->cw + pad * (f32)(b->cols + 1);
        b->h = b->rows ? (f32)b->rows * b->ch + pad * (f32)(b->rows + 1) : 2 * pad;
        b->w = MAX(b->w, 4 * pad);
    }
    u32 cols, rows;
    grid(d, -1, d->root_columns, &cols, &rows);
    f32 cw, ch;
    cell_size(d, -1, pad, &cw, &ch);
    *width = (f32)cols * cw + pad * (f32)(cols - 1);
    *height = rows ? (f32)rows * ch + pad * (f32)(rows - 1) : 0;
    place(d, -1, 0, 0, *width, *height, cols, MAX(rows, 1u), pad); // mutate: ignore: a row at least
    for (u32 i = 0; i < d->block_count; i++) {
        Block *b = &d->blocks[i];
        if (b->shape == SHAPE_GROUP)
            place(d, (i32)i, b->x + pad, b->y + pad, b->w - 2 * pad, b->h - 2 * pad, b->cols,
                  MAX(b->rows, 1u), pad); // mutate: ignore: no row: nothing placed
    }
}

// --- painting -------------------------------------------------------------------------------

// An arrow along the box, with heads at the ends `dirs` asks for. Its outline, around, as a
// closed line; its inside as a shaft and triangles, which are convex.
static void draw_arrow(MermaidScene *s, f32 x, f32 y, f32 w, f32 h, bool across, bool head_a,
                       bool head_b, MermaidPaint fill, MermaidPaint stroke, f32 sw) {
    // In (u, v): u along the arrow, v across it; mapped back at the end.
    f32 len = across ? w : h, room = across ? h : w;
    // No fatter than it is long, however wide its cell: centred across it.
    f32 thick = MIN(room, len * 0.75f), off = (room - thick) * 0.5f;
    f32 head = MIN(thick * 0.5f, len * 0.4f), shaft = thick * 0.25f, mid = thick * 0.5f;
    f32 u0 = head_a ? head : 0, u1 = head_b ? len - head : len;
    MermaidPoint p[11];
    u32 n = 0;
    p[n++] = (MermaidPoint){u0, mid - shaft};
    p[n++] = (MermaidPoint){u1, mid - shaft};
    if (head_b) {
        p[n++] = (MermaidPoint){u1, 0};
        p[n++] = (MermaidPoint){len, mid};
        p[n++] = (MermaidPoint){u1, thick};
    }
    p[n++] = (MermaidPoint){u1, mid + shaft};
    p[n++] = (MermaidPoint){u0, mid + shaft};
    if (head_a) {
        p[n++] = (MermaidPoint){u0, thick};
        p[n++] = (MermaidPoint){0, mid};
        p[n++] = (MermaidPoint){u0, 0};
    }
    p[n++] = p[0];
    for (u32 i = 0; i < n; i++)
        p[i] = across ? (MermaidPoint){x + p[i].x, y + off + p[i].y}
                      : (MermaidPoint){x + off + p[i].y, y + p[i].x};
    MermaidPaint none = mermaid_paint(MERMAID_TONE_NONE);
    MermaidPoint q[4] = {p[0], p[1], head_b ? p[5] : p[2], head_b ? p[6] : p[3]};
    mermaid_polygon(s, q, 4, fill, none, 0);
    if (head_b) mermaid_polygon(s, p + 2, 3, fill, none, 0);
    if (head_a) mermaid_polygon(s, p + n - 4, 3, fill, none, 0);
    mermaid_line(s, p, n, stroke, sw, MERMAID_DASH_NONE);
}

static void draw_shape(MermaidScene *s, const Block *b, MermaidPaint fill, MermaidPaint stroke,
                       f32 sw) {
    MermaidMetrics m = s->m;
    f32 x = b->x, y = b->y, w = b->w, h = b->h;
    MermaidPaint none = mermaid_paint(MERMAID_TONE_NONE);
    f32 d = h * 0.3f;
    switch (b->shape) {
    case SHAPE_CIRCLE:
    case SHAPE_DOUBLE_CIRCLE: {
        f32 r = MIN(w, h) * 0.5f, cx = x + w * 0.5f, cy = y + h * 0.5f;
        mermaid_rect(s, cx - r, cy - r, 2 * r, 2 * r, fill, stroke, sw, r);
        f32 r2 = r - m.cell_w * 0.5f;
        if (b->shape == SHAPE_DOUBLE_CIRCLE && r2 > 0)
            mermaid_rect(s, cx - r2, cy - r2, 2 * r2, 2 * r2, none, stroke, sw, r2);
        break;
    }
    case SHAPE_CYLINDER: {
        enum { N = 24 };
        f32 ry = MIN(h * 0.15f, m.line_h * 0.4f), rx = w * 0.5f, cx = x + rx;
        MermaidPoint p[2 * N + 2], front[N + 1];
        u32 n = 0;
        for (u32 i = 0; i <= N; i++) { // the bottom, left to right, then the top, back
            f32 a = 3.14159265f * (f32)i / N;
            p[n++] = (MermaidPoint){cx - rx * cosf(a), y + h - ry + ry * sinf(a)};
        }
        for (u32 i = 0; i <= N; i++) {
            f32 a = 3.14159265f * (f32)i / N;
            p[n++] = (MermaidPoint){cx + rx * cosf(a), y + ry - ry * sinf(a)};
            front[i] = (MermaidPoint){cx + rx * cosf(a), y + ry + ry * sinf(a)};
        }
        mermaid_polygon(s, p, n, fill, stroke, sw);
        mermaid_line(s, front, N + 1, stroke, sw, MERMAID_DASH_NONE);
        break;
    }
    case SHAPE_ARROW: {
        bool horizontal = b->dirs & (DIR_LEFT | DIR_RIGHT),
             vertical = b->dirs & (DIR_UP | DIR_DOWN);
        if (horizontal)
            draw_arrow(s, x, y + (vertical ? h * 0.25f : 0), w, vertical ? h * 0.5f : h, true,
                       b->dirs & DIR_LEFT, b->dirs & DIR_RIGHT, fill, stroke, sw);
        if (vertical)
            draw_arrow(s, x + (horizontal ? w * 0.3f : 0), y, horizontal ? w * 0.4f : w, h, false,
                       b->dirs & DIR_UP, b->dirs & DIR_DOWN, fill, stroke, sw);
        break;
    }
    case SHAPE_GROUP:
        mermaid_rect(s, x, y, w, h, mermaid_paint(MERMAID_TONE_GROUP),
                     mermaid_paint(MERMAID_TONE_GRID), sw, m.line_h * 0.25f);
        break;
    default: {
        MermaidPoint p[6];
        u32 n = 0;
        switch (b->shape) {
        case SHAPE_ASYMMETRIC: // fanned from its top right corner, which sees the notch
            p[0] = (MermaidPoint){x + w, y}, p[1] = (MermaidPoint){x + w, y + h};
            p[2] = (MermaidPoint){x, y + h}, p[3] = (MermaidPoint){x + h * 0.25f, y + h * 0.5f};
            p[4] = (MermaidPoint){x, y}, n = 5;
            break;
        case SHAPE_DIAMOND:
            p[0] = (MermaidPoint){x + w * 0.5f, y}, p[1] = (MermaidPoint){x + w, y + h * 0.5f};
            p[2] = (MermaidPoint){x + w * 0.5f, y + h}, p[3] = (MermaidPoint){x, y + h * 0.5f};
            n = 4;
            break;
        case SHAPE_HEXAGON:
            p[0] = (MermaidPoint){x + h * 0.5f, y}, p[1] = (MermaidPoint){x + w - h * 0.5f, y};
            p[2] = (MermaidPoint){x + w, y + h * 0.5f},
            p[3] = (MermaidPoint){x + w - h * 0.5f, y + h};
            p[4] = (MermaidPoint){x + h * 0.5f, y + h}, p[5] = (MermaidPoint){x, y + h * 0.5f};
            n = 6;
            break;
        case SHAPE_LEAN_RIGHT:
            p[0] = (MermaidPoint){x + d, y}, p[1] = (MermaidPoint){x + w, y};
            p[2] = (MermaidPoint){x + w - d, y + h}, p[3] = (MermaidPoint){x, y + h}, n = 4;
            break;
        case SHAPE_LEAN_LEFT:
            p[0] = (MermaidPoint){x, y}, p[1] = (MermaidPoint){x + w - d, y};
            p[2] = (MermaidPoint){x + w, y + h}, p[3] = (MermaidPoint){x + d, y + h}, n = 4;
            break;
        case SHAPE_TRAPEZOID:
            p[0] = (MermaidPoint){x + d, y}, p[1] = (MermaidPoint){x + w - d, y};
            p[2] = (MermaidPoint){x + w, y + h}, p[3] = (MermaidPoint){x, y + h}, n = 4;
            break;
        case SHAPE_TRAPEZOID_ALT:
            p[0] = (MermaidPoint){x, y}, p[1] = (MermaidPoint){x + w, y};
            p[2] = (MermaidPoint){x + w - d, y + h}, p[3] = (MermaidPoint){x + d, y + h}, n = 4;
            break;
        default:
            break;
        }
        if (n) {
            mermaid_polygon(s, p, n, fill, stroke, sw);
            break;
        }
        f32 radius = b->shape == SHAPE_STADIUM ? h * 0.5f
                     : b->shape == SHAPE_ROUND ? m.line_h * 0.5f
                                               : m.line_h * 0.2f;
        mermaid_rect(s, x, y, w, h, fill, stroke, sw, MIN(radius, MIN(w, h) * 0.5f));
        f32 inset = m.cell_w;
        if (b->shape == SHAPE_SUBROUTINE) {
            mermaid_segment(s, x + inset, y, x + inset, y + h, stroke, sw, MERMAID_DASH_NONE);
            mermaid_segment(s, x + w - inset, y, x + w - inset, y + h, stroke, sw,
                            MERMAID_DASH_NONE);
        }
    }
    }
}

// Where the line from the middle of a box toward (tx, ty) leaves it.
static MermaidPoint box_edge(const Block *b, f32 tx, f32 ty) {
    f32 cx = b->x + b->w * 0.5f, cy = b->y + b->h * 0.5f, dx = tx - cx, dy = ty - cy;
    f32 sx = fabsf(dx) > 1e-3f ? b->w * 0.5f / fabsf(dx) : 1e9f;
    f32 sy = fabsf(dy) > 1e-3f ? b->h * 0.5f / fabsf(dy) : 1e9f;
    f32 t = MIN(1, MIN(sx, sy));
    return (MermaidPoint){cx + dx * t, cy + dy * t};
}

static void style_of(const Diagram *d, const Block *b, MermaidStyle *style) {
    *style = (MermaidStyle){0};
    for (u32 k = 0; k < d->class_count && b->cls.len; k++)
        if (str_eq(d->classes[k].name, b->cls)) mermaid_style_read(d->classes[k].css, style);
    if (b->css.len) mermaid_style_read(b->css, style);
}

bool mermaid_draw_block(MermaidScene *s, const MermaidSource *src) {
    Reader r = {.arena = s->arena};
    r.d = arena_push_zero(s->arena, sizeof *r.d, _Alignof(Diagram));
    if (!read_diagram(&r, src)) return false;
    Diagram *d = r.d;
    MermaidMetrics m = s->m;
    f32 width, height;
    layout(d, m, &width, &height);
    f32 thin = MAX(1, roundf(m.line_h / 13)), sw = MAX(thin, 1.25f);
    MermaidPaint page = mermaid_paint(MERMAID_TONE_PAGE), none = mermaid_paint(MERMAID_TONE_NONE);
    // An empty frame for the whole, so that spaces at the edges keep their room.
    mermaid_rect(s, 0, 0, width, height, none, none, 0, 0);
    for (u32 i = 0; i < d->block_count; i++) {
        const Block *b = &d->blocks[i];
        if (b->shape == SHAPE_SPACE) continue;
        MermaidStyle style;
        style_of(d, b, &style);
        // The page under a block, so that the faint fill reads the same over a composite one.
        if (b->shape != SHAPE_GROUP) draw_shape(s, b, page, none, 0);
        u32 first = s->item_count;
        draw_shape(s, b, mermaid_paint(MERMAID_TONE_NODE), mermaid_paint(MERMAID_TONE_EDGE), sw);
        for (u32 k = first; k < s->item_count; k++) mermaid_style_apply(&style, &s->items[k]);
    }
    MermaidPaint dim = mermaid_paint(MERMAID_TONE_DIM);
    for (u32 i = 0; i < d->link_count; i++) {
        const Link *l = &d->links[i];
        const Block *a = &d->blocks[l->from], *b = &d->blocks[l->to];
        if (l->from == l->to) continue;
        MermaidPoint p[2] = {box_edge(a, b->x + b->w * 0.5f, b->y + b->h * 0.5f),
                             box_edge(b, a->x + a->w * 0.5f, a->y + a->h * 0.5f)};
        mermaid_link(s, p, 2, l->tail, l->head, dim, l->thick ? thin * 2.5f : thin, l->dash);
    }
    for (u32 i = 0; i < d->block_count; i++) {
        const Block *b = &d->blocks[i];
        if (b->shape == SHAPE_SPACE || b->shape == SHAPE_GROUP) // mutate: ignore: no label
            continue;
        MermaidStyle style;
        style_of(d, b, &style);
        u32 first = s->item_count;
        mermaid_label_at(s, b->x + b->w * 0.5f, b->y + b->h * 0.5f, b->label, MERMAID_CENTER, 0,
                         mermaid_paint(MERMAID_TONE_TEXT));
        for (u32 k = first; k < s->item_count; k++) mermaid_style_apply(&style, &s->items[k]);
    }
    for (u32 i = 0; i < d->link_count; i++) {
        const Link *l = &d->links[i];
        const Block *a = &d->blocks[l->from], *b = &d->blocks[l->to];
        mermaid_label_patch(s, (a->x + a->w * 0.5f + b->x + b->w * 0.5f) * 0.5f,
                            (a->y + a->h * 0.5f + b->y + b->h * 0.5f) * 0.5f, l->label, dim);
    }
    mermaid_finish(s, src->title);
    return true;
}
