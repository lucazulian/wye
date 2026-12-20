// text/mermaid_draw: what the readers of each kind of Mermaid diagram share, inside
// text/mermaid. Not for callers outside it, which use mermaid_draw (text/mermaid.h).
//
// mermaid_draw.c splits the source into lines, finds which kind it is by its first word and
// hands the lines after that word to the kind's reader (mermaid_<kind>.c), which reads them,
// lays the diagram out and paints it into the scene with the builders below. A reader returns
// false for anything it does not understand: the caller then shows the source. Coordinates
// are pixels, from wherever the reader likes: mermaid_finish moves the picture to (0, 0).
//
// Everything a reader is given comes from a document: nothing here trusts it.
#ifndef WYE_TEXT_MERMAID_DRAW_H
#define WYE_TEXT_MERMAID_DRAW_H

#include "text/mermaid.h"

// --- the source -----------------------------------------------------------------------------

typedef struct MermaidSourceLine {
    Str text;   // trimmed
    u32 indent; // columns of blanks before it (a tab counts 4)
    u32 number; // its line in the source, from 0
} MermaidSourceLine;

typedef struct MermaidSource {
    Str head;  // what follows the kind's word on its line, trimmed ("TD", "showData")
    Str title; // from the front matter (---\ntitle: ...\n---), or empty
    MermaidSourceLine *lines; // the lines after the kind's, without blank lines and comments (%%)
    u32 count;
} MermaidSource;

// True when `line` starts with `word` followed by its end, a blank or one of `after` (which
// may be NULL), so that "end" is not "endpoint".
bool mermaid_word(Str line, const char *word, const char *after);
// What follows the first `n` bytes of a line, trimmed.
Str mermaid_rest(Str line, usize n);
// The line split at the first `sep`: what is before it, trimmed, in *left and what is after,
// trimmed, in *right. False when there is no `sep`.
bool mermaid_split(Str line, Str sep, Str *left, Str *right);
// A number written in a diagram (12, -3.5, 1e3, .5): false when `text`, trimmed, is not one.
bool mermaid_number(Str text, f64 *out);
// A number as a chart writes it: at most `decimals` decimals, without trailing zeros.
Str mermaid_number_text(Arena *arena, f64 value, u32 decimals);
// The lines accTitle, accDescr (also accDescr { ... } over several lines) and title: true when
// `line` is one, which most readers pass over. A title is put in *title when it is not NULL.
bool mermaid_common_line(Str line, Str *title);

// A label as written: surrounding quotes and backticks taken off, entities (#quot;, #35;,
// &amp;, &lt;...) turned into their characters, Markdown's ** and * and __ and _ taken off,
// tags other than <br> taken off. Lines are kept apart with '\n' (<br>, <br/>, <br />, and
// "\n" written as two characters). Each line is cut at MERMAID_MAX_LABEL bytes.
Str mermaid_label(Arena *arena, Str raw);
// The lines of a label that mermaid_label made, at most `cap`; their count.
u32 mermaid_label_lines(Str label, Str *lines, u32 cap);

// A color written in a style: #rgb, #rrggbb, #rrggbbaa (its opacity dropped), rgb(), rgba(),
// hsl() and CSS's names (red, steelblue...). False when it is none of those.
bool mermaid_color(Str text, u32 *rgb);

// Reads a style, classDef or linkStyle into *style, over what it already holds. What is not
// understood is passed over.
void mermaid_style_read(Str css, MermaidStyle *style);
// The style laid over what an item already has.
void mermaid_style_apply(const MermaidStyle *style, MermaidItem *item);

// --- painting -------------------------------------------------------------------------------

MermaidPaint mermaid_paint(u8 tone);
MermaidPaint mermaid_paint_alpha(u8 tone, f32 alpha);
MermaidPaint mermaid_series(u32 index, f32 alpha);
MermaidPaint mermaid_rgb(u32 rgb);

// The builders return the item, or NULL when the scene is full (MermaidScene.full is then
// set, and mermaid_draw fails).
MermaidItem *mermaid_rect(MermaidScene *s, f32 x, f32 y, f32 w, f32 h, MermaidPaint fill,
                          MermaidPaint stroke, f32 stroke_w, f32 radius);
MermaidItem *mermaid_line(MermaidScene *s, const MermaidPoint *p, u32 n, MermaidPaint stroke,
                          f32 width, u8 dash);
MermaidItem *mermaid_segment(MermaidScene *s, f32 x0, f32 y0, f32 x1, f32 y1, MermaidPaint stroke,
                             f32 width, u8 dash);
MermaidItem *mermaid_polygon(MermaidScene *s, const MermaidPoint *p, u32 n, MermaidPaint fill,
                             MermaidPaint stroke, f32 stroke_w);
