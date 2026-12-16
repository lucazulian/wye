// text/mermaid: flowcharts written in Mermaid's text ("graph TD", "flowchart LR"), read and
// laid out so that a Markdown preview can draw them. Only flowcharts, and of those the
// common part: nodes with a shape and a label, links with their three kinds of line, an
// arrow or none, and a label, chains of them, comments. The other kinds of diagram
// (sequence, class, state, gantt...) and what this does not understand (several nodes
// joined with &, links that start with an arrow) are refused: the caller shows the source.
// Subgraphs are read as their nodes and links, without their frame; styles are passed over.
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
#define MERMAID_MAX_SOURCE KB(32)
#define MERMAID_MAX_LABEL 120 // bytes of a label shown
#define MERMAID_POINTS 6      // corners of a link; a short one repeats its last

typedef enum MermaidShape {
    MERMAID_BOX,     // A[text]
    MERMAID_ROUND,   // A(text), A([text])
    MERMAID_DIAMOND, // A{text}
    MERMAID_CIRCLE,  // A((text))
} MermaidShape;

typedef enum MermaidLine { MERMAID_SOLID, MERMAID_DOTTED, MERMAID_THICK } MermaidLine;

typedef struct MermaidNode {
    Str id, label; // the label is the id when none is given
    u8 shape;
    u32 rank, order; // its layer, and its place in it
    f32 x, y, w, h;  // set by mermaid_layout
} MermaidNode;

typedef struct MermaidEdge {
    u32 from, to;
    Str label;
    u8 line; // MermaidLine
    bool arrow;
    // Set by mermaid_layout: the corners of its pieces, from the node it leaves to the node
    // it reaches, each piece level or upright, and the middle of the piece its label goes on.
    f32 px[MERMAID_POINTS], py[MERMAID_POINTS];
    f32 label_x, label_y;
} MermaidEdge;

typedef struct MermaidGraph {
    MermaidNode *nodes;
    MermaidEdge *edges;
    u32 node_count, edge_count;
    bool across;       // layers go from left to right rather than down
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

#endif
