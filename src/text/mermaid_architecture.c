// Architecture diagrams ("architecture-beta", "architecture"): services with icons, in groups,
// joined by edges that leave and reach them by the side the author names.
//
// Understood: `group id(icon)[Title]` and `group id[Title]`, optionally `in parent`;
// `service id(icon)[Title]`, `service id("text")[Title]` (a text in place of an icon) and
// `service id[Title]`, optionally `in group`; `junction id`, optionally `in group`; edges
// `a:R -- L:b`, with the sides L, R, T and B, an arrow at either end or both (`<--`, `-->`,
// `<-->`), a title `-[Title]-` and the modifier `{group}` after an id (`a{group}:R -- L:b`,
// the edge then meets the frame of the service's group). The icons cloud, database, disk,
// internet and server are drawn as small pictograms; any other name (an iconify name such as
// `logos:aws`) as a question mark on the icon's square, as Mermaid does for an icon it has not
// got. A `title` line is shown (the front matter's title first); accTitle and accDescr are
// passed over. Refused: an unknown statement, a group or service in a group not declared before
// it, an edge to an id not declared, ids declared twice, groups nested deeper than 16, more
// than 200 services or 300 edges.
//
// Layout: Mermaid places the services with a force layout constrained by the sides of the
// edges. Here they are placed on a grid instead, from the first one declared, along the edges:
// `a:R -- L:b` puts b one column to the right of a, `a:B -- T:b` one row below, `a:R -- T:b`
// one to the right and one below; a cell taken already pushes it further the same way. Each
// set of services not joined to the others goes to the right of the previous one. Groups are
// dashed frames around their services and their groups, which can come to cover a service of
// another group when the edges ask for that; a group with nothing in it is not drawn. Edges go
// out level or upright from the sides named, with at most two turns.
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

#define MAX_SERVICES 200
#define MAX_GROUPS 64
#define MAX_EDGES 300
#define MAX_DEPTH 16
#define PI_F 3.14159265f

typedef enum Side { SIDE_L, SIDE_R, SIDE_T, SIDE_B } Side;

typedef struct Group {
    Str id, title, icon;
    i32 parent;
    u32 depth;
    bool any; // it holds something, and x0..y1 is its frame
    f32 x0, y0, x1, y1;
} Group;

typedef struct Service {
    Str id, title, icon;
    bool text_icon, junction, placed;
    i32 group;
    u32 component; // which set of services joined together it is in
    i32 gx, gy;
    f32 cx, cy; // the middle of its icon
} Service;

typedef struct Edge {
    u32 a, b;
    u8 side_a, side_b; // Side
    bool group_a, group_b, arrow_a, arrow_b;
    Str title;
} Edge;

typedef struct Diagram {
    Service services[MAX_SERVICES];
    Group groups[MAX_GROUPS];
    Edge edges[MAX_EDGES];
    u32 service_count, group_count, edge_count;
    Str title; // a title statement's
} Diagram;

static bool id_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-' || (u8)c >= 0x80;
}

static Str read_id(Str t, usize *at) {
    usize start = *at;
    // A dash is part of an id, but not the start of an edge's line.
    while (
        *at < t.len && id_char(t.ptr[*at]) &&
        !(t.ptr[*at] == '-' && *at + 1 < t.len && (t.ptr[*at + 1] == '-' || t.ptr[*at + 1] == '[')))
        (*at)++;
    return str_sub(t, start, *at);
}

static void skip_spaces(Str t, usize *at) {
    while (*at < t.len && (t.ptr[*at] == ' ' || t.ptr[*at] == '\t')) (*at)++;
}

// What is between `open` and `close` at *at, which is moved past it; false when there is no
// such thing there.
static bool read_between(Str t, usize *at, char open, char close, Str *out) {
    if (*at >= t.len || t.ptr[*at] != open) return false;
    usize end = str_find_char(str_sub(t, *at + 1, t.len), close);
    if (end == STR_NPOS) return false;
    *out = str_sub(t, *at + 1, *at + 1 + end);
    *at += end + 2;
    return true;
}

static i32 find_service(const Diagram *d, Str id) {
    for (u32 i = 0; i < d->service_count; i++)
        if (str_eq(d->services[i].id, id)) return (i32)i;
    return -1;
}

