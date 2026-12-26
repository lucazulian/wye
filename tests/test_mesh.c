// 3D models: the STL reader, in text and in binary, and the renderer, checked on what each
// puts where.
#include "test.h"

#include "base/arena.h"
#include "base/str.h"
#include "mesh/mesh.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NEAR(a, b) (fabs((f64)(a) - (f64)(b)) < 1e-6)

typedef struct Read {
    Arena *arena;
    Mesh *mesh;
    bool ok;
    Str error;
} Read;

static Read read_bytes(Str data) {
    Read r = {.arena = arena_new(0), .mesh = mesh_new()};
    r.ok = stl_read(r.mesh, data, r.arena, &r.error);
    return r;
}

static Read read_text(const char *text) {
    return read_bytes(str_from_cstr(text));
}

static void done(Read *r) {
    mesh_free(r->mesh);
    arena_free(r->arena);
}

static bool vec_is(MeshVec v, f64 x, f64 y, f64 z) {
    return NEAR(v.x, x) && NEAR(v.y, y) && NEAR(v.z, z);
}

static const MeshTriangle *triangle(const Read *r, usize i) {
    static const MeshTriangle none = {{9e9f, 9e9f, 9e9f}, {9e9f, 9e9f, 9e9f}, {9e9f, 9e9f, 9e9f}};
    return i < r->mesh->triangles.len ? &r->mesh->triangles.items[i] : &none;
}

// A binary file: a header that starts with `start`, a count, and the triangles given as nine
// floats each.
typedef struct Binary {
    char bytes[STL_HEADER_BYTES + 8 * STL_TRIANGLE_BYTES];
    usize len;
} Binary;

static void put_le32(char *p, u32 v) {
    for (int i = 0; i < 4; i++) p[i] = (char)(v >> (8 * i));
}

static Binary binary(const char *start, u32 count, const f32 *corners, u32 given) {
    Binary b = {.len = STL_HEADER_BYTES + (usize)given * STL_TRIANGLE_BYTES};
    ASSERT(given <= 8);
    memset(b.bytes, 0, sizeof b.bytes);
    memcpy(b.bytes, start, strlen(start));
    put_le32(b.bytes + 80, count);
    for (u32 i = 0; i < given; i++) {
        char *p = b.bytes + STL_HEADER_BYTES + (usize)i * STL_TRIANGLE_BYTES;
        // A normal that says nothing true, to see that it is not what is read.
        f32 normal[3] = {7, 7, 7};
        memcpy(p, normal, 12);
        for (int k = 0; k < 9; k++) {
            u32 bits;
            memcpy(&bits, &corners[i * 9 + (u32)k], 4);
            put_le32(p + 12 + k * 4, bits);
        }
        p[48] = 3; // the two bytes after a triangle mean nothing
    }
    return b;
}

static Str binary_str(const Binary *b) {
    return (Str){b->bytes, b->len};
}

// --- the model ---------------------------------------------------------------------------

TEST(mesh_box_holds_every_corner) {
    Mesh *m = mesh_new();
    CHECK(NEAR(mesh_radius(m), 0));
    CHECK(vec_is(mesh_center(m), 0, 0, 0));
    CHECK(mesh_add(m, (MeshVec){5, 6, 7}, (MeshVec){1, 9, 7}, (MeshVec){3, 6, -2}));
    // The first triangle alone makes the box: not the origin with it.
    CHECK(vec_is(m->min, 1, 6, -2));
    CHECK(vec_is(m->max, 5, 9, 7));
    CHECK(mesh_add(m, (MeshVec){-1, 7, 0}, (MeshVec){2, 7, 11}, (MeshVec){2, 2, 0}));
    CHECK(vec_is(m->min, -1, 2, -2));
    CHECK(vec_is(m->max, 5, 9, 11));
    CHECK(vec_is(mesh_center(m), 2, 5.5, 4.5));
    CHECK(NEAR(mesh_radius(m), sqrt(6 * 6 + 7 * 7 + 13 * 13) / 2));
    CHECK_EQ(m->triangles.len, 2);
    mesh_free(m);
}

