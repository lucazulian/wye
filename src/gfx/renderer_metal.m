// The Metal backend of gfx.h, for macOS. The only file that includes Metal.
//
// A frame is drawn into a texture of the renderer's own, and copied to the
// window's layer in gfx_present. Asking the layer for its next drawable is
// what waits for the display, so keeping it out of gfx_end keeps that wait
// out of the time a frame is measured to take, as a buffer swap is with
// OpenGL; and a screenshot reads the frame back from that texture.
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/CATransaction.h>

// Foundation has its own MIN and MAX; Wye's are the same.
#undef MIN
#undef MAX
#include "gfx/batch.h"

#include <stdio.h>
#include <stdlib.h>

// The same three shaders as the OpenGL backend, in Metal's language. Each draws
// a quad of four vertices made from the vertex number, once per instance.
static NSString *const k_shaders =
    @"#include <metal_stdlib>\n"
     "using namespace metal;\n"
     "struct Instance { float4 rect; float4 a; float4 b; float4 c; };\n"
     "struct Uniforms { float2 viewport; float2 atlas_size; };\n"
     "static float2 corner(uint vid) { return float2(vid & 1, (vid >> 1) & 1); }\n"
     "static float4 to_clip(float2 px, float2 viewport) {\n"
     "    float2 ndc = px / viewport * 2.0 - 1.0;\n"
     "    return float4(ndc.x, -ndc.y, 0.0, 1.0);\n"
     "}\n"
     "\n"
     "struct RectVaryings {\n"
     "    float4 position [[position]];\n"
     "    float2 pos;\n"
     "    float2 half_size [[flat]];\n"
     "    float4 fill [[flat]];\n"
     "    float4 border [[flat]];\n"
     "    float2 params [[flat]];\n"
     "};\n"
     "// Rectangle: the quad is grown by one pixel so the antialiased edge fits.\n"
     "vertex RectVaryings rect_vs(uint vid [[vertex_id]], uint iid [[instance_id]],\n"
     "                            const device Instance *instances [[buffer(0)]],\n"
     "                            constant Uniforms &u [[buffer(1)]]) {\n"
     "    Instance in = instances[iid];\n"
     "    float2 size = in.rect.zw + 2.0;\n"
     "    float2 c = corner(vid);\n"
     "    RectVaryings out;\n"
     "    out.pos = (c - 0.5) * size;\n"
     "    out.half_size = in.rect.zw * 0.5;\n"
     "    out.fill = in.a;\n"
     "    out.border = in.b;\n"
     "    out.params = in.c.xy;\n"
     "    out.position = to_clip(in.rect.xy - 1.0 + c * size, u.viewport);\n"
     "    return out;\n"
     "}\n"
     "// Signed distance to a box with rounded corners (Inigo Quilez).\n"
     "static float sd_round_box(float2 p, float2 b, float r) {\n"
     "    float2 q = abs(p) - b + r;\n"
     "    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
     "}\n"
     "fragment float4 rect_fs(RectVaryings in [[stage_in]]) {\n"
     "    float radius = min(in.params.x, min(in.half_size.x, in.half_size.y));\n"
     "    float d = sd_round_box(in.pos, in.half_size, radius);\n"
     "    float coverage = clamp(0.5 - d, 0.0, 1.0);\n"
     "    float4 color = in.fill;\n"
     "    if (in.params.y > 0.0) {\n"
     "        float inside = clamp(0.5 - (d + in.params.y), 0.0, 1.0);\n"
     "        color = mix(in.border, in.fill, inside);\n"
     "    }\n"
     "    return float4(color.rgb * color.a, color.a) * coverage;\n"
     "}\n"
     "\n"
     "struct ShapeVaryings {\n"
     "    float4 position [[position]];\n"
     "    float2 pos;\n"
     "    float4 p01 [[flat]];\n"
     "    float4 p2 [[flat]];\n"
     "    float4 color [[flat]];\n"
     "    float edges [[flat]];\n"
     "};\n"
     "// Line or triangle: the quad is the box around the points, grown so that the\n"
     "// antialiased edge, and half the width of a line, fit.\n"
     "vertex ShapeVaryings shape_vs(uint vid [[vertex_id]], uint iid [[instance_id]],\n"
     "                              const device Instance *instances [[buffer(0)]],\n"
     "                              constant Uniforms &u [[buffer(1)]]) {\n"
     "    Instance in = instances[iid];\n"
     "    bool tri = in.a.w > 0.5;\n"
     "    float2 lo = min(in.rect.xy, in.rect.zw), hi = max(in.rect.xy, in.rect.zw);\n"
     "    if (tri) { lo = min(lo, in.a.xy); hi = max(hi, in.a.xy); }\n"
     "    float grow = tri ? 1.0 : in.a.z * 0.5 + 1.0;\n"
     "    ShapeVaryings out;\n"
     "    out.pos = mix(lo - grow, hi + grow, corner(vid));\n"
     "    out.p01 = in.rect;\n"
     "    out.p2 = in.a;\n"
     "    out.color = in.b;\n"
     "    out.edges = in.c.x;\n"
     "    out.position = to_clip(out.pos, u.viewport);\n"
     "    return out;\n"
     "}\n"
     "// How far p is inside the edge from a to b, in pixels, for a triangle turning way o.\n"
     "static float inside(float2 p, float2 a, float2 b, float o) {\n"
     "    float2 d = b - a;\n"
     "    return o * (d.x * (p.y - a.y) - d.y * (p.x - a.x)) / max(length(d), 1e-4);\n"
     "}\n"
     "static float side(float d, bool smooth_edge) {\n"
     "    // A hard edge is shared with the next triangle of a fan; computed from either side, a\n"
     "    // pixel on it can be a rounding error outside both, so the edge reaches a little out.\n"
     "    return smooth_edge ? clamp(d + 0.5, 0.0, 1.0) : (d >= -0.02 ? 1.0 : 0.0);\n"
     "}\n"
     "fragment float4 shape_fs(ShapeVaryings in [[stage_in]]) {\n"
     "    float2 p0 = in.p01.xy, p1 = in.p01.zw;\n"
     "    float coverage;\n"
     "    if (in.p2.w < 0.5) {\n"
     "        float2 d = p1 - p0;\n"
     "        float t = clamp(dot(in.pos - p0, d) / max(dot(d, d), 1e-4), 0.0, 1.0);\n"
     "        coverage = clamp(0.5 - (length(in.pos - p0 - d * t) - in.p2.z * 0.5), 0.0, 1.0);\n"
     "    } else {\n"
     "        float2 p2 = in.p2.xy;\n"
     "        float o = (p1.x - p0.x) * (p2.y - p0.y) - (p1.y - p0.y) * (p2.x - p0.x) < 0.0 ? -1.0 "
     ": 1.0;\n"
     "        int e = int(in.edges + 0.5);\n"
     "        coverage = side(inside(in.pos, p0, p1, o), (e & 1) != 0) *\n"
     "                   side(inside(in.pos, p1, p2, o), (e & 2) != 0) *\n"
     "                   side(inside(in.pos, p2, p0, o), (e & 4) != 0);\n"
     "    }\n"
     "    return float4(in.color.rgb * in.color.a, in.color.a) * coverage;\n"
     "}\n"
     "\n"
     "struct GlyphVaryings {\n"
     "    float4 position [[position]];\n"
     "    float2 uv;\n"
     "    float4 tint [[flat]];\n"
     "    float is_color [[flat]];\n"
     "};\n"
     "vertex GlyphVaryings glyph_vs(uint vid [[vertex_id]], uint iid [[instance_id]],\n"
     "                              const device Instance *instances [[buffer(0)]],\n"
     "                              constant Uniforms &u [[buffer(1)]]) {\n"
     "    Instance in = instances[iid];\n"
     "    float2 c = corner(vid);\n"
     "    GlyphVaryings out;\n"
     "    out.uv = (in.a.xy + c * in.a.zw) / u.atlas_size;\n"
     "    out.tint = in.b;\n"
     "    out.is_color = in.c.x;\n"
     "    out.position = to_clip(in.rect.xy + c * in.rect.zw, u.viewport);\n"
     "    return out;\n"
     "}\n"
     "fragment float4 glyph_fs(GlyphVaryings in [[stage_in]],\n"
     "                         texture2d<float> atlas [[texture(0)]],\n"
     "                         sampler atlas_sampler [[sampler(0)]]) {\n"
     "    float4 texel = atlas.sample(atlas_sampler, in.uv);\n"
     "    float4 mask = float4(in.tint.rgb, 1.0) * (in.tint.a * texel.a);\n"
     "    float4 colored = texel * in.tint.a;\n"
     "    return mix(mask, colored, in.is_color);\n"
     "}\n";