MermaidItem *mermaid_strip(MermaidScene *s, const MermaidPoint *p, u32 n, MermaidPaint fill);
// One line of text, its top at y, x being its left, middle or right as `align` says.
MermaidItem *mermaid_text(MermaidScene *s, f32 x, f32 y, Str text, u8 align, u8 font,
                          MermaidPaint color);

// The size of a label of several lines (see mermaid_label) in the scene's metrics.
typedef struct MermaidSize {
    f32 w, h;
} MermaidSize;
MermaidSize mermaid_label_size(MermaidMetrics m, Str label);
// A label of several lines, each centred on cx (or starting at it, or ending at it, as
// `align` says), the block centred on cy.
void mermaid_label_at(MermaidScene *s, f32 cx, f32 cy, Str label, u8 align, u8 font,
                      MermaidPaint color);
// The same over a patch of the page, so that it reads on a line.
void mermaid_label_patch(MermaidScene *s, f32 cx, f32 cy, Str label, MermaidPaint color);

// An ellipse in the box (x, y, w, h), as a polygon.
void mermaid_ellipse(MermaidScene *s, f32 x, f32 y, f32 w, f32 h, MermaidPaint fill,
                     MermaidPaint stroke, f32 stroke_w);
// A slice of a disc around (cx, cy), from angle a0 to a1 (radians, clockwise from the top).
void mermaid_wedge(MermaidScene *s, f32 cx, f32 cy, f32 r, f32 a0, f32 a1, MermaidPaint fill,
                   MermaidPaint stroke, f32 stroke_w);
// The points of a cubic Bézier curve from p0 to p3, `n` of them, into out.
void mermaid_bezier(MermaidPoint p0, MermaidPoint p1, MermaidPoint p2, MermaidPoint p3,
                    MermaidPoint *out, u32 n);

// What ends a link.
typedef enum MermaidMark {
    MERMAID_MARK_NONE,
    MERMAID_MARK_ARROW,        // a filled head
    MERMAID_MARK_OPEN,         // a head of two strokes
    MERMAID_MARK_TRIANGLE,     // a hollow head: inheritance, realization
    MERMAID_MARK_DIAMOND,      // filled: composition
    MERMAID_MARK_DIAMOND_OPEN, // hollow: aggregation
    MERMAID_MARK_CIRCLE,       // hollow
    MERMAID_MARK_DOT,          // filled
    MERMAID_MARK_CROSS,
    MERMAID_MARK_HALF,      // one stroke of a head, above the line: asynchronous
    MERMAID_MARK_ONE,       // crow's foot notation: exactly one ||
    MERMAID_MARK_ZERO_ONE,  // |o
    MERMAID_MARK_ONE_MANY,  // }|
    MERMAID_MARK_ZERO_MANY, // }o
} MermaidMark;

// A line through the points, with a mark at its first and at its last point; the line stops
// short of a mark that has a body, so that it does not show through.
void mermaid_link(MermaidScene *s, const MermaidPoint *p, u32 n, u8 start_mark, u8 end_mark,
                  MermaidPaint paint, f32 width, u8 dash);

// Ends a picture: everything moved so that what it covers starts at (0, 0), a title, when
// there is one, set above it, and the scene's size.
void mermaid_finish(MermaidScene *s, Str title);

// --- graphs of boxes ------------------------------------------------------------------------

// An empty graph whose arrays hold the most there can be, for mermaid_place.
void mermaid_graph_init(Arena *arena, MermaidGraph *g);
// The node with this id, made (with no size) if it is not there: its index, or -1 when the
// graph is full.
i32 mermaid_graph_node(Arena *arena, MermaidGraph *g, Str id);
// A link, or false when the graph is full.
bool mermaid_graph_edge(MermaidGraph *g, u32 from, u32 to);
// The corners of a placed link as points, without those repeated at its end; their count.
u32 mermaid_edge_points(const MermaidEdge *e, MermaidPoint *out);

// --- the readers ----------------------------------------------------------------------------

bool mermaid_draw_flowchart(MermaidScene *s, const MermaidSource *src, Str source);
bool mermaid_draw_sequence(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_class(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_state(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_er(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_requirement(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_c4(MermaidScene *s, const MermaidSource *src, Str kind);
bool mermaid_draw_pie(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_gantt(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_xychart(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_quadrant(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_sankey(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_radar(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_treemap(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_packet(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_journey(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_timeline(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_gitgraph(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_mindmap(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_kanban(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_block(MermaidScene *s, const MermaidSource *src);
bool mermaid_draw_architecture(MermaidScene *s, const MermaidSource *src);

#endif
