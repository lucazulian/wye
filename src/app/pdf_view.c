// PDF files as their pages, one under the other. The system reads and draws them
// (platform_pdf_pages, platform_pdf_render); here they are laid out, drawn on the thread pool
// at the size they are shown, and kept as textures only while they are near the view.
#include "app/app.h"

#include "platform/os.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define PDF_MAX_BYTES MB(256)
#define UNUSED_NS 60000000000ull // a document nobody shows is dropped after a minute
#define MIN_ZOOM 0.1f
#define MAX_ZOOM 8.0f
#define MAX_SIDE 8192                  // a page is never drawn larger: it is stretched instead
#define MAX_PIXELS (24u * 1000 * 1000) // nor with more pixels than this
#define MAX_JOBS 3                     // pages being drawn at once, for one document

// The file's bytes, shared by the jobs that draw its pages. Counted on the main thread only:
// a job takes a reference when it is submitted and gives it back when it is done.
typedef struct PdfData {
    int refs;
    Str bytes;
} PdfData;

typedef struct PdfPage {
    f32 w, h; // in points, as shown
    f32 top;  // points of the pages above it
    u32 texture;
    int tw, th; // the size it was drawn at
    bool busy;
    bool stale; // drawn from an earlier version of the file
} PdfPage;

typedef struct Pdf {
    char *path;
    ImageState state;
    u64 bytes;
    i64 mtime_ns;
    u64 used_ns;
    u32 generation; // a new one for each read of the file; older jobs are let go
    bool opening;
    u32 jobs;
    PdfData *data;
    PdfPage *pages;
    u32 count;
    f32 widest, height; // in points, the gaps left out
} Pdf;

typedef struct PdfJob {
    App *app;
    char *path;
    u32 generation;
    PdfData *data; // to draw a page from; NULL when the job reads the file
    u32 page;
    int w, h;
    u8 *pixels;
    // What reading the file found.
    Str bytes;
    f32 *sizes;
    u32 count;
} PdfJob;

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

static void data_release(PdfData *d) {
    if (d && --d->refs == 0) {
        free((void *)d->bytes.ptr);
        free(d);
    }
}

static Pdf *find_pdf(App *app, const char *path) {
    for (usize i = 0; i < app->pdfs.len; i++)
        if (!strcmp(app->pdfs.items[i]->path, path)) return app->pdfs.items[i];
    return NULL;
}

static void opened(void *arg) {
    PdfJob *job = arg;
    Pdf *pdf = find_pdf(job->app, job->path);
    if (pdf && pdf->generation == job->generation) {
        pdf->opening = false;
        if (job->sizes) {
            PdfPage *pages = calloc(job->count, sizeof *pages);
            ASSERT(pages);
            f32 top = 0, widest = 0;
            for (u32 i = 0; i < job->count; i++) {
                PdfPage *p = &pages[i];
                p->w = job->sizes[2 * i];
                p->h = job->sizes[2 * i + 1];
                p->top = top;
                top += p->h;
                widest = MAX(widest, p->w);
                // The picture of the earlier version stays until the new one is drawn.
                if (i < pdf->count) {
                    PdfPage *old = &pdf->pages[i];
                    p->texture = old->texture;
                    p->tw = old->tw;
                    p->th = old->th;
                    p->stale = true;
                    old->texture = 0;
                }
            }
            for (u32 i = 0; i < pdf->count; i++)
                gfx_texture_free(job->app->renderer, pdf->pages[i].texture);
            free(pdf->pages);
            data_release(pdf->data);
            pdf->data = calloc(1, sizeof *pdf->data);
            ASSERT(pdf->data);
            pdf->data->refs = 1;
            pdf->data->bytes = job->bytes;
            job->bytes = (Str){0};
            pdf->pages = pages;
            pdf->count = job->count;
            pdf->widest = widest;
            pdf->height = top;
            pdf->jobs = 0; // the jobs still drawing belong to the earlier version
            pdf->state = IMAGE_READY;
        } else if (pdf->state != IMAGE_READY) {
            pdf->state = IMAGE_FAILED;
        }
        job->app->image_revision++;
        job->app->dirty = true;
    }
    free((void *)job->bytes.ptr);
    free(job->sizes);
    free(job->path);
    free(job);
}

