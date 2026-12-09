// Tabs that show something instead of text to edit: image files here, and
// Markdown as it reads in markdown_view.c. Also the cache of decoded images.
#include "app/app.h"

#include "platform/os.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define MIN_ZOOM 0.1f
#define MAX_ZOOM 20.0f
#define IMAGE_MAX_BYTES MB(256)
#define UNUSED_NS 60000000000ull // an image nobody draws is dropped after a minute

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

bool preview_is_image(const char *path) {
    static const char *const kinds[] = {".png", ".jpg",  ".jpeg", ".gif",  ".webp", ".bmp",
                                        ".tif", ".tiff", ".ico",  ".heic", ".icns", ".avif"};
    const char *dot = strrchr(path, '.');
    for (usize i = 0; dot && i < ARRAY_LEN(kinds); i++) {
        usize n = strlen(kinds[i]), k = 0;
        while (k < n && (dot[k] | 32) == (kinds[i][k] | 32)) k++;
        if (k == n && !dot[n]) return true;
    }
    return false;
}

// --- images -------------------------------------------------------------------------

typedef struct ImageJob {
    App *app;
    char *path;
    u8 *pixels;
    int w, h;
} ImageJob;

static Image *find_image(App *app, const char *path) {
    for (usize i = 0; i < app->images.len; i++)
        if (!strcmp(app->images.items[i]->path, path)) return app->images.items[i];
    return NULL;
}

static void image_done(void *arg) {
    ImageJob *job = arg;
    Image *im = find_image(job->app, job->path);
    if (im) {
        u32 tex =
            job->pixels ? gfx_texture_new(job->app->renderer, job->pixels, job->w, job->h) : 0;
        gfx_texture_free(job->app->renderer, im->texture);
        im->texture = tex;
        im->w = tex ? job->w : 0;
        im->h = tex ? job->h : 0;
        im->state = tex ? IMAGE_READY : IMAGE_FAILED;
        job->app->image_revision++;
        job->app->dirty = true;
    }
    free(job->pixels);
    free(job->path);
    free(job);
}

static void image_work(void *arg) {
    ImageJob *job = arg;
    Arena *arena = arena_new(0);
    Str data;
    if (os_file_info(job->path).size <= IMAGE_MAX_BYTES && os_read_file(arena, job->path, &data))
        job->pixels = platform_decode_image(data, &job->w, &job->h);
    arena_free(arena);
    pool_post_main(job->app->pool, image_done, job);
}

static void load(App *app, Image *im) {
    FileInfo info = os_file_info(im->path);
    im->bytes = info.size;
    im->mtime_ns = info.mtime_ns;
    if (!info.exists || info.is_dir) {
        im->state = IMAGE_FAILED;
        return;
    }
    ImageJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    job->app = app;
    job->path = strdup(im->path);
    pool_submit(app->pool, image_work, job);
}

const Image *image_get(App *app, const char *path) {
    Image *im = find_image(app, path);
    if (!im) {
        im = calloc(1, sizeof *im);
        ASSERT(im);
        im->path = strdup(path);
        array_push(&app->images, im);
        load(app, im);
    }
    im->used_ns = app->now_ns;
    return im;
}

static void image_free(App *app, Image *im) {
    gfx_texture_free(app->renderer, im->texture);
    free(im->path);
    free(im);
}

void images_tick(App *app) {
    static u64 last;
    if (app->now_ns - last < 1000000000ull) return;
    last = app->now_ns;
    for (usize i = app->images.len; i-- > 0;) {
        Image *im = app->images.items[i];
        if (app->now_ns - im->used_ns > UNUSED_NS) {
            image_free(app, im);
            array_remove(&app->images, i);
        } else if (os_file_info(im->path).mtime_ns != im->mtime_ns) {
            load(app, im); // the old picture stays until the new one is ready
        }
    }
}

void images_shutdown(App *app) {
    for (usize i = 0; i < app->images.len; i++) image_free(app, app->images.items[i]);
    array_free(&app->images);
}

// --- the image viewer -----------------------------------------------------------------
// Opens at its real size, or reduced to fit. A picture's pixel is a point at
// 100%, as in a browser.

static f32 fit_zoom(const App *app, const Image *im, RectF area) {
    f32 room = px(app, 32);
    f32 x = (area.w - room) / ((f32)im->w * app->scale);
    f32 y = (area.h - room) / ((f32)im->h * app->scale);
    return CLAMP(MIN(x, y), 0.01f, 1.0f);
}

