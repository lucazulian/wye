// STL files, in their two forms.
//
// The binary one is 80 bytes of anything, the number of triangles, and 50 bytes a triangle:
// a normal, three corners of three little-endian floats each, and two bytes nobody agrees on.
// The text one is lines of words: "solid name", then for each triangle "facet normal x y z",
// "outer loop", three "vertex x y z", "endloop" and "endfacet", and "endsolid name" at the end.
// A file may hold several solids. The normals are not read: a face is drawn from its corners.
#include "mesh/mesh.h"

#include <math.h>
#include <string.h>

static u32 le32(const char *p) {
    const u8 *b = (const u8 *)p;
    return (u32)b[0] | (u32)b[1] << 8 | (u32)b[2] << 16 | (u32)b[3] << 24;
}

static f32 le_f32(const char *p) {
    u32 bits = le32(p);
    f32 value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static MeshVec le_vec(const char *p) {
    return (MeshVec){le_f32(p), le_f32(p + 4), le_f32(p + 8)};
}

bool stl_is_binary(Str head, u64 size) {
    if (size < STL_HEADER_BYTES || head.len < STL_HEADER_BYTES) return false;
    u64 count = le32(head.ptr + 80);
    if (size == STL_HEADER_BYTES + count * STL_TRIANGLE_BYTES) return true;
    return memchr(head.ptr, 0, STL_HEADER_BYTES) != NULL;
}

static bool fail(Arena *arena, Str *error, Str message) {
    *error = str_dup(arena, message);
    return false;
}

static bool read_binary(Mesh *mesh, Str data, Arena *arena, Str *error) {
    u32 count = le32(data.ptr + 80);
    if (count > MESH_MAX_TRIANGLES)
        return fail(arena, error, S("this model has more than 5 million triangles"));
    if (data.len < STL_HEADER_BYTES + (u64)count * STL_TRIANGLE_BYTES)
        return fail(arena, error,
                    str_fmt(arena, "the file ends before the last of its %u triangles", count));
    for (u32 i = 0; i < count; i++) {
        // After the header and the triangles before it; its first 12 bytes are the normal.
        const char *p = data.ptr + STL_HEADER_BYTES + (usize)i * STL_TRIANGLE_BYTES + 12;
        if (!mesh_add(mesh, le_vec(p), le_vec(p + 12), le_vec(p + 24)))
            return fail(
                arena, error,
                str_fmt(arena, "triangle %u has a corner that is not a number, or too far", i + 1));
    }
    return true;
}

static bool is_blank(char c) {
    return c == ' ' || c == '\t' || c == '\r';
}

// Takes the first word off a line; empty when the line has none left.
static Str next_word(Str *line) {
    usize start = 0;
    while (start < line->len && is_blank(line->ptr[start])) start++;
    usize end = start;
    while (end < line->len && !is_blank(line->ptr[end])) end++;
    Str word = str_sub(*line, start, end);
    *line = str_sub(*line, end, line->len);
    return word;
}

// Some programs write the words in capitals.
static bool word_is(Str word, const char *keyword) {
    usize n = strlen(keyword);
    if (word.len != n) return false;
    for (usize i = 0; i < n; i++)
        if ((word.ptr[i] | 32) != keyword[i]) return false;
    return true;
}

// A decimal number: sign, digits, a fraction, an exponent. The whole word must be the number.
static bool number(Str s, f64 *out) {
    usize i = 0;
    bool negative = false;
    if (i < s.len && (s.ptr[i] == '+' || s.ptr[i] == '-')) negative = s.ptr[i++] == '-';
    f64 value = 0;
    int exponent = 0;
    usize digits = 0;
    for (; i < s.len && s.ptr[i] >= '0' && s.ptr[i] <= '9'; i++, digits++)
        value = value * 10 + (s.ptr[i] - '0');
    if (i < s.len && s.ptr[i] == '.') {
        for (i++; i < s.len && s.ptr[i] >= '0' && s.ptr[i] <= '9'; i++, digits++) {
            value = value * 10 + (s.ptr[i] - '0');
            if (exponent > -400) exponent--; // mutate: ignore (any bound past 1e-324 does)
        }
    }
    if (!digits) return false;
    if (i < s.len && (s.ptr[i] | 32) == 'e') {
        i++;
        bool down = false;
        if (i < s.len && (s.ptr[i] == '+' || s.ptr[i] == '-')) down = s.ptr[i++] == '-';
        int e = 0;
        usize exp_from = i;
        for (; i < s.len && s.ptr[i] >= '0' && s.ptr[i] <= '9'; i++)
            if (e < 1000) e = e * 10 + (s.ptr[i] - '0');
        if (i == exp_from) return false;
        exponent += down ? -e : e;
    }
    if (i != s.len) return false;
    value *= pow(10, exponent);
    *out = negative ? -value : value;
    return true;
}

// The three numbers after "vertex". A number too large for a float becomes infinite, which
// mesh_add refuses.
static bool corner(Str rest, MeshVec *out) {
    f64 v[3];
    for (int i = 0; i < 3; i++)
        if (!number(next_word(&rest), &v[i])) return false;
    *out = (MeshVec){(f32)v[0], (f32)v[1], (f32)v[2]};
    return next_word(&rest).len == 0;
}

static bool read_text(Mesh *mesh, Str data, Arena *arena, Str *error) {
    MeshVec corners[3];
    u32 count = 0, row = 0;
    bool started = false;
    while (data.len) {
        usize end = str_find_char(data, '\n');
        Str line = str_sub(data, 0, end == STR_NPOS ? data.len : end);
        data = str_sub(data, end == STR_NPOS ? data.len : end + 1, data.len);
        row++;
        Str word = next_word(&line);
        if (!word.len) continue;
        if (!started) {
            if (!word_is(word, "solid")) return fail(arena, error, S("this is not an STL file"));
            started = true;
        } else if (word_is(word, "facet") || word_is(word, "outer")) {
            count = 0;
        } else if (word_is(word, "vertex")) {
            if (count == 3)
                return fail(arena, error,
                            str_fmt(arena, "line %u: a facet has more than three corners", row));
            if (!corner(line, &corners[count++]))
                return fail(arena, error,
                            str_fmt(arena, "line %u: a vertex is three numbers", row));
        } else if (word_is(word, "endloop")) {
            if (count != 3)
                return fail(arena, error,
                            str_fmt(arena, "line %u: a facet has fewer than three corners", row));
            if (mesh->triangles.len >= MESH_MAX_TRIANGLES)
                return fail(arena, error, S("this model has more than 5 million triangles"));
            if (!mesh_add(mesh, corners[0], corners[1], corners[2]))
                return fail(arena, error,
                            str_fmt(arena, "line %u: a corner of this facet is too far", row));
            count = 0;
        } else if (!word_is(word, "solid") && !word_is(word, "endsolid") &&
                   !word_is(word, "endfacet")) {
            return fail(arena, error,
                        str_fmt(arena, "line %u: this is not a line of an STL file", row));
        }
    }
    if (!started) return fail(arena, error, S("this is not an STL file"));
    return true;
}

bool stl_read(Mesh *mesh, Str data, Arena *arena, Str *error) {
    Str head = str_sub(data, 0, STL_HEADER_BYTES);
    return stl_is_binary(head, data.len) ? read_binary(mesh, data, arena, error)
                                         : read_text(mesh, data, arena, error);
}