typedef struct Uniforms {
    f32 viewport[2];
    f32 atlas_size[2];
} Uniforms;

// The GPU may still be reading a frame's instances while the next frame is
// being filled in, so each frame in flight has a buffer of its own.
enum { FRAMES_IN_FLIGHT = 3 };

// No blending in a color space: colors are blended as the numbers the themes
// give, like the OpenGL backend does.
static const MTLPixelFormat k_target_format = MTLPixelFormatBGRA8Unorm;
// What every Mac's GPU takes for a 2D texture.
enum { MAX_TEXTURE_SIZE = 16384 };

// What every renderer of the process shares: a picture or a glyph atlas is uploaded once
// and drawn in any window. The atlases are told apart by where their pixels are, which
// stays the same for as long as the font sets that fill one live (gfx_atlas_forget ends it).
enum { MAX_ATLASES = 16 };
static struct {
    u32 renderers;
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    id<MTLRenderPipelineState> pipes[BATCH_KINDS];
    id<MTLSamplerState> atlas_sampler, image_sampler;
    NSMutableArray *textures;
    const u8 *atlas_pixels[MAX_ATLASES];
    id<MTLTexture> atlas[MAX_ATLASES];
} g_shared;

struct Renderer {
    DrawList list;
    CAMetalLayer *layer;
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    id<MTLRenderPipelineState> pipes[BATCH_KINDS];
    id<MTLSamplerState> atlas_sampler, image_sampler;
    id<MTLTexture> atlas; // the one this frame's glyphs are in
    int atlas_w, atlas_h;
    id<MTLTexture> target; // the frame, the size of the framebuffer
    // Textures of gfx_texture_new: handle - 1 is the index, NSNull marks a free one.
    NSMutableArray *textures;
    id<MTLBuffer> instances[FRAMES_IN_FLIGHT];
    dispatch_semaphore_t in_flight;
    u32 frame;
    id<MTLCommandBuffer> last; // the latest submitted
    Color clear;
    Color shown_background; // the layer's background color, set from the clear color
    // Screen recording's capture: a buffer both sides share, and the copy into it.
    id<MTLBuffer> capture;
    id<MTLCommandBuffer> capture_commands;
    int capture_w, capture_h;
};