static f32 zoom_of(App *app, Tab *t, const Image *im, RectF area) {
    return t->zoom > 0 ? t->zoom : fit_zoom(app, im, area);
}

// Zooms keeping the point under (x, y) where it is.
static void zoom_at(App *app, Tab *t, f32 factor, f32 x, f32 y) {
    const Image *im = image_get(app, t->od->path);
    if (im->state != IMAGE_READY) return;
    RectF area = t->view.area;
    f32 old = zoom_of(app, t, im, area);
    t->zoom = CLAMP(old * factor, MIN(MIN_ZOOM, old), MAX_ZOOM);
    f32 k = t->zoom / old, cx = area.x + area.w * 0.5f, cy = area.y + area.h * 0.5f;
    t->pan_x = (x - cx) - ((x - cx) - t->pan_x) * k;
    t->pan_y = (y - cy) - ((y - cy) - t->pan_y) * k;
    app->dirty = true;
}

static void draw_message(App *app, RectF area, Str text) {
    FontMetrics m = fontset_metrics(app->fonts);
    f32 w = text_width(app->fonts, text);
    draw_text(app->renderer, app->fonts, text, roundf(area.x + (area.w - w) * 0.5f),
              roundf(area.y + area.h * 0.5f) + m.baseline, g_theme.dim, area.x, area.x + area.w);
}

static void draw_image_tab(App *app, Tab *t, RectF area) {
    const Image *im = image_get(app, t->od->path);
    if (im->state != IMAGE_READY) {
        draw_message(app, area,
                     im->state == IMAGE_LOADING ? S("loading...")
                                                : S("this image cannot be shown"));
        return;
    }
    Renderer *r = app->renderer;
    f32 zoom = zoom_of(app, t, im, area);
    f32 w = MAX(roundf((f32)im->w * zoom * app->scale), 1);
    f32 h = MAX(roundf((f32)im->h * zoom * app->scale), 1);
    // Never so far that the picture is lost.
    f32 mx = MAX((w + area.w) * 0.5f - px(app, 40), 0),
        my = MAX((h + area.h) * 0.5f - px(app, 40), 0);
    t->pan_x = CLAMP(t->pan_x, -mx, mx);
    t->pan_y = CLAMP(t->pan_y, -my, my);
    RectF box = {roundf(area.x + (area.w - w) * 0.5f + t->pan_x),
                 roundf(area.y + (area.h - h) * 0.5f + t->pan_y), w, h};
    // A checkered background shows what is transparent.
    f32 left = MAX(box.x, area.x), top = MAX(box.y, area.y);
    f32 right = MIN(box.x + w, area.x + area.w), bottom = MIN(box.y + h, area.y + area.h);
    f32 cell = px(app, 12);
    if (right > left && bottom > top)
        gfx_rect(r, (RectF){left, top, right - left, bottom - top}, g_theme.sidebar);
    for (f32 y = box.y + floorf((top - box.y) / cell) * cell; y < bottom; y += cell) {
        for (f32 x = box.x + floorf((left - box.x) / cell) * cell; x < right; x += cell) {
            if (((int)lroundf((x - box.x) / cell) + (int)lroundf((y - box.y) / cell)) % 2) continue;
            f32 x0 = MAX(x, left), y0 = MAX(y, top);
            gfx_rect(r, (RectF){x0, y0, MIN(x + cell, right) - x0, MIN(y + cell, bottom) - y0},
                     g_theme.bracket);
        }
    }
    gfx_image(r, im->texture, box);
    f32 line = MAX(1, px(app, 1));
    gfx_rect_styled(r, (RectF){box.x - line, box.y - line, w + 2 * line, h + 2 * line},
                    (Color){0, 0, 0, 0}, 0, line, g_theme.panel_border);
}

void preview_status(App *app, Tab *t, char *out, usize cap) {
    out[0] = 0;
    if (t->kind != TAB_IMAGE) return;
    const Image *im = image_get(app, t->od->path);
    if (im->state == IMAGE_READY)
        snprintf(out, cap, "%d x %d   %.1f KB   %.0f%%", im->w, im->h, (f64)im->bytes / 1024,
                 (f64)(zoom_of(app, t, im, t->view.area) * 100));
}