TEST(mesh_refuses_corners_that_are_not_numbers_or_too_far) {
    Mesh *m = mesh_new();
    MeshVec o = {0, 0, 0}, far = {MESH_MAX_COORD, -MESH_MAX_COORD, MESH_MAX_COORD};
    CHECK(mesh_add(m, o, o, far)); // the limit itself is in
    f32 bad[] = {NAN, INFINITY, -INFINITY, MESH_MAX_COORD * 2, -MESH_MAX_COORD * 2};
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        // In each of the nine places.
        for (int place = 0; place < 9; place++) {
            f32 v[9] = {0};
            v[place] = bad[i];
            CHECK(!mesh_add(m, (MeshVec){v[0], v[1], v[2]}, (MeshVec){v[3], v[4], v[5]},
                            (MeshVec){v[6], v[7], v[8]}));
        }
    }
    CHECK_EQ(m->triangles.len, 1);
    CHECK(vec_is(m->min, 0, -MESH_MAX_COORD, 0));
    mesh_free(m);
}

TEST(mesh_holds_no_more_triangles_than_its_limit) {
    Mesh *m = mesh_new();
    MeshVec o = {0, 0, 0}, far = {9, 9, 9};
    CHECK(mesh_add(m, o, o, o));
    // A full model, without the memory of one: the length alone says it is full.
    m->triangles.len = MESH_MAX_TRIANGLES;
    CHECK(!mesh_add(m, o, o, far));
    CHECK_EQ(m->triangles.len, MESH_MAX_TRIANGLES);
    CHECK(vec_is(m->max, 0, 0, 0));
    m->triangles.len = 1;
    mesh_free(m);
}

TEST(mesh_free_takes_no_model) {
    mesh_free(NULL);
}

// --- STL as text ---------------------------------------------------------------------------

TEST(stl_text_triangle_is_read_from_its_corners) {
    Read r = read_text("solid tri\n"
                       "  facet normal 9 9 9\n"
                       "    outer loop\n"
                       "      vertex 0 0 0\n"
                       "      vertex 1.5 0 0\n"
                       "      vertex 0 1.000000e+00 -2.5E-1\n"
                       "    endloop\n"
                       "  endfacet\n"
                       "endsolid tri\n");
    CHECK(r.ok);
    CHECK_EQ(r.mesh->triangles.len, 1);
    CHECK(vec_is(triangle(&r, 0)->a, 0, 0, 0));
    CHECK(vec_is(triangle(&r, 0)->b, 1.5, 0, 0));
    CHECK(vec_is(triangle(&r, 0)->c, 0, 1, -0.25));
    done(&r);
}

TEST(stl_text_reads_several_solids_capitals_and_other_line_ends) {
    Read r = read_text("\r\n"
                       "SOLID first part\r\n"
                       "FACET NORMAL 0 0 1\r\n"
                       "OUTER LOOP\r\n"
                       "\tVERTEX\t+1\t-2\t.5\r\n"
                       "VERTEX 1e1 2E-1 3.\r\n"
                       "VERTEX 0 0 0\r\n"
                       "ENDLOOP\r\n"
                       "ENDFACET\r\n"
                       "ENDSOLID first part\r\n"
                       "\r\n"
                       "solid\n"
                       "facet normal 0 0 1\n"
                       "outer loop\n"
                       "vertex 4 5 6\n"
                       "vertex 7 8 9\n"
                       "vertex 1 1 1\n"
                       "endloop\n"
                       "endfacet\n"
                       "endsolid"); // no line end after the last word
    CHECK(r.ok);
    CHECK_EQ(r.mesh->triangles.len, 2);
    CHECK(vec_is(triangle(&r, 0)->a, 1, -2, 0.5));
    CHECK(vec_is(triangle(&r, 0)->b, 10, 0.2, 3));
    CHECK(vec_is(triangle(&r, 1)->a, 4, 5, 6));
    CHECK(vec_is(triangle(&r, 1)->c, 1, 1, 1));
    done(&r);
}

TEST(stl_text_solid_without_facets_is_an_empty_model) {
    Read r = read_text("solid nothing\nendsolid nothing\n");
    CHECK(r.ok);
    CHECK_EQ(r.mesh->triangles.len, 0);
    done(&r);
}

