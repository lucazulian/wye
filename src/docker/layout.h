// docker/layout: where the boxes and cards of the container graph go, and the routes of the
// links between them (phase 15). Pure geometry: plain arrays in, rectangles and segments out;
// nothing of Docker. Headless.
//
// Units are points at zoom 1; y grows downwards. A card is LAYOUT_CARD_W x LAYOUT_CARD_H; a box
// has LAYOUT_PAD around its cards and a title LAYOUT_TITLE high above them.
//
//   Inside a box: layers by the longest path along the links, the users at the top and what
//   they use below. Cycles are broken by dropping the back edges of a depth-first walk. Each
//   layer is ordered by the barycentre of its neighbours above and below, four sweeps down and
//   up. Cards without links go in a last row. LAYOUT_GAP_X between cards, LAYOUT_GAP_Y between
//   layers. Only links whose two cards are in the same box shape the layers.
//   Boxes: packed in shelves, tallest first, towards the aspect ratio asked, LAYOUT_BOX_GAP
//   apart.
//   Links: from the bottom of the user's card to the top of the used one, in three segments
//   (down, across, down) with the horizontal one halfway in the gap; when the used card is not
//   below the user, out of the side and around. Links leaving the same side of a card are
//   spread LAYOUT_PORT_GAP apart, parallel horizontal segments in one gap get lanes
//   LAYOUT_LANE_GAP apart. No avoidance of cards.
//
// Fixed cards (a pin, or a box kept as it was) are put where they say, relative to their box's
// content origin (the top left corner inside the padding, under the title); the other cards of
// the box are laid out around them, never overlapping one.
#ifndef WYE_DOCKER_LAYOUT_H
#define WYE_DOCKER_LAYOUT_H

#include "base/arena.h"
#include "base/base.h"

#define LAYOUT_CARD_W 200.0f
#define LAYOUT_CARD_H 96.0f
#define LAYOUT_PAD 16.0f
#define LAYOUT_TITLE 36.0f
#define LAYOUT_GAP_X 48.0f
#define LAYOUT_GAP_Y 72.0f
#define LAYOUT_BOX_GAP 64.0f
#define LAYOUT_PORT_GAP 12.0f
#define LAYOUT_LANE_GAP 6.0f
#define LAYOUT_MAX_CARDS 8192
#define LAYOUT_MAX_EDGES 32768

typedef struct LayoutCard {
    u32 box;
    bool fixed; // keep at (x, y)
    f32 x, y;   // relative to the box's content origin, when fixed
} LayoutCard;

typedef struct LayoutEdge {
    u32 from, to; // cards: the user, the used
} LayoutEdge;

typedef struct LayoutInput {
    const LayoutCard *cards;
    u32 card_count;
    const LayoutEdge *edges;
    u32 edge_count;
    u32 box_count; // every card's box is below this; a box without cards gets an empty rect
    f32 aspect;    // width over height of the pane; <= 0 for 16:10
} LayoutInput;

typedef struct LayoutRect {
    f32 x, y, w, h;
} LayoutRect;

typedef struct LayoutPoint {
    f32 x, y;
} LayoutPoint;

// The route of edge i: a polyline of points[first .. first + count), each segment horizontal
// or vertical. The first point is on the user card's border, the last on the used one's.
typedef struct LayoutRoute {
    u32 first, count;
} LayoutRoute;

typedef struct LayoutResult {
    LayoutRect *boxes;   // box_count, absolute
    LayoutRect *cards;   // card_count, absolute
    LayoutRect content;  // what everything covers
    LayoutRoute *routes; // edge_count; count 0 for an edge from a card to itself or dropped
    LayoutPoint *points;
    u32 point_count;
} LayoutResult;

// Lays out the whole graph in the arena. Input out of range (a card's box, an edge's card, too
// many cards or edges) makes it return false, never assert: the fuzzer feeds it bytes.
bool layout_compute(Arena *arena, const LayoutInput *in, LayoutResult *out);
// Only the inside of one box: the positions of its cards relative to its content origin, and
// the size of its content. `cards` are the box's own (their `box` is ignored), `edges` between
// them. Used by layout_compute, and by the caller to keep a box as it was.
bool layout_box(Arena *arena, const LayoutCard *cards, u32 card_count, const LayoutEdge *edges,
                u32 edge_count, LayoutPoint *pos, f32 *content_w, f32 *content_h);
// The segment of a route its label goes on: the longest. -1 when the route has none.
i32 layout_label_segment(const LayoutResult *r, u32 edge);

#endif