static i32 find_group(const Diagram *d, Str id) {
    for (u32 i = 0; i < d->group_count; i++)
        if (str_eq(d->groups[i].id, id)) return (i32)i;
    return -1;
}

// `in group` at the end of a declaration: the group, -1 for none; false when there is
// something else or the group is not known.
static bool read_in(const Diagram *d, Str t, usize at, i32 *group) {
    Str rest = str_trim(str_sub(t, at, t.len));
    *group = -1;
    if (!rest.len) return true;
    if (!mermaid_word(rest, "in", NULL)) return false;
    *group = find_group(d, mermaid_rest(rest, 2));
    return *group >= 0;
}

// `group ...`, `service ...` or `junction ...`, after the word.
static bool read_declaration(Arena *arena, Diagram *d, Str t, u32 kind) {
    usize at = 0;
    Str id = read_id(t, &at), icon = {0}, title = {0};
    if (!id.len || find_service(d, id) >= 0 || find_group(d, id) >= 0) return false;
    bool text_icon = false;
    if (kind != 2) {
        if (read_between(t, &at, '(', ')', &icon)) {
            text_icon = icon.len >= 2 && icon.ptr[0] == '"' && icon.ptr[icon.len - 1] == '"';
            icon = text_icon ? mermaid_label(arena, icon) : str_trim(icon);
        }
        if (at < t.len && t.ptr[at] == '[') {
            if (!read_between(t, &at, '[', ']', &title)) return false;
            title = mermaid_label(arena, title);
        }
    }
    if (at < t.len && t.ptr[at] != ' ' && t.ptr[at] != '\t') return false;
    i32 in;
    if (!read_in(d, t, at, &in)) return false;
    if (kind == 0) {
        if (d->group_count >= MAX_GROUPS) return false;
        u32 depth = in >= 0 ? d->groups[in].depth + 1 : 0;
        if (depth >= MAX_DEPTH) return false;
        d->groups[d->group_count++] =
            (Group){.id = id, .title = title, .icon = icon, .parent = in, .depth = depth};
        return true;
    }
    if (d->service_count >= MAX_SERVICES) return false;
    d->services[d->service_count++] = (Service){.id = id,
                                                .title = title,
                                                .icon = icon,
                                                .text_icon = text_icon,
                                                .junction = kind == 2,
                                                .group = in};
    return true;
}

static bool read_side(Str t, usize *at, u8 *side) {
    if (*at >= t.len) return false;
    const char *p = strchr("LRTB", t.ptr[*at]);
    if (!p || !t.ptr[*at]) return false;
    *side = (u8)(p - "LRTB");
    (*at)++;
    return true;
}

static bool read_group_mark(Str t, usize *at) {
    if (!str_starts_with(str_sub(t, *at, t.len), S("{group}"))) return false;
    *at += 7;
    return true;
}

// `a{group}:R <-[Title]-> L:b{group}`.
static bool read_edge(Arena *arena, Diagram *d, Str t) {
    Edge e = {0};
    usize at = 0;
    i32 a = find_service(d, read_id(t, &at));
    e.group_a = read_group_mark(t, &at);
    if (a < 0 || at >= t.len || t.ptr[at++] != ':' || !read_side(t, &at, &e.side_a)) return false;
    skip_spaces(t, &at);
    if (at < t.len && t.ptr[at] == '<') e.arrow_a = true, at++;
    if (str_starts_with(str_sub(t, at, t.len), S("--"))) {
        at += 2;
    } else if (str_starts_with(str_sub(t, at, t.len), S("-["))) {
        at++;
        if (!read_between(t, &at, '[', ']', &e.title) || at >= t.len || t.ptr[at++] != '-')
            return false;
        e.title = mermaid_label(arena, e.title);
    } else {
        return false;
    }
    if (at < t.len && t.ptr[at] == '>') e.arrow_b = true, at++;
    skip_spaces(t, &at);
    if (!read_side(t, &at, &e.side_b) || at >= t.len || t.ptr[at++] != ':') return false;
    i32 b = find_service(d, read_id(t, &at));
    e.group_b = read_group_mark(t, &at);
    if (b < 0 || at != t.len || d->edge_count >= MAX_EDGES) return false;
    e.a = (u32)a, e.b = (u32)b;
    d->edges[d->edge_count++] = e;
    return true;
}

