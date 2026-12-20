// Flowcharts as pictures: the graph mermaid_parse reads, placed by mermaid_layout, painted.
// Subgraphs are frames drawn around what they hold, under everything else; nodes are painted
// in their shapes and styles, links with the marks at their ends and their labels last.
#include "text/mermaid_draw.h"

#include <math.h>

// The mark drawn for an end of a link.
static u8 mark_of(u8 end) {
    switch (end) {
    case MERMAID_END_ARROW:
        return MERMAID_MARK_ARROW;
    case MERMAID_END_CIRCLE:
        return MERMAID_MARK_DOT;
    case MERMAID_END_CROSS:
        return MERMAID_MARK_CROSS;
    default:
        return MERMAID_MARK_NONE;
    }
}

typedef struct Frame {
    f32 x0, y0, x1, y1;
    bool any;
} Frame;

// The frames of the subgraphs: what their nodes cover and their own subgraphs' frames, with
// room around it and above it for the title. Inner ones first, so that each outer one holds
// them; a subgraph is always written after the one it is in.
static void cluster_frames(const MermaidGraph *g, MermaidMetrics m, Frame *frames) {
    f32 pad = m.gap * 0.5f, title = m.line_h * 1.4f;
    for (u32 c = 0; c < g->cluster_count; c++) frames[c] = (Frame){0};
    for (u32 i = 0; i < g->node_count; i++) {
        const MermaidNode *n = &g->nodes[i];
        if (n->cluster < 0 || (u32)n->cluster >= g->cluster_count) continue;
        Frame *f = &frames[n->cluster];
        if (!f->any) *f = (Frame){n->x, n->y, n->x + n->w, n->y + n->h, true};
        f->x0 = MIN(f->x0, n->x), f->y0 = MIN(f->y0, n->y);
        f->x1 = MAX(f->x1, n->x + n->w), f->y1 = MAX(f->y1, n->y + n->h);
    }
    for (u32 c = g->cluster_count; c-- > 0;) {
        Frame *f = &frames[c];
        if (!f->any) continue;
        f32 title_w = mermaid_text_width(m, g->clusters[c].title) + 2 * pad;
        f->x0 -= pad, f->x1 += pad, f->y0 -= pad + title, f->y1 += pad;
        if (f->x1 - f->x0 < title_w) {
            f32 grow = (title_w - (f->x1 - f->x0)) * 0.5f;
            f->x0 -= grow, f->x1 += grow;
        }
        i32 parent = g->clusters[c].parent;
        if (parent < 0) continue;
        Frame *p = &frames[parent];
        if (!p->any) *p = (Frame){f->x0, f->y0, f->x1, f->y1, true};
        p->x0 = MIN(p->x0, f->x0), p->y0 = MIN(p->y0, f->y0);
        p->x1 = MAX(p->x1, f->x1), p->y1 = MAX(p->y1, f->y1);
    }
}

