// Gerber (RS-274X, with the X2 attributes that name the layer): one layer of a board as a
// stream of commands, each ended by '*'. The longer ones are between '%' signs. A command sets
// the state (the units, the aperture, the polarity) or makes a shape with it: a draw from the
// current point (D01), a move (D02), a flash of the aperture (D03), or a region filled between
// G36 and G37.
//
// An aperture is kept as the shapes it is made of, around its own origin, and stamped where it
// is flashed. The deprecated commands that old files still carry are read (G54, G70, G71,
// G90, G91, omitted trailing zeros); the ones that change the whole image (IP, MI, SF, OF, IR,
// AS) are ignored.
#include "pcb/pcb.h"

#include <math.h>
#include <stdlib.h>

#define PI 3.14159265358979323846
#define MM_PER_INCH 25.4
#define MAX_VARIABLES 64
#define MAX_NESTING 8
#define MAX_REPEATS 10000.0
#define MAX_EXPRESSION_DEPTH 32
#define MAX_POLYGON_VERTICES 12 // what the format allows a regular polygon

typedef struct Macro {
    Str name;
    Str body; // the blocks after the name, each ended by '*'
} Macro;

typedef struct Aperture {
    u32 id;
    PcbLayer shape; // around the origin
    bool has_clear; // stamped as a group, so that its holes do not reach what is under it
    // What a draw uses: a circle's diameter, or a rectangle's sides.
    f64 diameter, width, height;
    bool is_rect;
} Aperture;

typedef struct Repeat {
    bool on;
    PcbLayer *layer;
    u32 first;
    u32 nx, ny;
    f64 dx, dy;
} Repeat;

typedef struct Gerber {
    PcbBoard *board;
    PcbLayer *layer; // the file's layer
    PcbLayer *out;   // where shapes go: the layer, or the block being defined
    Arena *arena;
    Str error;
    bool failed;

    int int_digits, dec_digits;
    bool trailing_omitted, incremental;
    bool format_set;
    f64 unit; // millimetres per unit of the file
    PcbPoint at;
    int mode;    // 1 linear, 2 clockwise, 3 counter-clockwise
    bool single; // arcs of at most a quarter turn, their centre's signs left out
    int last_op; // the D01, D02 or D03 a coordinate without one repeats
    bool region;
    PcbPoints contour; // the region being filled
    bool clear;
    PcbPlace place; // mirroring, rotation and scaling of what is made (LM, LR, LS)

    Array(Aperture *) apertures;
    Aperture *aperture;
    Array(Macro) macros;
    PcbLayer *stack[MAX_NESTING]; // the targets under the blocks being defined
    int depth;
    Repeat repeat;
    bool ended;
} Gerber;