static bool read_diagram(Arena *arena, const MermaidSource *src, Diagram *d) {
    if (src->head.len) return false; // mutate: ignore: an empty scene is refused
    for (u32 i = 0; i < src->count; i++) {
        Str line = src->lines[i].text;
        Str title = {0};
        if (mermaid_common_line(line, &title)) {
            if (title.len) d->title = mermaid_label(arena, title);
            continue;
        }
        bool ok;
        if (mermaid_word(line, "group", NULL))
            ok = read_declaration(arena, d, mermaid_rest(line, 5), 0); // mutate: ignore: a blank
        else if (mermaid_word(line, "service", NULL))
            ok = read_declaration(arena, d, mermaid_rest(line, 7), 1); // mutate: ignore: a blank
        else if (mermaid_word(line, "junction", NULL))
            ok = read_declaration(arena, d, mermaid_rest(line, 8), 2); // mutate: ignore: a blank
        else
            ok = read_edge(arena, d, line);
        if (!ok) return false;
    }
    return d->service_count > 0 || d->group_count > 0; // mutate: ignore: an empty scene is refused
}

// --- layout ---------------------------------------------------------------------------------

static const i32 k_dx[4] = {-1, 1, 0, 0}, k_dy[4] = {0, 0, -1, 1};

// Where the other end of an edge goes from this one, as a step on the grid: toward the side
// this end leaves by and away from the side the other end comes in by.
static void step_of(u8 from_side, u8 to_side, i32 *dx, i32 *dy) {
    i32 x = k_dx[from_side] - k_dx[to_side], y = k_dy[from_side] - k_dy[to_side];
    if (!x && !y) x = k_dx[from_side], y = k_dy[from_side];
    *dx = CLAMP(x, -1, 1), *dy = CLAMP(y, -1, 1);
}

static bool taken(const Diagram *d, u32 component, i32 gx, i32 gy) {
    for (u32 i = 0; i < d->service_count; i++) {
        const Service *s = &d->services[i];
        if (s->placed && s->component == component && s->gx == gx && s->gy == gy) return true;
    }
    return false;
}

// Each set of services joined together placed from its first one, then moved right of the
// sets before it.
static void place_on_grid(Arena *arena, Diagram *d) {
    u32 *queue = arena_alloc_n(arena, u32, MAX(d->service_count, 1u)); // mutate: ignore: a size
    i32 next_x = 0;    // mutate: ignore: the picture is moved to (0, 0)
    u32 component = 0; // mutate: ignore: a name only
    for (u32 root = 0; root < d->service_count; root++) {
        if (d->services[root].placed) continue;
        component++;
        Service *r = &d->services[root];
        r->placed = true, r->component = component, r->gx = r->gy = 0;
        u32 head = 0, tail = 0;
        queue[tail++] = root;
        i32 min_x = 0, max_x = 0;
        while (head < tail) {
            u32 u = queue[head++];
            for (u32 k = 0; k < d->edge_count; k++) {
                const Edge *e = &d->edges[k];
                u32 v;
                i32 dx, dy;
                if (e->a == u && e->b != u)
                    v = e->b, step_of(e->side_a, e->side_b, &dx, &dy);
                else if (e->b == u && e->a != u)
                    v = e->a, step_of(e->side_b, e->side_a, &dx, &dy);
                else
                    continue;
                Service *s = &d->services[v];
                if (s->placed) continue;
                i32 gx = d->services[u].gx + dx, gy = d->services[u].gy + dy;
                while (taken(d, component, gx, gy)) gx += dx, gy += dy;
                s->placed = true, s->component = component, s->gx = gx, s->gy = gy;
                min_x = MIN(min_x, gx), max_x = MAX(max_x, gx);
                queue[tail++] = v;
            }
        }
        for (u32 k = 0; k < tail; k++) d->services[queue[k]].gx += next_x - min_x;
        next_x += max_x - min_x + 1;
    }
}

typedef struct Geometry {
    f32 icon, title_h, pad, head, step_x, step_y;
} Geometry;

