// The layout of the container graph: layers inside each box, shelves of boxes, orthogonal
// routes. See layout.h for the rules; the choices that header leaves open are explained where
// they are made.
#include "docker/layout.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// Fixed positions come from a file the person can edit; anything beyond this is clamped, and a
// position that is not a number makes the card free again.
#define FIXED_MAX 1000000.0f
// How far an unfixed card keeps from a fixed one: half the usual gaps, so a pin in the middle of
// a row still leaves room around it.
#define OBSTACLE_GAP_X (LAYOUT_GAP_X / 2)
#define OBSTACLE_GAP_Y (LAYOUT_GAP_Y / 4)
// Ports keep this far from a card's corners when many links share a side.
#define PORT_MARGIN 8.0f
// Routes that go around a card leave it this far out to the side.
#define AROUND_OUT (LAYOUT_GAP_X / 2)
// The most boxes one layout takes: more boxes than cards can only be a broken input.
#define MAX_BOXES LAYOUT_MAX_CARDS

static const f32 k_step_x = LAYOUT_CARD_W + LAYOUT_GAP_X;
static const f32 k_step_y = LAYOUT_CARD_H + LAYOUT_GAP_Y;

// A fixed card's position, made safe: non-negative, so the card is inside its box's content
// area, and bounded. False when it cannot be used and the card is laid out as a free one.
static bool fixed_position(const LayoutCard *c, f32 *x, f32 *y) {
    if (!c->fixed || !isfinite(c->x) || !isfinite(c->y)) return false;
    *x = CLAMP(c->x, 0.0f, FIXED_MAX);
    *y = CLAMP(c->y, 0.0f, FIXED_MAX);
    return true;
}

// Sorting with ties broken by index keeps everything deterministic whatever qsort does.
typedef struct Keyed {
    f64 key;
    f64 key2;
    u32 index;
} Keyed;

static int by_key(const void *pa, const void *pb) {
    const Keyed *a = pa, *b = pb;
    if (a->key != b->key) return a->key < b->key ? -1 : 1;
    if (a->key2 != b->key2) return a->key2 < b->key2 ? -1 : 1;
    return a->index < b->index ? -1 : a->index > b->index;
}

// One row of free cards, placed left to right from their wished positions: never closer than
// LAYOUT_GAP_X to the previous one, and pushed past every fixed card they would touch.
// `obstacles` are the x of the fixed cards whose band meets the row, sorted; every card has the
// same width, so sorted by left edge is sorted by right edge too.
static void place_row(const u32 *row, u32 n, const f32 *wish, f32 y, const f32 *obstacles,
                      u32 obstacle_count, LayoutPoint *pos) {
    f32 prev_right = -INFINITY;
    u32 p = 0;
    for (u32 i = 0; i < n; i++) {
        f32 x = wish[i];
        if (x < prev_right + LAYOUT_GAP_X) x = prev_right + LAYOUT_GAP_X;
        while (p < obstacle_count) {
            f32 ox = obstacles[p];
            if (ox + LAYOUT_CARD_W + OBSTACLE_GAP_X <= x) {
                p++;
            } else if (ox - OBSTACLE_GAP_X >= x + LAYOUT_CARD_W) {
                break;
            } else {
                x = ox + LAYOUT_CARD_W + OBSTACLE_GAP_X;
                p++;
            }
        }
        pos[row[i]] = (LayoutPoint){x, y};
        prev_right = x + LAYOUT_CARD_W;
    }
}

static int by_f32(const void *pa, const void *pb) {
    f32 a = *(const f32 *)pa, b = *(const f32 *)pb;
    return a < b ? -1 : a > b;
}

// The x of the fixed cards that a row at y must keep clear of, sorted, in `out`.
static u32 row_obstacles(const LayoutPoint *fixed, u32 fixed_count, f32 y, f32 *out) {
    u32 n = 0;
    for (u32 i = 0; i < fixed_count; i++) {
        f32 fy = fixed[i].y;
        if (fy < y + LAYOUT_CARD_H + OBSTACLE_GAP_Y && fy + LAYOUT_CARD_H > y - OBSTACLE_GAP_Y)
            out[n++] = fixed[i].x;
    }
    qsort(out, n, sizeof *out, by_f32);
    return n;
}