static void open_work(void *arg) {
    PdfJob *job = arg;
    FileInfo info = os_file_info(job->path);
    Arena *arena = arena_new(0);
    Str data;
    if (info.exists && !info.is_dir && info.size <= PDF_MAX_BYTES &&
        os_read_file(arena, job->path, &data) && data.len) {
        job->sizes = platform_pdf_pages(data, &job->count);
        if (job->sizes) {
            char *copy = malloc(data.len);
            ASSERT(copy);
            memcpy(copy, data.ptr, data.len);
            job->bytes = (Str){copy, data.len};
        }
    }
    arena_free(arena);
    pool_post_main(job->app->pool, opened, job);
}

static void load(App *app, Pdf *pdf) {
    FileInfo info = os_file_info(pdf->path);
    pdf->bytes = info.size;
    pdf->mtime_ns = info.mtime_ns;
    pdf->generation++;
    pdf->opening = true;
    PdfJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    job->app = app;
    job->path = strdup(pdf->path);
    job->generation = pdf->generation;
    pool_submit_named(app->pool, "PDF", open_work, job);
}

static Pdf *pdf_get(App *app, const char *path) {
    Pdf *pdf = find_pdf(app, path);
    if (!pdf) {
        pdf = calloc(1, sizeof *pdf);
        ASSERT(pdf);
        pdf->path = strdup(path);
        array_push(&app->pdfs, pdf);
        load(app, pdf);
    }
    pdf->used_ns = app->now_ns;
    return pdf;
}

static void drawn(void *arg) {
    PdfJob *job = arg;
    Pdf *pdf = find_pdf(job->app, job->path);
    if (pdf && pdf->generation == job->generation && job->page < pdf->count) {
        PdfPage *p = &pdf->pages[job->page];
        u32 tex =
            job->pixels ? gfx_texture_new(job->app->renderer, job->pixels, job->w, job->h) : 0;
        p->busy = false;
        if (pdf->jobs) pdf->jobs--;
        if (tex) {
            gfx_texture_free(job->app->renderer, p->texture);
            p->texture = tex;
            p->tw = job->w;
            p->th = job->h;
            p->stale = false;
        } else {
            // Not drawn: asked again only at another size, rather than at every frame.
            p->tw = job->w;
            p->th = job->h;
            p->stale = false;
        }
        job->app->dirty = true;
    }
    data_release(job->data);
    free(job->pixels);
    free(job->path);
    free(job);
}

static void draw_work(void *arg) {
    PdfJob *job = arg;
    job->pixels = platform_pdf_render(job->data->bytes, job->page, job->w, job->h);
    pool_post_main(job->app->pool, drawn, job);
}

static void request(App *app, Pdf *pdf, u32 index, int w, int h) {
    PdfPage *p = &pdf->pages[index];
    p->busy = true;
    pdf->jobs++;
    pdf->data->refs++;
    PdfJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    job->app = app;
    job->path = strdup(pdf->path);
    job->generation = pdf->generation;
    job->data = pdf->data;
    job->page = index;
    job->w = w;
    job->h = h;
    pool_submit_named(app->pool, "PDF", draw_work, job);
}

static void pdf_free(App *app, Pdf *pdf) {
    for (u32 i = 0; i < pdf->count; i++) gfx_texture_free(app->renderer, pdf->pages[i].texture);
    free(pdf->pages);
    data_release(pdf->data);
    free(pdf->path);
    free(pdf);
}

void pdfs_tick(App *app) {
    for (usize i = app->pdfs.len; i-- > 0;) {
        Pdf *pdf = app->pdfs.items[i];
        if (app->now_ns - pdf->used_ns > UNUSED_NS) {
            pdf_free(app, pdf);
            array_remove(&app->pdfs, i);
        } else if (!pdf->opening && os_file_info(pdf->path).mtime_ns != pdf->mtime_ns) {
            load(app, pdf); // the old pages stay until the new ones are drawn
        }
    }
}

void pdfs_shutdown(App *app) {
    for (usize i = 0; i < app->pdfs.len; i++) pdf_free(app, app->pdfs.items[i]);
    array_free(&app->pdfs);
}

// --- layout ---------------------------------------------------------------------------
// In pixels: pages are zoom * scale pixels per point, with fixed gaps between them and a
// margin around them.

typedef struct Layout {
    f32 k;             // pixels per point
    f32 gap, margin;   // pixels
    f32 width, height; // of all the pages, the margins left out
    f32 left, top;     // where the column of pages starts on screen
} Layout;