static void draw_node(MermaidScene *s, const MermaidNode *n, f32 thin) {
    MermaidMetrics m = s->m;
    f32 x = n->x, y = n->y, w = n->w, h = n->h, sw = MAX(thin, 1.25f);
    MermaidPaint page = mermaid_paint(MERMAID_TONE_PAGE), none = mermaid_paint(MERMAID_TONE_NONE);
    MermaidPaint fill = mermaid_paint(MERMAID_TONE_NODE), edge = mermaid_paint(MERMAID_TONE_EDGE);
    if (n->style.has_fill) fill = mermaid_rgb(n->style.fill);
    if (n->style.has_stroke) edge = mermaid_rgb(n->style.stroke);
    if (n->style.has_width) sw = MAX(n->style.stroke_w * thin, 0);
    u8 dash = n->style.dashed ? MERMAID_DASHED : MERMAID_DASH_NONE;
    MermaidItem *outline = NULL;
    f32 slant = h * 0.4f;
    switch (n->shape) {
    case MERMAID_DIAMOND:
    case MERMAID_HEXAGON:
    case MERMAID_LEAN_RIGHT:
    case MERMAID_LEAN_LEFT:
    case MERMAID_TRAPEZOID:
    case MERMAID_TRAPEZOID_ALT:
    case MERMAID_ASYMMETRIC: {
        MermaidPoint p[6];
        u32 k = 0;
        if (n->shape == MERMAID_DIAMOND) {
            p[k++] = (MermaidPoint){x + w * 0.5f, y};
            p[k++] = (MermaidPoint){x + w, y + h * 0.5f};
            p[k++] = (MermaidPoint){x + w * 0.5f, y + h};
            p[k++] = (MermaidPoint){x, y + h * 0.5f};
        } else if (n->shape == MERMAID_HEXAGON) {
            p[k++] = (MermaidPoint){x + slant, y};
            p[k++] = (MermaidPoint){x + w - slant, y};
            p[k++] = (MermaidPoint){x + w, y + h * 0.5f};
            p[k++] = (MermaidPoint){x + w - slant, y + h};
            p[k++] = (MermaidPoint){x + slant, y + h};
            p[k++] = (MermaidPoint){x, y + h * 0.5f};
        } else if (n->shape == MERMAID_ASYMMETRIC) {
            p[k++] = (MermaidPoint){x, y};
            p[k++] = (MermaidPoint){x + w, y};
            p[k++] = (MermaidPoint){x + w, y + h};
            p[k++] = (MermaidPoint){x, y + h};
            p[k++] = (MermaidPoint){x + slant, y + h * 0.5f};
        } else {
            // The four slanted shapes: how far in the top and the bottom corners are.
            bool right = n->shape == MERMAID_LEAN_RIGHT, left = n->shape == MERMAID_LEAN_LEFT;
            bool wide_bottom = n->shape == MERMAID_TRAPEZOID;
            f32 tl = right || wide_bottom ? slant : 0, tr = left || wide_bottom ? slant : 0;
            f32 bl = left || n->shape == MERMAID_TRAPEZOID_ALT ? slant : 0;
            f32 br = right || n->shape == MERMAID_TRAPEZOID_ALT ? slant : 0;
            p[k++] = (MermaidPoint){x + tl, y};
            p[k++] = (MermaidPoint){x + w - tr, y};
            p[k++] = (MermaidPoint){x + w - br, y + h};
            p[k++] = (MermaidPoint){x + bl, y + h};
        }
        // The asymmetric shape's notch is not star-shaped from its first corner: start the
        // fan at the notch, which sees every corner.
        if (n->shape == MERMAID_ASYMMETRIC) {
            MermaidPoint q[5] = {p[4], p[0], p[1], p[2], p[3]};
            mermaid_polygon(s, q, 5, page, none, 0);
            outline = mermaid_polygon(s, q, 5, fill, edge, sw);
        } else {
            mermaid_polygon(s, p, k, page, none, 0);
            outline = mermaid_polygon(s, p, k, fill, edge, sw);
        }
        break;
    }
    case MERMAID_CYLINDER: {
        f32 lid = m.line_h * 0.3f;
        mermaid_rect(s, x, y + lid, w, h - 2 * lid, page, none, 0, 0);
        mermaid_ellipse(s, x, y + h - 2 * lid, w, 2 * lid, page, none, 0);
        mermaid_rect(s, x, y + lid, w, h - 2 * lid, fill, none, 0, 0);
        mermaid_ellipse(s, x, y + h - 2 * lid, w, 2 * lid, fill, edge, sw);
        mermaid_segment(s, x, y + lid, x, y + h - lid, edge, sw, dash);
        mermaid_segment(s, x + w, y + lid, x + w, y + h - lid, edge, sw, dash);
        mermaid_ellipse(s, x, y, w, 2 * lid, page, none, 0);
        outline = NULL;
        mermaid_ellipse(s, x, y, w, 2 * lid, fill, edge, sw);
        break;
    }
    case MERMAID_DOUBLE_CIRCLE: {
        f32 gap = m.cell_w * 0.5f;
        mermaid_rect(s, x, y, w, h, page, none, 0, w * 0.5f);
        outline = mermaid_rect(s, x, y, w, h, fill, edge, sw, w * 0.5f);
        mermaid_rect(s, x + gap, y + gap, w - 2 * gap, h - 2 * gap, none, edge, sw,
                     (w - 2 * gap) * 0.5f);
        break;
    }
    default: {
        f32 radius = n->shape == MERMAID_BOX || n->shape == MERMAID_SUBROUTINE ? m.line_h * 0.2f
                     : n->shape == MERMAID_ROUND                               ? m.line_h * 0.45f
                                                                               : MIN(w, h) * 0.5f;
        mermaid_rect(s, x, y, w, h, page, none, 0, radius);
        outline = mermaid_rect(s, x, y, w, h, fill, edge, sw, radius);
        if (n->shape == MERMAID_SUBROUTINE) {
            f32 in = m.cell_w;
            mermaid_segment(s, x + in, y, x + in, y + h, edge, sw, dash);
            mermaid_segment(s, x + w - in, y, x + w - in, y + h, edge, sw, dash);
        }
        break;
    }
    }
    if (outline) outline->dash = dash;
    MermaidPaint text =
        n->style.has_color ? mermaid_rgb(n->style.color) : mermaid_paint(MERMAID_TONE_TEXT);
    u8 font = (n->style.bold ? MERMAID_BOLD : 0) | (n->style.italic ? MERMAID_ITALIC : 0);
    // A shape with a slanted left side, or a notch, has its text a little to the right.
    f32 shift = n->shape == MERMAID_ASYMMETRIC ? h * 0.2f : 0;
    mermaid_label_at(s, x + w * 0.5f + shift, y + h * 0.5f, n->label, MERMAID_CENTER, font, text);
}

