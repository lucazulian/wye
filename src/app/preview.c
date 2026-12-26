// Tabs that show something instead of text to edit: image files here, SVG files as the
// picture their text draws, Markdown and receipts as they read in markdown_view.c, PDF files in
// pdf_view.c, circuit boards in pcb_view.c and 3D models in mesh_view.c. Also the cache of
// decoded images.
#include "app/app.h"

#include "mesh/mesh.h"
#include "pcb/pcb.h"
#include "platform/os.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define MIN_ZOOM 0.1f
#define MAX_ZOOM 20.0f
#define IMAGE_MAX_BYTES MB(256)
#define UNUSED_NS 60000000000ull // an image nobody draws is dropped after a minute

static bool has_extension(const char *path, const char *ext) {
    const char *dot = strrchr(path, '.');
    usize n = strlen(ext), k = 0;
    while (dot && k < n && (dot[k] | 32) == (ext[k] | 32)) k++;
    return dot && k == n && !dot[n];
}

bool preview_is_pdf(const char *path) {
    return has_extension(path, ".pdf");
}

bool preview_is_image(const char *path) {
    static const char *const kinds[] = {".png", ".jpg",  ".jpeg", ".gif",  ".webp", ".bmp",
                                        ".tif", ".tiff", ".ico",  ".heic", ".icns", ".avif"};
    for (usize i = 0; i < ARRAY_LEN(kinds); i++)
        if (has_extension(path, kinds[i])) return true;
    return preview_is_pdf(path);
}

// The two forms of an STL file have one name: its first bytes tell which it is.
static bool is_binary_stl(const char *path) {
    if (!has_extension(path, ".stl")) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char head[STL_HEADER_BYTES];
    usize n = fread(head, 1, sizeof head, f);
    fclose(f);
    return stl_is_binary((Str){head, n}, os_file_info(path).size);
}

bool preview_is_binary(const char *path) {
    return preview_is_image(path) || sheet_is_workbook(path) || is_binary_stl(path);
}

// A PDF file's tab, which shows pages rather than one picture.
static bool is_pdf_tab(const Tab *t) {
    return t->kind == TAB_IMAGE && t->od->path && !preview_is_svg(t->od) &&
           preview_is_pdf(t->od->path);
}

// An SVG is text to edit first; the picture is its preview.
bool preview_is_svg(const OpenDoc *od) {
    return od->doc && od->path && !od->multi && has_extension(od->path, ".svg");
}

bool preview_is_pcb(const OpenDoc *od) {
    return od->doc && od->path && !od->multi && pcb_is_board_file(str_from_cstr(od->path));
}

bool preview_is_receipt(const OpenDoc *od) {
    return od->doc && od->path && !od->multi && has_extension(od->path, ".rel");
}

bool preview_is_mesh(const OpenDoc *od) {
    return od->doc && od->path && !od->multi && has_extension(od->path, ".stl");
}

bool preview_is_drawn(const OpenDoc *od) {
    return preview_is_svg(od) || preview_is_pcb(od) || (preview_is_mesh(od) && !od->binary);
}

static bool is_pcb_tab(const Tab *t) {
    return t->kind == TAB_IMAGE && preview_is_pcb(t->od);
}

static bool is_mesh_tab(const Tab *t) {
    return t->kind == TAB_IMAGE && preview_is_mesh(t->od);
}

TabKind preview_kind(const OpenDoc *od) {
    return preview_is_drawn(od) ? TAB_IMAGE : sheet_is_csv(od) ? TAB_GRID : TAB_MARKDOWN;
}

void preview_turn_on(App *app, Tab *t) {
    if (sheet_is_csv(t->od))
        sheet_view_attach(app, t);
    else
        t->kind = preview_kind(t->od);
}

bool preview_is_shown(const Tab *t) {
    return t->kind == TAB_MARKDOWN || (t->kind == TAB_IMAGE && preview_is_drawn(t->od)) ||
           (t->kind == TAB_GRID && sheet_is_csv(t->od));
}

// --- images -------------------------------------------------------------------------

typedef struct ImageJob {
    App *app;
    char *path;
    bool from_text;
    Arena *arena; // holds the text, for an image drawn from a document
    Str text;
    u8 *pixels;
    int w, h;
} ImageJob;

static Image *find_image(App *app, const char *path, bool from_text) {
    for (usize i = 0; i < app->images.len; i++) {
        Image *im = app->images.items[i];
        if (im->from_text == from_text && !strcmp(im->path, path)) return im;
    }
    return NULL;
}