static id<MTLRenderPipelineState> pipeline_new(Renderer *r, id<MTLLibrary> library, NSString *vs,
                                               NSString *fs) {
    MTLRenderPipelineDescriptor *desc = [MTLRenderPipelineDescriptor new];
    desc.vertexFunction = [library newFunctionWithName:vs];
    desc.fragmentFunction = [library newFunctionWithName:fs];
    MTLRenderPipelineColorAttachmentDescriptor *color = desc.colorAttachments[0];
    color.pixelFormat = k_target_format;
    color.blendingEnabled = YES; // premultiplied alpha
    color.sourceRGBBlendFactor = MTLBlendFactorOne;
    color.sourceAlphaBlendFactor = MTLBlendFactorOne;
    color.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    color.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    NSError *error = nil;
    id<MTLRenderPipelineState> state = [r->device newRenderPipelineStateWithDescriptor:desc
                                                                                 error:&error];
    if (!state)
        fprintf(stderr, "wye: cannot build a Metal pipeline: %s\n",
                error.localizedDescription.UTF8String);
    return state;
}

static id<MTLSamplerState> sampler_new(Renderer *r, bool smooth_when_reduced) {
    MTLSamplerDescriptor *desc = [MTLSamplerDescriptor new];
    desc.magFilter = MTLSamplerMinMagFilterNearest;
    desc.minFilter =
        smooth_when_reduced ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    desc.mipFilter =
        smooth_when_reduced ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNotMipmapped;
    desc.sAddressMode = MTLSamplerAddressModeClampToEdge;
    desc.tAddressMode = MTLSamplerAddressModeClampToEdge;
    return [r->device newSamplerStateWithDescriptor:desc];
}