TEST(stl_text_says_which_line_stopped_it) {
    static const struct {
        const char *text, *error;
    } cases[] = {
        {"", "this is not an STL file"},
        {"\n  \n", "this is not an STL file"},
        {"hello\n", "this is not an STL file"},
        {"vertex 1 2 3\n", "this is not an STL file"},
        {"solid a\nvertex 1 2\n", "line 2: a vertex is three numbers"},
        {"solid a\nvertex 1 2 3 4\n", "line 2: a vertex is three numbers"},
        {"solid a\nvertex 1 two 3\n", "line 2: a vertex is three numbers"},
        {"solid a\nvertex 1 2 3x\n", "line 2: a vertex is three numbers"},
        {"solid a\nvertex 1 2 e5\n", "line 2: a vertex is three numbers"},
        {"solid a\nvertex 1 2 1e\n", "line 2: a vertex is three numbers"},
        {"solid a\nvertex 1 2 -\n", "line 2: a vertex is three numbers"},
        {"solid a\nvertex 1 2 .\n", "line 2: a vertex is three numbers"},
        {"solid a\nvertex nan 2 3\n", "line 2: a vertex is three numbers"},
        {"solid a\nouter loop\nvertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\nvertex 1 1 0\n",
         "line 6: a facet has more than three corners"},
        {"solid a\nouter loop\nvertex 0 0 0\nvertex 1 0 0\nendloop\n",
         "line 5: a facet has fewer than three corners"},
        {"solid a\nendloop\n", "line 2: a facet has fewer than three corners"},
        {"solid a\n\n\nfacets\n", "line 4: this is not a line of an STL file"},
        {"solid a\nsolidify\n", "line 2: this is not a line of an STL file"},
        {"solid a\nvertex 0 0 0\nvertex 0 0 0\nvertex 0 0 1e30\nendloop\n",
         "line 5: a corner of this facet is too far"},
        {"solid a\nvertex 0 0 0\nvertex 0 0 0\nvertex 0 0 1e999\nendloop\n",
         "line 5: a corner of this facet is too far"},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Read r = read_text(cases[i].text);
        CHECK(!r.ok);
        CHECK_STR(r.error, str_from_cstr(cases[i].error));
        done(&r);
    }
}

// A facet starts its corners again, so that one cut short does not give its corners to the
// next, and a loop needs its three.
TEST(stl_text_facet_starts_its_corners_again) {
    Read r = read_text("solid a\n"
                       "vertex 9 9 9\n"
                       "facet normal 0 0 1\n"
                       "vertex 8 8 8\n"
                       "outer loop\n"
                       "vertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\n"
                       "endloop\n"
                       "endfacet\n"
                       "vertex 5 5 5\n"
                       "facet normal 0 0 1\n"
                       "vertex 0 0 2\nvertex 1 0 2\nvertex 0 1 2\n"
                       "endloop\n");
    CHECK(r.ok);
    CHECK_EQ(r.mesh->triangles.len, 2);
    CHECK(vec_is(triangle(&r, 0)->a, 0, 0, 0));
    CHECK(vec_is(triangle(&r, 1)->a, 0, 0, 2));
    done(&r);
}

// What was read before the error stays: the reader does not take it back.
TEST(stl_text_keeps_what_it_read_before_an_error) {
    Read r = read_text("solid a\nvertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\nendloop\nwhat\n");
    CHECK(!r.ok);
    CHECK_EQ(r.mesh->triangles.len, 1);
    done(&r);
}

// --- STL in binary ---------------------------------------------------------------------------

static const f32 k_two[18] = {0, 0, 0, 1.5f, 0, 0, 0, 1, -0.25f, 4, 5, 6, 7, 8, 9, -1, -2, -3};

TEST(stl_binary_triangles_are_read_from_their_corners) {
    Binary b = binary("made by a program", 2, k_two, 2);
    Read r = read_bytes(binary_str(&b));
    CHECK(r.ok);
    CHECK_EQ(r.mesh->triangles.len, 2);
    CHECK(vec_is(triangle(&r, 0)->a, 0, 0, 0));
    CHECK(vec_is(triangle(&r, 0)->b, 1.5, 0, 0));
    CHECK(vec_is(triangle(&r, 0)->c, 0, 1, -0.25));
    CHECK(vec_is(triangle(&r, 1)->a, 4, 5, 6));
    CHECK(vec_is(triangle(&r, 1)->b, 7, 8, 9));
    CHECK(vec_is(triangle(&r, 1)->c, -1, -2, -3));
    done(&r);
}

// Programs write "solid" at the start of a binary file too: its size tells.
TEST(stl_binary_file_may_start_with_solid) {
    Binary b = binary("solid made by a program", 1, k_two, 1);
    CHECK(stl_is_binary(binary_str(&b), b.len));
    Read r = read_bytes(binary_str(&b));
    CHECK(r.ok);
    CHECK_EQ(r.mesh->triangles.len, 1);
    done(&r);
}

TEST(stl_binary_without_triangles_is_an_empty_model) {
    Binary b = binary("", 0, NULL, 0);
    Read r = read_bytes(binary_str(&b));
    CHECK(r.ok);
    CHECK_EQ(r.mesh->triangles.len, 0);
    done(&r);
}

