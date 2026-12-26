// The model: its triangles and the box around them.
#include "mesh/mesh.h"

#include <math.h>
#include <stdlib.h>

Mesh *mesh_new(void) {
    Mesh *mesh = calloc(1, sizeof *mesh);
    ASSERT(mesh);
    return mesh;
}

void mesh_free(Mesh *mesh) {
    if (!mesh) return;
    array_free(&mesh->triangles); // mutate: ignore (a leak, which no test on macOS sees)
    free(mesh);                   // mutate: ignore (the same)
}

// False for a number that is not one, too: no comparison with it holds.
static bool in_range(MeshVec v) {
    return fabsf(v.x) <= MESH_MAX_COORD && fabsf(v.y) <= MESH_MAX_COORD &&
           fabsf(v.z) <= MESH_MAX_COORD;
}

static void grow_box(Mesh *mesh, MeshVec v) {
    mesh->min = (MeshVec){MIN(mesh->min.x, v.x), MIN(mesh->min.y, v.y), MIN(mesh->min.z, v.z)};
    mesh->max = (MeshVec){MAX(mesh->max.x, v.x), MAX(mesh->max.y, v.y), MAX(mesh->max.z, v.z)};
}

bool mesh_add(Mesh *mesh, MeshVec a, MeshVec b, MeshVec c) {
    if (!in_range(a) || !in_range(b) || !in_range(c)) return false;
    if (mesh->triangles.len >= MESH_MAX_TRIANGLES) return false;
    if (!mesh->triangles.len) mesh->min = mesh->max = a;
    grow_box(mesh, a);
    grow_box(mesh, b);
    grow_box(mesh, c);
    MeshTriangle t = {a, b, c};
    array_push(&mesh->triangles, t);
    return true;
}

MeshVec mesh_center(const Mesh *mesh) {
    if (!mesh->triangles.len) return (MeshVec){0, 0, 0};
    return (MeshVec){(f32)(((f64)mesh->min.x + mesh->max.x) * 0.5),
                     (f32)(((f64)mesh->min.y + mesh->max.y) * 0.5),
                     (f32)(((f64)mesh->min.z + mesh->max.z) * 0.5)};
}

f64 mesh_radius(const Mesh *mesh) {
    if (!mesh->triangles.len) return 0;
    f64 x = (f64)mesh->max.x - mesh->min.x, y = (f64)mesh->max.y - mesh->min.y,
        z = (f64)mesh->max.z - mesh->min.z;
    return sqrt(x * x + y * y + z * z) * 0.5;
}
