// The STL reader and the renderer on anything.
//  - a file from raw bytes, from text assembled out of the words of the format, so that the
//    reader gets past its first line, and from bytes behind a binary header that counts them
//    right: never a crash, a failure always has a message, and a model never holds more than
//    MESH_MAX_TRIANGLES;
//  - whatever was read: every corner a number, in range and inside the model's box;
//  - the model drawn from a place, at a scale and in a picture taken from the bytes: never a
//    write outside the picture (ASan watches its ends), and no color above its alpha.
#include "base/arena.h"
#include "mesh/mesh.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_words[] = {
    "solid part\n",
    "SOLID\n",
    "facet normal 0 0 1\n",
    "outer loop\n",
    "vertex 0 0 0\n",
    "vertex 1 0 0\n",
    "vertex 0 1 0\n",
    "vertex 0.5 0.5 2\n",
    "vertex -3e2 4.5 1E-3\n",
    "vertex 1e38 0 0\n",
    "vertex 1e39 0 0\n",
    "vertex 1e9 1e9 -1e9\n",
    "vertex 1 2\n",
    "vertex",
    " 7",
    " -.5e1",
    "endloop\n",
    "endfacet\n",
    "endsolid part\n",
    "\r\n",
    "\t",
    "e",
    "-",
    ".",
    "9",
    "\n",
};

typedef struct Bytes {
    const u8 *p;
    usize n, at;
} Bytes;

static u8 next(Bytes *b) {
    return b->at < b->n ? b->p[b->at++] : 0;
}

static Str assemble(Arena *arena, Bytes *b) {
    Str text = S("solid\n");
    while (b->at < b->n && text.len < 4096)
        text = str_concat(arena, text, str_from_cstr(k_words[next(b) % ARRAY_LEN(k_words)]));
    return text;
}

// The bytes as the triangles of a binary file, with the header such a file has.
static Str as_binary(Arena *arena, Str raw) {
    u32 count = (u32)(raw.len / STL_TRIANGLE_BYTES);
    char *bytes = arena_push(arena, STL_HEADER_BYTES + raw.len, 1);
    memset(bytes, 0, STL_HEADER_BYTES);
    for (int i = 0; i < 4; i++) bytes[80 + i] = (char)(count >> (8 * i));
    if (raw.len) memcpy(bytes + STL_HEADER_BYTES, raw.ptr, raw.len);
    return (Str){bytes, STL_HEADER_BYTES + raw.len};
}

static bool in_box(const Mesh *mesh, MeshVec v) {
    return v.x >= mesh->min.x && v.x <= mesh->max.x && v.y >= mesh->min.y && v.y <= mesh->max.y &&
           v.z >= mesh->min.z && v.z <= mesh->max.z && fabsf(v.x) <= MESH_MAX_COORD &&
           fabsf(v.y) <= MESH_MAX_COORD && fabsf(v.z) <= MESH_MAX_COORD;
}

static void check_mesh(const Mesh *mesh, Bytes *b) {
    ASSERT(mesh->triangles.len <= MESH_MAX_TRIANGLES);
    for (usize i = 0; i < mesh->triangles.len; i++) {
        const MeshTriangle *t = &mesh->triangles.items[i];
        ASSERT(in_box(mesh, t->a) && in_box(mesh, t->b) && in_box(mesh, t->c));
    }
    f64 radius = mesh_radius(mesh);
    ASSERT(isfinite(radius) && radius >= 0);
    // A picture of exactly its size, so that ASan sees a write past its end.
    MeshView view = {.width = 1 + next(b) % 40, .height = 1 + next(b) % 40};
    view.yaw = (f64)next(b) * 3 - 360;
    view.pitch = (f64)next(b) - 128;
    view.scale = pow(10, (f64)(next(b) % 19) - 9);
    view.cx = ((f64)next(b) - 64) * view.width / 128;
    view.cy = ((f64)next(b) - 64) * view.height / 128;
    view.color[0] = next(b);
    view.color[1] = next(b);
    view.color[2] = next(b);
    usize count = (usize)view.width * (usize)view.height;
    u8 *rgba = malloc(count * 4);
    ASSERT(rgba);
    bool drawn = mesh_render(mesh, &view, rgba);
    ASSERT(drawn);
    for (usize i = 0; i < count; i++) {
        // Premultiplied: no color is more than its alpha.
        ASSERT(rgba[i * 4] <= rgba[i * 4 + 3] && rgba[i * 4 + 1] <= rgba[i * 4 + 3] &&
               rgba[i * 4 + 2] <= rgba[i * 4 + 3]);
    }
    free(rgba);
}

static void read_one(Str data, Bytes *b) {
    Arena *arena = arena_new(0);
    Mesh *mesh = mesh_new();
    Str error = {0};
    bool ok = stl_read(mesh, data, arena, &error);
    ASSERT(ok || error.len > 0);
    check_mesh(mesh, b);
    mesh_free(mesh);
    arena_free(arena);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 2) return 0;
    Bytes b = {data, size, 1};
    Arena *arena = arena_new(0);
    Str raw = {(const char *)data + 1, size - 1};
    stl_is_binary(str_sub(raw, 0, STL_HEADER_BYTES), raw.len);
    switch (data[0] % 3) {
    case 0:
        read_one(raw, &b);
        break;
    case 1:
        read_one(assemble(arena, &b), &b);
        break;
    default:
        read_one(as_binary(arena, raw), &b);
        break;
    }
    arena_free(arena);
    return 0;
}