// A service's box: its icon and the title under it.
static void service_box(const Geometry *g, MermaidMetrics m, const Service *s, f32 *x0, f32 *y0,
                        f32 *x1, f32 *y1) {
    f32 half = s->junction ? m.line_h * 0.5f : g->icon * 0.5f;
    f32 w = s->junction ? half : MAX(half, mermaid_label_size(m, s->title).w * 0.5f);
    *x0 = s->cx - w, *x1 = s->cx + w, *y0 = s->cy - half;
    *y1 = s->cy + half + (s->title.len ? g->title_h : 0);
}

// A group's title as its head shows it: the head has room for one line.
static Str head_title(Str title) {
    usize nl = str_find_char(title, '\n');
    return nl == STR_NPOS ? title : str_sub(title, 0, nl);
}

static void layout(Arena *arena, Diagram *d, MermaidMetrics m, Geometry *g) {
    place_on_grid(arena, d);
    g->icon = roundf(m.line_h * 3.5f);
    g->pad = roundf(m.line_h * 0.8f);
    g->head = roundf(m.line_h * 1.5f);
    f32 widest = g->icon, title_h = 0;
    for (u32 i = 0; i < d->service_count; i++) {
        MermaidSize size = mermaid_label_size(m, d->services[i].title);
        if (!d->services[i].title.len) continue;
        widest = MAX(widest, size.w), title_h = MAX(title_h, size.h);
    }
    g->title_h = title_h ? title_h + m.line_h * 0.4f : 0;
    u32 depth = 0;
    for (u32 i = 0; i < d->group_count; i++) depth = MAX(depth, d->groups[i].depth + 1);
    // Between two cells, room for the frames of the groups either side and for the titles
    // of edges.
    f32 edge_w = 0, edge_h = 0;
    for (u32 i = 0; i < d->edge_count; i++) {
        if (!d->edges[i].title.len) continue;
        MermaidSize size = mermaid_label_size(m, d->edges[i].title);
        edge_w = MAX(edge_w, size.w + 2 * m.cell_w), edge_h = MAX(edge_h, size.h);
    }
    g->step_x = widest + MAX(m.gap * 1.5f, 4 * m.cell_w) + (f32)depth * 2 * g->pad + edge_w;
    g->step_y = g->icon + g->title_h + MAX(m.gap, 2 * m.line_h) +
                (f32)depth * (2 * g->pad + g->head) + edge_h;
    for (u32 i = 0; i < d->service_count; i++) {
        Service *s = &d->services[i];
        s->cx = (f32)s->gx * g->step_x, s->cy = (f32)s->gy * g->step_y;
    }
    // Frames from the innermost groups out, each around what it holds.
    for (u32 level = depth; level-- > 0;) {
        // The slot after the last group holds nothing.
        for (u32 i = 0; i < d->group_count; i++) { // mutate: ignore: see above
            Group *gr = &d->groups[i];
            if (gr->depth != level) continue;
            for (u32 k = 0; k < d->service_count; k++) {
                const Service *s = &d->services[k];
                if (s->group != (i32)i) continue;
                f32 x0, y0, x1, y1;
                service_box(g, m, s, &x0, &y0, &x1, &y1);
                if (!gr->any) gr->x0 = x0, gr->y0 = y0, gr->x1 = x1, gr->y1 = y1, gr->any = true;
                gr->x0 = MIN(gr->x0, x0), gr->y0 = MIN(gr->y0, y0);
                gr->x1 = MAX(gr->x1, x1), gr->y1 = MAX(gr->y1, y1);
            }
            // A parent comes first, so group 0 is no child; the slot after the last, none.
            for (u32 k = 0; k < d->group_count; k++) { // mutate: ignore: see above
                const Group *c = &d->groups[k];
                if (c->parent != (i32)i || !c->any) continue;
                if (!gr->any)
                    gr->x0 = c->x0, gr->y0 = c->y0, gr->x1 = c->x1, gr->y1 = c->y1, gr->any = true;
                gr->x0 = MIN(gr->x0, c->x0), gr->y0 = MIN(gr->y0, c->y0);
                gr->x1 = MAX(gr->x1, c->x1), gr->y1 = MAX(gr->y1, c->y1);
            }
            if (!gr->any) continue;
            gr->x0 -= g->pad, gr->x1 += g->pad, gr->y1 += g->pad;
            gr->y0 -= g->pad + g->head;
            f32 title_w =
                mermaid_text_width(m, head_title(gr->title)) + m.line_h * 1.5f + 2 * g->pad;
            gr->x1 = MAX(gr->x1, gr->x0 + title_w);
        }
    }
}