TEST(stl_binary_says_what_stopped_it) {
    Binary cut = binary("", 2, k_two, 1);
    Read r = read_bytes(binary_str(&cut));
    CHECK(!r.ok);
    CHECK_STR(r.error, S("the file ends before the last of its 2 triangles"));
    done(&r);
    // One byte short of its two triangles.
    Binary whole = binary("", 2, k_two, 2);
    r = read_bytes((Str){whole.bytes, whole.len - 1});
    CHECK(!r.ok);
    done(&r);
    Binary many = binary("", MESH_MAX_TRIANGLES + 1, k_two, 1);
    r = read_bytes(binary_str(&many));
    CHECK(!r.ok);
    CHECK_STR(r.error, S("this model has more than 5 million triangles"));
    done(&r);
    f32 bad[18];
    memcpy(bad, k_two, sizeof bad);
    bad[17] = NAN;
    Binary nan = binary("", 2, bad, 2);
    r = read_bytes(binary_str(&nan));
    CHECK(!r.ok);
    CHECK_STR(r.error, S("triangle 2 has a corner that is not a number, or too far"));
    CHECK_EQ(r.mesh->triangles.len, 1);
    done(&r);
}

// Bytes after the last triangle are not the model's.
TEST(stl_binary_ignores_what_follows_its_triangles) {
    Binary b = binary("", 1, k_two, 2);
    Read r = read_bytes(binary_str(&b));
    CHECK(r.ok);
    CHECK_EQ(r.mesh->triangles.len, 1);
    done(&r);
}

TEST(stl_form_is_told_from_size_and_header) {
    Binary b = binary("x", 2, k_two, 2);
    CHECK(stl_is_binary((Str){b.bytes, STL_HEADER_BYTES}, b.len));
    // Text: no zero byte, and not the size its bytes 80 to 83 would say.
    char text[200];
    memset(text, ' ', sizeof text);
    memcpy(text, "solid a", 7);
    CHECK(!stl_is_binary((Str){text, STL_HEADER_BYTES}, sizeof text));
    // The size alone is enough: a header without a zero byte.
    u64 count = 0x01020304, size = STL_HEADER_BYTES + count * STL_TRIANGLE_BYTES;
    put_le32(text + 80, (u32)count);
    CHECK(stl_is_binary((Str){text, STL_HEADER_BYTES}, size));
    CHECK(!stl_is_binary((Str){text, STL_HEADER_BYTES}, size + 1));
    CHECK(!stl_is_binary((Str){text, STL_HEADER_BYTES}, size - 1));
    // A zero byte alone is enough too, wherever it is in the header: a file cut short.
    for (int at = 0; at < STL_HEADER_BYTES; at++) {
        memset(text, ' ', sizeof text);
        text[at] = 0;
        CHECK(stl_is_binary((Str){text, STL_HEADER_BYTES}, sizeof text));
    }
    // One after the header says nothing.
    memset(text, ' ', sizeof text);
    text[STL_HEADER_BYTES] = 0;
    CHECK(!stl_is_binary((Str){text, STL_HEADER_BYTES}, sizeof text));
    // Too short to be binary, zero bytes or not.
    char zeros[STL_HEADER_BYTES] = {0};
    CHECK(!stl_is_binary((Str){zeros, STL_HEADER_BYTES - 1}, STL_HEADER_BYTES - 1));
    CHECK(!stl_is_binary((Str){zeros, STL_HEADER_BYTES - 1}, STL_HEADER_BYTES));
    CHECK(stl_is_binary((Str){zeros, STL_HEADER_BYTES}, STL_HEADER_BYTES));
    CHECK(!stl_is_binary(S(""), 0));
}

// --- the picture -----------------------------------------------------------------------------

static MeshView view_of(int w, int h, f64 scale, f64 yaw, f64 pitch) {
    return (MeshView){.yaw = yaw,
                      .pitch = pitch,
                      .scale = scale,
                      .cx = w * 0.5,
                      .cy = h * 0.5,
                      .width = w,
                      .height = h,
                      .color = {255, 255, 255}};
}

static const u8 *pixel(const u8 *rgba, const MeshView *v, int x, int y) {
    return rgba + ((usize)y * (usize)v->width + (usize)x) * 4;
}

// A square of side 2 around the origin, standing in front of a viewer at yaw 0.
static Mesh *wall(f32 y) {
    Mesh *m = mesh_new();
    mesh_add(m, (MeshVec){-1, y, -1}, (MeshVec){1, y, -1}, (MeshVec){1, y, 1});
    mesh_add(m, (MeshVec){-1, y, -1}, (MeshVec){1, y, 1}, (MeshVec){-1, y, 1});
    return m;
}