static f32 fit_zoom(const App *app, const Pdf *pdf, RectF area) {
    if (pdf->widest <= 0) return 1;
    f32 room = area.w - 2 * px(app, 16);
    return CLAMP(room / (pdf->widest * app->scale), MIN_ZOOM, MAX_ZOOM);
}

static f32 zoom_of(const App *app, const Tab *t, const Pdf *pdf, RectF area) {
    return t->zoom > 0 ? t->zoom : fit_zoom(app, pdf, area);
}

static f32 page_y(const Layout *l, const Pdf *pdf, u32 i) {
    return l->top + pdf->pages[i].top * l->k + (f32)i * l->gap;
}

// Keeps the pages in view: never further than their margin from the edges, and centred
// when they fit.
static Layout layout(const App *app, Tab *t, const Pdf *pdf, RectF area) {
    Layout l = {0};
    l.k = zoom_of(app, t, pdf, area) * app->scale;
    l.gap = px(app, 12);
    l.margin = px(app, 16);
    l.width = pdf->widest * l.k;
    l.height = pdf->height * l.k + (f32)(pdf->count ? pdf->count - 1 : 0) * l.gap;
    f32 spare_x = area.w - 2 * l.margin - l.width;
    if (spare_x >= 0) {
        t->pan_x = 0;
    } else {
        t->pan_x = CLAMP(t->pan_x, spare_x * 0.5f, -spare_x * 0.5f);
    }
    f32 spare_y = area.h - 2 * l.margin - l.height;
    if (spare_y >= 0) {
        t->pan_y = 0;
        l.top = area.y + l.margin + roundf(spare_y * 0.5f);
    } else {
        t->pan_y = CLAMP(t->pan_y, spare_y, 0);
        l.top = area.y + l.margin + roundf(t->pan_y);
    }
    l.left = area.x + roundf((area.w - l.width) * 0.5f + t->pan_x);
    return l;
}

// The page at a height on screen: the one it falls on, or the one after the gap it is in.
static u32 page_at(const Layout *l, const Pdf *pdf, f32 y) {
    u32 lo = 0, hi = pdf->count;
    while (hi - lo > 1) {
        u32 mid = lo + (hi - lo) / 2;
        if (page_y(l, pdf, mid) <= y)
            lo = mid;
        else
            hi = mid;
    }
    return lo;
}

static Pdf *tab_pdf(App *app, Tab *t) {
    return pdf_get(app, t->od->path);
}

// The page a person is reading: the one a third of the way down the pane.
static u32 current_page(App *app, Tab *t, Pdf *pdf) {
    if (!pdf->count) return 0;
    Layout l = layout(app, t, pdf, t->view.area);
    return page_at(&l, pdf, t->view.area.y + t->view.area.h / 3);
}

// --- drawing --------------------------------------------------------------------------

// The pixels a page is drawn with: its size on screen, kept under the limits.
static void wanted_size(const PdfPage *p, f32 k, int *w, int *h) {
    f64 fw = MAX(roundf(p->w * k), 1), fh = MAX(roundf(p->h * k), 1);
    f64 shrink = MIN(1.0, (f64)MAX_SIDE / MAX(fw, fh));
    shrink = MIN(shrink, sqrt((f64)MAX_PIXELS / (fw * fh)));
    *w = (int)MAX(lround(fw * shrink), 1);
    *h = (int)MAX(lround(fh * shrink), 1);
}