static bool renderer_init(Renderer *r, void *surface) {
    if (!surface) {
        fprintf(stderr, "wye: the window has no Metal layer to draw to\n");
        return false;
    }
    r->layer = (__bridge CAMetalLayer *)surface;
    r->device = g_shared.device ? g_shared.device : MTLCreateSystemDefaultDevice();
    if (!r->device) {
        fprintf(stderr, "wye: this machine has no GPU that Metal can use\n");
        return false;
    }
    r->layer.device = r->device;
    r->layer.pixelFormat = k_target_format;
    // The frame is copied into the drawable, which a drawable made only to be
    // rendered to does not allow.
    r->layer.framebufferOnly = NO;
    // Theme colors are sRGB; without a color space the display would take
    // them as its own, and show them too vivid on a wide-gamut one.
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    r->layer.colorspace = srgb;
    CGColorSpaceRelease(srgb);
    // When the window grows before a frame of the new size is drawn, the layer
    // would stretch the last frame to fill it, text and all. Kept at its size in
    // the top left corner, it stays sharp, and the layer's background, the
    // theme's, fills the rest.
    r->layer.contentsGravity = kCAGravityTopLeft;
    r->shown_background.a = -1; // no color set yet

    r->in_flight = dispatch_semaphore_create(FRAMES_IN_FLIGHT);
    if (g_shared.renderers) {
        // A later window: everything but its layer and its frame is the first one's.
        r->queue = g_shared.queue;
        for (int i = 0; i < BATCH_KINDS; i++) r->pipes[i] = g_shared.pipes[i];
        r->atlas_sampler = g_shared.atlas_sampler;
        r->image_sampler = g_shared.image_sampler;
        r->textures = g_shared.textures;
        g_shared.renderers++;
        return true;
    }
    r->queue = [r->device newCommandQueue];
    NSError *error = nil;
    id<MTLLibrary> library = [r->device newLibraryWithSource:k_shaders options:nil error:&error];
    if (!library) {
        fprintf(stderr, "wye: shader compile error:\n%s\n", error.localizedDescription.UTF8String);
        return false;
    }
    r->pipes[BATCH_RECT] = pipeline_new(r, library, @"rect_vs", @"rect_fs");
    r->pipes[BATCH_GLYPH] = pipeline_new(r, library, @"glyph_vs", @"glyph_fs");
    r->pipes[BATCH_SHAPE] = pipeline_new(r, library, @"shape_vs", @"shape_fs");
    if (!r->pipes[BATCH_RECT] || !r->pipes[BATCH_GLYPH] || !r->pipes[BATCH_SHAPE]) return false;
    r->atlas_sampler = sampler_new(r, false);
    r->image_sampler = sampler_new(r, true);
    r->textures = [NSMutableArray new];
    if (!r->queue || !r->atlas_sampler || !r->image_sampler) return false;
    g_shared.device = r->device;
    g_shared.queue = r->queue;
    for (int i = 0; i < BATCH_KINDS; i++) g_shared.pipes[i] = r->pipes[i];
    g_shared.atlas_sampler = r->atlas_sampler;
    g_shared.image_sampler = r->image_sampler;
    g_shared.textures = r->textures;
    g_shared.renderers = 1;
    return true;
}

// The last renderer lets go of what they shared.
static void shared_release(void) {
    if (!g_shared.renderers || --g_shared.renderers) return;
    g_shared.device = nil;
    g_shared.queue = nil;
    for (int i = 0; i < BATCH_KINDS; i++) g_shared.pipes[i] = nil;
    g_shared.atlas_sampler = g_shared.image_sampler = nil;
    g_shared.textures = nil;
    for (int i = 0; i < MAX_ATLASES; i++) {
        g_shared.atlas[i] = nil;
        g_shared.atlas_pixels[i] = NULL;
    }
}