static void image_done(void *arg) {
    ImageJob *job = arg;
    Image *im = find_image(job->app, job->path, job->from_text);
    if (im) {
        u32 tex =
            job->pixels ? gfx_texture_new(job->app->win->renderer, job->pixels, job->w, job->h) : 0;
        im->busy = false;
        if (!tex && im->from_text && im->state == IMAGE_READY) {
            // Text being typed is often not an SVG for a moment: keep what it last drew.
            im->stale = true;
        } else {
            gfx_texture_free(job->app->win->renderer, im->texture);
            im->texture = tex;
            im->w = tex ? job->w : 0;
            im->h = tex ? job->h : 0;
            im->state = tex ? IMAGE_READY : IMAGE_FAILED;
            im->stale = false;
        }
        job->app->image_revision++;
        job->app->dirty = true;
    }
    free(job->pixels);
    free(job->path);
    if (job->arena) arena_free(job->arena);
    free(job);
}

static void image_work(void *arg) {
    ImageJob *job = arg;
    if (job->from_text) {
        job->pixels = platform_decode_image(job->text, &job->w, &job->h);
    } else {
        Arena *arena = arena_new(0);
        Str data;
        if (os_file_info(job->path).size <= IMAGE_MAX_BYTES &&
            os_read_file(arena, job->path, &data))
            job->pixels = platform_decode_image(data, &job->w, &job->h);
        arena_free(arena);
    }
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
    pool_submit_named(app->pool, "Images", image_work, job);
}

static Image *image_new(App *app, const char *path, bool from_text) {
    Image *im = calloc(1, sizeof *im);
    ASSERT(im);
    im->path = strdup(path);
    im->from_text = from_text;
    // The platform decoder draws an SVG at twice its size, so it stays sharp when zoomed.
    im->density = has_extension(path, ".svg") ? 2 : 1;
    array_push(&app->images, im);
    return im;
}

const Image *image_get(App *app, const char *path) {
    Image *im = find_image(app, path, false);
    if (!im) {
        im = image_new(app, path, false);
        load(app, im);
    }
    im->used_ns = app->now_ns;
    return im;
}

const Image *image_get_text(App *app, const char *path, const Rope *text, u64 version) {
    Image *im = find_image(app, path, true);
    if (!im) {
        im = image_new(app, path, true);
        im->text_version = version + 1; // not drawn yet
    }
    im->used_ns = app->now_ns;
    // One decode at a time: the text typed meanwhile is drawn when it is done.
    if (!im->busy && im->text_version != version) {
        im->busy = true;
        im->text_version = version;
        im->bytes = rope_len(text);
        ImageJob *job = calloc(1, sizeof *job);
        ASSERT(job);
        job->app = app;
        job->path = strdup(path);
        job->from_text = true;
        job->arena = arena_new(0);
        if (im->bytes <= IMAGE_MAX_BYTES) job->text = rope_to_str(text, job->arena);
        pool_submit_named(app->pool, "Images", image_work, job);
    }
    return im;
}

static void image_free(App *app, Image *im) {
    gfx_texture_free(app->win->renderer, im->texture);
    free(im->path);
    free(im);
}

void images_tick(App *app) {
    if (app->now_ns - app->images_checked_ns < 1000000000ull) return;
    app->images_checked_ns = app->now_ns;
    pdfs_tick(app);
    for (usize i = app->images.len; i-- > 0;) {
        Image *im = app->images.items[i];
        if (app->now_ns - im->used_ns > UNUSED_NS) {
            image_free(app, im);
            array_remove(&app->images, i);
        } else if (!im->from_text && os_file_info(im->path).mtime_ns != im->mtime_ns) {
            load(app, im); // the old picture stays until the new one is ready
        }
    }
}

void images_shutdown(App *app) {
    pdfs_shutdown(app);
    for (usize i = 0; i < app->images.len; i++) image_free(app, app->images.items[i]);
    array_free(&app->images);
}

// --- the image viewer -----------------------------------------------------------------
// Opens at its real size, or reduced to fit. A picture's pixel is a point at
// 100%, as in a browser.

// The size in points, which is what 100% shows.
static f32 points_w(const Image *im) {
    return (f32)im->w / (f32)MAX(im->density, 1);
}
static f32 points_h(const Image *im) {
    return (f32)im->h / (f32)MAX(im->density, 1);
}

static f32 fit_zoom(const App *app, const Image *im, RectF area) {
    f32 room = px(app, 32);
    f32 x = (area.w - room) / (points_w(im) * app->win->scale);
    f32 y = (area.h - room) / (points_h(im) * app->win->scale);
    return CLAMP(MIN(x, y), 0.01f, 1.0f);
}