// --- what both kinds share ------------------------------------------------------------

bool preview_update(App *app, Tab *t, f64 dt, RectF area) {
    t->view.area = area;
    return t->kind == TAB_MARKDOWN && markdown_update(app, t, dt, area);
}

void preview_draw(App *app, Tab *t, RectF area) {
    gfx_clip(app->renderer, &area);
    if (t->kind == TAB_IMAGE)
        draw_image_tab(app, t, area);
    else
        markdown_draw(app, t, area);
    gfx_clip(app->renderer, NULL);
}

void preview_scroll(App *app, Tab *t, const Event *ev) {
    if (t->kind == TAB_MARKDOWN) {
        markdown_scroll(t, ev->scroll_y, !ev->scroll_precise);
    } else if (ev->mods & (MOD_SUPER | MOD_CTRL)) {
        zoom_at(app, t, powf(1.01f, -ev->scroll_y / app->scale), ev->x, ev->y);
    } else {
        t->pan_x -= ev->scroll_x;
        t->pan_y -= ev->scroll_y;
    }
}

void preview_mouse_down(App *app, Tab *t, const Event *ev) {
    if (t->kind == TAB_MARKDOWN) {
        markdown_mouse_down(app, t, ev->x, ev->y, ev->clicks, (ev->mods & MOD_SHIFT) != 0);
        return;
    }
    t->panning = true;
    t->view.drag_x = ev->x;
    t->view.drag_y = ev->y;
}

void preview_mouse_up(App *app, Tab *t, f32 x, f32 y) {
    t->panning = false;
    if (t->kind == TAB_MARKDOWN) markdown_mouse_up(app, t, x, y);
}

void preview_mouse_drag(Tab *t, f32 x, f32 y) {
    if (t->kind == TAB_MARKDOWN) {
        markdown_mouse_drag(t, x, y);
        return;
    }
    if (!t->panning) return;
    t->pan_x += x - t->view.drag_x;
    t->pan_y += y - t->view.drag_y;
    t->view.drag_x = x;
    t->view.drag_y = y;
}

// --- actions --------------------------------------------------------------------------

static bool is_markdown(const Tab *t) {
    const Language *lang = t->od->syntax ? syntax_language(t->od->syntax) : NULL;
    return lang && str_eq(language_name(lang), S("markdown"));
}

bool preview_available_for(const Tab *t) {
    return t->kind == TAB_MARKDOWN || (t->kind == TAB_TEXT && is_markdown(t));
}

bool preview_available(App *app) {
    Tab *t = app_active_tab(app);
    return t && preview_available_for(t);
}

void act_preview(App *app, int what, int b) {
    UNUSED(b);
    Tab *t = app_active_tab(app);
    if (!t) return;
    if (what == PREVIEW_OPEN || what == PREVIEW_OPEN_SIDE) {
        if (!preview_available(app))
            app_set_status(app, "only Markdown files have a preview");
        else if (what == PREVIEW_OPEN || t->kind == TAB_MARKDOWN)
            markdown_toggle(app, t);
        else
            app_open_preview(app, t);
        return;
    }
    if (t->kind == TAB_IMAGE) {
        f32 cx = t->view.area.x + t->view.area.w * 0.5f,
            cy = t->view.area.y + t->view.area.h * 0.5f;
        if (what == PREVIEW_ZOOM_IN) zoom_at(app, t, 1.1f, cx, cy);
        if (what == PREVIEW_ZOOM_OUT) zoom_at(app, t, 1 / 1.1f, cx, cy);
        if (what == PREVIEW_ZOOM_RESET || what == PREVIEW_ZOOM_FIT) {
            t->zoom = what == PREVIEW_ZOOM_FIT ? 0 : 1;
            t->pan_x = t->pan_y = 0;
        }
    } else if (t->kind == TAB_MARKDOWN) {
        f64 page = t->view.area.h * 0.9, line = px(app, 40);
        f64 by = what == PREVIEW_UP          ? -line
                 : what == PREVIEW_DOWN      ? line
                 : what == PREVIEW_PAGE_UP   ? -page
                 : what == PREVIEW_PAGE_DOWN ? page
                 : what == PREVIEW_TOP       ? -1e9
                 : what == PREVIEW_BOTTOM    ? 1e9
                                             : 0;
        markdown_scroll(t, by, true);
    }
}