// Releases every object the renderer holds, then the renderer.
static void renderer_release(Renderer *r) {
    // One that was counted among those sharing has its queue from them.
    if (r->queue && r->queue == g_shared.queue) shared_release();
    draw_list_free(&r->list);
    *r = (Renderer){0};
    free(r);
}

Renderer *gfx_new(void *surface) {
    @autoreleasepool {
        Renderer *r = calloc(1, sizeof *r);
        ASSERT(r);
        if (!renderer_init(r, surface)) {
            renderer_release(r);
            return NULL;
        }
        return r;
    }
}

void gfx_free(Renderer *r) {
    if (!r) return;
    @autoreleasepool {
        // A semaphore must be back at its first value when it is destroyed:
        // wait for every frame in flight to be given back.
        for (int i = 0; i < FRAMES_IN_FLIGHT; i++)
            dispatch_semaphore_wait(r->in_flight, DISPATCH_TIME_FOREVER);
        for (int i = 0; i < FRAMES_IN_FLIGHT; i++) dispatch_semaphore_signal(r->in_flight);
        renderer_release(r);
    }
}

DrawList *gfx_draw_list(Renderer *r) {
    return &r->list;
}

void gfx_begin(Renderer *r, int width, int height, Color clear) {
    draw_list_begin(&r->list, width, height);
    r->clear = clear;
}

// The texture a frame is drawn into, remade when the framebuffer changes size.
// False when there is nothing to draw to (a window of no size).
static bool ensure_target(Renderer *r) {
    int width = r->list.width, height = r->list.height;
    if (width <= 0 || height <= 0 || width > MAX_TEXTURE_SIZE || height > MAX_TEXTURE_SIZE)
        return false;
    if (r->target && (int)r->target.width == width && (int)r->target.height == height) return true;
    MTLTextureDescriptor *desc =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:k_target_format
                                                           width:(NSUInteger)width
                                                          height:(NSUInteger)height
                                                       mipmapped:NO];
    desc.usage = MTLTextureUsageRenderTarget;
    r->target = [r->device newTextureWithDescriptor:desc];
    return r->target != nil;
}

// Copies this frame's instances to the GPU, rectangles first, and says where
// each kind starts. Nil when there are none.
static id<MTLBuffer> upload_instances(Renderer *r, u32 slot, usize offsets[BATCH_KINDS]) {
    usize total = 0;
    for (int i = 0; i < BATCH_KINDS; i++) {
        offsets[i] = total;
        total += r->list.instances[i].len * sizeof(Instance);
    }
    if (total == 0) return nil;
    id<MTLBuffer> buffer = r->instances[slot];
    if (!buffer || buffer.length < total) {
        usize cap = 64 * 1024;
        while (cap < total) cap *= 2;
        buffer = [r->device newBufferWithLength:cap options:MTLResourceStorageModeShared];
        r->instances[slot] = buffer;
        if (!buffer) return nil;
    }
    for (int i = 0; i < BATCH_KINDS; i++) {
        usize size = r->list.instances[i].len * sizeof(Instance);
        if (size) memcpy((u8 *)buffer.contents + offsets[i], r->list.instances[i].items, size);
    }
    return buffer;
}

// A batch's clip rectangle in whole pixels, cut to the frame, which Metal
// insists on. It is rounded as the OpenGL backend rounds it, measuring from
// the bottom edge, so that both draw the same pixels. False when nothing is
// left to draw.
static bool batch_scissor(const DrawList *list, const Batch *b, MTLScissorRect *out) {
    i64 x0 = 0, y0 = 0, x1 = list->width, y1 = list->height;
    if (b->clipped) {
        i64 x = (i64)b->clip.x;
        i64 bottom = (i64)((f32)list->height - b->clip.y - b->clip.h);
        i64 w = (i64)MAX(b->clip.w, 0), h = (i64)MAX(b->clip.h, 0);
        i64 top = (i64)list->height - bottom - h;
        x0 = MAX(x, 0);
        y0 = MAX(top, 0);
        x1 = MIN(x + w, x1);
        y1 = MIN(top + h, y1);
    }
    if (x1 <= x0 || y1 <= y0) return false;
    *out = (MTLScissorRect){(NSUInteger)x0, (NSUInteger)y0, (NSUInteger)(x1 - x0),
                            (NSUInteger)(y1 - y0)};
    return true;
}

