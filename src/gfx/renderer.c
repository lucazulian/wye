#include "gfx/gfx.h"

#include "base/array.h"
#include "gfx/gl.h"

#include <stdio.h>
#include <stdlib.h>

// Both primitives use the same instance layout: four vec4 attributes.
//   rect:  xywh | fill | border color | radius, border width, -, -
//   glyph: xywh | atlas uv xywh | tint | is_color, -, -, -
typedef struct Instance {
    f32 rect[4];
    f32 a[4];
    f32 b[4];
    f32 c[4];
} Instance;

typedef enum BatchKind { BATCH_RECT, BATCH_GLYPH } BatchKind;

typedef struct Batch {
    BatchKind kind;
    u32 first, count;
    bool clipped;
    RectF clip;
    GLuint texture; // glyphs: 0 for the atlas
} Batch;

typedef struct Pipeline {
    GLuint program;
    GLuint vao, vbo;
    GLint u_viewport, u_atlas_size, u_atlas;
    Array(Instance) instances;
} Pipeline;

struct Renderer {
    Pipeline pipes[2];
    Array(Batch) batches;
    GLuint atlas_tex;
    int atlas_w, atlas_h;
    int width, height;
    bool clipped;
    RectF clip;
    GLuint texture; // for the next instance
    f32 radius_scale; // 0 until set: 1
    GfxStats stats;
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

Renderer *gfx_new(void) {
    Renderer *r = calloc(1, sizeof *r);
    ASSERT(r);
    if (!pipeline_init(&r->pipes[BATCH_RECT], k_rect_vs, k_rect_fs) ||
        !pipeline_init(&r->pipes[BATCH_GLYPH], k_glyph_vs, k_glyph_fs)) {
        free(r);
        return NULL;
    }
    glGenTextures(1, &r->atlas_tex);
    glBindTexture(GL_TEXTURE_2D, r->atlas_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return r;
}

void gfx_free(Renderer *r) {
    if (!r) return;
    for (int i = 0; i < 2; i++) {
        glDeleteProgram(r->pipes[i].program);
        glDeleteBuffers(1, &r->pipes[i].vbo);
        glDeleteVertexArrays(1, &r->pipes[i].vao);
        array_free(&r->pipes[i].instances);
    }
    glDeleteTextures(1, &r->atlas_tex);
    array_free(&r->batches);
    free(r);
}

void gfx_begin(Renderer *r, int width, int height, Color clear) {
    r->width = width;
    r->height = height;
    r->clipped = false;
    r->stats = (GfxStats){0};
    array_clear(&r->batches);
    array_clear(&r->pipes[0].instances);
    array_clear(&r->pipes[1].instances);
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(clear.r, clear.g, clear.b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

static bool same_clip(const Renderer *r, const Batch *b) {
    if (b->clipped != r->clipped) return false;
    return !b->clipped || memcmp(&b->clip, &r->clip, sizeof(RectF)) == 0;
}

static void push_instance(Renderer *r, BatchKind kind, Instance inst) {
    Pipeline *p = &r->pipes[kind];
    Batch *last = r->batches.len ? &array_last(&r->batches) : NULL;
    if (!last || last->kind != kind || !same_clip(r, last) || last->texture != r->texture) {
        Batch b = {kind, (u32)p->instances.len, 0, r->clipped, r->clip, r->texture};
        array_push(&r->batches, b);
        last = &array_last(&r->batches);
    }
    array_push(&p->instances, inst);
    last->count++;
}

void gfx_rect_styled(Renderer *r, RectF rect, Color fill, f32 radius, f32 border_width,
                     Color border) {
    if (rect.w <= 0 || rect.h <= 0) return;
    if (r->radius_scale > 0) radius *= r->radius_scale - 1;
    Instance inst = {{rect.x, rect.y, rect.w, rect.h},
                     {fill.r, fill.g, fill.b, fill.a},
                     {border.r, border.g, border.b, border.a},
                     {radius, border_width, 0, 0}};
    push_instance(r, BATCH_RECT, inst);
    r->stats.rects++;
}

void gfx_set_radius_scale(Renderer *r, f32 scale) {
    r->radius_scale = MAX(scale, 0) + 1; // stored plus one, so that zero means unset
}

void gfx_rect(Renderer *r, RectF rect, Color fill) {
    gfx_rect_styled(r, rect, fill, 0, 0, fill);
}

void gfx_glyph(Renderer *r, f32 x, f32 y, f32 w, f32 h, f32 u, f32 v, Color tint, bool color) {
    Instance inst = {{x, y, w, h},
                     {u, v, w, h},
                     {tint.r, tint.g, tint.b, tint.a},
                     {color ? 1.0f : 0.0f, 0, 0, 0}};
    push_instance(r, BATCH_GLYPH, inst);
    r->stats.glyphs++;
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

void gfx_image(Renderer *r, u32 texture, RectF rect) {
    if (!texture) return;
    Instance inst = {{rect.x, rect.y, rect.w, rect.h}, {0, 0, 1, 1}, {1, 1, 1, 1}, {1, 0, 0, 0}};
    r->texture = texture;
    push_instance(r, BATCH_GLYPH, inst);
    r->texture = 0;
}

void gfx_clip(Renderer *r, const RectF *rect) {
    r->clipped = rect != NULL;
    if (rect) r->clip = *rect;
}

void gfx_atlas_update(Renderer *r, const u8 *rgba, int width, int height, int y0, int y1) {
    glBindTexture(GL_TEXTURE_2D, r->atlas_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (width != r->atlas_w || height != r->atlas_h) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        r->atlas_w = width;
        r->atlas_h = height;
        return;
    }
    if (y1 <= y0) return;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, width, y1 - y0, GL_RGBA, GL_UNSIGNED_BYTE,
                    rgba + (usize)y0 * (usize)width * 4);
}

void gfx_end(Renderer *r) {
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // premultiplied alpha
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, r->atlas_tex);

    for (int i = 0; i < 2; i++) {
        Pipeline *p = &r->pipes[i];
        if (p->instances.len == 0) continue;
        glBindBuffer(GL_ARRAY_BUFFER, p->vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(p->instances.len * sizeof(Instance)),
                     p->instances.items, GL_STREAM_DRAW);
    }

    for (usize i = 0; i < r->batches.len; i++) {
        const Batch *b = &r->batches.items[i];
        Pipeline *p = &r->pipes[b->kind];
        if (b->clipped) {
            glEnable(GL_SCISSOR_TEST);
            glScissor((GLint)b->clip.x, (GLint)((f32)r->height - b->clip.y - b->clip.h),
                      (GLsizei)MAX(b->clip.w, 0), (GLsizei)MAX(b->clip.h, 0));
        } else {
            glDisable(GL_SCISSOR_TEST);
        }
        glUseProgram(p->program);
        glUniform2f(p->u_viewport, (f32)r->width, (f32)r->height);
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
        r->stats.draw_calls++;
    }
    glBindVertexArray(0);
    glDisable(GL_SCISSOR_TEST);
}

void gfx_finish(void) {
    glFinish();
}

GfxStats gfx_stats(const Renderer *r) {
    return r->stats;
}

void gfx_read_pixels(Renderer *r, u8 *out) {
    usize row = (usize)r->width * 4;
    u8 *tmp = malloc(row * (usize)r->height);
    ASSERT(tmp);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, r->width, r->height, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
    // OpenGL returns the bottom row first.
    for (int y = 0; y < r->height; y++)
        memcpy(out + (usize)y * row, tmp + (usize)(r->height - 1 - y) * row, row);
    free(tmp);
}
