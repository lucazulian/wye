// Circuit boards as pictures: a Gerber, drill or KiCad file is text first, and its preview is
// the board it describes (src/pcb reads and draws it). The file is read and the picture drawn
// on the thread pool; what is drawn is the part of the board in the pane, at the pane's own
// resolution, so that zooming in stays sharp. Each tab has its board, its side and the kinds
// of layer it shows.
#include "app/app.h"

#include "pcb/pcb.h"
#include "platform/os.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define MM_POINTS (96.0f / 25.4f) // the points a millimetre takes at 100%
#define MIN_ZOOM 0.05f
#define MAX_ZOOM 400.0f
#define PCB_MAX_BYTES MB(128)
#define MAX_PICTURE (12u * 1000 * 1000) // pixels of one picture
// How much of the pane's size is drawn beyond each of its sides, so that a small pan shows
// what is there already.
#define MARGIN 0.25

// A board in hand, shared with the job that draws it. Counted on the main thread only.
typedef struct Shared {
    int refs;
    PcbBoard *board;
} Shared;

struct Pcb {
    u64 id;
    ImageState state;
    char error[128];
    bool read_once, reading, drawing;
    u64 text_version; // the text the board was read from, or is being read from
    bool whole;       // with the other files of the board in the folder
    bool whole_asked; // what the last read was started with
    bool whole_read;  // what the board in hand was read with
    Shared *shared;
    u32 serial; // a new one for each board
    bool stale; // the latest text was not a board: the picture is of an earlier one
    PcbRect bounds;
    bool has_bounds;
    u32 layers, files, skipped;
    bool bottom;
    u32 show;
    u32 texture;
    PcbView drawn;
    u32 drawn_serial;
    bool has_picture;
    // The last picture asked for: one that could not be made is not asked for again.
    PcbView asked;
    u32 asked_serial;
};

typedef struct ReadJob {
    App *app;
    u64 id;
    char *path;
    Arena *arena;
    Str text;
    bool too_large;
    bool whole;
    PcbBoard *board;
    char error[128];
    u32 files, skipped;
} ReadJob;

typedef struct DrawJob {
    App *app;
    u64 id;
    Shared *shared;
    u32 serial;
    PcbView view;
    u8 *pixels;
} DrawJob;

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

static void shared_release(Shared *s) {
    if (s && --s->refs == 0) {
        pcb_board_free(s->board);
        free(s);
    }
}

static Pcb *find_pcb(App *app, u64 id) {
    for (usize i = 0; i < app->pcbs.len; i++)
        if (app->pcbs.items[i]->id == id) return app->pcbs.items[i];
    return NULL;
}

static Pcb *pcb_of(App *app, Tab *t) {
    if (!t->pcb) {
        Pcb *p = calloc(1, sizeof *p);
        ASSERT(p);
        p->id = ++app->pcb_serial;
        p->show = PCB_SHOW_DEFAULT;
        array_push(&app->pcbs, p);
        t->pcb = p;
    }
    return t->pcb;
}

static void pcb_free(App *app, Pcb *p) {
    gfx_texture_free(app->renderer, p->texture);
    shared_release(p->shared);
    free(p);
}

void pcb_tab_free(App *app, Tab *t) {
    if (!t->pcb) return;
    for (usize i = 0; i < app->pcbs.len; i++) {
        if (app->pcbs.items[i] != t->pcb) continue;
        array_remove(&app->pcbs, i);
        break;
    }
    pcb_free(app, t->pcb);
    t->pcb = NULL;
}

void pcbs_shutdown(App *app) {
    // The tabs are closed by now; what is left belongs to nobody.
    for (usize i = 0; i < app->pcbs.len; i++) pcb_free(app, app->pcbs.items[i]);
    array_free(&app->pcbs);
}

// --- reading ---------------------------------------------------------------------------------

static Str file_name(Str path) {
    for (usize i = path.len; i-- > 0;)
        if (path.ptr[i] == '/') return str_sub(path, i + 1, path.len);
    return path;
}

static int name_cmp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

