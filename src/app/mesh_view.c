// 3D models as pictures: an STL file drawn as the model it describes (src/mesh reads and
// draws it). A file in the text form is text first, and the model is its preview, drawn from
// the text as it is in the editor; a file in the binary form has no text, and its tab is the
// model, read from the file. The model is read and the picture drawn on the thread pool; a
// picture is the pane, from where the tab's viewer stands. Each tab has its own viewer.
#include "app/app.h"

#include "mesh/mesh.h"
#include "platform/os.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define MIN_ZOOM 0.05f
#define MAX_ZOOM 200.0f
#define MESH_MAX_BYTES MB(256)
// Where the viewer stands when a model opens: to its front right, a little above.
#define FIRST_YAW 45.0
#define FIRST_PITCH 30.0
// The degrees a drag of one point turns the model by.
#define TURN_PER_POINT 0.5
// How often a binary file is looked at for a change, as images are.
#define CHECK_NS 1000000000ull

// A model in hand, shared with the job that draws it. Counted on the main thread only.
typedef struct Shared {
    int refs;
    Mesh *mesh;
} Shared;

// What a picture was drawn from: the view, and how many of the pane's pixels one of its
// pixels covers on a side (more than one in a pane too large for a picture).
typedef struct Shot {
    MeshView view;
    int coarse;
} Shot;

struct MeshTab {
    u64 id;
    ImageState state;
    char error[128];
    bool read_once, reading, drawing;
    u64 version;    // of the text or of the file the model was read from, or is being read from
    u64 checked_ns; // when a binary file was last looked at
    Shared *shared;
    u32 serial; // a new one for each model
    bool stale; // the latest text was not a model: the picture is of an earlier one
    usize triangles;
    MeshVec size;
    f64 radius;
    f64 yaw, pitch; // where the viewer stands (MeshView)
    bool turning;   // the drag under way turns the model; else it moves it
    f64 turn_per_pixel;
    u32 texture;
    Shot drawn;
    u32 drawn_serial;
    bool has_picture;
    // The last picture asked for: one that could not be made is not asked for again.
    Shot asked;
    u32 asked_serial;
};

typedef struct ReadJob {
    App *app;
    u64 id;
    char *path; // of a binary file; NULL when the text is in hand
    Arena *arena;
    Str text;
    bool too_large;
    Mesh *mesh;
    char error[128];
} ReadJob;

typedef struct DrawJob {
    App *app;
    u64 id;
    Shared *shared;
    u32 serial;
    Shot shot;
    u8 *pixels;
} DrawJob;

static void shared_release(Shared *s) {
    if (s && --s->refs == 0) {
        mesh_free(s->mesh);
        free(s);
    }
}

static MeshTab *find_mesh(App *app, u64 id) {
    for (usize i = 0; i < app->meshes.len; i++)
        if (app->meshes.items[i]->id == id) return app->meshes.items[i];
    return NULL;
}

static MeshTab *mesh_of(App *app, Tab *t) {
    if (!t->mesh) {
        MeshTab *m = calloc(1, sizeof *m);
        ASSERT(m);
        m->id = ++app->mesh_serial;
        m->yaw = FIRST_YAW;
        m->pitch = FIRST_PITCH;
        array_push(&app->meshes, m);
        t->mesh = m;
    }
    return t->mesh;
}

static void mesh_tab_drop(App *app, MeshTab *m) {
    gfx_texture_free(app->win->renderer, m->texture);
    shared_release(m->shared);
    free(m);
}

void mesh_tab_free(App *app, Tab *t) {
    if (!t->mesh) return;
    for (usize i = 0; i < app->meshes.len; i++) {
        if (app->meshes.items[i] != t->mesh) continue;
        array_remove(&app->meshes, i);
        break;
    }
    mesh_tab_drop(app, t->mesh);
    t->mesh = NULL;
}