void pdf_draw(App *app, Tab *t, RectF area) {
    Pdf *pdf = tab_pdf(app, t);
    if (pdf->state != IMAGE_READY) {
        preview_draw_message(app, area,
                             pdf->state == IMAGE_LOADING ? S("loading...")
                                                         : S("this PDF cannot be shown"));
        return;
    }
    Renderer *r = app->renderer;
    Layout l = layout(app, t, pdf, area);
    f32 line = MAX(1, px(app, 1));
    // Pages this far from the view keep their pictures, so scrolling back finds them.
    f32 keep = area.h * 2;
    u32 first = page_at(&l, pdf, area.y - keep);
    for (u32 i = first; i < pdf->count; i++) {
        PdfPage *p = &pdf->pages[i];
        f32 y = page_y(&l, pdf, i);
        if (y > area.y + area.h + keep) break;
        f32 w = MAX(roundf(p->w * l.k), 1), h = MAX(roundf(p->h * l.k), 1);
        RectF box = {roundf(l.left + (l.width - w) * 0.5f), roundf(y), w, h};
        bool near = box.y + h >= area.y - area.h && box.y <= area.y + 2 * area.h;
        int tw, th;
        wanted_size(p, l.k, &tw, &th);
        if (near && !p->busy && pdf->jobs < MAX_JOBS &&
            (!p->tw || p->stale || abs(p->tw - tw) > 1 || abs(p->th - th) > 1))
            request(app, pdf, i, tw, th);
        bool visible = box.y + h > area.y && box.y < area.y + area.h;
        if (!visible) continue;
        if (p->texture)
            gfx_image(r, p->texture, box);
        else
            gfx_rect(r, box, (Color){255, 255, 255, 255});
        gfx_rect_styled(r, (RectF){box.x - line, box.y - line, w + 2 * line, h + 2 * line},
                        (Color){0, 0, 0, 0}, 0, line, g_theme.panel_border);
    }
    // Pictures far from the view are let go.
    for (u32 i = 0; i < pdf->count; i++) {
        PdfPage *p = &pdf->pages[i];
        if (!p->texture || p->busy) continue;
        f32 y = page_y(&l, pdf, i), h = p->h * l.k;
        if (y + h < area.y - keep || y > area.y + area.h + keep) {
            gfx_texture_free(r, p->texture);
            p->texture = 0;
            p->tw = p->th = 0;
        }
    }
}

// --- moving ---------------------------------------------------------------------------

// Zooms keeping the point under (x, y) where it is.
void pdf_zoom_at(App *app, Tab *t, f32 factor, f32 x, f32 y) {
    Pdf *pdf = tab_pdf(app, t);
    if (pdf->state != IMAGE_READY || !pdf->count) return;
    RectF area = t->view.area;
    Layout before = layout(app, t, pdf, area);
    u32 i = page_at(&before, pdf, y);
    f32 within = (y - page_y(&before, pdf, i)) / before.k; // points into page i
    f32 old = zoom_of(app, t, pdf, area);
    t->zoom = CLAMP(old * factor, MIN(MIN_ZOOM, old), MAX_ZOOM);
    f32 k = t->zoom / old, cx = area.x + area.w * 0.5f;
    t->pan_x = (x - cx) - ((x - cx) - t->pan_x) * k;
    Layout after = layout(app, t, pdf, area);
    t->pan_y += y - (page_y(&after, pdf, i) + within * after.k);
    app->dirty = true;
}

void pdf_set_zoom(App *app, Tab *t, f32 zoom) {
    Pdf *pdf = tab_pdf(app, t);
    if (pdf->state != IMAGE_READY || !pdf->count) {
        t->zoom = zoom;
        return;
    }
    RectF area = t->view.area;
    Layout before = layout(app, t, pdf, area);
    u32 i = page_at(&before, pdf, area.y + area.h / 3);
    f32 above = page_y(&before, pdf, i) - area.y;
    t->zoom = zoom;
    t->pan_x = 0;
    Layout after = layout(app, t, pdf, area);
    t->pan_y += above - (page_y(&after, pdf, i) - area.y);
    app->dirty = true;
}

void pdf_move(App *app, Tab *t, int what) {
    Pdf *pdf = tab_pdf(app, t);
    if (pdf->state != IMAGE_READY || !pdf->count) return;
    RectF area = t->view.area;
    f32 by = what == PREVIEW_UP          ? px(app, 40)
             : what == PREVIEW_DOWN      ? -px(app, 40)
             : what == PREVIEW_PAGE_UP   ? area.h * 0.9f
             : what == PREVIEW_PAGE_DOWN ? -area.h * 0.9f
             : what == PREVIEW_TOP       ? 1e9f
             : what == PREVIEW_BOTTOM    ? -1e9f
                                         : 0;
    t->pan_y += by;
    layout(app, t, pdf, area); // clamps
    app->dirty = true;
}

void pdf_status(App *app, Tab *t, char *out, usize cap) {
    Pdf *pdf = tab_pdf(app, t);
    if (pdf->state != IMAGE_READY || !pdf->count) {
        snprintf(out, cap, "%s",
                 pdf->state == IMAGE_LOADING ? "loading" : "this PDF cannot be shown");
        return;
    }
    u32 i = current_page(app, t, pdf);
    const PdfPage *p = &pdf->pages[i];
    snprintf(out, cap, "page %u of %u   %.0f x %.0f   %.1f KB   %.0f%%", i + 1, pdf->count,
             (f64)p->w, (f64)p->h, (f64)pdf->bytes / 1024,
             (f64)(zoom_of(app, t, pdf, t->view.area) * 100));
}