// The other Gerber and drill files of the same board, from the folder of `path`, in the order
// of their names so that the same folder always gives the same picture.
static void read_siblings(ReadJob *job) {
    Str path = str_from_cstr(job->path), own = file_name(path);
    Str stem = pcb_board_stem(own);
    char *dir = str_cstr(job->arena,
                         path.len > own.len ? str_sub(path, 0, path.len - own.len - 1) : S("."));
    Array(char *) names = {0};
    DIR *d = opendir(*dir ? dir : "/");
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        Str name = str_from_cstr(e->d_name);
        if (str_eq(name, own) || !pcb_is_board_file(name) || !str_starts_with(name, stem) ||
            str_ends_with(name, S(".kicad_pcb")))
            continue;
        array_push(&names, str_cstr(job->arena, name));
    }
    if (d) closedir(d);
    if (names.len) qsort(names.items, names.len, sizeof *names.items, name_cmp);
    for (usize i = 0; i < names.len; i++) {
        Str name = str_from_cstr(names.items[i]);
        char *file = str_cstr(job->arena, str_fmt(job->arena, "%s/%s", dir, names.items[i]));
        FileInfo info = os_file_info(file);
        Str text, error;
        if (!info.exists || info.is_dir) continue;
        PcbFormat format = PCB_FORMAT_NONE;
        bool ok = info.size <= PCB_MAX_BYTES && os_read_file(job->arena, file, &text);
        if (ok) format = pcb_sniff(name, text);
        usize before = job->board->layers.len;
        ok = ok && format != PCB_FORMAT_KICAD &&
             pcb_read(job->board, format, text, name, job->arena, &error);
        if (ok) {
            job->files++;
        } else {
            // What a file that stopped half way left is not part of the picture.
            while (job->board->layers.len > before) {
                PcbLayer *layer = array_pop(&job->board->layers);
                pcb_layer_free(layer);
                free(layer);
            }
            job->skipped++;
        }
    }
    array_free(&names);
}

static void read_done(void *arg) {
    ReadJob *job = arg;
    Pcb *p = find_pcb(job->app, job->id);
    if (p) {
        p->reading = false;
        if (job->board) {
            shared_release(p->shared);
            p->shared = calloc(1, sizeof *p->shared);
            ASSERT(p->shared);
            p->shared->refs = 1;
            p->shared->board = job->board;
            job->board = NULL;
            p->serial++;
            p->has_bounds = pcb_bounds(p->shared->board, &p->bounds);
            p->layers = (u32)p->shared->board->layers.len;
            p->files = job->files;
            p->skipped = job->skipped;
            p->whole_read = job->whole;
            p->state = IMAGE_READY;
            p->stale = false;
        } else if (p->state == IMAGE_READY) {
            // Text being typed is often not a board for a moment: keep what it last drew.
            p->stale = true;
        } else {
            p->state = IMAGE_FAILED;
            snprintf(p->error, sizeof p->error, "%s", job->error);
        }
        job->app->image_revision++;
        job->app->dirty = true;
    }
    pcb_board_free(job->board);
    arena_free(job->arena);
    free(job->path);
    free(job);
}

static void read_work(void *arg) {
    ReadJob *job = arg;
    Str name = file_name(str_from_cstr(job->path)), error = S("this file cannot be drawn");
    PcbFormat format = pcb_sniff(name, job->text);
    job->board = pcb_board_new();
    job->files = 1;
    if (job->too_large) error = S("this file is too large to draw");
    if (!job->too_large && pcb_read(job->board, format, job->text, name, job->arena, &error)) {
        if (job->whole && format != PCB_FORMAT_KICAD) read_siblings(job);
        pcb_finish(job->board);
    } else {
        snprintf(job->error, sizeof job->error, "%.*s", STR_ARG(error));
        pcb_board_free(job->board);
        job->board = NULL;
    }
    pool_post_main(job->app->pool, read_done, job);
}

static void read_start(App *app, Tab *t, Pcb *p, u64 version) {
    const Rope *text = buf_text(t->od->doc->buf);
    p->reading = true;
    p->read_once = true;
    p->text_version = version;
    p->whole_asked = p->whole;
    ReadJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    job->app = app;
    job->id = p->id;
    job->path = strdup(t->od->path);
    job->whole = p->whole;
    job->arena = arena_new(0);
    job->too_large = rope_len(text) > PCB_MAX_BYTES;
    if (!job->too_large) job->text = rope_to_str(text, job->arena);
    pool_submit_named(app->pool, "Boards", read_work, job);
}

