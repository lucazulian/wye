// text/mermaid: diagrams written in Mermaid's text, read and laid out so that a Markdown
// preview can draw them.
//
// mermaid_draw is what a caller uses: it reads a diagram of any kind it knows (flowcharts,
// sequence, class, state and entity-relationship diagrams, Gantt and pie charts, and the
// others listed with k_kinds in mermaid_draw.c) and lays it out as a MermaidScene, a picture
// made of rectangles, filled polygons, lines and lines of text, in pixels, painted with tones
// that the caller turns into the colors of its theme. What it does not understand all the way
// is refused, and the caller shows the source.
//
// Below it, flowcharts ("graph TD", "flowchart LR") have a graph of their own, which the
// layered layout places; the other kinds that are graphs of boxes (class, state...) borrow
// that layout through mermaid_place.
//
// The layout is in layers: each node goes one layer after the last of those that lead to
// it, layers follow one another down the page (or across it). A link to the very next layer
// is three straight pieces. One that goes back, stays in its layer or skips a layer leaves its
// node into the free room between two layers, goes round beyond every node of the layers it
// passes, and comes into the other node from the room between two layers: five pieces, none
// of which goes through a node.
//
// The input is whatever a document holds: nothing here trusts it.
#ifndef WYE_TEXT_MERMAID_H
#define WYE_TEXT_MERMAID_H

#include "base/arena.h"
#include "base/str.h"

#define MERMAID_MAX_NODES 128
#define MERMAID_MAX_EDGES 256
#define MERMAID_MAX_CLUSTERS 32 // subgraphs of a flowchart
#define MERMAID_MAX_SOURCE KB(32)
#define MERMAID_MAX_LABEL 120 // bytes of a line of a label shown
#define MERMAID_POINTS 6      // corners of a link; a short one repeats its last

typedef enum MermaidShape {
    MERMAID_BOX,           // A[text]
    MERMAID_ROUND,         // A(text)
    MERMAID_DIAMOND,       // A{text}
    MERMAID_CIRCLE,        // A((text))
    MERMAID_STADIUM,       // A([text])
    MERMAID_SUBROUTINE,    // A[[text]]
    MERMAID_CYLINDER,      // A[(text)]
    MERMAID_DOUBLE_CIRCLE, // A(((text)))
    MERMAID_ASYMMETRIC,    // A>text]
    MERMAID_HEXAGON,       // A{{text}}
    MERMAID_LEAN_RIGHT,    // A[/text/]
    MERMAID_LEAN_LEFT,     // A[\text\]
    MERMAID_TRAPEZOID,     // A[/text\], wider at the bottom
    MERMAID_TRAPEZOID_ALT, // A[\text/], wider at the top
} MermaidShape;

typedef enum MermaidLine {
    MERMAID_SOLID,
    MERMAID_DOTTED,
    MERMAID_THICK,
    MERMAID_INVISIBLE
} MermaidLine;

// What an end of a link has: --> an arrow, --o a circle, --x a cross.
typedef enum MermaidEnd {
    MERMAID_END_NONE,
    MERMAID_END_ARROW,
    MERMAID_END_CIRCLE,
    MERMAID_END_CROSS
} MermaidEnd;

// What a style, classDef or linkStyle says: "fill:#f9f,stroke:#333,stroke-width:4px,
// color:#fff,stroke-dasharray: 5 5,font-weight:bold". Colors are 0xRRGGBB.
typedef struct MermaidStyle {
    bool has_fill, has_stroke, has_color, has_width, dashed, bold, italic;
    u32 fill, stroke, color;
    f32 stroke_w;
} MermaidStyle;

typedef struct MermaidNode {
    Str id, label; // the label is the id when none is given; lines apart with '\n'
    u8 shape;
    i32 cluster; // the innermost subgraph it is in, or -1
    MermaidStyle style;
    u32 rank, order; // its layer, and its place in it
    f32 x, y, w, h;  // set by mermaid_layout
} MermaidNode;

typedef struct MermaidEdge {
    u32 from, to;
    Str label;
    u8 line;       // MermaidLine
    u8 head, tail; // MermaidEnd at `to` and at `from`
    u8 span;       // layers it should go over at least: 1, more for --->, ---->...
    MermaidStyle style;
    // The room its label takes, with its patch around it; set by mermaid_layout, 0 when the
    // label is drawn elsewhere. mermaid_place keeps that room free between the layers.
    f32 label_w, label_h;
    // Set by mermaid_layout: the corners of its pieces, from the node it leaves to the node
    // it reaches, each piece level or upright, and the middle of the piece its label goes on.
    f32 px[MERMAID_POINTS], py[MERMAID_POINTS];
    f32 label_x, label_y;
} MermaidEdge;

// A subgraph: a frame around its nodes and its own subgraphs, with a title.
typedef struct MermaidCluster {
    Str id, title;
    i32 parent; // the subgraph it is in, or -1
} MermaidCluster;

typedef struct MermaidGraph {
    MermaidNode *nodes;
    MermaidEdge *edges;
    MermaidCluster *clusters;
    u32 node_count, edge_count, cluster_count;
    bool across;       // layers go from left to right rather than down
    bool reversed;     // BT and RL: up the page, or from right to left
    f32 width, height; // set by mermaid_layout
} MermaidGraph;

// Reads a flowchart. False for anything else, for a text that is not understood all the
// way, and for one with more nodes or links than the limits above: nothing of *out is then
// to be used. Labels and ids point into the arena.
bool mermaid_parse(Arena *arena, Str source, MermaidGraph *out);