TEST(mesh_project_puts_the_axes_where_the_viewer_sees_them) {
    MeshVec o = {0, 0, 0};
    MeshView v = view_of(100, 80, 10, 0, 0);
    // From the front: x to the right, z up, y away.
    MeshPoint p = mesh_project(&v, o, (MeshVec){1, 0, 0});
    CHECK(NEAR(p.x, 60) && NEAR(p.y, 40) && NEAR(p.depth, 0));
    p = mesh_project(&v, o, (MeshVec){0, 0, 1});
    CHECK(NEAR(p.x, 50) && NEAR(p.y, 30) && NEAR(p.depth, 0));
    p = mesh_project(&v, o, (MeshVec){0, 1, 0});
    CHECK(NEAR(p.x, 50) && NEAR(p.y, 40) && NEAR(p.depth, 1));
    // A quarter of a turn counter-clockwise, on the side of +x: y to the right, x towards.
    v.yaw = 90;
    p = mesh_project(&v, o, (MeshVec){0, 1, 0});
    CHECK(NEAR(p.x, 60) && NEAR(p.y, 40) && NEAR(p.depth, 0));
    p = mesh_project(&v, o, (MeshVec){1, 0, 0});
    CHECK(NEAR(p.x, 50) && NEAR(p.y, 40) && NEAR(p.depth, -1));
    // From the top: x to the right, y up, z towards.
    v.yaw = 0;
    v.pitch = 90;
    p = mesh_project(&v, o, (MeshVec){0, 1, 0});
    CHECK(NEAR(p.x, 50) && NEAR(p.y, 30) && NEAR(p.depth, 0));
    p = mesh_project(&v, o, (MeshVec){0, 0, 1});
    CHECK(NEAR(p.x, 50) && NEAR(p.y, 40) && NEAR(p.depth, -1));
    // Half way up: what is above is also nearer.
    v.pitch = 30;
    p = mesh_project(&v, o, (MeshVec){0, 0, 2});
    CHECK(NEAR(p.x, 50) && NEAR(p.y, 40 - 20 * cos(30 * 3.14159265358979323846 / 180)) &&
          NEAR(p.depth, -1));
    // Around the middle given, not around the origin.
    v = view_of(100, 80, 10, 0, 0);
    p = mesh_project(&v, (MeshVec){1, 2, 3}, (MeshVec){3, 2, 2});
    CHECK(NEAR(p.x, 70) && NEAR(p.y, 50) && NEAR(p.depth, 0));
}

TEST(mesh_render_fills_the_face_and_nothing_else) {
    Mesh *m = wall(0);
    MeshView v = view_of(40, 30, 5, 0, 0);
    u8 *rgba = malloc(40 * 30 * 4);
    memset(rgba, 0x55, 40 * 30 * 4);
    CHECK(mesh_render(m, &v, rgba));
    // The wall is 10 pixels wide around (20, 15).
    for (int y = 0; y < 30; y++) {
        for (int x = 0; x < 40; x++) {
            bool in = x >= 15 && x < 25 && y >= 10 && y < 20;
            const u8 *p = pixel(rgba, &v, x, y);
            if (p[3] != (in ? 255 : 0))
                test_fail(__FILE__, __LINE__, "pixel %d %d has alpha %d", x, y, p[3]);
            // One color all over a flat face, and none outside.
            if (in ? p[0] != pixel(rgba, &v, 20, 15)[0] : p[0] != 0)
                test_fail(__FILE__, __LINE__, "pixel %d %d has red %d", x, y, p[0]);
        }
    }
    free(rgba);
    mesh_free(m);
}

// The middle of the model goes where the view says, whatever the model's own place.
TEST(mesh_render_draws_the_model_around_its_middle) {
    Mesh *m = mesh_new();
    mesh_add(m, (MeshVec){100, 7, 200}, (MeshVec){102, 7, 200}, (MeshVec){102, 7, 202});
    mesh_add(m, (MeshVec){100, 7, 200}, (MeshVec){102, 7, 202}, (MeshVec){100, 7, 202});
    MeshView v = view_of(40, 30, 5, 0, 0);
    v.cx = 12;
    v.cy = 9;
    u8 *rgba = malloc(40 * 30 * 4);
    CHECK(mesh_render(m, &v, rgba));
    CHECK_EQ(pixel(rgba, &v, 7, 4)[3], 255);
    CHECK_EQ(pixel(rgba, &v, 16, 13)[3], 255);
    CHECK_EQ(pixel(rgba, &v, 6, 4)[3], 0);
    CHECK_EQ(pixel(rgba, &v, 17, 13)[3], 0);
    CHECK_EQ(pixel(rgba, &v, 7, 3)[3], 0);
    CHECK_EQ(pixel(rgba, &v, 16, 14)[3], 0);
    free(rgba);
    mesh_free(m);
}