// --- drawing ---------------------------------------------------------------------------------

static void draw_done(void *arg) {
    DrawJob *job = arg;
    Pcb *p = find_pcb(job->app, job->id);
    if (p) {
        p->drawing = false;
        u32 texture = job->pixels ? gfx_texture_new(job->app->renderer, job->pixels,
                                                    job->view.width, job->view.height)
                                  : 0;
        if (texture) {
            gfx_texture_free(job->app->renderer, p->texture);
            p->texture = texture;
            p->drawn = job->view;
            p->drawn_serial = job->serial;
            p->has_picture = true;
        }
        job->app->image_revision++;
        job->app->dirty = true;
    }
    shared_release(job->shared);
    free(job->pixels);
    free(job);
}

static void draw_work(void *arg) {
    DrawJob *job = arg;
    job->pixels = malloc((usize)job->view.width * (usize)job->view.height * 4);
    if (job->pixels && !pcb_render(job->shared->board, &job->view, job->pixels)) {
        free(job->pixels);
        job->pixels = NULL;
    }
    pool_post_main(job->app->pool, draw_done, job);
}

static void draw_start(App *app, Pcb *p, PcbView view) {
    p->drawing = true;
    DrawJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    job->app = app;
    job->id = p->id;
    job->shared = p->shared;
    job->shared->refs++;
    job->serial = p->serial;
    job->view = view;
    p->asked = view;
    p->asked_serial = p->serial;
    pool_submit_named(app->pool, "Boards", draw_work, job);
}

// The board's rectangle on the screen's axes, in millimetres, for the side the tab shows.
static PcbRect screen_box(const Pcb *p) {
    PcbRect b = p->bounds;
    return (PcbRect){p->bottom ? -b.x1 : b.x0, -b.y1, p->bottom ? -b.x0 : b.x1, -b.y0};
}

static f64 fit_scale(const App *app, const Pcb *p, RectF area) {
    PcbRect box = screen_box(p);
    f64 room = px(app, 32);
    f64 w = MAX(box.x1 - box.x0, 1e-3), h = MAX(box.y1 - box.y0, 1e-3);
    f64 fit = MIN((area.w - room) / w, (area.h - room) / h);
    return CLAMP(fit, (f64)MIN_ZOOM * MM_POINTS * app->scale,
                 (f64)MAX_ZOOM * MM_POINTS * app->scale);
}

// Pixels a millimetre of the board takes.
static f64 scale_of(const App *app, const Tab *t, const Pcb *p, RectF area) {
    return t->zoom > 0 ? (f64)t->zoom * MM_POINTS * app->scale : fit_scale(app, p, area);
}

static bool same_view(const PcbView *a, const PcbView *b) {
    return a->x == b->x && a->y == b->y && a->scale == b->scale && a->width == b->width &&
           a->height == b->height && a->bottom == b->bottom && a->show == b->show;
}

