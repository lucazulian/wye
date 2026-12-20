// The OpenGL backend of gfx.h. Needs a current OpenGL 3.3 core context, which
// the window makes; the window also shows the frame, in window_swap.
#include "gfx/batch.h"

#include "gfx/gl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Pipeline {
    GLuint program;
    GLuint vao, vbo;
    GLint u_viewport, u_atlas_size, u_atlas;
} Pipeline;

struct Renderer {
    DrawList list;
    Pipeline pipes[BATCH_KINDS];
    GLuint atlas_tex;
    int atlas_w, atlas_h;
    // Screen recording's capture: a pixel buffer the frame is copied into without waiting.
    GLuint capture;
    usize capture_size;
    int capture_w, capture_h;
    bool capture_pending;
};

static const char *k_vertex_common =
    "#version 330 core\n"
    "layout(location = 0) in vec4 a_rect;\n"
    "layout(location = 1) in vec4 a_a;\n"
    "layout(location = 2) in vec4 a_b;\n"
    "layout(location = 3) in vec4 a_c;\n"
    "uniform vec2 u_viewport;\n"
    "vec2 corner() { return vec2(gl_VertexID & 1, (gl_VertexID >> 1) & 1); }\n"
    "vec4 to_clip(vec2 px) {\n"
    "    vec2 ndc = px / u_viewport * 2.0 - 1.0;\n"
    "    return vec4(ndc.x, -ndc.y, 0.0, 1.0);\n"
    "}\n";

// Rectangle: the quad is grown by one pixel so the antialiased edge fits.
static const char *k_rect_vs = "out vec2 v_pos;\n"
                               "flat out vec2 v_half;\n"
                               "flat out vec4 v_fill;\n"
                               "flat out vec4 v_border;\n"
                               "flat out vec2 v_params;\n"
                               "void main() {\n"
                               "    vec2 size = a_rect.zw + 2.0;\n"
                               "    vec2 c = corner();\n"
                               "    v_pos = (c - 0.5) * size;\n"
                               "    v_half = a_rect.zw * 0.5;\n"
                               "    v_fill = a_a;\n"
                               "    v_border = a_b;\n"
                               "    v_params = a_c.xy;\n"
                               "    gl_Position = to_clip(a_rect.xy - 1.0 + c * size);\n"
                               "}\n";

static const char *k_rect_fs = "#version 330 core\n"
                               "in vec2 v_pos;\n"
                               "flat in vec2 v_half;\n"
                               "flat in vec4 v_fill;\n"
                               "flat in vec4 v_border;\n"
                               "flat in vec2 v_params;\n"
                               "out vec4 frag;\n"
                               "// Signed distance to a box with rounded corners (Inigo Quilez).\n"
                               "float sd_round_box(vec2 p, vec2 b, float r) {\n"
                               "    vec2 q = abs(p) - b + r;\n"
                               "    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
                               "}\n"
                               "void main() {\n"
                               "    float radius = min(v_params.x, min(v_half.x, v_half.y));\n"
                               "    float d = sd_round_box(v_pos, v_half, radius);\n"
                               "    float coverage = clamp(0.5 - d, 0.0, 1.0);\n"
                               "    vec4 color = v_fill;\n"
                               "    if (v_params.y > 0.0) {\n"
                               "        float inside = clamp(0.5 - (d + v_params.y), 0.0, 1.0);\n"
                               "        color = mix(v_border, v_fill, inside);\n"
                               "    }\n"
                               "    frag = vec4(color.rgb * color.a, color.a) * coverage;\n"
                               "}\n";

// Line or triangle: the quad is the box around the points, grown so that the antialiased
// edge, and half the width of a line, fit.
static const char *k_shape_vs =
    "out vec2 v_pos;\n"
    "flat out vec4 v_p01;\n"
    "flat out vec4 v_p2;\n"
    "flat out vec4 v_color;\n"
    "flat out float v_edges;\n"
    "void main() {\n"
    "    bool tri = a_a.w > 0.5;\n"
    "    vec2 lo = min(a_rect.xy, a_rect.zw), hi = max(a_rect.xy, a_rect.zw);\n"
    "    if (tri) { lo = min(lo, a_a.xy); hi = max(hi, a_a.xy); }\n"
    "    float grow = tri ? 1.0 : a_a.z * 0.5 + 1.0;\n"
    "    v_pos = mix(lo - grow, hi + grow, corner());\n"
    "    v_p01 = a_rect;\n"
    "    v_p2 = a_a;\n"
    "    v_color = a_b;\n"
    "    v_edges = a_c.x;\n"
    "    gl_Position = to_clip(v_pos);\n"
    "}\n";

