#include "gfx/batch.h"

#include <string.h>

void draw_list_begin(DrawList *list, int width, int height) {
    list->width = width;
    list->height = height;
    list->clipped = false;
    list->texture = 0;
    list->stats = (GfxStats){0};
    array_clear(&list->batches);
    for (int i = 0; i < BATCH_KINDS; i++) array_clear(&list->instances[i]);
}

void draw_list_free(DrawList *list) {
    array_free(&list->batches);
    for (int i = 0; i < BATCH_KINDS; i++) array_free(&list->instances[i]);
}

static bool same_clip(const DrawList *list, const Batch *b) {
    if (b->clipped != list->clipped) return false;
    return !b->clipped || memcmp(&b->clip, &list->clip, sizeof(RectF)) == 0;
}

static void push_instance(DrawList *list, BatchKind kind, Instance inst) {
    Batch *last = list->batches.len ? &array_last(&list->batches) : NULL;
    if (!last || last->kind != kind || !same_clip(list, last) || last->texture != list->texture) {
        Batch b = {.kind = kind,
                   .first = (u32)list->instances[kind].len,
                   .clipped = list->clipped,
                   .clip = list->clip,
                   .texture = list->texture};
        array_push(&list->batches, b);
        last = &array_last(&list->batches);
    }
    array_push(&list->instances[kind], inst);
    last->count++;
}

void gfx_rect_styled(Renderer *r, RectF rect, Color fill, f32 radius, f32 border_width,
                     Color border) {
    DrawList *list = gfx_draw_list(r);
    if (rect.w <= 0 || rect.h <= 0) return;
    if (list->radius_scale > 0) radius *= list->radius_scale - 1;
    Instance inst = {{rect.x, rect.y, rect.w, rect.h},
                     {fill.r, fill.g, fill.b, fill.a},
                     {border.r, border.g, border.b, border.a},
                     {radius, border_width, 0, 0}};
    push_instance(list, BATCH_RECT, inst);
    list->stats.rects++;
}

void gfx_set_radius_scale(Renderer *r, f32 scale) {
    // Stored plus one, so that zero means unset.
    gfx_draw_list(r)->radius_scale = MAX(scale, 0) + 1;
}

void gfx_rect(Renderer *r, RectF rect, Color fill) {
    gfx_rect_styled(r, rect, fill, 0, 0, fill);
}

void gfx_glyph(Renderer *r, f32 x, f32 y, f32 w, f32 h, f32 u, f32 v, Color tint, bool color) {
    DrawList *list = gfx_draw_list(r);
    Instance inst = {{x, y, w, h},
                     {u, v, w, h},
                     {tint.r, tint.g, tint.b, tint.a},
                     {color ? 1.0f : 0.0f, 0, 0, 0}};
    push_instance(list, BATCH_GLYPH, inst);
    list->stats.glyphs++;
}

void gfx_image(Renderer *r, u32 texture, RectF rect) {
    if (!texture) return;
    DrawList *list = gfx_draw_list(r);
    Instance inst = {{rect.x, rect.y, rect.w, rect.h}, {0, 0, 1, 1}, {1, 1, 1, 1}, {1, 0, 0, 0}};
    list->texture = texture;
    push_instance(list, BATCH_GLYPH, inst);
    list->texture = 0;
}

void gfx_clip(Renderer *r, const RectF *rect) {
    DrawList *list = gfx_draw_list(r);
    list->clipped = rect != NULL;
    if (rect) list->clip = *rect;
}

GfxStats gfx_stats(const Renderer *r) {
    // The list is only read; the accessor takes the renderer every other call has.
    return gfx_draw_list((Renderer *)r)->stats;
}