static bool fail(Gerber *g, const char *message) {
    if (!g->failed) {
        g->failed = true;
        g->error = str_dup(g->arena, str_from_cstr(message));
    }
    return false;
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

// --- apertures -------------------------------------------------------------------------------

static Aperture *aperture_find(Gerber *g, u32 id) {
    for (usize i = g->apertures.len; i-- > 0;)
        if (g->apertures.items[i]->id == id) return g->apertures.items[i];
    return NULL;
}

static Aperture *aperture_new(Gerber *g, u32 id) {
    Aperture *ap = aperture_find(g, id);
    if (ap) {
        // Defined again: the later one counts. The board does not get its items back.
        pcb_layer_free(&ap->shape);
        memset(ap, 0, sizeof *ap);
    } else {
        ap = calloc(1, sizeof *ap);
        ASSERT(ap);
        array_push(&g->apertures, ap);
    }
    ap->id = id;
    return ap;
}

static bool shape_rect(Gerber *g, PcbLayer *shape, f64 cx, f64 cy, f64 w, f64 h, f64 turn,
                       bool clear) {
    PcbPlace place = {.turn = turn};
    PcbPoint corners[4] = {{cx - w / 2, cy - h / 2},
                           {cx + w / 2, cy - h / 2},
                           {cx + w / 2, cy + h / 2},
                           {cx - w / 2, cy + h / 2}};
    for (int i = 0; i < 4; i++) corners[i] = pcb_place(&place, corners[i]);
    return pcb_add_polygon(g->board, shape, corners, 4, clear, false);
}

static bool shape_regular(Gerber *g, PcbLayer *shape, f64 cx, f64 cy, f64 diameter, f64 vertices,
                          f64 turn, bool clear) {
    if (!(vertices >= 3 && vertices <= MAX_POLYGON_VERTICES)) return false;
    PcbPoint points[MAX_POLYGON_VERTICES];
    u32 n = (u32)vertices;
    PcbPlace place = {.turn = turn};
    for (u32 i = 0; i < n; i++) {
        f64 a = 2 * PI * (f64)i / (f64)n;
        points[i] =
            pcb_place(&place, (PcbPoint){cx + diameter / 2 * cos(a), cy + diameter / 2 * sin(a)});
    }
    return pcb_add_polygon(g->board, shape, points, n, clear, false);
}

// The four pieces of a ring that a cross of gaps leaves.
static bool shape_thermal(Gerber *g, PcbLayer *shape, f64 cx, f64 cy, f64 outer, f64 inner, f64 gap,
                          f64 turn) {
    f64 ro = outer / 2, ri = inner / 2, half = gap / 2;
    if (!(ro > 0) || !(ri >= 0) || !(half >= 0) || ri >= ro || half >= ro * 0.7071) return false;
    PcbPoints points = {0};
    bool ok = true;
    for (int q = 0; ok && q < 4; q++) {
        array_clear(&points);
        // In the first quadrant, then turned: from the outer arc's start near the x axis.
        f64 from = asin(half / ro), to = PI / 2 - from;
        PcbPoint start = {ro * cos(from), ro * sin(from)};
        array_push(&points, start);
        ok = pcb_arc_points((PcbPoint){0, 0}, start, to - from, &points);
        if (ri > half * 1.4143) { // mutate: ignore (at the limit the inner arc is one point)
            f64 inner_from = asin(half / ri), inner_to = PI / 2 - inner_from;
            PcbPoint inner_start = {ri * cos(inner_to), ri * sin(inner_to)};
            array_push(&points, inner_start);
            ok =
                ok && pcb_arc_points((PcbPoint){0, 0}, inner_start, inner_from - inner_to, &points);
        } else {
            PcbPoint corner = {half, half};
            array_push(&points, corner);
        }
        PcbPlace place = {.turn = turn + PI / 2 * q};
        for (usize i = 0; i < points.len; i++) {
            PcbPoint p = pcb_place(&place, points.items[i]);
            points.items[i] = (PcbPoint){p.x + cx, p.y + cy};
        }
        ok = ok && pcb_add_polygon(g->board, shape, points.items, (u32)points.len, false, false);
    }
    array_free(&points);
    return ok;
}

// --- aperture macros -------------------------------------------------------------------------
// A macro's body is a list of primitives, "code,parameter,parameter...", whose parameters are
// arithmetic on the numbers the aperture definition gives ($1, $2...), and of assignments
// "$4=$1x2".

typedef struct Expr {
    Str s;
    usize at;
    const f64 *vars;
    bool bad;
} Expr;

static f64 expr_sum(Expr *e, int depth);

static void expr_space(Expr *e) {
    while (e->at < e->s.len && (e->s.ptr[e->at] == ' ' || e->s.ptr[e->at] == '\t')) e->at++;
}

static f64 expr_atom(Expr *e, int depth) {
    expr_space(e);
    if (e->at >= e->s.len || depth > MAX_EXPRESSION_DEPTH) {
        e->bad = true;
        return 0;
    }
    char c = e->s.ptr[e->at];
    if (c == '-' || c == '+') {
        e->at++;
        f64 v = expr_atom(e, depth + 1);
        return c == '-' ? -v : v;
    }
    if (c == '(') {
        e->at++;
        f64 v = expr_sum(e, depth + 1);
        expr_space(e);
        if (e->at < e->s.len && e->s.ptr[e->at] == ')')
            e->at++;
        else
            e->bad = true;
        return v;
    }
    if (c == '$') {
        u32 n = 0;
        usize from = ++e->at;
        while (e->at < e->s.len && is_digit(e->s.ptr[e->at]) && n < 100000)
            n = n * 10 + (u32)(e->s.ptr[e->at++] - '0');
        if (e->at == from) e->bad = true;
        return n >= 1 && n <= MAX_VARIABLES ? e->vars[n - 1] : 0;
    }
    usize from = e->at;
    while (e->at < e->s.len && (is_digit(e->s.ptr[e->at]) || e->s.ptr[e->at] == '.')) e->at++;
    f64 v = 0;
    if (!pcb_number(str_sub(e->s, from, e->at), &v)) e->bad = true;
    return v;
}

static f64 expr_product(Expr *e, int depth) {
    f64 v = expr_atom(e, depth);
    for (;;) {
        expr_space(e);
        char c = e->at < e->s.len ? e->s.ptr[e->at] : 0;
        if (c != 'x' && c != 'X' && c != '/') return v;
        e->at++;
        f64 w = expr_atom(e, depth);
        if (c == '/') {
            if (w == 0)
                e->bad = true;
            else
                v /= w;
        } else {
            v *= w;
        }
    }
}

static f64 expr_sum(Expr *e, int depth) {
    f64 v = expr_product(e, depth);
    for (;;) {
        expr_space(e);
        char c = e->at < e->s.len ? e->s.ptr[e->at] : 0;
        if (c != '+' && c != '-') return v;
        e->at++;
        f64 w = expr_product(e, depth);
        v = c == '+' ? v + w : v - w;
    }
}

static bool expr_eval(Str s, const f64 *vars, f64 *out) {
    Expr e = {.s = s, .vars = vars};
    *out = expr_sum(&e, 0); // mutate: ignore (where the count of nesting starts)
    expr_space(&e);
    return !e.bad && e.at == s.len && isfinite(*out);
}

// One primitive of a macro, its parameters worked out.
static bool macro_primitive(Gerber *g, Aperture *ap, const f64 *p, u32 n) {
    PcbLayer *shape = &ap->shape;
    f64 k = g->unit;
    int code = (int)CLAMP(p[0], -1, 1000);
    // An exposure of 0 removes: the shape becomes a group with holes.
    bool clear = n > 1 && p[1] == 0 && code != 7 && code != 6;
    if (clear) ap->has_clear = true;
    // A rotation turns the whole primitive around the macro's origin.
#define TURN(i) ((n > (i) ? p[i] : 0) * PI / 180)
    switch (code) {
    case 1: {
        if (n < 5) return false;
        PcbPlace place = {.turn = TURN(5)};
        return pcb_add_circle(g->board, shape, pcb_place(&place, (PcbPoint){p[3] * k, p[4] * k}),
                              fabs(p[2]) * k / 2, clear);
    }
    case 2:
    case 20: {
        if (n < 7) return false;
        // A line with square ends, of a width: a rectangle along it.
        f64 x1 = p[3] * k, y1 = p[4] * k, x2 = p[5] * k, y2 = p[6] * k, w = p[2] * k;
        f64 len = hypot(x2 - x1, y2 - y1);
        if (!(len > 0)) return true;
        f64 nx = -(y2 - y1) / len * w / 2, ny = (x2 - x1) / len * w / 2;
        PcbPlace place = {.turn = TURN(7)};
        PcbPoint corners[4] = {
            {x1 + nx, y1 + ny}, {x2 + nx, y2 + ny}, {x2 - nx, y2 - ny}, {x1 - nx, y1 - ny}};
        for (int i = 0; i < 4; i++) corners[i] = pcb_place(&place, corners[i]);
        return pcb_add_polygon(g->board, shape, corners, 4, clear, false);
    }
    case 21:
        if (n < 6) return false;
        return shape_rect(g, shape, p[4] * k, p[5] * k, p[2] * k, p[3] * k, TURN(6), clear);
    case 22:
        if (n < 6) return false;
        return shape_rect(g, shape, (p[4] + p[2] / 2) * k, (p[5] + p[3] / 2) * k, p[2] * k,
                          p[3] * k, TURN(6), clear);
    case 4: {
        if (n < 3 || !(p[2] >= 2 && p[2] <= 4000)) return false;
        u32 count = (u32)p[2] + 1;
        if (n < 3 + 2 * count) return false;
        PcbPlace place = {.turn = TURN(3 + 2 * count)};
        PcbPoints points = {0};
        // The last point repeats the first.
        for (u32 i = 0; i + 1 < count; i++)
            array_push(&points, pcb_place(&place, (PcbPoint){p[3 + 2 * i] * k, p[4 + 2 * i] * k}));
        bool ok = pcb_add_polygon(g->board, shape, points.items, (u32)points.len, clear, false);
        array_free(&points);
        return ok;
    }
    case 5:
        if (n < 6) return false;
        return shape_regular(g, shape, p[3] * k, p[4] * k, p[5] * k, p[2], TURN(6), clear);
    case 6: {
        // Moire: a target of rings and a cross. Drawn as its rings' outer edge and its cross.
        if (n < 9) return false;
        PcbPlace place = {.turn = TURN(9)};
        PcbPoint c = pcb_place(&place, (PcbPoint){p[1] * k, p[2] * k});
        f64 half = p[8] * k / 2;
        PcbPoint dx = pcb_place(&place, (PcbPoint){half, 0}),
                 dy = pcb_place(&place, (PcbPoint){0, half});
        return pcb_add_arc(g->board, shape, c, (PcbPoint){c.x + (p[3] - p[4]) * k / 2, c.y}, 2 * PI,
                           fabs(p[4]) * k, false) &&
               pcb_add_stroke(g->board, shape, (PcbPoint){c.x - dx.x, c.y - dx.y},
                              (PcbPoint){c.x + dx.x, c.y + dx.y}, fabs(p[7]) * k, false) &&
               pcb_add_stroke(g->board, shape, (PcbPoint){c.x - dy.x, c.y - dy.y},
                              (PcbPoint){c.x + dy.x, c.y + dy.y}, fabs(p[7]) * k, false);
    }
    case 7: {
        if (n < 6) return false;
        PcbPlace place = {.turn = TURN(6)};
        PcbPoint c = pcb_place(&place, (PcbPoint){p[1] * k, p[2] * k});
        return shape_thermal(g, shape, c.x, c.y, p[3] * k, p[4] * k, p[5] * k, TURN(6));
    }
    default:
        return code == 0; // a comment
    }
#undef TURN
}

static bool macro_build(Gerber *g, Aperture *ap, const Macro *macro, const f64 *given, u32 count) {
    f64 vars[MAX_VARIABLES] = {0};
    for (u32 i = 0; i < count && i < MAX_VARIABLES; i++) vars[i] = given[i];
    Array(f64) params = {0};
    bool ok = true;
    usize at = 0;
    while (ok && at < macro->body.len) {
        usize end = at;
        while (end < macro->body.len && macro->body.ptr[end] != '*') end++;
        Str block = str_trim(str_sub(macro->body, at, end));
        at = end + 1;
        if (!block.len || block.ptr[0] == '0') continue; // a comment: "0 text"
        if (block.ptr[0] == '$') {
            usize eq = str_find_char(block, '=');
            u32 n = 0;
            for (usize i = 1; eq != STR_NPOS && i < eq && is_digit(block.ptr[i]) && n < 100000; i++)
                n = n * 10 + (u32)(block.ptr[i] - '0');
            f64 v;
            ok = eq != STR_NPOS && n >= 1 && n <= MAX_VARIABLES &&
                 expr_eval(str_sub(block, eq + 1, block.len), vars, &v);
            if (ok) vars[n - 1] = v;
            continue;
        }
        array_clear(&params);
        usize from = 0;
        while (ok && from <= block.len) {
            usize comma = from;
            while (comma < block.len && block.ptr[comma] != ',') comma++;
            f64 v;
            ok = expr_eval(str_trim(str_sub(block, from, comma)), vars, &v) && params.len < 9000;
            if (ok) array_push(&params, v);
            from = comma + 1;
        }
        ok = ok && macro_primitive(g, ap, params.items, (u32)params.len);
    }
    array_free(&params);
    return ok;
}

// %ADD10C,0.5*% and its kind: the template's name and its parameters, separated by 'X'.
static bool aperture_define(Gerber *g, Str block) {
    usize i = 3;
    u32 id = 0;
    while (i < block.len && is_digit(block.ptr[i]) && id < 100000000)
        id = id * 10 + (u32)(block.ptr[i++] - '0');
    if (id < 10) return fail(g, "an aperture has a number under 10");
    usize comma = str_find_char(block, ',');
    Str name = str_sub(block, i, comma == STR_NPOS ? block.len : comma);
    f64 p[MAX_VARIABLES] = {0};
    u32 n = 0;
    usize from = comma == STR_NPOS ? block.len : comma + 1;
    while (from < block.len && n < MAX_VARIABLES) {
        usize x = from;
        while (x < block.len && block.ptr[x] != 'X' && block.ptr[x] != 'x') x++;
        if (!pcb_number(str_trim(str_sub(block, from, x)), &p[n]))
            return fail(g, "an aperture's parameter is not a number");
        n++;
        from = x + 1;
    }
    Aperture *ap = aperture_new(g, id);
    PcbLayer *shape = &ap->shape;
    f64 k = g->unit, hole = 0;
    bool ok;
    if (str_eq(name, S("C"))) {
        ap->diameter = p[0] * k;
        hole = p[1] * k; // a parameter left out is 0
        ok = n >= 1 && pcb_add_circle(g->board, shape, (PcbPoint){0, 0}, ap->diameter / 2, false);
    } else if (str_eq(name, S("R"))) {
        ap->is_rect = true;
        ap->width = p[0] * k;
        ap->height = p[1] * k;
        ap->diameter = MIN(ap->width, ap->height);
        hole = p[2] * k;
        ok = n >= 2 && ap->width >= 0 && ap->height >= 0 &&
             shape_rect(g, shape, 0, 0, ap->width, ap->height, 0, false);
    } else if (str_eq(name, S("O"))) {
        f64 w = p[0] * k, h = p[1] * k, across = MIN(w, h);
        ap->diameter = across;
        hole = p[2] * k;
        // A rectangle with half circles on its short sides: a stroke along the long one.
        // As wide as high, it is a circle either way: any change here is the same.
        PcbPoint a =
            w > h ? (PcbPoint){-(w - h) / 2, 0} : (PcbPoint){0, -(h - w) / 2}; // mutate: ignore
        ok = n >= 2 && w >= 0 && h >= 0 &&
             pcb_add_stroke(g->board, shape, a, (PcbPoint){-a.x, -a.y}, across, false);
    } else if (str_eq(name, S("P"))) {
        ap->diameter = p[0] * k;
        hole = p[3] * k;
        ok = n >= 2 && shape_regular(g, shape, 0, 0, ap->diameter, p[1], p[2] * PI / 180, false);
    } else {
        const Macro *macro = NULL;
        for (usize m = g->macros.len; m-- > 0 && !macro;)
            if (str_eq(g->macros.items[m].name, name)) macro = &g->macros.items[m];
        if (!macro) return fail(g, "an aperture uses a macro that is not defined");
        ok = macro_build(g, ap, macro, p, n);
        PcbRect box;
        if (ok && pcb_layer_bounds(shape, &box))
            ap->diameter = MIN(box.x1 - box.x0, box.y1 - box.y0);
    }
    if (ok && hole > 0) {
        ap->has_clear = true;
        ok = pcb_add_circle(g->board, shape, (PcbPoint){0, 0}, hole / 2, true);
    }
    return ok || fail(g, "an aperture cannot be drawn as it is defined");
}

// --- making shapes ---------------------------------------------------------------------------

static bool flash(Gerber *g) {
    Aperture *ap = g->aperture;
    if (!ap) return fail(g, "a flash before any aperture is chosen");
    // A block flashed while it is being defined would never end.
    if (&ap->shape == g->out) return fail(g, "a block aperture flashes itself");
    PcbPlace place = g->place;
    place.at = g->at;
    return pcb_stamp(g->board, g->out, &ap->shape, 0, (u32)ap->shape.prims.len, &place, g->clear,
                     ap->has_clear) ||
           fail(g, "the board is too large");
}

static int point_cmp(const void *x, const void *y) {
    const PcbPoint *a = x, *b = y;
    return a->x < b->x ? -1 : a->x > b->x ? 1 : a->y < b->y ? -1 : a->y > b->y ? 1 : 0;
}

static f64 turn_of(PcbPoint o, PcbPoint a, PcbPoint b) {
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

// What a rectangle sweeps when it is drawn from one point to another: the hull of its
// corners at both ends.
static bool draw_rect(Gerber *g, PcbPoint from, PcbPoint to, f64 w, f64 h) {
    PcbPoint pts[8], hull[16];
    for (int i = 0; i < 8; i++) {
        PcbPoint c = i < 4 ? from : to;
        pts[i] = (PcbPoint){c.x + (i & 1 ? w : -w) / 2, c.y + (i & 2 ? h : -h) / 2};
    }
    qsort(pts, 8, sizeof *pts, point_cmp);
    int n = 0;
    for (int i = 0; i < 8; i++) {
        while (n >= 2 && turn_of(hull[n - 2], hull[n - 1], pts[i]) <= 0) n--;
        hull[n++] = pts[i];
    }
    for (int i = 6, lower = n + 1; i >= 0; i--) {
        while (n >= lower && turn_of(hull[n - 2], hull[n - 1], pts[i]) <= 0) n--;
        hull[n++] = pts[i];
    }
    n--; // the first point again
    return n >= 3 ? pcb_add_polygon(g->board, g->out, hull, (u32)n, g->clear, false) : true;
}

// The centre of an arc from the current point to `to`, and how far it turns.
static bool arc_shape(Gerber *g, PcbPoint to, f64 i, f64 j, PcbPoint *centre, f64 *sweep) {
    PcbPoint from = g->at;
    bool clockwise = g->mode == 2;
    if (!g->single) {
        *centre = (PcbPoint){from.x + i, from.y + j};
        f64 a0 = atan2(from.y - centre->y, from.x - centre->x);
        f64 a1 = atan2(to.y - centre->y, to.x - centre->x);
        f64 turn = a1 - a0;
        // The same point at both ends is a full circle.
        if (clockwise) {
            while (turn >= 0) turn -= 2 * PI;
        } else {
            while (turn <= 0) turn += 2 * PI;
        }
        if (from.x != to.x || from.y != to.y) {
            if (clockwise && turn < -2 * PI + 1e-12) turn = 0;
            if (!clockwise && turn > 2 * PI - 1e-12) turn = 0;
        }
        *sweep = turn;
        return true;
    }
    // A quarter turn at most, and the offsets without their signs: the centre is the one of
    // the four that is as far from both ends and gives the shortest turn the right way.
    f64 best = 1e300;
    bool found = false;
    for (int s = 0; s < 4; s++) {
        PcbPoint c = {from.x + (s & 1 ? -i : i), from.y + (s & 2 ? -j : j)};
        f64 r0 = hypot(from.x - c.x, from.y - c.y), r1 = hypot(to.x - c.x, to.y - c.y);
        f64 turn = atan2(to.y - c.y, to.x - c.x) - atan2(from.y - c.y, from.x - c.x);
        if (clockwise) {
            while (turn > 0) turn -= 2 * PI;
        } else {
            while (turn < 0) turn += 2 * PI;
        }
        if (fabs(turn) > PI / 2 + 1e-6) continue;
        f64 off = fabs(r0 - r1);
        if (off < best) {
            best = off;
            *centre = c;
            *sweep = turn;
            found = true;
        }
    }
    return found;
}

static bool region_close(Gerber *g) {
    bool ok = true;
    if (g->contour.len >= 3)
        ok = pcb_add_polygon(g->board, g->out, g->contour.items, (u32)g->contour.len, g->clear,
                             false) ||
             fail(g, "the board is too large");
    array_clear(&g->contour);
    return ok; // mutate: ignore (the reader goes by g->failed, set already)
}

static bool interpolate(Gerber *g, PcbPoint to, f64 i, f64 j) {
    PcbPoint from = g->at, centre = {0, 0};
    f64 sweep = 0;
    bool arc = g->mode != 1;
    if (arc && !arc_shape(g, to, i, j, &centre, &sweep)) arc = false;
    if (g->region) {
        if (!g->contour.len) array_push(&g->contour, from);
        // One point more or less at four million: any change here is the same.
        bool full = g->contour.len > PCB_MAX_ITEMS; // mutate: ignore
        if (full) return fail(g, "the board is too large");
        if (arc && sweep != 0) {
            if (!pcb_arc_points(centre, from, sweep, &g->contour))
                return fail(g, "a coordinate is out of range");
            array_last(&g->contour) = to;
        } else {
            array_push(&g->contour, to);
        }
        return true;
    }
    Aperture *ap = g->aperture;
    if (!ap) return fail(g, "a draw before any aperture is chosen");
    f64 k = fabs(g->place.scale != 0 ? g->place.scale : 1);
    bool ok;
    // An arc that does not turn ends where it starts: the stroke below is it: any change here is
    // the same.
    if (arc && sweep != 0) // mutate: ignore
        ok = pcb_add_arc(g->board, g->out, centre, from, sweep, ap->diameter * k, g->clear);
    else if (ap->is_rect && !arc)
        ok = draw_rect(g, from, to, ap->width * k, ap->height * k);
    else
        ok = pcb_add_stroke(g->board, g->out, from, to, ap->diameter * k, g->clear);
    return ok || fail(g, "a coordinate is out of range or the board is too large");
}

// --- step and repeat, blocks -----------------------------------------------------------------

static bool repeat_close(Gerber *g) {
    Repeat r = g->repeat;
    g->repeat.on = false;
    if (!r.on || r.layer != g->out || r.first > r.layer->prims.len) return true;
    u32 count = (u32)r.layer->prims.len - r.first;
    for (u32 x = 0; x < r.nx; x++) {
        for (u32 y = 0; y < r.ny; y++) {
            if (!x && !y) continue;
            PcbPlace place = {.at = {r.dx * x, r.dy * y}};
            if (!pcb_stamp(g->board, r.layer, r.layer, r.first, count, &place, false, false))
                return fail(g, "the board is too large");
        }
    }
    return true;
}

static bool repeat_open(Gerber *g, Str block) {
    if (!repeat_close(g)) return false;
    if (block.len <= 2) return true; // %SR*% only closes
    f64 v[4] = {1, 1, 0, 0};
    usize i = 2;
    while (i < block.len) {
        char c = block.ptr[i++];
        usize from = i;
        // The byte after the block is the '*' that ends it: any change here is the same.
        while (i < block.len && (is_digit(block.ptr[i]) || block.ptr[i] == '.' || // mutate: ignore
                                 block.ptr[i] == '-' || block.ptr[i] == '+'))
            i++;
        int which = c == 'X' ? 0 : c == 'Y' ? 1 : c == 'I' ? 2 : c == 'J' ? 3 : -1;
        if (which < 0 || !pcb_number(str_sub(block, from, i), &v[which]))
            return fail(g, "a step and repeat cannot be read");
    }
    if (!(v[0] >= 1 && v[1] >= 1 && v[0] * v[1] <= MAX_REPEATS))
        return fail(g, "a step and repeat has too many copies");
    g->repeat = (Repeat){.on = true,
                         .layer = g->out,
                         .first = (u32)g->out->prims.len,
                         .nx = (u32)v[0],
                         .ny = (u32)v[1],
                         .dx = v[2] * g->unit,
                         .dy = v[3] * g->unit};
    return true;
}

static bool block_command(Gerber *g, Str block) {
    if (!repeat_close(g)) return false;
    if (block.len <= 2) {
        if (g->depth > 0) g->out = g->stack[--g->depth];
        return true;
    }
    u32 id = 0;
    usize i = 3;
    if (block.ptr[2] != 'D') return fail(g, "a block aperture has no number");
    while (i < block.len && is_digit(block.ptr[i]) && id < 100000000)
        id = id * 10 + (u32)(block.ptr[i++] - '0');
    if (id < 10) return fail(g, "an aperture has a number under 10");
    if (g->depth >= MAX_NESTING) return fail(g, "block apertures are nested too deep");
    Aperture *ap = aperture_new(g, id);
    g->stack[g->depth++] = g->out;
    g->out = &ap->shape;
    return true;
}

// --- commands --------------------------------------------------------------------------------

// X2 says what the file is: "TF.FileFunction,Copper,L1,Top".
static void file_function(Gerber *g, Str value) {
    PcbLayer *layer = g->layer;
    bool top = str_find(value, S(",Top")) != STR_NPOS, bot = str_find(value, S(",Bot")) != STR_NPOS;
    PcbSide side = top ? PCB_TOP : bot ? PCB_BOTTOM : PCB_BOTH;
    if (str_starts_with(value, S("Copper"))) {
        layer->kind = PCB_COPPER;
        layer->side = top ? PCB_TOP : bot ? PCB_BOTTOM : PCB_INNER;
    } else if (str_starts_with(value, S("Soldermask"))) {
        layer->kind = PCB_MASK;
        layer->side = side;
    } else if (str_starts_with(value, S("Legend"))) {
        layer->kind = PCB_SILK;
        layer->side = side;
    } else if (str_starts_with(value, S("Paste"))) {
        layer->kind = PCB_PASTE;
        layer->side = side;
    } else if (str_starts_with(value, S("Profile"))) {
        layer->kind = PCB_OUTLINE;
        layer->side = PCB_BOTH;
    } else if (str_starts_with(value, S("Plated")) || str_starts_with(value, S("NonPlated"))) {
        layer->kind = PCB_DRILL;
        layer->side = PCB_BOTH;
    } else {
        layer->kind = PCB_OTHER;
        layer->side = side;
    }
}

static bool format_spec(Gerber *g, Str block) {
    // %FSLAX24Y24*%: leading or trailing zeros left out, absolute or incremental, then the
    // digits before and after the decimal point.
    usize i = str_find_char(block, 'X');
    if (i == STR_NPOS) return fail(g, "the coordinate format cannot be read");
    Str how = str_sub(block, 2, i);
    g->trailing_omitted = str_find_char(how, 'T') != STR_NPOS;
    g->incremental = str_find_char(how, 'I') != STR_NPOS;
    if (i + 2 >= block.len || !is_digit(block.ptr[i + 1]) || !is_digit(block.ptr[i + 2]))
        return fail(g, "the coordinate format cannot be read");
    g->int_digits = block.ptr[i + 1] - '0';
    g->dec_digits = block.ptr[i + 2] - '0';
    g->format_set = true;
    return true;
}

static bool number_after(Str block, usize from, f64 *out) {
    return pcb_number(str_sub(block, from, block.len), out);
}

static bool extended_block(Gerber *g, Str block) {
    f64 v = 0;
    if (str_starts_with(block, S("FS"))) return format_spec(g, block);
    if (str_starts_with(block, S("MO"))) {
        g->unit = str_starts_with(block, S("MOIN")) ? MM_PER_INCH : 1;
        return true;
    }
    if (str_starts_with(block, S("ADD"))) return aperture_define(g, block);
    if (str_starts_with(block, S("LP"))) {
        g->clear = block.len > 2 && block.ptr[2] == 'C';
        return true;
    }
    if (str_starts_with(block, S("LM"))) {
        g->place.mirror_x = str_find_char(str_sub(block, 2, block.len), 'X') != STR_NPOS;
        g->place.mirror_y = str_find_char(str_sub(block, 2, block.len), 'Y') != STR_NPOS;
        return true;
    }
    if (str_starts_with(block, S("LR"))) {
        if (!number_after(block, 2, &v)) return fail(g, "a rotation is not a number");
        g->place.turn = v * PI / 180;
        return true;
    }
    if (str_starts_with(block, S("LS"))) {
        if (!number_after(block, 2, &v) || !(v > 0)) return fail(g, "a scale is not a number");
        g->place.scale = v;
        return true;
    }
    if (str_starts_with(block, S("SR"))) return repeat_open(g, block);
    if (str_starts_with(block, S("AB"))) return block_command(g, block);
    if (str_starts_with(block, S("TF.FileFunction,")))
        file_function(g, str_sub(block, 16, block.len));
    return true; // attributes and the commands that are ignored
}

// What is between two % signs: one command or, in old files, several, each ended by '*'. A
// macro is its name and then its body, kept as it is until an aperture uses it.
static bool extended(Gerber *g, Str content) {
    usize at = 0;
    while (at < content.len) {
        usize star = at;
        while (star < content.len && content.ptr[star] != '*') star++;
        Str block = str_trim(str_sub(content, at, star));
        at = star + 1;
        if (str_starts_with(block, S("AM"))) {
            Macro macro = {str_sub(block, 2, block.len),
                           at < content.len ? str_sub(content, at, content.len) : S("")};
            array_push(&g->macros, macro);
            return true;
        }
        if (block.len >= 2 && !extended_block(g, block)) return false;
    }
    return true;
}

// A coordinate's digits as a length, by the format the file declared.
static bool coordinate(Gerber *g, Str digits, f64 *out) {
    if (str_find_char(digits, '.') != STR_NPOS) {
        if (!pcb_number(digits, out)) return false;
        *out *= g->unit;
        return true;
    }
    bool negative = false;
    usize i = 0;
    if (i < digits.len && (digits.ptr[i] == '-' || digits.ptr[i] == '+'))
        negative = digits.ptr[i++] == '-';
    usize count = digits.len - i;
    if (!count || count > 15) return false;
    f64 value = 0;
    for (; i < digits.len; i++) {
        if (!is_digit(digits.ptr[i])) return false;
        value = value * 10 + (digits.ptr[i] - '0');
    }
    // With trailing zeros left out the digits start at the most significant place.
    int total = g->int_digits + g->dec_digits;
    if (g->trailing_omitted && (int)count < total) value *= pow(10, total - (int)count);
    value /= pow(10, g->dec_digits);
    *out = (negative ? -value : value) * g->unit;
    return true;
}

static bool select_aperture(Gerber *g, u32 id) {
    g->aperture = aperture_find(g, id);
    return g->aperture || fail(g, "an aperture is used that is not defined");
}

static bool word(Gerber *g, Str block) {
    usize i = 0;
    bool has_x = false, has_y = false, moved = false;
    f64 x = 0, y = 0, off_i = 0, off_j = 0;
    int op = 0;
    while (i < block.len) {
        char c = block.ptr[i++];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        usize from = i;
        while (i < block.len && (is_digit(block.ptr[i]) || block.ptr[i] == '-' ||
                                 block.ptr[i] == '+' || block.ptr[i] == '.'))
            i++;
        Str digits = str_sub(block, from, i);
        u32 code = 0;
        for (usize d = 0; d < digits.len && is_digit(digits.ptr[d]) && code < 100000000; d++)
            code = code * 10 + (u32)(digits.ptr[d] - '0');
        switch (c) {
        case 'G':
            if (code == 4) return true; // a comment to the end of the block
            if (code >= 1 && code <= 3) g->mode = (int)code;
            if (code == 36) g->region = true;
            if (code == 37) {
                g->region = false;
                if (!region_close(g)) return false;
            }
            if (code == 70) g->unit = MM_PER_INCH;
            if (code == 71) g->unit = 1;
            if (code == 74) g->single = true;
            if (code == 75) g->single = false;
            if (code == 90) g->incremental = false;
            if (code == 91) g->incremental = true;
            break;
        case 'X':
            if (!coordinate(g, digits, &x)) return fail(g, "a coordinate cannot be read");
            has_x = moved = true;
            break;
        case 'Y':
            if (!coordinate(g, digits, &y)) return fail(g, "a coordinate cannot be read");
            has_y = moved = true;
            break;
        case 'I':
            if (!coordinate(g, digits, &off_i)) return fail(g, "a coordinate cannot be read");
            break;
        case 'J':
            if (!coordinate(g, digits, &off_j)) return fail(g, "a coordinate cannot be read");
            break;
        case 'D':
            if (!digits.len) return fail(g, "a D code has no number");
            if (code >= 10) {
                if (!select_aperture(g, code)) return false;
            } else {
                op = (int)code;
            }
            break;
        case 'M':
            if (code == 0 || code == 2) g->ended = true;
            break;
        case 'N':
            break; // a block's sequence number
        default:
            return fail(g, "a command is not Gerber");
        }
    }
    if (!op && moved) op = g->last_op; // old files give the operation once
    if (!op) return !moved || fail(g, "a coordinate without an operation");
    if (op > 3) return fail(g, "a D code is not an operation");
    g->last_op = op;
    PcbPoint to = g->at;
    if (g->incremental) {
        to.x += x;
        to.y += y;
    } else {
        if (has_x) to.x = x;
        if (has_y) to.y = y;
    }
    if (!isfinite(to.x) || !isfinite(to.y) || fabs(to.x) > PCB_MAX_COORD ||
        fabs(to.y) > PCB_MAX_COORD)
        return fail(g, "a coordinate is out of range");
    bool ok = true;
    if (op == 1) {
        ok = interpolate(g, to, off_i, off_j);
        g->at = to;
    } else if (op == 2) {
        if (g->region) ok = region_close(g);
        g->at = to;
    } else {
        g->at = to;
        ok = !g->region && flash(g);
        if (g->region) ok = fail(g, "a flash inside a region");
    }
    return ok;
}

bool gerber_read(PcbBoard *board, Str text, Str name, Arena *arena, Str *error) {
    Gerber g = {
        .board = board, .arena = arena, .unit = 1, .mode = 1, .int_digits = 2, .dec_digits = 4};
    PcbLayerKind kind;
    PcbSide side;
    pcb_guess_layer(name, &kind, &side);
    g.layer = g.out = pcb_layer_add(board, name, kind, side);
    if (!g.layer) fail(&g, "the board has too many layers");
    usize at = 0;
    bool any = false;
    while (!g.failed && !g.ended && at < text.len) {
        char c = text.ptr[at];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '*') {
            at++;
            continue;
        }
        if (c == '%') {
            usize end = at + 1;
            while (end < text.len && text.ptr[end] != '%') end++;
            if (end >= text.len) {
                fail(&g, "a command between % signs is not closed");
                break;
            }
            extended(&g, str_sub(text, at + 1, end));
            at = end + 1;
        } else {
            usize end = at;
            while (end < text.len && text.ptr[end] != '*' && text.ptr[end] != '%') end++;
            if (end >= text.len || text.ptr[end] != '*') {
                fail(&g, "a command is not ended by *");
                break;
            }
            word(&g, str_sub(text, at, end));
            at = end + 1;
        }
        any = true;
    }
    if (!g.failed) {
        if (g.region) region_close(&g);
        repeat_close(&g);
    }
    if (!g.failed && !any) fail(&g, "the file is empty");
    for (usize i = 0; i < g.apertures.len; i++) {
        pcb_layer_free(&g.apertures.items[i]->shape);
        free(g.apertures.items[i]);
    }
    array_free(&g.apertures);
    array_free(&g.macros);
    array_free(&g.contour);
    if (g.failed && error) *error = g.error;
    return !g.failed;
}