// Where an edge meets a service: the middle of the side of its icon (below its title for the
// bottom), or the frame of its group with {group}.
static MermaidPoint end_point(const Diagram *d, const Geometry *g, MermaidMetrics m,
                              const Service *s, u8 side, bool to_group) {
    f32 x0, y0, x1, y1;
    service_box(g, m, s, &x0, &y0, &x1, &y1);
    f32 half = s->junction ? 0 : g->icon * 0.5f;
    MermaidPoint p = {s->cx + (f32)k_dx[side] * half, s->cy};
    if (side == SIDE_T) p.y = s->junction ? s->cy : y0;
    if (side == SIDE_B) p.y = s->junction ? s->cy : y1;
    if (to_group && s->group >= 0 && d->groups[s->group].any) {
        const Group *gr = &d->groups[s->group];
        if (side == SIDE_L) p.x = gr->x0;
        if (side == SIDE_R) p.x = gr->x1;
        if (side == SIDE_T) p.y = gr->y0;
        if (side == SIDE_B) p.y = gr->y1;
    }
    return p;
}

// The corners of an edge from a (leaving by side sa) to b (coming in by sb), level and
// upright pieces only; their count.
static u32 route(MermaidPoint a, u8 sa, MermaidPoint b, u8 sb, f32 stub, MermaidPoint *out) {
    bool level_a = sa == SIDE_L || sa == SIDE_R, level_b = sb == SIDE_L || sb == SIDE_R;
    u32 n = 0;
    out[n++] = a;
    if (level_a && level_b && fabsf(a.y - b.y) > 0.5f) {
        f32 mx = (a.x + b.x) * 0.5f;
        if (sa == sb) mx = sa == SIDE_R ? MAX(a.x, b.x) + stub : MIN(a.x, b.x) - stub;
        out[n++] = (MermaidPoint){mx, a.y};
        out[n++] = (MermaidPoint){mx, b.y};
    } else if (!level_a && !level_b && fabsf(a.x - b.x) > 0.5f) {
        f32 my = (a.y + b.y) * 0.5f;
        if (sa == sb) my = sa == SIDE_B ? MAX(a.y, b.y) + stub : MIN(a.y, b.y) - stub;
        out[n++] = (MermaidPoint){a.x, my};
        out[n++] = (MermaidPoint){b.x, my};
    } else if (level_a && !level_b) {
        out[n++] = (MermaidPoint){b.x, a.y};
    } else if (!level_a && level_b) {
        out[n++] = (MermaidPoint){a.x, b.y};
    }
    out[n++] = b;
    return n;
}

// --- painting -------------------------------------------------------------------------------

static bool icon_is(Str icon, const char *name) {
    return str_eq(icon, str_from_cstr(name));
}

static bool icon_known(Str icon) {
    return icon_is(icon, "cloud") || icon_is(icon, "database") || icon_is(icon, "disk") ||
           icon_is(icon, "internet") || icon_is(icon, "server");
}