// What an image tab shows: the file, or for an SVG the text as it is now, saved or not.
static const Image *tab_image(App *app, Tab *t) {
    if (preview_is_svg(t->od)) {
        const Buffer *buf = t->od->doc->buf;
        return image_get_text(app, t->od->path, buf_text(buf), (u64)buf_text_edit_count(buf));
    }
    return image_get(app, t->od->path);
}

static f32 zoom_of(App *app, Tab *t, const Image *im, RectF area) {
    return t->zoom > 0 ? t->zoom : fit_zoom(app, im, area);
}

// Zooms keeping the point under (x, y) where it is.
static void zoom_at(App *app, Tab *t, f32 factor, f32 x, f32 y) {
    const Image *im = tab_image(app, t);
    if (im->state != IMAGE_READY) return;
    RectF area = t->view.area;
    f32 old = zoom_of(app, t, im, area);
    t->zoom = CLAMP(old * factor, MIN(MIN_ZOOM, old), MAX_ZOOM);
    f32 k = t->zoom / old, cx = area.x + area.w * 0.5f, cy = area.y + area.h * 0.5f;
    t->pan_x = (x - cx) - ((x - cx) - t->pan_x) * k;
    t->pan_y = (y - cy) - ((y - cy) - t->pan_y) * k;
    app->dirty = true;
}

void preview_draw_message(App *app, RectF area, Str text) {
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 w = text_width(app->win->fonts, text);
    draw_text(app->win->renderer, app->win->fonts, text, roundf(area.x + (area.w - w) * 0.5f),
              roundf(area.y + area.h * 0.5f) + m.baseline, g_theme.dim, area.x, area.x + area.w);
}

static void draw_image_tab(App *app, Tab *t, RectF area) {
    const Image *im = tab_image(app, t);
    if (im->state != IMAGE_READY) {
        preview_draw_message(app, area,
                             im->state == IMAGE_LOADING ? S("loading...")
                             : im->from_text            ? S("this SVG cannot be drawn")
                                                        : S("this image cannot be shown"));
        return;
    }
    Renderer *r = app->win->renderer;
    f32 zoom = zoom_of(app, t, im, area);
    f32 w = MAX(roundf(points_w(im) * zoom * app->win->scale), 1);
    f32 h = MAX(roundf(points_h(im) * zoom * app->win->scale), 1);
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
    f32 line = ui_hair(app);
    gfx_rect_styled(r, (RectF){box.x - line, box.y - line, w + 2 * line, h + 2 * line},
                    (Color){0, 0, 0, 0}, 0, line, g_theme.panel_border);
}

void preview_status(App *app, Tab *t, char *out, usize cap) {
    out[0] = 0;
    if (t->kind != TAB_IMAGE) return;
    if (is_pdf_tab(t)) {
        pdf_status(app, t, out, cap);
        return;
    }
    if (is_pcb_tab(t)) {
        pcb_status(app, t, out, cap);
        return;
    }
    if (is_mesh_tab(t)) {
        mesh_status(app, t, out, cap);
        return;
    }
    const Image *im = tab_image(app, t);
    if (im->state == IMAGE_READY)
        snprintf(out, cap, "%.0f x %.0f   %.1f KB   %.0f%%%s", (f64)points_w(im), (f64)points_h(im),
                 (f64)im->bytes / 1024, (f64)(zoom_of(app, t, im, t->view.area) * 100),
                 im->stale ? "   the text has an error: an earlier picture" : "");
}

// --- what both kinds share ------------------------------------------------------------

bool preview_update(App *app, Tab *t, f64 dt, RectF area) {
    t->view.area = area;
    return t->kind == TAB_MARKDOWN && markdown_update(app, t, dt, area);
}

void preview_draw(App *app, Tab *t, RectF area) {
    gfx_clip(app->win->renderer, &area);
    if (is_pdf_tab(t))
        pdf_draw(app, t, area);
    else if (is_pcb_tab(t))
        pcb_draw(app, t, area);
    else if (is_mesh_tab(t))
        mesh_draw(app, t, area);
    else if (t->kind == TAB_IMAGE)
        draw_image_tab(app, t, area);
    else
        markdown_draw(app, t, area);
    gfx_clip(app->win->renderer, NULL);
}