void pcb_draw(App *app, Tab *t, RectF area) {
    Pcb *p = pcb_of(app, t);
    u64 version = (u64)buf_text_edit_count(t->od->doc->buf);
    if (!p->reading && (!p->read_once || p->text_version != version || p->whole != p->whole_asked))
        read_start(app, t, p, version);
    if (p->state != IMAGE_READY) {
        preview_draw_message(app, area,
                             p->state == IMAGE_FAILED ? str_from_cstr(p->error) : S("loading..."));
        return;
    }
    if (!p->has_bounds) {
        preview_draw_message(app, area, S("this board has nothing to draw"));
        return;
    }
    PcbRect box = screen_box(p);
    f64 scale = scale_of(app, t, p, area);
    f64 w = (box.x1 - box.x0) * scale, h = (box.y1 - box.y0) * scale;
    // Never so far that the board is lost.
    f32 mx = MAX((f32)(w + area.w) * 0.5f - px(app, 40), 0),
        my = MAX((f32)(h + area.h) * 0.5f - px(app, 40), 0);
    t->pan_x = CLAMP(t->pan_x, -mx, mx);
    t->pan_y = CLAMP(t->pan_y, -my, my);
    // Where the middle of the board is, on a whole pixel so that the picture's pixels are
    // the screen's.
    f64 cx = (box.x0 + box.x1) * 0.5, cy = (box.y0 + box.y1) * 0.5;
    f64 ox = round(area.x + area.w * 0.5 + t->pan_x), oy = round(area.y + area.h * 0.5 + t->pan_y);
    // The part of the board in the pane, with two pixels around it for its soft edges.
    f64 left = floor(ox - w * 0.5) - 2, top = floor(oy - h * 0.5) - 2;
    f64 right = ceil(ox + w * 0.5) + 2, bottom = ceil(oy + h * 0.5) + 2;
    f64 seen_l = MAX(left, area.x), seen_t = MAX(top, area.y);
    f64 seen_r = MIN(right, area.x + area.w), seen_b = MIN(bottom, area.y + area.h);
    if (p->has_picture && p->drawn.bottom == p->bottom) {
        const PcbView *v = &p->drawn;
        f64 k = scale / v->scale;
        gfx_image(app->renderer, p->texture,
                  (RectF){(f32)(ox + (v->x - cx) * scale), (f32)(oy + (v->y - cy) * scale),
                          (f32)(v->width * k), (f32)(v->height * k)});
    }
    if (p->drawing || seen_r <= seen_l || seen_b <= seen_t) return;
    // Whether the picture in hand shows all of that as it is now.
    bool fresh = p->has_picture && p->drawn_serial == p->serial && p->drawn.scale == scale &&
                 p->drawn.bottom == p->bottom && p->drawn.show == p->show;
    if (fresh) {
        f64 dl = ox + (p->drawn.x - cx) * scale, dt = oy + (p->drawn.y - cy) * scale;
        fresh = dl <= seen_l + 0.01 && dt <= seen_t + 0.01 &&
                dl + p->drawn.width >= seen_r - 0.01 && dt + p->drawn.height >= seen_b - 0.01;
    }
    if (fresh) return;
    f64 margin_x = floor(area.w * MARGIN), margin_y = floor(area.h * MARGIN);
    f64 x0 = MAX(left, area.x - margin_x), y0 = MAX(top, area.y - margin_y);
    f64 x1 = MIN(right, area.x + area.w + margin_x), y1 = MIN(bottom, area.y + area.h + margin_y);
    if ((x1 - x0) * (y1 - y0) > MAX_PICTURE || x1 - x0 > PCB_MAX_PIXELS ||
        y1 - y0 > PCB_MAX_PIXELS) {
        // Too large with its margins: the pane alone, and no more than a picture may be.
        x0 = seen_l, y0 = seen_t;
        x1 = MIN(seen_r, x0 + PCB_MAX_PIXELS), y1 = MIN(seen_b, y0 + PCB_MAX_PIXELS);
    }
    PcbView view = {.x = cx + (x0 - ox) / scale,
                    .y = cy + (y0 - oy) / scale,
                    .scale = scale,
                    .width = (int)(x1 - x0),
                    .height = (int)(y1 - y0),
                    .bottom = p->bottom,
                    .show = p->show};
    if (view.width < 1 || view.height < 1) return;
    if (p->asked_serial == p->serial && same_view(&view, &p->asked)) return;
    draw_start(app, p, view);
}

void pcb_zoom_at(App *app, Tab *t, f32 factor, f32 x, f32 y) {
    Pcb *p = pcb_of(app, t);
    if (p->state != IMAGE_READY || !p->has_bounds) return;
    RectF area = t->view.area;
    f32 unit = MM_POINTS * app->scale;
    f32 old = (f32)scale_of(app, t, p, area) / unit;
    t->zoom = CLAMP(old * factor, MIN(MIN_ZOOM, old), MAX_ZOOM);
    // The point under (x, y) stays where it is.
    f32 k = t->zoom / old, cx = area.x + area.w * 0.5f, cy = area.y + area.h * 0.5f;
    t->pan_x = (x - cx) - ((x - cx) - t->pan_x) * k;
    t->pan_y = (y - cy) - ((y - cy) - t->pan_y) * k;
    app->dirty = true;
}