static const char *k_shape_fs =
    "#version 330 core\n"
    "in vec2 v_pos;\n"
    "flat in vec4 v_p01;\n"
    "flat in vec4 v_p2;\n"
    "flat in vec4 v_color;\n"
    "flat in float v_edges;\n"
    "out vec4 frag;\n"
    "// How far p is inside the edge from a to b, in pixels, for a triangle turning way o.\n"
    "float inside(vec2 p, vec2 a, vec2 b, float o) {\n"
    "    vec2 d = b - a;\n"
    "    return o * (d.x * (p.y - a.y) - d.y * (p.x - a.x)) / max(length(d), 1e-4);\n"
    "}\n"
    "float side(float d, bool smooth_edge) {\n"
    "    // A hard edge is shared with the next triangle of a fan; computed from either side, a\n"
    "    // pixel on it can be a rounding error outside both, so the edge reaches a little out.\n"
    "    return smooth_edge ? clamp(d + 0.5, 0.0, 1.0) : (d >= -0.02 ? 1.0 : 0.0);\n"
    "}\n"
    "void main() {\n"
    "    vec2 p0 = v_p01.xy, p1 = v_p01.zw;\n"
    "    float coverage;\n"
    "    if (v_p2.w < 0.5) {\n"
    "        vec2 d = p1 - p0;\n"
    "        float t = clamp(dot(v_pos - p0, d) / max(dot(d, d), 1e-4), 0.0, 1.0);\n"
    "        coverage = clamp(0.5 - (length(v_pos - p0 - d * t) - v_p2.z * 0.5), 0.0, 1.0);\n"
    "    } else {\n"
    "        vec2 p2 = v_p2.xy;\n"
    "        float o = (p1.x - p0.x) * (p2.y - p0.y) - (p1.y - p0.y) * (p2.x - p0.x) < 0.0 ? -1.0 "
    ": 1.0;\n"
    "        int e = int(v_edges + 0.5);\n"
    "        coverage = side(inside(v_pos, p0, p1, o), (e & 1) != 0) *\n"
    "                   side(inside(v_pos, p1, p2, o), (e & 2) != 0) *\n"
    "                   side(inside(v_pos, p2, p0, o), (e & 4) != 0);\n"
    "    }\n"
    "    frag = vec4(v_color.rgb * v_color.a, v_color.a) * coverage;\n"
    "}\n";

static const char *k_glyph_vs = "uniform vec2 u_atlas_size;\n"
                                "out vec2 v_uv;\n"
                                "flat out vec4 v_tint;\n"
                                "flat out float v_is_color;\n"
                                "void main() {\n"
                                "    vec2 c = corner();\n"
                                "    v_uv = (a_a.xy + c * a_a.zw) / u_atlas_size;\n"
                                "    v_tint = a_b;\n"
                                "    v_is_color = a_c.x;\n"
                                "    gl_Position = to_clip(a_rect.xy + c * a_rect.zw);\n"
                                "}\n";

static const char *k_glyph_fs = "#version 330 core\n"
                                "in vec2 v_uv;\n"
                                "flat in vec4 v_tint;\n"
                                "flat in float v_is_color;\n"
                                "uniform sampler2D u_atlas;\n"
                                "out vec4 frag;\n"
                                "void main() {\n"
                                "    vec4 texel = texture(u_atlas, v_uv);\n"
                                "    vec4 mask = vec4(v_tint.rgb, 1.0) * (v_tint.a * texel.a);\n"
                                "    vec4 colored = texel * v_tint.a;\n"
                                "    frag = mix(mask, colored, v_is_color);\n"
                                "}\n";