static id<MTLTexture> texture_for(Renderer *r, u32 handle) {
    if (handle == 0) return r->atlas;
    if (handle > r->textures.count) return nil;
    id texture = r->textures[handle - 1];
    return texture == [NSNull null] ? nil : texture;
}

void gfx_end(Renderer *r) {
    @autoreleasepool {
        DrawList *list = &r->list;
        if (!ensure_target(r)) return;
        dispatch_semaphore_wait(r->in_flight, DISPATCH_TIME_FOREVER);
        u32 slot = r->frame++ % FRAMES_IN_FLIGHT;
        usize offsets[BATCH_KINDS];
        id<MTLBuffer> instances = upload_instances(r, slot, offsets);

        id<MTLCommandBuffer> commands = [r->queue commandBuffer];
        MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = r->target;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        pass.colorAttachments[0].clearColor =
            MTLClearColorMake(r->clear.r, r->clear.g, r->clear.b, 1.0);
        id<MTLRenderCommandEncoder> enc = [commands renderCommandEncoderWithDescriptor:pass];
        [enc setFragmentSamplerState:r->atlas_sampler atIndex:0];

        for (usize i = 0; instances && i < list->batches.len; i++) {
            const Batch *b = &list->batches.items[i];
            MTLScissorRect scissor;
            if (!batch_scissor(list, b, &scissor)) continue;
            Uniforms uniforms = {{(f32)list->width, (f32)list->height}, {1, 1}};
            if (b->kind == BATCH_GLYPH) {
                id<MTLTexture> texture = texture_for(r, b->texture);
                if (!texture) continue; // freed since it was queued, or no atlas yet
                [enc setFragmentTexture:texture atIndex:0];
                [enc setFragmentSamplerState:b->texture ? r->image_sampler : r->atlas_sampler
                                     atIndex:0];
                // A texture's coordinates run from 0 to 1, the atlas's are texels.
                if (!b->texture) {
                    uniforms.atlas_size[0] = (f32)MAX(r->atlas_w, 1);
                    uniforms.atlas_size[1] = (f32)MAX(r->atlas_h, 1);
                }
            }
            [enc setScissorRect:scissor];
            [enc setRenderPipelineState:r->pipes[b->kind]];
            // The shader counts instances from zero: start the buffer at the batch.
            [enc setVertexBuffer:instances
                          offset:offsets[b->kind] + (usize)b->first * sizeof(Instance)
                         atIndex:0];
            [enc setVertexBytes:&uniforms length:sizeof uniforms atIndex:1];
            [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip
                    vertexStart:0
                    vertexCount:4
                  instanceCount:b->count];
            list->stats.draw_calls++;
        }
        [enc endEncoding];
        dispatch_semaphore_t in_flight = r->in_flight;
        [commands addCompletedHandler:^(id<MTLCommandBuffer> done) {
          UNUSED(done);
          dispatch_semaphore_signal(in_flight);
        }];
        [commands commit];
        r->last = commands;
    }
}

// The layer's own background, seen where the window has grown past the last
// frame. Set without the fade Core Animation gives a change of property.
static void set_layer_background(Renderer *r) {
    Color c = r->clear;
    Color was = r->shown_background;
    if (c.r == was.r && c.g == was.g && c.b == was.b && c.a == was.a) return;
    r->shown_background = c;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    CGColorRef color = CGColorCreateSRGB(c.r, c.g, c.b, c.a);
    r->layer.backgroundColor = color;
    CGColorRelease(color);
    [CATransaction commit];
}