// An edge that crosses pixels is smoothed: four samples a pixel in a small picture.
TEST(mesh_render_smooths_edges) {
    Mesh *m = mesh_new();
    mesh_add(m, (MeshVec){-1, 0, -1}, (MeshVec){1, 0, -1}, (MeshVec){-1, 0, 1});
    MeshView v = view_of(20, 20, 10, 0, 0);
    u8 *rgba = malloc(20 * 20 * 4);
    CHECK(mesh_render(m, &v, rgba));
    // The slanted side goes from the top left corner of the picture to the bottom right one.
    int partly = 0;
    for (int i = 0; i < 20; i++) {
        const u8 *p = pixel(rgba, &v, i, i);
        partly += p[3] > 0 && p[3] < 255;
        CHECK(p[0] <= p[3]); // premultiplied
    }
    CHECK_EQ(partly, 20);
    CHECK_EQ(pixel(rgba, &v, 2, 17)[3], 255);
    CHECK_EQ(pixel(rgba, &v, 17, 2)[3], 0);
    free(rgba);
    mesh_free(m);
    // A wall that ends in the middle of a column of pixels: two samples of four there, and
    // half the color of a whole pixel.
    m = wall(0);
    v = view_of(40, 30, 5, 0, 0);
    v.cx += 0.5;
    rgba = malloc(40 * 30 * 4);
    CHECK(mesh_render(m, &v, rgba));
    u8 whole = pixel(rgba, &v, 20, 15)[0];
    CHECK_EQ(pixel(rgba, &v, 20, 15)[3], 255);
    CHECK_EQ(pixel(rgba, &v, 15, 15)[3], 128);
    CHECK_EQ(pixel(rgba, &v, 15, 15)[0], (whole + 1) / 2);
    CHECK_EQ(pixel(rgba, &v, 25, 15)[3], 128);
    CHECK_EQ(pixel(rgba, &v, 14, 15)[3], 0);
    CHECK_EQ(pixel(rgba, &v, 26, 15)[3], 0);
    free(rgba);
    mesh_free(m);
}

// A picture too large for four samples a pixel has one: its pixels are in or out.
TEST(mesh_render_large_picture_has_one_sample_a_pixel) {
    Mesh *m = mesh_new();
    mesh_add(m, (MeshVec){-1, 0, -1}, (MeshVec){1, 0, -1}, (MeshVec){-1, 0, 1});
    // The largest with four samples, then one row more.
    int w = 2000, small = MESH_MAX_SAMPLES / 4 / 2000, large = small + 1;
    u8 *rgba = malloc((usize)w * (usize)large * 4);
    MeshView v = view_of(w, small, 300, 0, 0);
    CHECK(mesh_render(m, &v, rgba));
    int partly = 0;
    for (int i = 0; i < w * small; i++) partly += rgba[i * 4 + 3] > 0 && rgba[i * 4 + 3] < 255;
    CHECK(partly > 0);
    v = view_of(w, large, 300, 0, 0);
    CHECK(mesh_render(m, &v, rgba));
    partly = 0;
    int in = 0;
    for (int i = 0; i < w * large; i++) {
        partly += rgba[i * 4 + 3] > 0 && rgba[i * 4 + 3] < 255;
        in += rgba[i * 4 + 3] == 255;
    }
    CHECK_EQ(partly, 0);
    // Half of a square of 600 pixels.
    CHECK(in > 179000 && in < 181000);
    free(rgba);
    mesh_free(m);
}