void meshes_shutdown(App *app) {
    // The tabs are closed by now; what is left belongs to nobody.
    for (usize i = 0; i < app->meshes.len; i++) mesh_tab_drop(app, app->meshes.items[i]);
    array_free(&app->meshes);
}

// --- reading ---------------------------------------------------------------------------------

static void read_done(void *arg) {
    ReadJob *job = arg;
    MeshTab *m = find_mesh(job->app, job->id);
    if (m) {
        m->reading = false;
        if (job->mesh) {
            shared_release(m->shared);
            m->shared = calloc(1, sizeof *m->shared);
            ASSERT(m->shared);
            m->shared->refs = 1;
            m->shared->mesh = job->mesh;
            m->serial++;
            m->triangles = job->mesh->triangles.len;
            m->size =
                (MeshVec){job->mesh->max.x - job->mesh->min.x, job->mesh->max.y - job->mesh->min.y,
                          job->mesh->max.z - job->mesh->min.z};
            m->radius = mesh_radius(job->mesh);
            job->mesh = NULL;
            m->state = IMAGE_READY;
            m->stale = false;
        } else if (m->state == IMAGE_READY) {
            // Text being typed is often not a model for a moment: keep what it last drew.
            m->stale = true;
        } else {
            m->state = IMAGE_FAILED;
            snprintf(m->error, sizeof m->error, "%s", job->error);
        }
        job->app->image_revision++;
        job->app->dirty = true;
    }
    mesh_free(job->mesh);
    arena_free(job->arena);
    free(job->path);
    free(job);
}

static void read_work(void *arg) {
    ReadJob *job = arg;
    Str error = S("this file is too large to draw");
    bool ok = !job->too_large;
    if (ok && job->path && !os_read_file(job->arena, job->path, &job->text)) {
        error = S("this file cannot be read");
        ok = false;
    }
    job->mesh = mesh_new();
    if (!ok || !stl_read(job->mesh, job->text, job->arena, &error)) {
        snprintf(job->error, sizeof job->error, "%.*s", STR_ARG(error));
        mesh_free(job->mesh);
        job->mesh = NULL;
    }
    pool_post_main(job->app->pool, read_done, job);
}

static void read_start(App *app, Tab *t, MeshTab *m, u64 version) {
    m->reading = true;
    m->read_once = true;
    m->version = version;
    ReadJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    job->app = app;
    job->id = m->id;
    job->arena = arena_new(0);
    if (t->od->binary) {
        job->path = strdup(t->od->path);
        job->too_large = os_file_info(t->od->path).size > MESH_MAX_BYTES;
    } else {
        const Rope *text = buf_text(t->od->doc->buf);
        job->too_large = rope_len(text) > MESH_MAX_BYTES;
        if (!job->too_large) job->text = rope_to_str(text, job->arena);
    }
    pool_submit_named(app->pool, "Models", read_work, job);
}

// What the model in hand should have been read from: the text as it is now, or the file as
// it was when last looked at.
static u64 source_version(App *app, Tab *t, MeshTab *m) {
    if (!t->od->binary) return (u64)buf_text_edit_count(t->od->doc->buf);
    if (m->read_once && app->now_ns - m->checked_ns < CHECK_NS) return m->version;
    m->checked_ns = app->now_ns;
    FileInfo info = os_file_info(t->od->path);
    return (u64)info.mtime_ns ^ info.size;
}

// --- drawing ---------------------------------------------------------------------------------