// with_window: the frame is shown in the same Core Animation transaction as
// the window's change of size, which needs it scheduled on the GPU first.
static void present(Renderer *r, bool with_window) {
    @autoreleasepool {
        if (!r->target || !r->last) return;
        set_layer_background(r);
        CGSize size = CGSizeMake((CGFloat)r->target.width, (CGFloat)r->target.height);
        if (!CGSizeEqualToSize(r->layer.drawableSize, size)) r->layer.drawableSize = size;
        // Waits for a drawable to come back from the display when every one is in use.
        id<CAMetalDrawable> drawable = [r->layer nextDrawable];
        if (!drawable) return;
        id<MTLTexture> to = drawable.texture;
        id<MTLCommandBuffer> commands = [r->queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
        [blit copyFromTexture:r->target
                  sourceSlice:0
                  sourceLevel:0
                 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:MTLSizeMake(MIN(r->target.width, to.width),
                                          MIN(r->target.height, to.height), 1)
                    toTexture:to
             destinationSlice:0
             destinationLevel:0
            destinationOrigin:MTLOriginMake(0, 0, 0)];
        [blit endEncoding];
        if (with_window) {
            r->layer.presentsWithTransaction = YES;
            [commands commit];
            [commands waitUntilScheduled];
            [drawable present];
            r->layer.presentsWithTransaction = NO;
        } else {
            [commands presentDrawable:drawable];
            [commands commit];
        }
        r->last = commands;
    }
}

void gfx_present(Renderer *r) {
    present(r, false);
}

void gfx_present_resizing(Renderer *r) {
    present(r, true);
}

void gfx_finish(Renderer *r) {
    [r->last waitUntilCompleted];
}

u32 gfx_texture_new(Renderer *r, const u8 *rgba, int width, int height) {
    if (width <= 0 || height <= 0 || width > MAX_TEXTURE_SIZE || height > MAX_TEXTURE_SIZE)
        return 0;
    @autoreleasepool {
        MTLTextureDescriptor *desc =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                               width:(NSUInteger)width
                                                              height:(NSUInteger)height
                                                           mipmapped:YES];
        // Making the smaller levels renders into them.
        desc.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
        id<MTLTexture> texture = [r->device newTextureWithDescriptor:desc];
        if (!texture) return 0;
        [texture replaceRegion:MTLRegionMake2D(0, 0, (NSUInteger)width, (NSUInteger)height)
                   mipmapLevel:0
                     withBytes:rgba
                   bytesPerRow:(NSUInteger)width * 4];
        if (texture.mipmapLevelCount > 1) {
            id<MTLCommandBuffer> commands = [r->queue commandBuffer];
            id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
            [blit generateMipmapsForTexture:texture];
            [blit endEncoding];
            [commands commit];
        }
        NSUInteger slot = [r->textures indexOfObjectIdenticalTo:[NSNull null]];
        if (slot == NSNotFound) {
            [r->textures addObject:texture];
            return (u32)r->textures.count;
        }
        r->textures[slot] = texture;
        return (u32)slot + 1;
    }
}

void gfx_texture_free(Renderer *r, u32 texture) {
    // A frame in flight that draws it keeps it alive until it is done.
    if (texture && texture <= r->textures.count) r->textures[texture - 1] = [NSNull null];
}

void gfx_atlas_update(Renderer *r, const u8 *rgba, int width, int height, int y0, int y1) {
    if (width <= 0 || height <= 0 || width > MAX_TEXTURE_SIZE || height > MAX_TEXTURE_SIZE) return;
    @autoreleasepool {
        int slot = -1;
        for (int i = 0; i < MAX_ATLASES && slot < 0; i++)
            if (g_shared.atlas_pixels[i] == rgba) slot = i;
        for (int i = 0; i < MAX_ATLASES && slot < 0; i++)
            if (!g_shared.atlas_pixels[i]) slot = i;
        if (slot < 0) return; // more atlases than there are sizes of text on screens
        id<MTLTexture> atlas = g_shared.atlas_pixels[slot] ? g_shared.atlas[slot] : nil;
        if (!atlas || width != (int)atlas.width || height != (int)atlas.height) {
            MTLTextureDescriptor *desc =
                [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                   width:(NSUInteger)width
                                                                  height:(NSUInteger)height
                                                               mipmapped:NO];
            atlas = [r->device newTextureWithDescriptor:desc];
            g_shared.atlas[slot] = atlas;
            g_shared.atlas_pixels[slot] = atlas ? rgba : NULL;
            y0 = 0;
            y1 = height;
        }
        r->atlas = atlas;
        r->atlas_w = width;
        r->atlas_h = height;
        if (y1 <= y0 || !atlas) return;
        [r->atlas replaceRegion:MTLRegionMake2D(0, (NSUInteger)y0, (NSUInteger)width,
                                                (NSUInteger)(y1 - y0))
                    mipmapLevel:0
                      withBytes:rgba + (usize)y0 * (usize)width * 4
                    bytesPerRow:(NSUInteger)width * 4];
    }
}