// The pictogram of a built-in icon in the square (x, y, size), in the page's color.
static void pictogram(MermaidScene *s, Str icon, f32 x, f32 y, f32 size) {
    MermaidPaint ink = mermaid_paint(MERMAID_TONE_PAGE), none = mermaid_paint(MERMAID_TONE_NONE);
    f32 is = size * 0.6f, ix = x + size * 0.2f, iy = y + size * 0.2f, lw = MAX(1, size / 22);
    if (icon_is(icon, "server")) {
        f32 h = is / 3;
        for (u32 k = 0; k < 3; k++) {
            f32 ry = iy + (f32)k * h;
            mermaid_rect(s, ix, ry + lw * 0.5f, is, h - lw, none, ink, lw, h * 0.15f);
            f32 r = MAX(lw, h * 0.12f);
            mermaid_rect(s, ix + h * 0.35f - r, ry + h * 0.5f - r, 2 * r, 2 * r, ink, none, 0, r);
        }
    } else if (icon_is(icon, "database")) {
        f32 ry = is * 0.14f;
        MermaidPoint arc[2][17];
        for (u32 i = 0; i <= 16; i++) {
            f32 a = PI_F * (f32)i / 16;
            f32 px = ix + is * 0.5f - is * 0.5f * cosf(a), dy = ry * sinf(a);
            arc[0][i] = (MermaidPoint){px, iy + is * 0.5f + dy};
            arc[1][i] = (MermaidPoint){px, iy + is - ry + dy};
        }
        mermaid_ellipse(s, ix, iy, is, 2 * ry, none, ink, lw);
        mermaid_segment(s, ix, iy + ry, ix, iy + is - ry, ink, lw, MERMAID_DASH_NONE);
        mermaid_segment(s, ix + is, iy + ry, ix + is, iy + is - ry, ink, lw, MERMAID_DASH_NONE);
        mermaid_line(s, arc[0], 17, ink, lw, MERMAID_DASH_NONE);
        mermaid_line(s, arc[1], 17, ink, lw, MERMAID_DASH_NONE);
    } else if (icon_is(icon, "disk")) {
        f32 r = is * 0.5f, cx = ix + r, cy = iy + r, dot = MAX(lw, is * 0.1f);
        mermaid_rect(s, ix, iy, is, is, none, ink, lw, r);
        mermaid_rect(s, cx - dot, cy - dot, 2 * dot, 2 * dot, ink, none, 0, dot);
        mermaid_segment(s, cx + dot, cy + dot, cx + r * 0.55f, cy + r * 0.75f, ink, lw,
                        MERMAID_DASH_NONE);
    } else if (icon_is(icon, "internet")) {
        f32 r = is * 0.5f, cx = ix + r, cy = iy + r, chord = r * 0.866f;
        mermaid_rect(s, ix, iy, is, is, none, ink, lw, r);
        mermaid_ellipse(s, cx - r * 0.45f, iy, r * 0.9f, is, none, ink, lw);
        mermaid_segment(s, ix, cy, ix + is, cy, ink, lw, MERMAID_DASH_NONE);
        mermaid_segment(s, cx - chord, cy - r * 0.5f, cx + chord, cy - r * 0.5f, ink, lw,
                        MERMAID_DASH_NONE);
        mermaid_segment(s, cx - chord, cy + r * 0.5f, cx + chord, cy + r * 0.5f, ink, lw,
                        MERMAID_DASH_NONE);
    } else { // cloud: three discs on a base
        f32 r1 = is * 0.2f, r2 = is * 0.28f, r3 = is * 0.18f;
        mermaid_rect(s, ix + is * 0.3f - r1, iy + is * 0.6f - r1, 2 * r1, 2 * r1, ink, none, 0, r1);
        mermaid_rect(s, ix + is * 0.55f - r2, iy + is * 0.5f - r2, 2 * r2, 2 * r2, ink, none, 0,
                     r2);
        mermaid_rect(s, ix + is * 0.8f - r3, iy + is * 0.62f - r3, 2 * r3, 2 * r3, ink, none, 0,
                     r3);
        mermaid_rect(s, ix + is * 0.3f, iy + is * 0.5f, is * 0.5f, is * 0.3f, ink, none, 0, 0);
    }
}

static void draw_icon(MermaidScene *s, Str icon, bool text_icon, f32 x, f32 y, f32 size, f32 thin) {
    f32 radius = roundf(size * 0.12f);
    if (!icon.len || text_icon) {
        mermaid_rect(s, x, y, size, size, mermaid_paint(MERMAID_TONE_NODE),
                     mermaid_paint(MERMAID_TONE_EDGE), MAX(thin, 1.25f), radius);
        mermaid_label_at(s, x + size * 0.5f, y + size * 0.5f, icon, MERMAID_CENTER, 0,
                         mermaid_paint(MERMAID_TONE_TEXT));
        return;
    }
    mermaid_rect(s, x, y, size, size, mermaid_paint(MERMAID_TONE_EDGE),
                 mermaid_paint(MERMAID_TONE_NONE), 0, radius);
    if (icon_known(icon))
        pictogram(s, icon, x, y, size);
    else
        mermaid_text(s, x + size * 0.5f, y + size * 0.5f - s->m.line_h * 0.5f, S("?"),
                     MERMAID_CENTER, MERMAID_BOLD, mermaid_paint(MERMAID_TONE_PAGE));
}