static GLuint compile(GLenum type, const char *a, const char *b) {
    GLuint shader = glCreateShader(type);
    const char *sources[2] = {a, b ? b : ""};
    glShaderSource(shader, 2, sources, NULL);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        fprintf(stderr, "wye: shader compile error:\n%s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static bool pipeline_init(Pipeline *p, const char *vs_body, const char *fs) {
    GLuint vs = compile(GL_VERTEX_SHADER, k_vertex_common, vs_body);
    GLuint fsh = compile(GL_FRAGMENT_SHADER, fs, NULL);
    if (!vs || !fsh) return false;
    p->program = glCreateProgram();
    glAttachShader(p->program, vs);
    glAttachShader(p->program, fsh);
    glLinkProgram(p->program);
    glDeleteShader(vs);
    glDeleteShader(fsh);
    GLint ok = 0;
    glGetProgramiv(p->program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(p->program, sizeof log, NULL, log);
        fprintf(stderr, "wye: shader link error:\n%s\n", log);
        return false;
    }
    p->u_viewport = glGetUniformLocation(p->program, "u_viewport");
    p->u_atlas_size = glGetUniformLocation(p->program, "u_atlas_size");
    p->u_atlas = glGetUniformLocation(p->program, "u_atlas");
    glGenVertexArrays(1, &p->vao);
    glGenBuffers(1, &p->vbo);
    glBindVertexArray(p->vao);
    glBindBuffer(GL_ARRAY_BUFFER, p->vbo);
    for (GLuint i = 0; i < 4; i++) {
        glEnableVertexAttribArray(i);
        glVertexAttribDivisor(i, 1);
    }
    glBindVertexArray(0);
    return true;
}

// The glyph atlases, which the contexts of every window share (window_open asks for that):
// one is uploaded once and drawn in any window. They are told apart by where their pixels
// are, which stays the same for as long as the font sets that fill one live.
enum { MAX_ATLASES = 16 };
static struct {
    const u8 *pixels;
    GLuint tex;
    int w, h;
} g_atlases[MAX_ATLASES];

Renderer *gfx_new(void *surface) {
    UNUSED(surface);
    Renderer *r = calloc(1, sizeof *r);
    ASSERT(r);
    if (!pipeline_init(&r->pipes[BATCH_RECT], k_rect_vs, k_rect_fs) ||
        !pipeline_init(&r->pipes[BATCH_GLYPH], k_glyph_vs, k_glyph_fs) ||
        !pipeline_init(&r->pipes[BATCH_SHAPE], k_shape_vs, k_shape_fs)) {
        free(r);
        return NULL;
    }
    return r;
}

void gfx_free(Renderer *r) {
    if (!r) return;
    for (int i = 0; i < BATCH_KINDS; i++) {
        glDeleteProgram(r->pipes[i].program);
        glDeleteBuffers(1, &r->pipes[i].vbo);
        glDeleteVertexArrays(1, &r->pipes[i].vao);
    }
    if (r->capture) glDeleteBuffers(1, &r->capture);
    draw_list_free(&r->list);
    free(r);
}

void gfx_begin(Renderer *r, int width, int height, Color clear) {
    draw_list_begin(&r->list, width, height);
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(clear.r, clear.g, clear.b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

DrawList *gfx_draw_list(Renderer *r) {
    return &r->list;
}

u32 gfx_texture_new(Renderer *r, const u8 *rgba, int width, int height) {
    UNUSED(r);
    GLint max = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max);
    if (width > max || height > max) return 0;
    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return tex;
}

void gfx_texture_free(Renderer *r, u32 texture) {
    UNUSED(r);
    GLuint tex = texture;
    if (tex) glDeleteTextures(1, &tex);
}

void gfx_atlas_update(Renderer *r, const u8 *rgba, int width, int height, int y0, int y1) {
    int slot = -1;
    for (int i = 0; i < MAX_ATLASES && slot < 0; i++)
        if (g_atlases[i].pixels == rgba) slot = i;
    for (int i = 0; i < MAX_ATLASES && slot < 0; i++)
        if (!g_atlases[i].pixels) slot = i;
    if (slot < 0) return; // more atlases than there are sizes of text on screens
    bool made = !g_atlases[slot].pixels;
    if (made) {
        g_atlases[slot].pixels = rgba;
        g_atlases[slot].w = g_atlases[slot].h = 0;
        glGenTextures(1, &g_atlases[slot].tex);
    }
    r->atlas_tex = g_atlases[slot].tex;
    r->atlas_w = width;
    r->atlas_h = height;
    glBindTexture(GL_TEXTURE_2D, r->atlas_tex);
    if (made) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (width != g_atlases[slot].w || height != g_atlases[slot].h) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        g_atlases[slot].w = width;
        g_atlases[slot].h = height;
        return;
    }
    if (y1 <= y0) return;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, width, y1 - y0, GL_RGBA, GL_UNSIGNED_BYTE,
                    rgba + (usize)y0 * (usize)width * 4);
}

void gfx_atlas_forget(const u8 *rgba) {
    for (int i = 0; i < MAX_ATLASES; i++)
        if (g_atlases[i].pixels == rgba) {
            glDeleteTextures(1, &g_atlases[i].tex);
            g_atlases[i].pixels = NULL;
            g_atlases[i].tex = 0;
        }
}

