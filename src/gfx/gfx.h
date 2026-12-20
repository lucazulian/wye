// gfx: the GPU renderer.
//
// Everything on screen is one of two primitives, each drawn with instancing
// by its own shader:
//   - rectangles: filled, optionally rounded and bordered (signed distance field)
//   - glyphs: quads sampling the glyph atlas
// Draw calls are batched in submission order, so painter's order is kept.
// Coordinates are framebuffer pixels with the origin at the top left.
//
// There are two backends behind this interface, chosen when Wye is built:
// Metal (renderer_metal.m, macOS) and OpenGL 3.3 core (renderer.c). A frame is
//   gfx_begin, drawing calls, gfx_end, gfx_present, window_swap
// and nothing outside src/gfx knows which backend runs it.
#ifndef WYE_GFX_H
#define WYE_GFX_H

#include "base/base.h"
#include "base/geom.h"

typedef struct Color {
    f32 r, g, b, a; // straight (non-premultiplied) alpha
} Color;

static inline Color color_rgb(u32 hex) {
    return (Color){(f32)((hex >> 16) & 0xFF) / 255.0f, (f32)((hex >> 8) & 0xFF) / 255.0f,
                   (f32)(hex & 0xFF) / 255.0f, 1.0f};
}
static inline Color color_alpha(Color c, f32 a) {
    c.a *= a;
    return c;
}

typedef struct GfxStats {
    u32 draw_calls;
    u32 rects;
    u32 glyphs;
    u32 shapes; // lines and triangles
} GfxStats;

typedef struct Renderer Renderer;

// surface is what window_surface returns: the layer the Metal backend draws
// to. The OpenGL backend ignores it and needs a current OpenGL 3.3 context.
// Returns NULL (after logging why) if there is no GPU to draw with or the
// shaders fail to build.
// A process has one renderer per window. What they draw with is shared: the textures of
// gfx_texture_new, whose handles any of them draws, and the glyph atlases.
Renderer *gfx_new(void *surface);
void gfx_free(Renderer *r);

void gfx_begin(Renderer *r, int width, int height, Color clear);
void gfx_rect(Renderer *r, RectF rect, Color fill);
void gfx_rect_styled(Renderer *r, RectF rect, Color fill, f32 radius, f32 border_width,
                     Color border);
// Every radius given to gfx_rect_styled is multiplied by this (1 at first):
// 0 makes all corners square.
void gfx_set_radius_scale(Renderer *r, f32 scale);
// A straight line from (x0, y0) to (x1, y1), `width` pixels wide, with round ends, its
// edges antialiased.
void gfx_line(Renderer *r, f32 x0, f32 y0, f32 x1, f32 y1, f32 width, Color color);
// A filled triangle. `smooth_edges` has a bit for each edge that is antialiased: 1 for a to b,
// 2 for b to c, 4 for c to a. The others end where the centres of pixels do, so that two
// triangles sharing such an edge leave neither a seam nor an overlap between them: a shape
// cut into triangles smooths only its outline.
void gfx_triangle(Renderer *r, f32 ax, f32 ay, f32 bx, f32 by, f32 cx, f32 cy, Color color,
                  u32 smooth_edges);
// Draws a w x h region of the atlas whose top-left texel is (u, v) at (x, y).
// Mask glyphs are tinted; color glyphs (emoji) keep their own colors.
void gfx_glyph(Renderer *r, f32 x, f32 y, f32 w, f32 h, f32 u, f32 v, Color tint, bool color);
// An image of its own, outside the atlas: RGBA with premultiplied alpha. The
// result is 0 when it is too large for the GPU.
u32 gfx_texture_new(Renderer *r, const u8 *rgba, int width, int height);
void gfx_texture_free(Renderer *r, u32 texture);
// Draws a whole texture into a rectangle: smooth when reduced, with sharp
// pixels when enlarged.
void gfx_image(Renderer *r, u32 texture, RectF rect);
// Restricts drawing to a rectangle; NULL removes the restriction.
void gfx_clip(Renderer *r, const RectF *rect);
// Uploads rows [y0, y1) of the RGBA atlas image (premultiplied alpha), and makes it the atlas
// the renderer's glyphs are drawn from. An atlas is known by where its pixels are: the
// renderers of every window share its texture, so the rows are uploaded once, by whichever
// window draws first, and gfx_atlas_forget is called before the pixels are freed.
void gfx_atlas_update(Renderer *r, const u8 *rgba, int width, int height, int y0, int y1);
void gfx_atlas_forget(const u8 *rgba);
// Submits everything queued since gfx_begin.
void gfx_end(Renderer *r);
// Shows the frame gfx_end submitted. Metal owns its swap chain: the frame goes
// to the display here, and this is where a frame waits for the display when
// vsync is on. With OpenGL the window does both in window_swap, and this does
// nothing. Call both, this one first.
void gfx_present(Renderer *r);
// gfx_present for a frame drawn while the person drags the window's edge: the frame reaches
// the display together with the window's new size, so the two never show out of step. Slower
// than gfx_present (it waits for the GPU to take the frame), so only for those frames. With
// OpenGL, the same as gfx_present.
void gfx_present_resizing(Renderer *r);

// Blocks until the GPU has finished everything submitted (for honest timings).
void gfx_finish(Renderer *r);

GfxStats gfx_stats(const Renderer *r);
// Reads back the frame gfx_end submitted as RGBA, top row first. out holds
// width*height*4 bytes.
void gfx_read_pixels(Renderer *r, u8 *out);
// Screen recording: copies the rectangle (x, y, w, h) of the frame gfx_end submitted into a
// buffer the renderer keeps, without waiting for the GPU to draw it; the buffer is reused from
// one capture to the next. One capture is pending at a time: a new one replaces the last.
void gfx_capture(Renderer *r, int x, int y, int w, int h);
// The pixels of the pending capture, in BGRA, top row first: (*w) * (*h) * 4 bytes into out,
// which holds cap. Waits for the GPU only if it has not drawn that frame yet, which, read
// one frame later, it has. False when there is none, or it does not fit.
bool gfx_capture_read(Renderer *r, u8 *out, usize cap, int *w, int *h);

#endif