bool layout_box(Arena *arena, const LayoutCard *cards, u32 card_count, const LayoutEdge *edges,
                u32 edge_count, LayoutPoint *pos, f32 *content_w, f32 *content_h) {
    *content_w = *content_h = 0;
    if (card_count > LAYOUT_MAX_CARDS || edge_count > LAYOUT_MAX_EDGES) return false;
    if ((card_count && (!cards || !pos)) || (edge_count && !edges)) return false;
    for (u32 i = 0; i < edge_count; i++)
        if (edges[i].from >= card_count || edges[i].to >= card_count) return false;
    if (card_count == 0) return true;

    ArenaMark scratch = scratch_begin(arena);
    Arena *s = scratch.arena;
    u32 n = card_count;
    bool *is_fixed = arena_alloc_n(s, bool, n);
    LayoutPoint *fixed = arena_alloc_n(s, LayoutPoint, n);
    u32 fixed_count = 0;
    for (u32 i = 0; i < n; i++) {
        f32 x, y;
        if (fixed_position(&cards[i], &x, &y)) {
            is_fixed[i] = true;
            pos[i] = (LayoutPoint){x, y};
            fixed[fixed_count++] = pos[i];
        }
    }

    // The graph of the free cards: links between two of them, self links left out. Outgoing
    // edges for the walk, and both directions for the barycentres.
    u32 *out_count = arena_alloc_n(s, u32, n + 1);
    u32 *adj_count = arena_alloc_n(s, u32, n + 1);
    u32 m = 0;
    for (u32 i = 0; i < edge_count; i++) {
        u32 a = edges[i].from, b = edges[i].to;
        if (a == b || is_fixed[a] || is_fixed[b]) continue;
        out_count[a + 1]++;
        adj_count[a + 1]++;
        adj_count[b + 1]++;
        m++;
    }
    for (u32 i = 0; i < n; i++) {
        out_count[i + 1] += out_count[i];
        adj_count[i + 1] += adj_count[i];
    }
    u32 *out_to = arena_alloc_n(s, u32, m + 1);
    bool *dropped = arena_alloc_n(s, bool, m + 1);
    u32 *adj = arena_alloc_n(s, u32, 2 * m + 1);
    u32 *out_fill = arena_alloc_n(s, u32, n);
    u32 *adj_fill = arena_alloc_n(s, u32, n);
    for (u32 i = 0; i < edge_count; i++) {
        u32 a = edges[i].from, b = edges[i].to;
        if (a == b || is_fixed[a] || is_fixed[b]) continue;
        out_to[out_count[a] + out_fill[a]++] = b;
        adj[adj_count[a] + adj_fill[a]++] = b;
        adj[adj_count[b] + adj_fill[b]++] = a;
    }

    // Cycles: a depth-first walk in index order, without recursion, drops its back edges.
    u8 *colour = arena_alloc_n(s, u8, n);
    u32 *stack = arena_alloc_n(s, u32, n);
    u32 *next = arena_alloc_n(s, u32, n);
    for (u32 root = 0; root < n; root++) {
        if (is_fixed[root] || colour[root]) continue;
        u32 depth = 0;
        stack[depth++] = root;
        colour[root] = 1;
        next[root] = out_count[root];
        while (depth) {
            u32 v = stack[depth - 1];
            if (next[v] == out_count[v + 1]) {
                colour[v] = 2;
                depth--;
                continue;
            }
            u32 e = next[v]++;
            u32 w = out_to[e];
            if (colour[w] == 1) {
                dropped[e] = true;
            } else if (colour[w] == 0) {
                colour[w] = 1;
                next[w] = out_count[w];
                stack[depth++] = w;
            }
        }
    }

    // Longest path from the users: a topological order of what is left, then relaxation.
    u32 *indegree = arena_alloc_n(s, u32, n);
    for (u32 v = 0; v < n; v++)
        for (u32 e = out_count[v]; e < out_count[v + 1]; e++)
            if (!dropped[e]) indegree[out_to[e]]++;
    u32 *layer = arena_alloc_n(s, u32, n);
    u32 *queue = arena_alloc_n(s, u32, n);
    u32 head = 0, tail = 0;
    for (u32 v = 0; v < n; v++)
        if (!is_fixed[v] && indegree[v] == 0) queue[tail++] = v;
    while (head < tail) {
        u32 v = queue[head++];
        for (u32 e = out_count[v]; e < out_count[v + 1]; e++) {
            if (dropped[e]) continue;
            u32 w = out_to[e];
            if (layer[w] < layer[v] + 1) layer[w] = layer[v] + 1;
            if (--indegree[w] == 0) queue[tail++] = w;
        }
    }

    // Layers of the linked cards; the others wait for the last rows.
    u32 layer_count = 0;
    for (u32 v = 0; v < n; v++)
        if (!is_fixed[v] && adj_count[v + 1] > adj_count[v] && layer[v] + 1 > layer_count)
            layer_count = layer[v] + 1;
    u32 *layer_start = arena_alloc_n(s, u32, layer_count + 1);
    u32 loose_count = 0;
    for (u32 v = 0; v < n; v++) {
        if (is_fixed[v]) continue;
        if (adj_count[v + 1] > adj_count[v])
            layer_start[layer[v] + 1]++;
        else
            loose_count++;
    }
    for (u32 l = 0; l < layer_count; l++) layer_start[l + 1] += layer_start[l];
    u32 linked_count = layer_start[layer_count];
    u32 *order = arena_alloc_n(s, u32, linked_count + loose_count + 1);
    u32 *loose = order + linked_count;
    u32 *layer_fill = arena_alloc_n(s, u32, layer_count + 1);
    u32 loose_fill = 0;
    for (u32 v = 0; v < n; v++) {
        if (is_fixed[v]) continue;
        if (adj_count[v + 1] > adj_count[v])
            order[layer_start[layer[v]] + layer_fill[layer[v]]++] = v;
        else
            loose[loose_fill++] = v;
    }

    // Barycentres: a card's place is the middle of its layer's row, so layers of different
    // widths line up on their centres.
    f32 *place = arena_alloc_n(s, f32, n);
    u32 widest = 0;
    for (u32 l = 0; l < layer_count; l++) {
        u32 count = layer_start[l + 1] - layer_start[l];
        widest = MAX(widest, count);
        for (u32 k = 0; k < count; k++)
            place[order[layer_start[l] + k]] = (f32)k - (f32)(count - 1) / 2;
    }
    Keyed *keyed = arena_alloc_n(s, Keyed, linked_count + 1);
    for (u32 sweep = 0; sweep < 8 && layer_count > 1; sweep++) {
        bool down = sweep % 2 == 0;
        for (u32 step = 1; step < layer_count; step++) {
            u32 l = down ? step : layer_count - 1 - step;
            u32 first = layer_start[l], count = layer_start[l + 1] - first;
            for (u32 k = 0; k < count; k++) {
                u32 v = order[first + k];
                f64 sum = 0;
                u32 seen = 0;
                for (u32 a = adj_count[v]; a < adj_count[v + 1]; a++) {
                    u32 w = adj[a];
                    if (down ? layer[w] < l : layer[w] > l) {
                        sum += place[w];
                        seen++;
                    }
                }
                keyed[k] = (Keyed){seen ? sum / seen : place[v], place[v], v};
            }
            qsort(keyed, count, sizeof *keyed, by_key);
            for (u32 k = 0; k < count; k++) {
                order[first + k] = keyed[k].index;
                place[keyed[k].index] = (f32)k - (f32)(count - 1) / 2;
            }
        }
    }

    // Rows: each layer centred on the widest; the loose cards in rows below, wrapped so that a
    // box of unrelated containers comes out roughly square.
    u32 columns = widest;
    u32 square = 1;
    while (square * square < loose_count) square++;
    if (columns < square) columns = square;
    if (columns == 0) columns = 1;
    f32 *wish = arena_alloc_n(s, f32, n);
    f32 *obstacles = arena_alloc_n(s, f32, fixed_count + 1);
    for (u32 l = 0; l < layer_count; l++) {
        u32 first = layer_start[l], count = layer_start[l + 1] - first;
        f32 offset = (f32)(widest - count) * k_step_x / 2;
        for (u32 k = 0; k < count; k++) wish[k] = offset + (f32)k * k_step_x;
        f32 y = (f32)l * k_step_y;
        u32 obstacle_count = row_obstacles(fixed, fixed_count, y, obstacles);
        place_row(order + first, count, wish, y, obstacles, obstacle_count, pos);
    }
    for (u32 first = 0, row = 0; first < loose_count; first += columns, row++) {
        u32 count = MIN(columns, loose_count - first);
        for (u32 k = 0; k < count; k++) wish[k] = (f32)k * k_step_x;
        f32 y = (f32)(layer_count + row) * k_step_y;
        u32 obstacle_count = row_obstacles(fixed, fixed_count, y, obstacles);
        place_row(loose + first, count, wish, y, obstacles, obstacle_count, pos);
    }

    for (u32 i = 0; i < n; i++) {
        *content_w = MAX(*content_w, pos[i].x + LAYOUT_CARD_W);
        *content_h = MAX(*content_h, pos[i].y + LAYOUT_CARD_H);
    }
    scratch_end(scratch);
    return true;
}