bool mermaid_draw_flowchart(MermaidScene *s, const MermaidSource *src, Str source) {
    MermaidGraph g;
    if (!mermaid_parse(s->arena, source, &g)) return false;
    MermaidMetrics m = s->m;
    mermaid_layout(&g, m.cell_w, m.line_h, m.gap);
    f32 thin = MAX(1, roundf(m.line_h / 13));
    Frame frames[MERMAID_MAX_CLUSTERS];
    cluster_frames(&g, m, frames);
    for (u32 c = 0; c < g.cluster_count; c++) {
        const Frame *f = &frames[c];
        if (!f->any) continue;
        mermaid_rect(s, f->x0, f->y0, f->x1 - f->x0, f->y1 - f->y0,
                     mermaid_paint(MERMAID_TONE_GROUP), mermaid_paint(MERMAID_TONE_GRID), thin,
                     m.line_h * 0.2f);
        mermaid_text(s, (f->x0 + f->x1) * 0.5f, f->y0 + m.line_h * 0.3f, g.clusters[c].title,
                     MERMAID_CENTER, 0, mermaid_paint(MERMAID_TONE_TEXT));
    }
    for (u32 i = 0; i < g.edge_count; i++) {
        const MermaidEdge *e = &g.edges[i];
        if (e->line == MERMAID_INVISIBLE) continue;
        MermaidPoint p[MERMAID_POINTS];
        u32 n = mermaid_edge_points(e, p);
        if (n < 2) continue;
        f32 width = e->line == MERMAID_THICK ? thin * 2.5f : thin;
        MermaidPaint paint = mermaid_paint(MERMAID_TONE_DIM);
        if (e->style.has_stroke) paint = mermaid_rgb(e->style.stroke);
        if (e->style.has_width) width = MAX(e->style.stroke_w * thin, 0.5f);
        u8 dash = e->line == MERMAID_DOTTED || e->style.dashed ? MERMAID_DASHED : MERMAID_DASH_NONE;
        mermaid_link(s, p, n, mark_of(e->tail), mark_of(e->head), paint, width, dash);
    }
    for (u32 i = 0; i < g.node_count; i++) draw_node(s, &g.nodes[i], thin);
    for (u32 i = 0; i < g.edge_count; i++) {
        const MermaidEdge *e = &g.edges[i];
        if (e->line == MERMAID_INVISIBLE) continue;
        MermaidPaint text =
            e->style.has_color ? mermaid_rgb(e->style.color) : mermaid_paint(MERMAID_TONE_DIM);
        mermaid_label_patch(s, e->label_x, e->label_y, e->label, text);
    }
    mermaid_finish(s, src->title);
    return true;
}