bool mermaid_draw_architecture(MermaidScene *s, const MermaidSource *src) {
    Diagram *d = arena_push_zero(s->arena, sizeof *d, _Alignof(Diagram));
    if (!read_diagram(s->arena, src, d)) return false; // mutate: ignore: an empty scene is refused
    MermaidMetrics m = s->m;
    Geometry g;
    layout(s->arena, d, m, &g);
    f32 thin = MAX(1, roundf(m.line_h / 13));
    MermaidPaint none = mermaid_paint(MERMAID_TONE_NONE), text = mermaid_paint(MERMAID_TONE_TEXT),
                 dim = mermaid_paint(MERMAID_TONE_DIM);
    bool drawn = false;
    // Outer frames first, so that inner ones lie over them.
    for (u32 level = 0; level < MAX_DEPTH; level++) {
        for (u32 i = 0; i < d->group_count; i++) {
            const Group *gr = &d->groups[i];
            if (gr->depth != level || !gr->any) continue;
            drawn = true;
            MermaidItem *frame =
                mermaid_rect(s, gr->x0, gr->y0, gr->x1 - gr->x0, gr->y1 - gr->y0, none,
                             mermaid_paint_alpha(MERMAID_TONE_DIM, 0.8f), thin, m.line_h * 0.2f);
            if (frame) frame->dash = MERMAID_DASHED;
            f32 ix = gr->x0 + g.pad * 0.5f, iy = gr->y0 + g.pad * 0.5f, isz = m.line_h * 1.2f;
            f32 tx = ix;
            if (gr->icon.len) {
                draw_icon(s, gr->icon, false, ix, iy, isz, thin);
                tx += isz + m.cell_w * 0.6f;
            }
            mermaid_text(s, tx, iy + (isz - m.line_h) * 0.5f, head_title(gr->title), MERMAID_LEFT,
                         MERMAID_BOLD, text);
        }
    }
    for (u32 i = 0; i < d->edge_count; i++) {
        const Edge *e = &d->edges[i];
        const Service *a = &d->services[e->a], *b = &d->services[e->b];
        MermaidPoint p[4];
        u32 n = route(end_point(d, &g, m, a, e->side_a, e->group_a), e->side_a,
                      end_point(d, &g, m, b, e->side_b, e->group_b), e->side_b, g.pad, p);
        mermaid_link(s, p, n, e->arrow_a ? MERMAID_MARK_ARROW : MERMAID_MARK_NONE,
                     e->arrow_b ? MERMAID_MARK_ARROW : MERMAID_MARK_NONE, dim, thin * 1.5f,
                     MERMAID_DASH_NONE);
    }
    for (u32 i = 0; i < d->service_count; i++) {
        const Service *sv = &d->services[i];
        drawn = true;
        if (sv->junction) {
            f32 r = MAX(thin * 2, m.line_h * 0.25f);
            mermaid_rect(s, sv->cx - r, sv->cy - r, 2 * r, 2 * r, dim, none, 0, r);
            continue;
        }
        f32 half = g.icon * 0.5f;
        draw_icon(s, sv->icon, sv->text_icon, sv->cx - half, sv->cy - half, g.icon, thin);
        MermaidSize size = mermaid_label_size(m, sv->title);
        mermaid_label_at(s, sv->cx, sv->cy + half + m.line_h * 0.3f + size.h * 0.5f, sv->title,
                         MERMAID_CENTER, 0, text);
    }
    for (u32 i = 0; i < d->edge_count; i++) {
        const Edge *e = &d->edges[i];
        if (!e->title.len) continue;
        const Service *a = &d->services[e->a], *b = &d->services[e->b];
        MermaidPoint p[4];
        u32 n = route(end_point(d, &g, m, a, e->side_a, e->group_a), e->side_a,
                      end_point(d, &g, m, b, e->side_b, e->group_b), e->side_b, g.pad, p);
        u32 longest = 0;
        f32 best = -1;
        for (u32 k = 0; k + 1 < n; k++) {
            f32 len = fabsf(p[k + 1].x - p[k].x) + fabsf(p[k + 1].y - p[k].y);
            if (len > best) best = len, longest = k;
        }
        mermaid_label_patch(s, (p[longest].x + p[longest + 1].x) * 0.5f,
                            (p[longest].y + p[longest + 1].y) * 0.5f, e->title, dim);
    }
    if (!drawn) return false;
    mermaid_finish(s, src->title.len ? src->title : d->title);
    return true;
}