// --- routes -------------------------------------------------------------------------------

enum { SIDE_TOP, SIDE_BOTTOM, SIDE_LEFT, SIDE_RIGHT };

typedef enum RouteShape {
    ROUTE_NONE,
    ROUTE_DOWN,   // bottom of the user, top of the used, the used below
    ROUTE_AROUND, // right side of both, the used above
    ROUTE_RIGHT,  // right of the user to left of the used, side by side
    ROUTE_LEFT,   // the mirror
} RouteShape;

typedef struct RoutePlan {
    RouteShape shape;
    u8 from_side, to_side;
    f32 from_port, to_port; // offsets along the side from its middle
    f32 lane;               // the coordinate of the middle segment
} RoutePlan;

static f32 rect_right(LayoutRect r) {
    return r.x + r.w;
}

static f32 rect_bottom(LayoutRect r) {
    return r.y + r.h;
}

static f32 port_offset(f32 extent, u32 slot, u32 count) {
    if (count <= 1) return 0;
    f32 gap = MIN(LAYOUT_PORT_GAP, (extent - 2 * PORT_MARGIN) / (f32)(count - 1));
    return ((f32)slot - (f32)(count - 1) / 2) * gap;
}

static void route_edges(Arena *arena, Arena *s, const LayoutInput *in, LayoutResult *out) {
    u32 ec = in->edge_count;
    const LayoutRect *cr = out->cards;
    out->routes = arena_alloc_n(arena, LayoutRoute, ec + 1);
    out->points = arena_alloc_n(arena, LayoutPoint, 4 * (usize)ec + 1);
    out->point_count = 0;
    RoutePlan *plan = arena_alloc_n(s, RoutePlan, ec + 1);

    // The shape of each route, from where the two cards are.
    for (u32 i = 0; i < ec; i++) {
        u32 a = in->edges[i].from, b = in->edges[i].to;
        if (a == b) continue;
        LayoutRect u = cr[a], v = cr[b];
        RoutePlan *p = &plan[i];
        if (v.y >= rect_bottom(u)) {
            *p = (RoutePlan){.shape = ROUTE_DOWN, .from_side = SIDE_BOTTOM, .to_side = SIDE_TOP};
        } else if (v.x >= rect_right(u)) {
            *p = (RoutePlan){.shape = ROUTE_RIGHT, .from_side = SIDE_RIGHT, .to_side = SIDE_LEFT};
        } else if (rect_right(v) <= u.x) {
            *p = (RoutePlan){.shape = ROUTE_LEFT, .from_side = SIDE_LEFT, .to_side = SIDE_RIGHT};
        } else {
            // Above, or overlapping, which only a broken input could give: around the side.
            *p = (RoutePlan){.shape = ROUTE_AROUND, .from_side = SIDE_RIGHT, .to_side = SIDE_RIGHT};
        }
    }

    // Ports: the routes leaving or entering one side of a card are spread along it, ordered by
    // where their other end is so that they do not cross at the card.
    Keyed *ports = arena_alloc_n(s, Keyed, 2 * (usize)ec + 1);
    u32 port_count = 0;
    for (u32 i = 0; i < ec; i++) {
        if (plan[i].shape == ROUTE_NONE) continue;
        u32 a = in->edges[i].from, b = in->edges[i].to;
        for (u32 end = 0; end < 2; end++) {
            u32 card = end ? b : a, other = end ? a : b;
            u8 side = end ? plan[i].to_side : plan[i].from_side;
            bool vertical_side = side == SIDE_LEFT || side == SIDE_RIGHT;
            f64 along = vertical_side ? cr[other].y : cr[other].x;
            ports[port_count++] = (Keyed){(f64)card * 4 + side, along, i * 2 + end};
        }
    }
    qsort(ports, port_count, sizeof *ports, by_key);
    for (u32 g = 0; g < port_count;) {
        u32 h = g;
        while (h < port_count && ports[h].key == ports[g].key) h++;
        u32 side = (u32)fmod(ports[g].key, 4);
        f32 extent = side == SIDE_LEFT || side == SIDE_RIGHT ? LAYOUT_CARD_H : LAYOUT_CARD_W;
        for (u32 k = g; k < h; k++) {
            u32 e = ports[k].index / 2;
            f32 off = port_offset(extent, k - g, h - g);
            if (ports[k].index % 2)
                plan[e].to_port = off;
            else
                plan[e].from_port = off;
        }
        g = h;
    }

    // Lanes: middle segments that would lie on the same line are moved apart.
    Keyed *lanes = arena_alloc_n(s, Keyed, ec + 1);
    u32 lane_count = 0;
    for (u32 i = 0; i < ec; i++) {
        RoutePlan *p = &plan[i];
        if (p->shape == ROUTE_NONE) continue;
        LayoutRect u = cr[in->edges[i].from], v = cr[in->edges[i].to];
        f32 base;
        if (p->shape == ROUTE_DOWN)
            base = (rect_bottom(u) + v.y) / 2;
        else if (p->shape == ROUTE_RIGHT)
            base = (rect_right(u) + v.x) / 2;
        else if (p->shape == ROUTE_LEFT)
            base = (u.x + rect_right(v)) / 2;
        else
            base = MAX(rect_right(u), rect_right(v)) + AROUND_OUT;
        p->lane = base;
        lanes[lane_count++] = (Keyed){(f64)p->shape, floor(base), i};
    }
    qsort(lanes, lane_count, sizeof *lanes, by_key);
    for (u32 g = 0; g < lane_count;) {
        u32 h = g;
        while (h < lane_count && lanes[h].key == lanes[g].key && lanes[h].key2 == lanes[g].key2)
            h++;
        for (u32 k = g; k < h; k++) {
            RoutePlan *p = &plan[lanes[k].index];
            LayoutRect u = cr[in->edges[lanes[k].index].from];
            LayoutRect v = cr[in->edges[lanes[k].index].to];
            u32 lane = k - g;
            if (p->shape == ROUTE_AROUND) {
                // Outwards only, and not without end.
                p->lane += (f32)(lane % 64) * LAYOUT_LANE_GAP;
                continue;
            }
            f32 lo, hi;
            if (p->shape == ROUTE_DOWN)
                lo = rect_bottom(u), hi = v.y;
            else if (p->shape == ROUTE_RIGHT)
                lo = rect_right(u), hi = v.x;
            else
                lo = rect_right(v), hi = u.x;
            f32 off = ((f32)lane - (f32)(h - g - 1) / 2) * LAYOUT_LANE_GAP;
            if (hi - lo > 4) p->lane = CLAMP(p->lane + off, lo + 2, hi - 2);
        }
        g = h;
    }

    // The points.
    for (u32 i = 0; i < ec; i++) {
        RoutePlan *p = &plan[i];
        out->routes[i] = (LayoutRoute){out->point_count, 0};
        if (p->shape == ROUTE_NONE) continue;
        LayoutRect u = cr[in->edges[i].from], v = cr[in->edges[i].to];
        LayoutPoint pt[4];
        u32 count = 4;
        if (p->shape == ROUTE_DOWN) {
            f32 sx = u.x + u.w / 2 + p->from_port, ex = v.x + v.w / 2 + p->to_port;
            pt[0] = (LayoutPoint){sx, rect_bottom(u)};
            pt[1] = (LayoutPoint){sx, p->lane};
            pt[2] = (LayoutPoint){ex, p->lane};
            pt[3] = (LayoutPoint){ex, v.y};
            if (sx == ex) {
                pt[1] = pt[3];
                count = 2;
            }
        } else {
            f32 sx = p->from_side == SIDE_RIGHT ? rect_right(u) : u.x;
            f32 ex = p->to_side == SIDE_RIGHT ? rect_right(v) : v.x;
            f32 sy = u.y + u.h / 2 + p->from_port, ey = v.y + v.h / 2 + p->to_port;
            pt[0] = (LayoutPoint){sx, sy};
            pt[1] = (LayoutPoint){p->lane, sy};
            pt[2] = (LayoutPoint){p->lane, ey};
            pt[3] = (LayoutPoint){ex, ey};
            if (sy == ey && p->shape != ROUTE_AROUND) {
                pt[1] = pt[3];
                count = 2;
            }
        }
        memcpy(out->points + out->point_count, pt, count * sizeof *pt);
        out->point_count += count;
        out->routes[i].count = count;
    }
}