void gfx_end(Renderer *r) {
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // premultiplied alpha
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, r->atlas_tex);

    DrawList *list = &r->list;
    for (int i = 0; i < BATCH_KINDS; i++) {
        if (list->instances[i].len == 0) continue;
        glBindBuffer(GL_ARRAY_BUFFER, r->pipes[i].vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(list->instances[i].len * sizeof(Instance)),
                     list->instances[i].items, GL_STREAM_DRAW);
    }

    for (usize i = 0; i < list->batches.len; i++) {
        const Batch *b = &list->batches.items[i];
        Pipeline *p = &r->pipes[b->kind];
        if (b->clipped) {
            glEnable(GL_SCISSOR_TEST);
            glScissor((GLint)b->clip.x, (GLint)((f32)list->height - b->clip.y - b->clip.h),
                      (GLsizei)MAX(b->clip.w, 0), (GLsizei)MAX(b->clip.h, 0));
        } else {
            glDisable(GL_SCISSOR_TEST);
        }
        glUseProgram(p->program);
        glUniform2f(p->u_viewport, (f32)list->width, (f32)list->height);
        if (b->kind == BATCH_GLYPH) {
            // A texture's coordinates run from 0 to 1, the atlas's are texels.
            glBindTexture(GL_TEXTURE_2D, b->texture ? b->texture : r->atlas_tex);
            glUniform2f(p->u_atlas_size, b->texture ? 1 : (f32)MAX(r->atlas_w, 1),
                        b->texture ? 1 : (f32)MAX(r->atlas_h, 1));
            glUniform1i(p->u_atlas, 0);
        }
        glBindVertexArray(p->vao);
        glBindBuffer(GL_ARRAY_BUFFER, p->vbo);
        // OpenGL 3.3 has no base-instance draw: point the attributes at the batch.
        usize base = (usize)b->first * sizeof(Instance);
        for (GLuint a = 0; a < 4; a++)
            glVertexAttribPointer(a, 4, GL_FLOAT, GL_FALSE, sizeof(Instance),
                                  (const void *)(base + a * 4 * sizeof(f32)));
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)b->count);
        list->stats.draw_calls++;
    }
    glBindVertexArray(0);
    glDisable(GL_SCISSOR_TEST);
}

void gfx_finish(Renderer *r) {
    UNUSED(r);
    glFinish();
}

void gfx_present(Renderer *r) {
    UNUSED(r); // the window owns the back buffer: window_swap shows it
}

void gfx_present_resizing(Renderer *r) {
    gfx_present(r);
}

void gfx_capture(Renderer *r, int x, int y, int w, int h) {
    r->capture_pending = false;
    int width = r->list.width, height = r->list.height;
    if (w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > width || y + h > height) return;
    usize size = (usize)w * (usize)h * 4;
    if (!r->capture) glGenBuffers(1, &r->capture);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, r->capture);
    if (r->capture_size < size) {
        glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)size, NULL, GL_STREAM_READ);
        r->capture_size = size;
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_BACK);
    // Into the bound buffer: the call returns before the copy is done. OpenGL counts rows from
    // the bottom.
    glReadPixels(x, height - y - h, w, h, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    r->capture_w = w;
    r->capture_h = h;
    r->capture_pending = true;
}

bool gfx_capture_read(Renderer *r, u8 *out, usize cap, int *w, int *h) {
    if (!r->capture_pending) return false;
    r->capture_pending = false;
    usize row = (usize)r->capture_w * 4, size = row * (usize)r->capture_h;
    if (size > cap) return false;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, r->capture);
    const u8 *pixels = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)size, GL_MAP_READ_BIT);
    if (pixels) {
        for (int y = 0; y < r->capture_h; y++)
            memcpy(out + (usize)y * row, pixels + (usize)(r->capture_h - 1 - y) * row, row);
        glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    *w = r->capture_w;
    *h = r->capture_h;
    return pixels != NULL;
}

void gfx_read_pixels(Renderer *r, u8 *out) {
    int width = r->list.width, height = r->list.height;
    usize row = (usize)width * 4;
    u8 *tmp = malloc(row * (usize)height);
    ASSERT(tmp);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
    // OpenGL returns the bottom row first.
    for (int y = 0; y < height; y++)
        memcpy(out + (usize)y * row, tmp + (usize)(height - 1 - y) * row, row);
    free(tmp);
}
