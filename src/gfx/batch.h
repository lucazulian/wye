// gfx/batch: the half of the renderer that does not touch the GPU, shared by
// the backends (renderer.c for OpenGL, renderer_metal.m for Metal).
//
// It implements the drawing calls of gfx.h by queueing instances and cutting
// them into batches. A backend keeps a DrawList in its Renderer, hands it out
// with gfx_draw_list, and in gfx_end uploads the instances and draws one
// instanced quad per batch.
#ifndef WYE_GFX_BATCH_H
#define WYE_GFX_BATCH_H

#include "gfx/gfx.h"

#include "base/array.h"

// Every primitive uses the same instance layout: four vec4 attributes.
//   rect:  xywh | fill | border color | radius, border width, -, -
//   glyph: xywh | atlas uv xywh | tint | is_color, -, -, -
//   shape: p0 xy, p1 xy | p2 xy, line width, kind (0 line, 1 triangle) | color |
//          smooth edges of a triangle, -, -, -
typedef struct Instance {
    f32 rect[4];
    f32 a[4];
    f32 b[4];
    f32 c[4];
} Instance;

typedef enum BatchKind { BATCH_RECT, BATCH_GLYPH, BATCH_SHAPE, BATCH_KINDS } BatchKind;

// A run of instances of one kind drawn with the same state.
typedef struct Batch {
    BatchKind kind;
    u32 first, count; // in instances[kind]
    bool clipped;
    RectF clip;
    u32 texture; // glyphs: 0 for the atlas, else a handle of gfx_texture_new
} Batch;

typedef struct DrawList {
    Array(Instance) instances[BATCH_KINDS];
    Array(Batch) batches;
    int width, height; // of the frame, in pixels
    bool clipped;
    RectF clip;
    u32 texture;      // for the next instance
    f32 radius_scale; // 0 until set: 1
    GfxStats stats;   // the backend counts the draw calls
} DrawList;

// Provided by the backend.
DrawList *gfx_draw_list(Renderer *r);

// Empties the list for a new frame of this size.
void draw_list_begin(DrawList *list, int width, int height);
void draw_list_free(DrawList *list);

#endif