// Places the nodes and the links of a graph that mermaid_parse read. A label is taken to be
// its count of characters times `cell_w` wide and `line_h` high (the caller draws it in a
// font of fixed width); `gap` is the room left between nodes and between layers.
void mermaid_layout(MermaidGraph *g, f32 cell_w, f32 line_h, f32 gap);

// The placing half of mermaid_layout, for a graph whose nodes already have their w and h:
// layers, the order in each, the positions, the corners of the links and the size.
void mermaid_place(MermaidGraph *g, f32 gap);

// --- diagrams of every kind, as pictures --------------------------------------------------------

// Sizes of the text the caller draws with: a font of fixed width, `cell_w` per column (a wide
// character takes two), `line_h` per line; `gap` is the room the layouts leave between things.
typedef struct MermaidMetrics {
    f32 cell_w, line_h, gap;
} MermaidMetrics;

// What something is painted with. The caller turns a tone into a color of its theme.
typedef enum MermaidTone {
    MERMAID_TONE_NONE,   // not painted
    MERMAID_TONE_PAGE,   // the background of the diagram: patches under labels, hollow marks
    MERMAID_TONE_TEXT,   // text, and the outline of what is mostly text
    MERMAID_TONE_DIM,    // links, axes, secondary text
    MERMAID_TONE_GRID,   // faint: grids, frames of groups, lifelines
    MERMAID_TONE_NODE,   // the inside of a node (faint, of the accent)
    MERMAID_TONE_EDGE,   // the outline of a node (the accent)
    MERMAID_TONE_GROUP,  // the inside of a frame around several things (fainter than a node)
    MERMAID_TONE_NOTE,   // a note
    MERMAID_TONE_GOOD,   // done, passed
    MERMAID_TONE_WARN,   // active, in progress
    MERMAID_TONE_BAD,    // critical, failed
    MERMAID_TONE_SERIES, // one of a set of colors told apart: MermaidPaint.series says which
    MERMAID_TONE_RGB,    // a color written in the diagram (style, classDef): MermaidPaint.rgb
} MermaidTone;

#define MERMAID_SERIES 12 // series colors there are; a higher index takes them again

typedef struct MermaidPaint {
    u8 tone;   // MermaidTone
    u8 series; // MERMAID_TONE_SERIES
    u32 rgb;   // MERMAID_TONE_RGB: 0xRRGGBB
    f32 alpha; // how opaque, 0 to 1
} MermaidPaint;

typedef enum MermaidItemKind {
    MERMAID_ITEM_RECT,    // x, y, w, h, with `radius` at the corners (half the side: a circle)
    MERMAID_ITEM_POLYGON, // points, filled; star-shaped around its first point (a fan from it)
    MERMAID_ITEM_STRIP,   // points taken two by two across a band: 0-1, 2-3... filled between
    MERMAID_ITEM_LINE,    // points joined in turn
    MERMAID_ITEM_TEXT,    // one line of text, `w` wide, its box's top at y
} MermaidItemKind;

typedef enum MermaidDash { MERMAID_DASH_NONE, MERMAID_DASHED, MERMAID_DOTTED_LINE } MermaidDash;
typedef enum MermaidAlign { MERMAID_LEFT, MERMAID_CENTER, MERMAID_RIGHT } MermaidAlign;
enum { MERMAID_BOLD = 1, MERMAID_ITALIC = 2, MERMAID_UNDERLINE = 4 }; // MermaidItem.font

typedef struct MermaidPoint {
    f32 x, y;
} MermaidPoint;

// Something to paint, in the order given: what comes later is painted over. Texts are meant
// to be painted after every shape.
typedef struct MermaidItem {
    u8 kind;             // MermaidItemKind
    u8 dash;             // MermaidDash: a line, and the outline of a rectangle or a polygon
    u8 align;            // MermaidAlign: a text, as to x (its left, middle or right)
    u8 font;             // MERMAID_BOLD...: a text
    MermaidPaint fill;   // the inside, or the color of a text
    MermaidPaint stroke; // the outline, or the line
    f32 stroke_w;        // in pixels; 0: no outline
    f32 radius;          // a rectangle's corners
    f32 x, y, w, h;      // a rectangle; a text: x as `align` says, the top of its line, width
    u32 first, count;    // a polygon, strip or line: its points in MermaidScene.points
    Str text;            // a text
} MermaidItem;

typedef struct MermaidScene {
    Arena *arena;
    MermaidMetrics m;
    MermaidItem *items;
    MermaidPoint *points;
    u32 item_count, item_cap, point_count, point_cap;
    bool full;         // more than MERMAID_MAX_ITEMS or MERMAID_MAX_POINTS were asked for
    f32 width, height; // what the items cover, from (0, 0)
    const char *kind;  // which kind of diagram: "flowchart", "sequence", "pie"...
} MermaidScene;

#define MERMAID_MAX_ITEMS 40000
#define MERMAID_MAX_POINTS 200000

// Reads a diagram of a kind it knows and lays it out. False when the source is not one, is
// not understood all the way, is over MERMAID_MAX_SOURCE or not UTF-8, or would take more
// than the limits above: nothing of *out is then to be used. Everything is in the arena.
bool mermaid_draw(Arena *arena, Str source, MermaidMetrics m, MermaidScene *out);

// What a diagram says of itself for a screen reader: its `accTitle: ...` line and its
// `accDescr: ...` line or `accDescr { ... }` block, the block's lines joined by a space.
// Empty when the source has none. The strings are in the arena.
void mermaid_accessibility(Arena *arena, Str source, Str *title, Str *description);

// The width of a line of text in pixels, as the scene measures it.
f32 mermaid_text_width(MermaidMetrics m, Str text);

#endif