void pcb_set_zoom(App *app, Tab *t, f32 zoom) {
    t->zoom = zoom;
    t->pan_x = t->pan_y = 0;
    app->dirty = true;
}

static const struct {
    const char *name;
    u32 bit;
} k_kinds[] = {
    {"copper", PCB_KIND_BIT(PCB_COPPER)},   {"mask", PCB_KIND_BIT(PCB_MASK)},
    {"silkscreen", PCB_KIND_BIT(PCB_SILK)}, {"paste", PCB_KIND_BIT(PCB_PASTE)},
    {"outline", PCB_KIND_BIT(PCB_OUTLINE)}, {"holes", PCB_KIND_BIT(PCB_DRILL)},
    {"drawings", PCB_KIND_BIT(PCB_OTHER)},  {"inner layers", PCB_SHOW_INNER},
};

void pcb_status(App *app, Tab *t, char *out, usize cap) {
    out[0] = 0;
    const Pcb *p = t->pcb;
    if (!p || p->state != IMAGE_READY) {
        if (p && p->state == IMAGE_FAILED) snprintf(out, cap, "%s", p->error);
        return;
    }
    if (!p->has_bounds) {
        snprintf(out, cap, "nothing to draw");
        return;
    }
    f64 zoom = scale_of(app, t, p, t->view.area) / ((f64)MM_POINTS * app->scale) * 100;
    int n = snprintf(out, cap, "%.1f x %.1f mm   %u layer%s   %s   %.0f%%",
                     p->bounds.x1 - p->bounds.x0, p->bounds.y1 - p->bounds.y0, p->layers,
                     p->layers == 1 ? "" : "s", p->bottom ? "bottom" : "top", zoom);
    if (p->whole_read && n > 0 && (usize)n < cap)
        n += snprintf(out + n, cap - (usize)n, "   %u file%s", p->files, p->files == 1 ? "" : "s");
    if (p->skipped && n > 0 && (usize)n < cap)
        n += snprintf(out + n, cap - (usize)n, ", %u not read", p->skipped);
    // What is shown is the usual; what was changed is said.
    for (usize i = 0; i < ARRAY_LEN(k_kinds); i++) {
        bool on = p->show & k_kinds[i].bit, usual = PCB_SHOW_DEFAULT & k_kinds[i].bit;
        if (on != usual && n > 0 && (usize)n < cap)
            n += snprintf(out + n, cap - (usize)n, "   %s %s", on ? "with" : "no", k_kinds[i].name);
    }
    if (p->stale && n > 0 && (usize)n < cap)
        snprintf(out + n, cap - (usize)n, "   the text has an error: an earlier picture");
}

// --- actions ---------------------------------------------------------------------------------

static Tab *board_tab(App *app) {
    Tab *t = app_active_tab(app);
    return t && t->kind == TAB_IMAGE && preview_is_pcb(t->od) ? t : NULL;
}

bool pcb_enabled(App *app) {
    return board_tab(app) != NULL;
}

void act_pcb(App *app, int what, int kind) {
    Tab *t = board_tab(app);
    if (!t) {
        app_set_status(app, "no circuit board is shown");
        return;
    }
    Pcb *p = pcb_of(app, t);
    if (what == PCB_FLIP) {
        p->bottom = !p->bottom;
        // The same place of the board stays in the middle: left and right are exchanged.
        t->pan_x = -t->pan_x;
        app_set_status(app, "the board from %s", p->bottom ? "below" : "above");
    } else if (what == PCB_WHOLE) {
        if (str_ends_with(str_from_cstr(t->od->path), S(".kicad_pcb"))) {
            app_set_status(app, "a KiCad file is the whole board already");
            return;
        }
        p->whole = !p->whole;
        t->zoom = 0;
        t->pan_x = t->pan_y = 0;
        app_set_status(app, p->whole ? "the whole board, from the files next to this one"
                                     : "this file alone");
    } else {
        for (usize i = 0; i < ARRAY_LEN(k_kinds); i++) {
            if ((int)i != kind) continue;
            p->show ^= k_kinds[i].bit;
            app_set_status(app, "%s %s", k_kinds[i].name,
                           p->show & k_kinds[i].bit ? "shown" : "hidden");
        }
    }
    app->dirty = true;
}
