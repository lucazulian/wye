// Drawing a model into pixels, on the processor: no window and no GPU, so that it runs on a
// pool thread and in the tests.
//
// Every triangle is projected and filled into a grid of samples, each keeping the face
// nearest to the viewer (a depth buffer) and how lit that face is. The picture is then the
// samples of each pixel put together: where only some are on the model, the pixel is partly
// transparent, which is what smooths the model's edge.
#include "mesh/mesh.h"

#include <math.h>
#include <stdlib.h>

#define PI 3.14159265358979323846
// The light a face has when it gets none from the lamp: enough to tell it from a dark
// background.
#define AMBIENT 0.45
// Where the lamp is, seen by the viewer: to the left, above, and in front.
static const f64 k_light[3] = {-0.36, 0.56, 0.75};

typedef struct Basis {
    f64 right[3], up[3], away[3]; // the picture's axes and the viewer's direction, in the model
} Basis;

static Basis basis_of(const MeshView *view) {
    f64 yaw = view->yaw * PI / 180, pitch = view->pitch * PI / 180;
    f64 cy = cos(yaw), sy = sin(yaw), cp = cos(pitch), sp = sin(pitch);
    return (Basis){
        .right = {cy, sy, 0},
        .up = {-sy * sp, cy * sp, cp},
        .away = {-sy * cp, cy * cp, -sp},
    };
}

static f64 dot(const f64 axis[3], const f64 v[3]) {
    return axis[0] * v[0] + axis[1] * v[1] + axis[2] * v[2];
}

static MeshPoint project(const MeshView *view, const Basis *basis, MeshVec center, MeshVec p) {
    f64 v[3] = {(f64)p.x - center.x, (f64)p.y - center.y, (f64)p.z - center.z};
    return (MeshPoint){view->cx + dot(basis->right, v) * view->scale,
                       view->cy - dot(basis->up, v) * view->scale, dot(basis->away, v)};
}

MeshPoint mesh_project(const MeshView *view, MeshVec center, MeshVec p) {
    Basis basis = basis_of(view);
    return project(view, &basis, center, p);
}

typedef struct Samples {
    int w, h;
    f32 *depth; // of the face each sample shows
    u8 *light;  // of that face, 1 to 255; 0 where there is none
} Samples;

// A double as a sample index within [lo, hi], whatever its size.
static int clamp_int(f64 v, int lo, int hi) {
    return v <= lo ? lo : v >= hi ? hi : (int)v;
}

// How lit a face is, from its corners as the viewer sees them (x right, y down, in the same
// unit as the depth). The face is taken to look at the viewer, whichever way its corners turn.
static u8 light_of(const MeshPoint *a, const MeshPoint *b, const MeshPoint *c) {
    f64 u[3] = {b->x - a->x, a->y - b->y, a->depth - b->depth};
    f64 v[3] = {c->x - a->x, a->y - c->y, a->depth - c->depth};
    f64 n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
    f64 len = sqrt(dot(n, n));
    if (len <= 0) return 1;
    f64 facing = n[2] < 0 ? -1 : 1;
    f64 lamp = CLAMP(dot(n, k_light) * facing / len, 0, 1);
    return (u8)(1 + (AMBIENT + (1 - AMBIENT) * lamp) * 254 + 0.5);
}

// A triangle with less than this between its corners, in samples squared, is not filled: it
// is thinner than anything a sample could be in.
#define MIN_AREA 1e-9
// No model is this deep: what a face very thin on the screen works out beyond it is cut.
#define MAX_DEPTH 1e10

// One side of a triangle. Its two ends are taken in one order whichever triangle it belongs
// to, so that two faces that share it work out the same number for a sample, and each takes
// the samples of its own side: none twice by chance, none left out between them.
typedef struct Side {
    f64 x, y, dx, dy; // an end, and the way to the other
    f64 inside;       // the sign of side_at on the triangle's side
} Side;

static f64 side_at(const Side *s, f64 x, f64 y) {
    return s->dx * (y - s->y) - s->dy * (x - s->x);
}

static Side side_of(const MeshPoint *p, const MeshPoint *q, const MeshPoint *third) {
    if (q->x < p->x || (q->x == p->x && q->y < p->y)) {
        const MeshPoint *t = p;
        p = q;
        q = t;
    }
    Side s = {p->x, p->y, q->x - p->x, q->y - p->y, 0};
    s.inside = side_at(&s, third->x, third->y) < 0 ? -1 : 1;
    return s;
}