void preview_scroll(App *app, Tab *t, const Event *ev) {
    if (t->kind == TAB_MARKDOWN) {
        markdown_scroll(t, ev->scroll_y, !ev->scroll_precise);
    } else if (ev->mods & (MOD_SUPER | MOD_CTRL)) {
        f32 factor = powf(1.01f, -ev->scroll_y / app->win->scale);
        if (is_pdf_tab(t))
            pdf_zoom_at(app, t, factor, ev->x, ev->y);
        else if (is_pcb_tab(t))
            pcb_zoom_at(app, t, factor, ev->x, ev->y);
        else if (is_mesh_tab(t))
            mesh_zoom_at(app, t, factor, ev->x, ev->y);
        else
            zoom_at(app, t, factor, ev->x, ev->y);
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
    // A model is turned by a drag, and moved by one with Shift.
    if (is_mesh_tab(t)) mesh_drag_start(app, t, !(ev->mods & MOD_SHIFT));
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
    if (!is_mesh_tab(t) || !mesh_drag(t, x - t->view.drag_x, y - t->view.drag_y)) {
        t->pan_x += x - t->view.drag_x;
        t->pan_y += y - t->view.drag_y;
    }
    t->view.drag_x = x;
    t->view.drag_y = y;
}

// --- actions --------------------------------------------------------------------------

static bool is_markdown(const Tab *t) {
    const Language *lang = t->od->syntax ? syntax_language(t->od->syntax) : NULL;
    return lang && str_eq(language_name(lang), S("markdown"));
}

bool preview_available_for(const Tab *t) {
    if (preview_is_drawn(t->od)) return t->kind == TAB_TEXT || t->kind == TAB_IMAGE;
    if (sheet_is_csv(t->od)) return t->kind == TAB_TEXT || t->kind == TAB_GRID;
    return t->kind == TAB_MARKDOWN ||
           (t->kind == TAB_TEXT && (is_markdown(t) || preview_is_receipt(t->od)));
}

// An SVG, a circuit board or a model between its text and its picture, in the same tab.
static void svg_toggle(App *app, Tab *t) {
    if (t->kind == TAB_TEXT) {
        t->kind = TAB_IMAGE;
        t->zoom = 0; // fit
        t->pan_x = t->pan_y = 0;
    } else {
        t->kind = TAB_TEXT;
        t->view.seen_revision = editor_revision(t->ed); // the cursor stays where it was
    }
    app->dirty = true;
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
            app_set_status(app, "only Markdown, SVG, CSV, STL, circuit board and receipt (.rel) "
                                "files have a preview");
        else if (what == PREVIEW_OPEN_SIDE && t->kind == TAB_TEXT)
            app_open_preview(app, t);
        else if (preview_is_drawn(t->od))
            svg_toggle(app, t);
        else if (sheet_is_csv(t->od))
            sheet_view_toggle(app, t);
        else
            markdown_toggle(app, t);
        return;
    }
    if (is_pdf_tab(t)) {
        f32 cx = t->view.area.x + t->view.area.w * 0.5f,
            cy = t->view.area.y + t->view.area.h * 0.5f;
        if (what == PREVIEW_ZOOM_IN) pdf_zoom_at(app, t, 1.1f, cx, cy);
        if (what == PREVIEW_ZOOM_OUT) pdf_zoom_at(app, t, 1 / 1.1f, cx, cy);
        if (what == PREVIEW_ZOOM_RESET || what == PREVIEW_ZOOM_FIT)
            pdf_set_zoom(app, t, what == PREVIEW_ZOOM_FIT ? 0 : 1);
        if (what >= PREVIEW_UP) pdf_move(app, t, what);
    } else if (is_pcb_tab(t)) {
        f32 cx = t->view.area.x + t->view.area.w * 0.5f,
            cy = t->view.area.y + t->view.area.h * 0.5f;
        if (what == PREVIEW_ZOOM_IN) pcb_zoom_at(app, t, 1.1f, cx, cy);
        if (what == PREVIEW_ZOOM_OUT) pcb_zoom_at(app, t, 1 / 1.1f, cx, cy);
        if (what == PREVIEW_ZOOM_RESET || what == PREVIEW_ZOOM_FIT)
            pcb_set_zoom(app, t, what == PREVIEW_ZOOM_FIT ? 0 : 1);
    } else if (is_mesh_tab(t)) {
        f32 cx = t->view.area.x + t->view.area.w * 0.5f,
            cy = t->view.area.y + t->view.area.h * 0.5f;
        if (what == PREVIEW_ZOOM_IN) mesh_zoom_at(app, t, 1.1f, cx, cy);
        if (what == PREVIEW_ZOOM_OUT) mesh_zoom_at(app, t, 1 / 1.1f, cx, cy);
        // A model has no size of its own on the screen: 100% is the pane.
        if (what == PREVIEW_ZOOM_RESET || what == PREVIEW_ZOOM_FIT) mesh_fit(app, t);
    } else if (t->kind == TAB_IMAGE) {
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