// --- the whole graph ----------------------------------------------------------------------

static void cover(LayoutRect *r, bool *any, f32 x0, f32 y0, f32 x1, f32 y1) {
    if (!*any) {
        *r = (LayoutRect){x0, y0, x1 - x0, y1 - y0};
        *any = true;
        return;
    }
    f32 rx1 = MAX(r->x + r->w, x1), ry1 = MAX(r->y + r->h, y1);
    r->x = MIN(r->x, x0);
    r->y = MIN(r->y, y0);
    r->w = rx1 - r->x;
    r->h = ry1 - r->y;
}

bool layout_compute(Arena *arena, const LayoutInput *in, LayoutResult *out) {
    memset(out, 0, sizeof *out);
    u32 n = in->card_count, ec = in->edge_count, bc = in->box_count;
    if (n > LAYOUT_MAX_CARDS || ec > LAYOUT_MAX_EDGES || bc > MAX_BOXES) return false;
    if ((n && !in->cards) || (ec && !in->edges)) return false;
    for (u32 i = 0; i < n; i++)
        if (in->cards[i].box >= bc) return false;
    for (u32 i = 0; i < ec; i++)
        if (in->edges[i].from >= n || in->edges[i].to >= n) return false;

    ArenaMark scratch = scratch_begin(arena);
    Arena *s = scratch.arena;

    // The cards of each box, in index order, and each card's index inside its box.
    u32 *box_start = arena_alloc_n(s, u32, bc + 1);
    for (u32 i = 0; i < n; i++) box_start[in->cards[i].box + 1]++;
    for (u32 b = 0; b < bc; b++) box_start[b + 1] += box_start[b];
    u32 *members = arena_alloc_n(s, u32, n + 1);
    u32 *local = arena_alloc_n(s, u32, n + 1);
    u32 *fill = arena_alloc_n(s, u32, bc + 1);
    for (u32 i = 0; i < n; i++) {
        u32 b = in->cards[i].box;
        local[i] = fill[b];
        members[box_start[b] + fill[b]++] = i;
    }
    // The links inside each box, grouped the same way.
    u32 *edge_start = arena_alloc_n(s, u32, bc + 1);
    for (u32 i = 0; i < ec; i++) {
        u32 b = in->cards[in->edges[i].from].box;
        if (b == in->cards[in->edges[i].to].box) edge_start[b + 1]++;
    }
    for (u32 b = 0; b < bc; b++) edge_start[b + 1] += edge_start[b];
    LayoutEdge *box_edges = arena_alloc_n(s, LayoutEdge, ec + 1);
    memset(fill, 0, (bc + 1) * sizeof *fill);
    for (u32 i = 0; i < ec; i++) {
        u32 a = in->edges[i].from, c = in->edges[i].to, b = in->cards[a].box;
        if (b != in->cards[c].box) continue;
        box_edges[edge_start[b] + fill[b]++] = (LayoutEdge){local[a], local[c]};
    }

    LayoutCard *box_cards = arena_alloc_n(s, LayoutCard, n + 1);
    LayoutPoint *pos = arena_alloc_n(s, LayoutPoint, n + 1);
    f32 *box_w = arena_alloc_n(s, f32, bc + 1), *box_h = arena_alloc_n(s, f32, bc + 1);
    for (u32 b = 0; b < bc; b++) {
        u32 first = box_start[b], count = box_start[b + 1] - first;
        if (count == 0) continue;
        for (u32 k = 0; k < count; k++) box_cards[first + k] = in->cards[members[first + k]];
        f32 cw, ch;
        bool ok = layout_box(arena, box_cards + first, count, box_edges + edge_start[b],
                             edge_start[b + 1] - edge_start[b], pos + first, &cw, &ch);
        ASSERT(ok); // the input was checked above
        box_w[b] = cw + 2 * LAYOUT_PAD;
        box_h[b] = LAYOUT_TITLE + ch + 2 * LAYOUT_PAD;
    }

    // Shelves: tallest first, left to right up to a width that makes the whole close to the
    // aspect asked, never narrower than the widest box.
    f32 aspect = in->aspect > 0 && isfinite(in->aspect) ? in->aspect : 1.6f;
    aspect = CLAMP(aspect, 0.05f, 20.0f);
    Keyed *tall = arena_alloc_n(s, Keyed, bc + 1);
    u32 tall_count = 0;
    f64 area = 0, widest = 0;
    for (u32 b = 0; b < bc; b++) {
        if (box_start[b + 1] == box_start[b]) continue;
        tall[tall_count++] = (Keyed){-box_h[b], 0, b};
        area += (f64)(box_w[b] + LAYOUT_BOX_GAP) * (box_h[b] + LAYOUT_BOX_GAP);
        widest = MAX(widest, box_w[b]);
    }
    qsort(tall, tall_count, sizeof *tall, by_key);
    f64 limit = MAX(widest, sqrt(area * aspect));
    out->boxes = arena_alloc_n(arena, LayoutRect, bc + 1);
    out->cards = arena_alloc_n(arena, LayoutRect, n + 1);
    f32 x = 0, y = 0, shelf = 0;
    for (u32 k = 0; k < tall_count; k++) {
        u32 b = tall[k].index;
        if (x > 0 && x + box_w[b] > limit) {
            y += shelf + LAYOUT_BOX_GAP;
            x = 0;
            shelf = 0;
        }
        out->boxes[b] = (LayoutRect){x, y, box_w[b], box_h[b]};
        x += box_w[b] + LAYOUT_BOX_GAP;
        shelf = MAX(shelf, box_h[b]);
    }
    for (u32 b = 0; b < bc; b++) {
        LayoutRect r = out->boxes[b];
        f32 ox = r.x + LAYOUT_PAD, oy = r.y + LAYOUT_TITLE + LAYOUT_PAD;
        for (u32 k = box_start[b]; k < box_start[b + 1]; k++)
            out->cards[members[k]] =
                (LayoutRect){ox + pos[k].x, oy + pos[k].y, LAYOUT_CARD_W, LAYOUT_CARD_H};
    }

    route_edges(arena, s, in, out);

    bool any = false;
    for (u32 b = 0; b < bc; b++) {
        LayoutRect r = out->boxes[b];
        if (r.w > 0) cover(&out->content, &any, r.x, r.y, r.x + r.w, r.y + r.h);
    }
    for (u32 i = 0; i < out->point_count; i++) {
        LayoutPoint p = out->points[i];
        cover(&out->content, &any, p.x, p.y, p.x, p.y);
    }
    scratch_end(scratch);
    return true;
}

i32 layout_label_segment(const LayoutResult *r, u32 edge) {
    if (!r->routes) return -1;
    LayoutRoute route = r->routes[edge];
    if (route.count < 2) return -1;
    i32 best = -1;
    f32 longest = -1;
    for (u32 k = 0; k + 1 < route.count; k++) {
        LayoutPoint a = r->points[route.first + k], b = r->points[route.first + k + 1];
        f32 len = fabsf(b.x - a.x) + fabsf(b.y - a.y);
        if (len > longest) {
            longest = len;
            best = (i32)k;
        }
    }
    return best;
}