// Fills one triangle, its corners in samples. A sample is in the triangle when its middle is
// on the inner side of the three sides, or on one of them.
static void fill(Samples *s, const MeshPoint *a, const MeshPoint *b, const MeshPoint *c, u8 light) {
    f64 area = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
    if (!(fabs(area) >= MIN_AREA)) return; // seen from its edge
    int x0 = clamp_int(floor(MIN(MIN(a->x, b->x), c->x)), 0, s->w);
    int x1 = clamp_int(ceil(MAX(MAX(a->x, b->x), c->x)), 0, s->w);
    int y0 = clamp_int(floor(MIN(MIN(a->y, b->y), c->y)), 0, s->h);
    int y1 = clamp_int(ceil(MAX(MAX(a->y, b->y), c->y)), 0, s->h);
    Side sides[3] = {side_of(a, b, c), side_of(b, c, a), side_of(c, a, b)};
    // The depth is a plane over the picture.
    f64 depth_x =
        ((b->depth - a->depth) * (c->y - a->y) - (c->depth - a->depth) * (b->y - a->y)) / area;
    f64 depth_y =
        ((c->depth - a->depth) * (b->x - a->x) - (b->depth - a->depth) * (c->x - a->x)) / area;
    for (int y = y0; y < y1; y++) {
        usize row = (usize)y * (usize)s->w;
        for (int x = x0; x < x1; x++) {
            f64 px = x + 0.5, py = y + 0.5;
            if (side_at(&sides[0], px, py) * sides[0].inside < 0 ||
                side_at(&sides[1], px, py) * sides[1].inside < 0 ||
                side_at(&sides[2], px, py) * sides[2].inside < 0)
                continue;
            f64 at = a->depth + (px - a->x) * depth_x + (py - a->y) * depth_y;
            f32 depth = (f32)CLAMP(at, -MAX_DEPTH, MAX_DEPTH);
            if (s->light[row + (usize)x] && depth >= s->depth[row + (usize)x]) continue;
            s->depth[row + (usize)x] = depth;
            s->light[row + (usize)x] = light;
        }
    }
}

static bool view_ok(const MeshView *view) {
    if (view->width < 1 || view->height < 1) return false;
    if ((u64)view->width * (u64)view->height > MESH_MAX_SAMPLES) return false;
    if (!isfinite(view->yaw) || !isfinite(view->pitch) || !isfinite(view->cx) ||
        !isfinite(view->cy))
        return false;
    return view->scale > 0 && view->scale <= MESH_MAX_SCALE;
}

bool mesh_render(const Mesh *mesh, const MeshView *view, u8 *rgba) {
    if (!view_ok(view)) return false;
    usize pixels = (usize)view->width * (usize)view->height;
    int per = pixels * 4 <= MESH_MAX_SAMPLES ? 2 : 1; // samples on a side of a pixel
    Samples s = {.w = view->width * per, .h = view->height * per};
    usize count = pixels * (usize)(per * per);
    s.depth = malloc(count * sizeof *s.depth);
    s.light = calloc(count, 1);
    if (!s.depth || !s.light) {
        free(s.depth);
        free(s.light);
        return false;
    }
    // The same view, in samples.
    MeshView in_samples = *view;
    in_samples.scale *= per;
    in_samples.cx *= per;
    in_samples.cy *= per;
    Basis basis = basis_of(view);
    MeshVec center = mesh_center(mesh);
    for (usize i = 0; i < mesh->triangles.len; i++) {
        const MeshTriangle *t = &mesh->triangles.items[i];
        MeshPoint a = project(&in_samples, &basis, center, t->a);
        MeshPoint b = project(&in_samples, &basis, center, t->b);
        MeshPoint c = project(&in_samples, &basis, center, t->c);
        // The light wants the three axes in one unit: the depth in samples too.
        MeshPoint la = a, lb = b, lc = c;
        la.depth *= in_samples.scale;
        lb.depth *= in_samples.scale;
        lc.depth *= in_samples.scale;
        fill(&s, &a, &b, &c, light_of(&la, &lb, &lc));
    }
    for (int y = 0; y < view->height; y++) {
        for (int x = 0; x < view->width; x++) {
            u32 sum = 0, covered = 0;
            for (int j = 0; j < per; j++) {
                for (int i = 0; i < per; i++) {
                    u8 light = s.light[(usize)(y * per + j) * (usize)s.w + (usize)(x * per + i)];
                    sum += light;
                    covered += light != 0;
                }
            }
            // Premultiplied: a sample off the model adds nothing to the color either.
            u8 *out = rgba + ((usize)y * (usize)view->width + (usize)x) * 4;
            u32 all = (u32)(per * per);
            for (int ch = 0; ch < 3; ch++)
                out[ch] = (u8)((view->color[ch] * sum + 255u * all / 2) / (255u * all));
            out[3] = (u8)((255u * covered + all / 2) / all);
        }
    }
    free(s.depth);
    free(s.light);
    return true;
}