void gfx_atlas_forget(const u8 *rgba) {
    for (int i = 0; i < MAX_ATLASES; i++)
        if (g_shared.atlas_pixels[i] == rgba) {
            g_shared.atlas_pixels[i] = NULL;
            g_shared.atlas[i] = nil;
        }
}

void gfx_capture(Renderer *r, int x, int y, int w, int h) {
    r->capture_commands = nil;
    if (!r->target || w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > (int)r->target.width ||
        y + h > (int)r->target.height)
        return;
    @autoreleasepool {
        NSUInteger row = (NSUInteger)w * 4, size = row * (NSUInteger)h;
        if (!r->capture || r->capture.length < size) {
            r->capture = [r->device newBufferWithLength:size options:MTLResourceStorageModeShared];
            if (!r->capture) return;
        }
        // After the frame's own commands, which run first: no wait here.
        id<MTLCommandBuffer> commands = [r->queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
        [blit copyFromTexture:r->target
                         sourceSlice:0
                         sourceLevel:0
                        sourceOrigin:MTLOriginMake((NSUInteger)x, (NSUInteger)y, 0)
                          sourceSize:MTLSizeMake((NSUInteger)w, (NSUInteger)h, 1)
                            toBuffer:r->capture
                   destinationOffset:0
              destinationBytesPerRow:row
            destinationBytesPerImage:size];
        [blit endEncoding];
        [commands commit];
        r->capture_commands = commands;
        r->capture_w = w;
        r->capture_h = h;
    }
}

bool gfx_capture_read(Renderer *r, u8 *out, usize cap, int *w, int *h) {
    if (!r->capture_commands) return false;
    usize size = (usize)r->capture_w * (usize)r->capture_h * 4;
    bool ok = size <= cap;
    if (ok) {
        [r->capture_commands waitUntilCompleted]; // done long ago, one frame later
        ok = r->capture_commands.status == MTLCommandBufferStatusCompleted;
        if (ok) memcpy(out, r->capture.contents, size); // the frame is BGRA already
        *w = r->capture_w;
        *h = r->capture_h;
    }
    r->capture_commands = nil;
    return ok;
}

void gfx_read_pixels(Renderer *r, u8 *out) {
    int width = r->list.width, height = r->list.height;
    @autoreleasepool {
        if (!r->target || (int)r->target.width != width || (int)r->target.height != height) {
            memset(out, 0, (usize)width * (usize)height * 4);
            return;
        }
        // The texture may live in memory only the GPU reaches: have the GPU
        // copy it into a buffer both sides share. Commands run in the order
        // they were committed, so the frame is drawn by then.
        NSUInteger row = (NSUInteger)width * 4, size = row * (NSUInteger)height;
        id<MTLBuffer> buffer = [r->device newBufferWithLength:size
                                                      options:MTLResourceStorageModeShared];
        if (!buffer) {
            memset(out, 0, size);
            return;
        }
        id<MTLCommandBuffer> commands = [r->queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
        [blit copyFromTexture:r->target
                         sourceSlice:0
                         sourceLevel:0
                        sourceOrigin:MTLOriginMake(0, 0, 0)
                          sourceSize:MTLSizeMake((NSUInteger)width, (NSUInteger)height, 1)
                            toBuffer:buffer
                   destinationOffset:0
              destinationBytesPerRow:row
            destinationBytesPerImage:size];
        [blit endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        memcpy(out, buffer.contents, size);
    }
    // The frame is BGRA.
    for (usize i = 0, n = (usize)width * (usize)height; i < n; i++) {
        u8 blue = out[i * 4];
        out[i * 4] = out[i * 4 + 2];
        out[i * 4 + 2] = blue;
    }
}