// What is nearer hides what is behind, in whatever order the file gives them.
TEST(mesh_render_nearer_face_hides_the_one_behind) {
    // A wall in front, lit from the front, and a floor seen from above behind it, darker.
    for (int order = 0; order < 2; order++) {
        Mesh *m = mesh_new();
        for (int k = 0; k < 2; k++) {
            if (k == order) {
                mesh_add(m, (MeshVec){-1, -1, -1}, (MeshVec){1, -1, -1}, (MeshVec){1, -1, 1});
            } else {
                mesh_add(m, (MeshVec){-9, 5, -9}, (MeshVec){9, 5, -9}, (MeshVec){9, 9, 9});
                mesh_add(m, (MeshVec){-9, 5, -9}, (MeshVec){9, 9, 9}, (MeshVec){-9, 9, 9});
            }
        }
        MeshView v = view_of(100, 100, 5, 0, 0);
        u8 *rgba = malloc(100 * 100 * 4);
        CHECK(mesh_render(m, &v, rgba));
        MeshVec c = mesh_center(m);
        MeshPoint on_near = mesh_project(&v, c, (MeshVec){0.5f, -1, -0.5f});
        MeshPoint on_far = mesh_project(&v, c, (MeshVec){-0.5f, 7, 0.5f});
        u8 near_light = pixel(rgba, &v, (int)on_near.x, (int)on_near.y)[0];
        u8 far_light = pixel(rgba, &v, (int)on_far.x, (int)on_far.y)[0];
        CHECK(near_light != far_light);
        // The whole of the near triangle shows its own light: one pixel inside each corner.
        MeshPoint a = mesh_project(&v, c, (MeshVec){-0.6f, -1, -0.9f});
        MeshPoint b = mesh_project(&v, c, (MeshVec){0.9f, -1, 0.6f});
        CHECK_EQ(pixel(rgba, &v, (int)a.x, (int)a.y)[0], near_light);
        CHECK_EQ(pixel(rgba, &v, (int)b.x, (int)b.y)[0], near_light);
        // And the far one where the near one is not.
        MeshPoint d = mesh_project(&v, c, (MeshVec){-0.9f, 7, 0.9f});
        CHECK_EQ(pixel(rgba, &v, (int)d.x, (int)d.y)[0], far_light);
        free(rgba);
        mesh_free(m);
    }
}

// The red of the middle pixel of a triangle with this normal, seen from the front.
static u8 light_of_normal(f64 nx, f64 ny, f64 nz, bool turned) {
    // Two directions in the face: any that is not along the normal, and the one across both.
    f64 ax = fabs(nx) < 0.9 ? 1 : 0, ay = fabs(nx) < 0.9 ? 0 : 1, az = 0;
    f64 ux = ny * az - nz * ay, uy = nz * ax - nx * az, uz = nx * ay - ny * ax;
    f64 vx = ny * uz - nz * uy, vy = nz * ux - nx * uz, vz = nx * uy - ny * ux;
    Mesh *m = mesh_new();
    f32 s = 20;
    MeshVec a = {(f32)(-ux - vx) * s, (f32)(-uy - vy) * s, (f32)(-uz - vz) * s};
    MeshVec b = {(f32)(ux - vx) * s, (f32)(uy - vy) * s, (f32)(uz - vz) * s};
    MeshVec c = {(f32)vx * s * 2, (f32)vy * s * 2, (f32)vz * s * 2};
    mesh_add(m, a, turned ? c : b, turned ? b : c);
    MeshView v = view_of(9, 9, 1, 0, 0);
    v.color[0] = 200;
    // The middle of the triangle in the middle of the picture.
    MeshVec middle = {(a.x + b.x + c.x) / 3, (a.y + b.y + c.y) / 3, (a.z + b.z + c.z) / 3};
    MeshPoint mid = mesh_project(&v, mesh_center(m), middle);
    v.cx += 4.5 - mid.x;
    v.cy += 4.5 - mid.y;
    u8 rgba[9 * 9 * 4];
    mesh_render(m, &v, rgba);
    const u8 *p = pixel(rgba, &v, 4, 4);
    u8 red = p[3] == 255 ? p[0] : 0;
    mesh_free(m);
    return red;
}

// The lamp is to the upper left, in front: a face turned to it has the view's color, one
// turned from it a darker one, and the way the corners turn changes nothing.
TEST(mesh_render_lights_a_face_from_the_upper_left) {
    // In the model, seen from the front: x is right, z is up, -y is towards the viewer.
    u8 at_lamp = light_of_normal(-0.36, -0.75, 0.56, false);
    u8 front = light_of_normal(0, -1, 0, false);
    u8 up_left = light_of_normal(-0.5, -0.5, 0.7, false);
    u8 down_right = light_of_normal(0.3, -0.9, -0.3, false);
    u8 away = light_of_normal(0.9, -0.1, -0.4, false);
    CHECK_EQ(at_lamp, 200);
    CHECK(front < at_lamp && front > down_right);
    CHECK(up_left > front);
    CHECK(down_right > away);
    // No light from the lamp: what is left is what every face has.
    CHECK_EQ(away, 90);
    CHECK_EQ(front, 173);
    for (int turned = 0; turned < 2; turned++) {
        CHECK_EQ(light_of_normal(-0.36, -0.75, 0.56, turned), at_lamp);
        CHECK_EQ(light_of_normal(0.36, 0.75, -0.56, turned), at_lamp); // seen from its back
        CHECK_EQ(light_of_normal(0.3, -0.9, -0.3, turned), down_right);
        CHECK_EQ(light_of_normal(-0.3, 0.9, 0.3, turned), down_right);
    }
}

