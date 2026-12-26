// mesh: 3D models made of triangles, read from STL files and drawn as pictures.
//
// A model is a list of triangles in the file's own unit (millimetres, most often), with z
// going up. stl.c reads the two forms of an STL file, the text one and the binary one;
// render.c draws a model into pixels as it looks from where the viewer stands.
//
//   Mesh *mesh = mesh_new();
//   if (stl_read(mesh, data, arena, &error)) mesh_render(mesh, &view, rgba);
//   mesh_free(mesh);
//
// A model is not changed after it is read, so that a thread can draw it while another holds
// it.
//
// The files come from anywhere: the reader fails with a message on what it cannot read, never
// asserts on it, and stops at MESH_MAX_TRIANGLES so that a small file cannot ask for a huge
// model.
#ifndef WYE_MESH_H
#define WYE_MESH_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

#define MESH_MAX_TRIANGLES (5u * 1000 * 1000)
// No coordinate is further than this from the origin.
#define MESH_MAX_COORD 1e9f

typedef struct MeshVec {
    f32 x, y, z;
} MeshVec;

typedef struct MeshTriangle {
    MeshVec a, b, c;
} MeshTriangle;

typedef struct Mesh {
    Array(MeshTriangle) triangles;
    MeshVec min, max; // the box around every corner, once there is a triangle
} Mesh;

Mesh *mesh_new(void);
void mesh_free(Mesh *mesh);
// Adds a triangle. False, adding nothing, when a coordinate is not finite or out of range, or
// the model is full.
bool mesh_add(Mesh *mesh, MeshVec a, MeshVec b, MeshVec c);
// The middle of the model's box, and the distance from there to a corner of the box: the
// radius of a ball that holds the model however it is turned. Zero for an empty model.
MeshVec mesh_center(const Mesh *mesh);
f64 mesh_radius(const Mesh *mesh);

// --- STL files -------------------------------------------------------------------------------

// What the binary form starts with: 80 bytes of anything, then the number of triangles.
#define STL_HEADER_BYTES 84
#define STL_TRIANGLE_BYTES 50

// Whether a file is the binary form, from its first bytes (STL_HEADER_BYTES of them, or the
// whole file when it is shorter) and its size: both forms have the same name. A binary file is
// as long as its number of triangles says, or holds a zero byte in its header, which text
// never does.
bool stl_is_binary(Str head, u64 size);
// Reads a file of either form into an empty model. On failure `error` (allocated in `arena`)
// says what stopped it, and the model holds what was read so far.
bool stl_read(Mesh *mesh, Str data, Arena *arena, Str *error);

// --- drawing ---------------------------------------------------------------------------------

// The most samples a picture is drawn with. A picture of up to a quarter of them has four
// samples a pixel, which smooths its edges; a larger one has one.
#define MESH_MAX_SAMPLES (12u * 1000 * 1000)
#define MESH_MAX_SCALE 1e9

// From where a model is looked at. The viewer stands around the model at `yaw` degrees,
// counter-clockwise seen from above, 0 being in front of it (on the side of -y), and
// `pitch` degrees above its middle (90: from the top). There is no perspective: a unit of
// the model is `scale` pixels wherever it is. The middle of the model's box is drawn at
// (cx, cy) of the picture, in pixels, y going down.
typedef struct MeshView {
    f64 yaw, pitch;
    f64 scale;
    f64 cx, cy;
    int width, height;
    u8 color[3]; // of a face in full light
} MeshView;

typedef struct MeshPoint {
    f64 x, y;  // in the picture
    f64 depth; // how far behind the middle of the model, in its unit
} MeshPoint;

// Where a point of the model is drawn.
MeshPoint mesh_project(const MeshView *view, MeshVec center, MeshVec p);
// Draws the model into width x height pixels of RGBA with premultiplied alpha, transparent
// where the model is not. A face is lit from the upper left, whichever way its corners turn.
// False, drawing nothing, when the view is not one that can be drawn (a size of zero, more
// than MESH_MAX_SAMPLES pixels, a number that is not finite) or there is no memory.
bool mesh_render(const Mesh *mesh, const MeshView *view, u8 *rgba);

#endif