static void draw_done(void *arg) {
    DrawJob *job = arg;
    MeshTab *m = find_mesh(job->app, job->id);
    if (m) {
        m->drawing = false;
        u32 texture = job->pixels ? gfx_texture_new(job->app->win->renderer, job->pixels,
                                                    job->shot.view.width, job->shot.view.height)
                                  : 0;
        if (texture) {
            gfx_texture_free(job->app->win->renderer, m->texture);
            m->texture = texture;
            m->drawn = job->shot;
            m->drawn_serial = job->serial;
            m->has_picture = true;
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
    const MeshView *view = &job->shot.view;
    job->pixels = malloc((usize)view->width * (usize)view->height * 4);
    if (job->pixels && !mesh_render(job->shared->mesh, view, job->pixels)) {
        free(job->pixels);
        job->pixels = NULL;
    }
    pool_post_main(job->app->pool, draw_done, job);
}

static void draw_start(App *app, MeshTab *m, Shot shot) {
    m->drawing = true;
    DrawJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    job->app = app;
    job->id = m->id;
    job->shared = m->shared;
    job->shared->refs++;
    job->serial = m->serial;
    job->shot = shot;
    m->asked = shot;
    m->asked_serial = m->serial;
    pool_submit_named(app->pool, "Models", draw_work, job);
}

// How much larger than fitted the model is shown.
static f32 zoom_of(const Tab *t) {
    return t->zoom > 0 ? t->zoom : 1;
}

// Pixels a unit of the model takes when it fits the pane however it is turned.
static f64 fit_scale(const App *app, const MeshTab *m, RectF area) {
    f64 room = MAX(MIN(area.w, area.h) - px(app, 32), 1);
    return room / (2 * MAX(m->radius, 1e-30));
}

static bool same_shot(const Shot *a, const Shot *b) {
    const MeshView *v = &a->view, *w = &b->view;
    return a->coarse == b->coarse && v->yaw == w->yaw && v->pitch == w->pitch &&
           v->scale == w->scale && v->cx == w->cx && v->cy == w->cy && v->width == w->width &&
           v->height == w->height;
}

// The picture of the whole pane as the tab is now. False when there is no room for one.
static bool shot_of(const App *app, const Tab *t, const MeshTab *m, RectF area, Shot *out) {
    int w = (int)area.w, h = (int)area.h;
    if (w < 1 || h < 1) return false;
    int coarse = 1;
    while ((u64)(w / coarse) * (u64)(h / coarse) > MESH_MAX_SAMPLES) coarse++;
    f64 scale = fit_scale(app, m, area) * zoom_of(t) / coarse;
    *out = (Shot){.view = {.yaw = m->yaw,
                           .pitch = m->pitch,
                           .scale = MIN(scale, MESH_MAX_SCALE),
                           .cx = (area.w * 0.5 + t->pan_x) / coarse,
                           .cy = (area.h * 0.5 + t->pan_y) / coarse,
                           .width = MAX(w / coarse, 1),
                           .height = MAX(h / coarse, 1),
                           .color = {176, 190, 208}},
                  .coarse = coarse};
    return true;
}

void mesh_draw(App *app, Tab *t, RectF area) {
    MeshTab *m = mesh_of(app, t);
    u64 version = source_version(app, t, m);
    if (!m->reading && (!m->read_once || m->version != version)) read_start(app, t, m, version);
    if (m->state != IMAGE_READY) {
        preview_draw_message(app, area,
                             m->state == IMAGE_FAILED ? str_from_cstr(m->error) : S("loading..."));
        return;
    }
    if (!m->triangles) {
        preview_draw_message(app, area, S("this model has no triangles"));
        return;
    }
    // Never so far that the model is lost.
    f32 reach = (f32)(fit_scale(app, m, area) * zoom_of(t) * m->radius);
    f32 mx = MAX(reach + area.w * 0.5f - px(app, 40), 0),
        my = MAX(reach + area.h * 0.5f - px(app, 40), 0);
    t->pan_x = CLAMP(t->pan_x, -mx, mx);
    t->pan_y = CLAMP(t->pan_y, -my, my);
    // The picture in hand stays, stretched over the pane, until the next one is ready.
    if (m->has_picture) gfx_image(app->win->renderer, m->texture, area);
    Shot shot;
    if (m->drawing || !shot_of(app, t, m, area, &shot)) return;
    if (m->has_picture && m->drawn_serial == m->serial && same_shot(&shot, &m->drawn)) return;
    if (m->asked_serial == m->serial && same_shot(&shot, &m->asked)) return;
    draw_start(app, m, shot);
}

void mesh_zoom_at(App *app, Tab *t, f32 factor, f32 x, f32 y) {
    MeshTab *m = mesh_of(app, t);
    if (m->state != IMAGE_READY || !m->triangles) return;
    RectF area = t->view.area;
    f32 old = zoom_of(t);
    t->zoom = CLAMP(old * factor, MIN_ZOOM, MAX_ZOOM);
    // The point under (x, y) stays where it is.
    f32 k = t->zoom / old, cx = area.x + area.w * 0.5f, cy = area.y + area.h * 0.5f;
    t->pan_x = (x - cx) - ((x - cx) - t->pan_x) * k;
    t->pan_y = (y - cy) - ((y - cy) - t->pan_y) * k;
    app->dirty = true;
}

void mesh_fit(App *app, Tab *t) {
    t->zoom = 0;
    t->pan_x = t->pan_y = 0;
    app->dirty = true;
}

void mesh_drag_start(App *app, Tab *t, bool turn) {
    MeshTab *m = mesh_of(app, t);
    m->turning = turn;
    m->turn_per_pixel = TURN_PER_POINT / app->win->scale;
}

bool mesh_drag(Tab *t, f32 dx, f32 dy) {
    MeshTab *m = t->mesh;
    if (!m || !m->turning) return false;
    // The model follows the pointer: to the right, the viewer goes around it clockwise; down,
    // the viewer goes up.
    m->yaw = fmod(m->yaw - dx * m->turn_per_pixel, 360);
    if (m->yaw < 0) m->yaw += 360;
    m->pitch = CLAMP(m->pitch + dy * m->turn_per_pixel, -90, 90);
    return true;
}

void mesh_status(App *app, Tab *t, char *out, usize cap) {
    UNUSED(app);
    out[0] = 0;
    const MeshTab *m = t->mesh;
    if (!m || m->state != IMAGE_READY) {
        if (m && m->state == IMAGE_FAILED) snprintf(out, cap, "%s", m->error);
        return;
    }
    if (!m->triangles) {
        snprintf(out, cap, "no triangles");
        return;
    }
    int n = snprintf(out, cap,
                     "%zu triangle%s   %.4g x %.4g x %.4g   around %.0f, above %.0f   "
                     "%.0f%%",
                     m->triangles, m->triangles == 1 ? "" : "s", (f64)m->size.x, (f64)m->size.y,
                     (f64)m->size.z, m->yaw, m->pitch, (f64)zoom_of(t) * 100);
    if (m->stale && n > 0 && (usize)n < cap)
        snprintf(out + n, cap - (usize)n, "   the %s has an error: an earlier picture",
                 t->od->binary ? "file" : "text");
}

// --- actions ---------------------------------------------------------------------------------

static const struct {
    const char *name;
    f64 yaw, pitch;
} k_views[] = {
    {"as it opened", FIRST_YAW, FIRST_PITCH},
    {"from the front", 0, 0},
    {"from the back", 180, 0},
    {"from the left", 270, 0},
    {"from the right", 90, 0},
    {"from the top", 0, 90},
    {"from the bottom", 0, -90},
};

static Tab *mesh_tab(App *app) {
    Tab *t = app_active_tab(app);
    return t && t->kind == TAB_IMAGE && preview_is_mesh(t->od) ? t : NULL;
}

bool mesh_enabled(App *app) {
    return mesh_tab(app) != NULL;
}

void act_mesh(App *app, int view, int b) {
    UNUSED(b);
    Tab *t = mesh_tab(app);
    if (!t) {
        app_set_status(app, "no 3D model is shown");
        return;
    }
    if (view < 0 || view >= (int)ARRAY_LEN(k_views)) return;
    MeshTab *m = mesh_of(app, t);
    m->yaw = k_views[view].yaw;
    m->pitch = k_views[view].pitch;
    mesh_fit(app, t);
    app_set_status(app, "the model %s", k_views[view].name);
}