TEST(mesh_render_takes_the_color_of_the_view) {
    Mesh *m = wall(0);
    MeshView v = view_of(8, 8, 2, 0, 0);
    v.color[0] = 250;
    v.color[1] = 100;
    v.color[2] = 0;
    u8 rgba[8 * 8 * 4];
    CHECK(mesh_render(m, &v, rgba));
    const u8 *p = pixel(rgba, &v, 4, 4);
    // 86 hundredths of the light: a face in front of the viewer.
    CHECK_EQ(p[0], 216);
    CHECK_EQ(p[1], 86);
    CHECK_EQ(p[2], 0);
    CHECK_EQ(p[3], 255);
    mesh_free(m);
}

TEST(mesh_render_draws_nothing_of_an_empty_model_or_one_seen_from_its_edge) {
    Mesh *m = mesh_new();
    MeshView v = view_of(6, 5, 1, 30, 20);
    u8 rgba[6 * 5 * 4];
    memset(rgba, 0x55, sizeof rgba);
    CHECK(mesh_render(m, &v, rgba));
    for (usize i = 0; i < sizeof rgba; i++) CHECK_EQ(rgba[i], 0);
    mesh_free(m);
    // A wall seen from the side is a line without width.
    m = wall(0);
    v = view_of(6, 5, 1, 90, 0);
    memset(rgba, 0x55, sizeof rgba);
    CHECK(mesh_render(m, &v, rgba));
    for (usize i = 0; i < sizeof rgba; i++) CHECK_EQ(rgba[i], 0);
    mesh_free(m);
}

TEST(mesh_render_refuses_a_view_it_cannot_draw) {
    Mesh *m = wall(0);
    u8 rgba[4 * 4 * 4];
    MeshView ok = view_of(4, 4, 1, 0, 0);
    CHECK(mesh_render(m, &ok, rgba));
    MeshView v = ok;
    v.width = 0;
    CHECK(!mesh_render(m, &v, rgba));
    v = ok;
    v.height = 0;
    CHECK(!mesh_render(m, &v, rgba));
    v = ok;
    v.width = -4;
    CHECK(!mesh_render(m, &v, rgba));
    v = ok;
    v.width = MESH_MAX_SAMPLES / 4 + 1; // by its height of 4: one pixel too many
    CHECK(!mesh_render(m, &v, rgba));
    v = ok;
    v.scale = 0;
    CHECK(!mesh_render(m, &v, rgba));
    v.scale = -1;
    CHECK(!mesh_render(m, &v, rgba));
    v.scale = MESH_MAX_SCALE * 2;
    CHECK(!mesh_render(m, &v, rgba));
    v.scale = NAN;
    CHECK(!mesh_render(m, &v, rgba));
    f64 *fields[] = {&v.yaw, &v.pitch, &v.cx, &v.cy};
    for (usize i = 0; i < ARRAY_LEN(fields); i++) {
        v = ok;
        *fields[i] = NAN;
        CHECK(!mesh_render(m, &v, rgba));
        *fields[i] = INFINITY;
        CHECK(!mesh_render(m, &v, rgba));
    }
    // The largest scale is one that can be drawn.
    v = ok;
    v.scale = MESH_MAX_SCALE;
    CHECK(mesh_render(m, &v, rgba));
    mesh_free(m);
}

// The largest picture there is, of the largest and of the smallest model: nothing overflows.
TEST(mesh_render_holds_at_its_limits) {
    Mesh *m = mesh_new();
    f32 far = MESH_MAX_COORD;
    mesh_add(m, (MeshVec){-far, 0, -far}, (MeshVec){far, 0, -far}, (MeshVec){0, 0, far});
    mesh_add(m, (MeshVec){0, 0, 0}, (MeshVec){1e-30f, 0, 0}, (MeshVec){0, 0, 1e-30f});
    MeshView v = view_of(3000, 4000, MESH_MAX_SCALE, 33, 44);
    u8 *rgba = malloc((usize)3000 * 4000 * 4);
    CHECK(mesh_render(m, &v, rgba));
    // So near that the large triangle is all there is to see.
    CHECK_EQ(pixel(rgba, &v, 0, 0)[3], 255);
    CHECK_EQ(pixel(rgba, &v, 2999, 3999)[3], 255);
    free(rgba);
    mesh_free(m);
}
