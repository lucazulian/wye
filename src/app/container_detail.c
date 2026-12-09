// A container's detail, in a tab of the dock (TAB_CONTAINER): a header with its state and the
// action buttons, the last events Docker sent about it, and four views: Info, Stats, Env and
// Config. One detail tab follows the selection; a pinned one keeps its container.
//
// Environment values are shown here and nowhere else. A value whose name matches
// "containers": {"mask_env"} is drawn as dots until clicked, one at a time, and is hidden again
// when the tab loses the keyboard. Copy copies what is shown, so a masked value stays masked.
#include "app/containers.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { VIEW_INFO, VIEW_STATS, VIEW_ENV, VIEW_CONFIG, VIEW_COUNT };
static const char *const k_views[VIEW_COUNT] = {"Info", "Stats", "Env", "Config"};

enum { BTN_RECREATE, BTN_REBUILD, BTN_RESTART, BTN_STOP, BTN_LOGS, BTN_COPY, BTN_COUNT };

struct ContainerDetail {
    char id[80];
    char name[128];
    int view;
    f64 scroll;   // pixels
    i32 revealed; // the env entry shown in clear, -1 for none
    RectF tabs[VIEW_COUNT];
    RectF buttons[BTN_COUNT];
    const char *button_action[BTN_COUNT];
    RectF port;
    RectF body;
    f32 row_h, body_top; // of the last frame, for clicks on env rows
    u32 env_first_row;   // the row index of the first env entry
    f64 max_scroll;
};

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

static Containers *cs(App *app) {
    return app->containers;
}

static DockerEntry *entry_of(App *app, const ContainerDetail *d) {
    Containers *c = cs(app);
    return c && d ? containers_entry(c, str_from_cstr(d->id)) : NULL;
}

static Tab *active_detail(App *app) {
    Tab *t = app_active_tab(app);
    return t && t->kind == TAB_CONTAINER && t->cdetail ? t : NULL;
}

DockerEntry *detail_target(App *app) {
    Containers *c = cs(app);
    if (!c) return NULL;
    Tab *t = active_detail(app);
    if (t) return entry_of(app, t->cdetail);
    return c->selected[0] ? containers_entry(c, str_from_cstr(c->selected)) : NULL;
}

bool detail_showing(App *app, const DockerEntry *e) {
    Containers *c = cs(app);
    if (!c || !e || !app->dock_visible || !app->dock || !app->dock->tabs.len) return false;
    Tab *t = app->dock->tabs.items[app->dock->active];
    return t->kind == TAB_CONTAINER && t->cdetail && str_eq(e->c.id, str_from_cstr(t->cdetail->id));
}

static void set_title(Tab *t, const DockerEntry *e, Containers *c) {
    char title[200];
    i32 p = containers_project_of(c, e);
    Str service = e->c.name;
    if (p >= 0) {
        for (usize i = 0; i < c->nodes.len; i++)
            if (c->nodes.items[i] == e) service = c->topo.service[i];
    }
    snprintf(title, sizeof title, "Container: %.*s", STR_ARG(service));
    if (t->od->title && !strcmp(t->od->title, title)) return;
    free(t->od->title);
    t->od->title = strdup(title);
}

void detail_open(App *app, const DockerEntry *e, bool logs) {
    Containers *c = cs(app);
    if (!c || !e) return;
    if (logs) {
        containers_open_logs(app, e, false);
        return;
    }
    // The detail that follows the selection is reused; pinned ones keep theirs.
    Tab *t = NULL;
    for (usize i = 0; i < c->details.len && !t; i++)
        if (!c->details.items[i]->pinned) t = c->details.items[i];
    for (usize i = 0; i < c->details.len; i++)
        if (str_eq(e->c.id, str_from_cstr(c->details.items[i]->cdetail->id)))
            t = c->details.items[i];
    if (!t) {
        OpenDoc *od = app_add_virtual(app, doc_new(1), "Container");
        t = app_dock_tab(app, od);
        t->kind = TAB_CONTAINER;
        t->cdetail = calloc(1, sizeof *t->cdetail);
        ASSERT(t->cdetail);
        t->cdetail->revealed = -1;
        array_push(&c->details, t);
    } else {
        app->dock_visible = true;
        for (usize i = 0; i < app->dock->tabs.len; i++)
            if (app->dock->tabs.items[i] == t) app_activate(app, app->dock, (u32)i);
    }
    ContainerDetail *d = t->cdetail;
    if (strncmp(d->id, e->c.id.ptr, e->c.id.len) != 0 || d->id[e->c.id.len]) {
        d->scroll = 0;
        d->revealed = -1;
    }
    snprintf(d->id, sizeof d->id, "%.*s", STR_ARG(e->c.id));
    snprintf(d->name, sizeof d->name, "%.*s", STR_ARG(e->c.name));
    set_title(t, e, c);
    app->dirty = true;
}

void detail_free(App *app, Tab *t) {
    Containers *c = cs(app);
    if (c)
        for (usize i = 0; i < c->details.len; i++)
            if (c->details.items[i] == t) {
                array_remove(&c->details, i);
                break;
            }
    free(t->cdetail);
    t->cdetail = NULL;
}

void detail_tick(App *app) {
    Containers *c = cs(app);
    if (!c) return;
    Tab *active = app_active_tab(app);
    for (usize i = 0; i < c->details.len; i++) {
        Tab *t = c->details.items[i];
        // A value shown in clear is hidden again as soon as the tab loses the keyboard.
        if (t != active && t->cdetail->revealed >= 0) {
            t->cdetail->revealed = -1;
            app->dirty = true;
        }
        DockerEntry *e = entry_of(app, t->cdetail);
        if (e) set_title(t, e, c);
    }
}

// --- the views, as rows of text
// --------------------------------------------------------------------

typedef struct Row {
    Str label, value;
    Color color;
    bool heading, hint;
    i32 env; // the env entry, or -1
} Row;
typedef Array(Row) Rows;

static void row(Rows *rows, Str label, Str value) {
    array_push(rows, ((Row){label, value, g_theme.text, false, false, -1}));
}

static void heading(Rows *rows, Str label) {
    array_push(rows, ((Row){label, S(""), g_theme.dim, true, false, -1}));
}

static void hint(Rows *rows, Str text) {
    array_push(rows, ((Row){S("Hint"), text, g_theme.warn, false, true, -1}));
}

static bool masked(App *app, Str name) {
    const ContainersSettings *s = &app->settings.containers;
    for (u32 m = 0; m < s->mask_count; m++) {
        Str pat = str_from_cstr(s->mask_env[m]);
        for (usize i = 0; pat.len && i + pat.len <= name.len; i++) {
            usize j = 0;
            while (j < pat.len) {
                char a = name.ptr[i + j], b = pat.ptr[j];
                if (a >= 'a' && a <= 'z') a = (char)(a - 32);
                if (b >= 'a' && b <= 'z') b = (char)(b - 32);
                if (a != b) break;
                j++;
            }
            if (j == pat.len) return true;
        }
    }
    return false;
}

static Str dots(Str value) {
    static const char k_dots[] = "••••••••••••";
    UNUSED(value); // the length is not shown either
    return S(k_dots);
}

// A value that is not masked by its name may still carry a password in a URL
// ("postgres://app:secret@db/app"): that part is drawn as dots.
static Str url_password_masked(Arena *a, Str value) {
    usize scheme = str_find(value, S("://"));
    if (scheme == STR_NPOS) return value;
    usize start = scheme + 3, at = STR_NPOS, colon = STR_NPOS;
    for (usize i = start; i < value.len; i++) {
        char ch = value.ptr[i];
        if (ch == '/' || ch == '?' || ch == '#') break;
        if (ch == ':' && colon == STR_NPOS) colon = i;
        if (ch == '@') at = i; // the last one: a password may hold '@'
    }
    if (at == STR_NPOS || colon == STR_NPOS || colon > at || colon + 1 == at) return value;
    return str_fmt(a, "%.*s••••••%.*s", (int)(colon + 1), value.ptr, (int)(value.len - at),
                   value.ptr + at);
}

static Str label_value(const DockerContainer *c, const char *key) {
    Str v;
    return docker_label(c, key, &v) ? v : S("");
}

static Str fmt_bytes(Arena *a, u64 b) {
    f64 mb = (f64)b / (1024.0 * 1024.0);
    return mb >= 1024 ? str_fmt(a, "%.2f GB", mb / 1024.0) : str_fmt(a, "%.1f MB", mb);
}

static void info_rows(Arena *a, Rows *rows, const DockerEntry *e) {
    const DockerContainer *c = &e->c;
    row(rows, S("Image"), c->image);
    row(rows, S("Image ID"), c->image_id);
    row(rows, S("Command"),
        e->inspect && e->inspect->command.len ? e->inspect->command : c->command);
    if (e->inspect && e->inspect->created.len)
        row(rows, S("Created"), e->inspect->created);
    else {
        char when[64];
        time_t t = (time_t)c->created;
        struct tm tm;
        gmtime_r(&t, &tm);
        strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S UTC", &tm);
        row(rows, S("Created"), str_dup(a, str_from_cstr(when)));
    }
    row(rows, S("Status"), c->status);
    Str project = label_value(c, "com.docker.compose.project");
    if (project.len) {
        heading(rows, S("Compose"));
        row(rows, S("Project"), project);
        row(rows, S("Service"), label_value(c, "com.docker.compose.service"));
        row(rows, S("Files"), label_value(c, "com.docker.compose.project.config_files"));
        row(rows, S("Folder"), label_value(c, "com.docker.compose.project.working_dir"));
    }
    heading(rows, S("Networks"));
    const DockerNetwork *nets =
        e->inspect && e->inspect->network_count ? e->inspect->networks : c->networks;
    u32 nn = e->inspect && e->inspect->network_count ? e->inspect->network_count : c->network_count;
    for (u32 i = 0; i < nn; i++) {
        Str aliases = S("");
        for (u32 k = 0; k < nets[i].alias_count; k++)
            aliases = str_fmt(a, "%.*s%s%.*s", STR_ARG(aliases), k ? ", " : "  aliases ",
                              STR_ARG(nets[i].aliases[k]));
        row(rows, nets[i].name, str_fmt(a, "%.*s%.*s", STR_ARG(nets[i].address), STR_ARG(aliases)));
    }
    if (!nn) row(rows, S("none"), S(""));
    heading(rows, S("Ports"));
    for (u32 i = 0; i < c->port_count; i++) {
        const DockerPort *p = &c->ports[i];
        Str v = p->public_port
                    ? str_fmt(a, "%.*s:%u -> %u/%.*s", STR_ARG(p->ip.len ? p->ip : S("*")),
                              p->public_port, p->private_port, STR_ARG(p->type))
                    : str_fmt(a, "%u/%.*s, not published", p->private_port, STR_ARG(p->type));
        row(rows, S(""), v);
    }
    if (!c->port_count) row(rows, S("none"), S(""));
    heading(rows, S("Mounts"));
    for (u32 i = 0; i < c->mount_count; i++) {
        const DockerMount *m = &c->mounts[i];
        row(rows, m->type,
            str_fmt(a, "%.*s -> %.*s %s", STR_ARG(m->source), STR_ARG(m->destination),
                    m->read_only ? "ro" : "rw"));
    }
    if (!c->mount_count) row(rows, S("none"), S(""));
}

static void config_rows(Arena *a, Rows *rows, const DockerEntry *e) {
    const DockerInspect *in = e->inspect;
    if (!in) {
        row(rows, S("Loading…"), S(""));
        return;
    }
    row(rows, S("Restart policy"), in->restart_policy.len ? in->restart_policy : S("no"));
    row(rows, S("Memory limit"), in->memory_limit ? fmt_bytes(a, in->memory_limit) : S("none"));
    row(rows, S("CPU limit"),
        in->nano_cpus ? str_fmt(a, "%.2f CPUs", (f64)in->nano_cpus / 1e9) : S("none"));
    static const char *const health[] = {"no health check", "starting", "healthy", "unhealthy"};
    row(rows, S("Health"), str_from_cstr(health[in->health]));
    if (in->health_test.len) row(rows, S("Check"), in->health_test);
    if (in->health_log.len) row(rows, S("Last result"), in->health_log);
    row(rows, S("Exit code"), str_fmt(a, "%d", in->exit_code));
    row(rows, S("TTY"), in->tty ? S("yes") : S("no"));
    // ContainerFlow's hints, as plain lines.
    if (!in->memory_limit) hint(rows, S("no memory limit"));
    if (!in->nano_cpus) hint(rows, S("no CPU limit"));
    if (!in->restart_policy.len || str_eq(in->restart_policy, S("no")))
        hint(rows, S("no restart policy"));
    Str image = e->c.image;
    usize slash = 0;
    for (usize i = 0; i < image.len; i++)
        if (image.ptr[i] == '/') slash = i + 1;
    Str last = str_sub(image, slash, image.len);
    if (str_find_char(last, '@') == STR_NPOS &&
        (str_find_char(last, ':') == STR_NPOS || str_ends_with(last, S(":latest"))))
        hint(rows, S("image tagged :latest"));
    heading(rows, S("Labels"));
    for (u32 i = 0; i < e->c.label_count; i++) row(rows, e->c.labels[i].key, e->c.labels[i].value);
}

static void env_rows(App *app, Arena *a, Rows *rows, const DockerEntry *e,
                     const ContainerDetail *d) {
    if (!e->inspect) {
        row(rows, S("Loading…"), S(""));
        return;
    }
    for (u32 i = 0; i < e->inspect->env_count; i++) {
        const DockerEnv *v = &e->inspect->env[i];
        bool hide = masked(app, v->name) && d->revealed != (i32)i;
        Str shown = hide                    ? dots(v->value)
                    : d->revealed == (i32)i ? v->value
                                            : url_password_masked(a, v->value);
        Row r = {v->name, shown, hide ? g_theme.dim : g_theme.text, false, false, (i32)i};
        array_push(rows, r);
    }
    if (!e->inspect->env_count) row(rows, S("none"), S(""));
}

static void build_rows(App *app, Arena *a, Rows *rows, const DockerEntry *e, ContainerDetail *d) {
    switch (d->view) {
    case VIEW_INFO:
        info_rows(a, rows, e);
        break;
    case VIEW_ENV:
        env_rows(app, a, rows, e, d);
        break;
    case VIEW_CONFIG:
        config_rows(a, rows, e);
        break;
    default:
        break;
    }
}

// --- drawing -------------------------------------------------------------------------------------

static f32 button(App *app, RectF *out, f32 right, f32 y, f32 h, const char *label, bool enabled,
                  bool danger) {
    FontSet *fs = app->ui_fonts;
    Str s = str_from_cstr(label);
    f32 w = ceilf(text_width(fs, s)) + px(app, 16);
    *out = (RectF){right - w, y, w, h};
    bool hot = enabled && rect_contains(*out, app->assist.mouse_x, app->assist.mouse_y);
    gfx_rect_styled(app->renderer, *out, hot ? g_theme.line_highlight : g_theme.panel, px(app, 5),
                    MAX(1, px(app, 1)), danger && enabled ? g_theme.bad : g_theme.panel_border);
    FontMetrics m = fontset_metrics(fs);
    draw_text(app->renderer, fs, s, out->x + px(app, 8),
              y + roundf((h - m.line_height) * 0.5f) + m.baseline,
              enabled ? g_theme.text : g_theme.dim, out->x, out->x + out->w);
    return out->x - px(app, 6);
}

static void sparkline(App *app, RectF box, const f32 *ring, const DockerEntry *e, f32 max,
                      Color color) {
    Renderer *r = app->renderer;
    gfx_rect_styled(r, box, color_alpha(color, 0.06f), px(app, 4), MAX(1, px(app, 1)),
                    color_alpha(color, 0.3f));
    u32 n = e->ring_count;
    if (!n || max <= 0) return;
    f32 bw = MAX(1, box.w / (f32)DOCKER_STATS_RING);
    for (u32 i = 0; i < n; i++) {
        u32 at = (e->ring_head + DOCKER_STATS_RING - n + i) % DOCKER_STATS_RING;
        f32 v = CLAMP(ring[at] / max, 0, 1);
        f32 h = MAX(1, roundf(v * (box.h - 2)));
        f32 x = box.x + box.w - (f32)(n - i) * bw;
        if (x < box.x) continue;
        gfx_rect(r, (RectF){x, box.y + box.h - 1 - h, bw, h}, color);
    }
}

static f32 stats_view(App *app, const DockerEntry *e, RectF body, f32 y) {
    Renderer *r = app->renderer;
    FontSet *fs = app->ui_fonts;
    FontMetrics m = fontset_metrics(fs);
    ArenaMark scratch = scratch_begin(NULL);
    f32 x = body.x + px(app, 12), w = MIN(body.w - px(app, 24), px(app, 640));
    bool running = e->c.state == DOCKER_RUNNING;
    f64 limit_cpu =
        e->inspect && e->inspect->nano_cpus ? (f64)e->inspect->nano_cpus / 1e9 * 100 : 0;
    u64 limit_mem = e->inspect && e->inspect->memory_limit ? e->inspect->memory_limit : 0;
    Str cpu = !running || e->cpu < 0 ? S("CPU –")
              : limit_cpu > 0
                  ? str_fmt(scratch.arena, "CPU %.1f%% of %.0f%% (its limit)", e->cpu, limit_cpu)
                  : str_fmt(scratch.arena, "CPU %.1f%%", e->cpu);
    Str mem = !running || !e->memory ? S("Memory –")
              : limit_mem            ? str_fmt(scratch.arena, "Memory %.*s of %.*s (its limit)",
                                               STR_ARG(fmt_bytes(scratch.arena, e->memory)),
                                               STR_ARG(fmt_bytes(scratch.arena, limit_mem)))
                                     : str_fmt(scratch.arena, "Memory %.*s, no limit",
                                               STR_ARG(fmt_bytes(scratch.arena, e->memory)));
    // Scaled to what was seen, a quarter above it: against the limit a quiet container would
    // be a flat line. The text above says the limit.
    f32 max_cpu = 0, max_mem = 0;
    for (u32 i = 0; i < DOCKER_STATS_RING; i++) {
        max_cpu = MAX(max_cpu, e->cpu_ring[i]);
        max_mem = MAX(max_mem, e->memory_ring[i]);
    }
    max_cpu = MAX(max_cpu * 1.25f, 1);
    max_mem = MAX(max_mem * 1.25f, 1);
    f32 chart_h = px(app, 56);
    draw_text(r, fs, cpu, x, y + m.baseline, g_theme.text, body.x, body.x + body.w);
    y += m.line_height + px(app, 4);
    sparkline(app, (RectF){x, y, w, chart_h}, e->cpu_ring, e, max_cpu, g_theme.meter_cpu);
    y += chart_h + px(app, 12);
    draw_text(r, fs, mem, x, y + m.baseline, g_theme.text, body.x, body.x + body.w);
    y += m.line_height + px(app, 4);
    sparkline(app, (RectF){x, y, w, chart_h}, e->memory_ring, e, max_mem, g_theme.meter_memory);
    y += chart_h + px(app, 8);
    draw_text(r, fs,
              app->settings.containers.stats
                  ? S("The last ten minutes, while its card was visible or selected.")
                  : S("Stats are off: \"containers\": {\"stats\": false}."),
              x, y + m.baseline, g_theme.dim, body.x, body.x + body.w);
    y += m.line_height;
    scratch_end(scratch);
    return y;
}

void detail_draw(App *app, Tab *t, RectF area, bool focused) {
    UNUSED(focused);
    ContainerDetail *d = t->cdetail;
    Renderer *r = app->renderer;
    FontSet *fs = app->ui_fonts;
    FontMetrics m = fontset_metrics(fs);
    gfx_rect(r, area, g_theme.background);
    if (!d) return;
    DockerEntry *e = entry_of(app, d);
    f32 pad = px(app, 12), lh = m.line_height;
    if (!e) {
        char text[256];
        snprintf(text, sizeof text,
                 cs(app) && cs(app)->tab ? "%s is gone."
                                         : "%s: open the Containers tab to follow it.",
                 d->name);
        draw_text(r, fs, str_from_cstr(text), area.x + pad, area.y + pad + m.baseline, g_theme.dim,
                  area.x, area.x + area.w);
        memset(d->buttons, 0, sizeof d->buttons);
        return;
    }
    gfx_clip(r, &area);
    ArenaMark scratch = scratch_begin(NULL);
    // The header: state dot, name, port, state; the buttons at the right.
    f32 y = area.y + px(app, 8), h = lh + px(app, 8);
    Color sc = docker_state_stopped(e->c.state)  ? g_theme.container_stopped
               : e->c.state == DOCKER_RESTARTING ? g_theme.container_restarting
                                                 : g_theme.container_running;
    f32 dot = px(app, 9);
    gfx_rect_styled(r, (RectF){area.x + pad, y + (h - dot) * 0.5f, dot, dot}, sc, dot * 0.5f, 0,
                    sc);
    f32 x = area.x + pad + dot + px(app, 8), base = y + roundf((h - lh) * 0.5f) + m.baseline;
    x = draw_text_styled(r, fs, e->c.name, x, base, g_theme.text, area.x, area.x + area.w,
                         FONT_BOLD);
    d->port = (RectF){0};
    for (u32 i = 0; i < e->c.port_count; i++) {
        if (!e->c.ports[i].public_port) continue;
        Str p = str_fmt(scratch.arena, ":%u", e->c.ports[i].public_port);
        f32 w = ceilf(text_width(fs, p));
        d->port = (RectF){x + px(app, 10), y, w, h};
        draw_text(r, fs, p, x + px(app, 10), base, g_theme.accent, area.x, area.x + area.w);
        x += px(app, 10) + w;
        break;
    }
    Str state =
        str_fmt(scratch.arena, "%s · %.*s", docker_state_name(e->c.state), STR_ARG(e->c.status));
    x = draw_text(r, fs, state, x + px(app, 12), base, g_theme.dim, area.x,
                  area.x + area.w * 0.55f);
    bool stopped = docker_state_stopped(e->c.state) || e->c.state == DOCKER_CREATED;
    static const char *const actions[BTN_COUNT] = {"container-recreate", "container-rebuild",
                                                   "container-restart",  NULL,
                                                   "container-logs",     "container-copy-name"};
    f32 right = area.x + area.w - pad;
    const char *stop_action = stopped ? "container-start" : "container-stop";
    d->button_action[BTN_STOP] = stop_action;
    right = button(app, &d->buttons[BTN_STOP], right, y, h, stopped ? "Start" : "Stop",
                   menus_enabled(app, stop_action), !stopped);
    for (int i = BTN_RESTART; i >= BTN_RECREATE; i--) {
        d->button_action[i] = actions[i];
        static const char *const labels[] = {"Recreate", "Rebuild", "Restart"};
        right = button(app, &d->buttons[i], right, y, h, labels[i], menus_enabled(app, actions[i]),
                       false);
    }
    d->button_action[BTN_LOGS] = actions[BTN_LOGS];
    right = button(app, &d->buttons[BTN_LOGS], right, y, h, "Logs",
                   menus_enabled(app, actions[BTN_LOGS]), false);
    UNUSED(right);
    y += h + px(app, 4);
    // Docker's events about it, the latest last.
    if (e->event_count) {
        Str events = S("");
        for (u32 i = 0; i < e->event_count; i++) {
            char when[16];
            time_t tt = (time_t)e->events[i].time;
            struct tm tm;
            localtime_r(&tt, &tm);
            strftime(when, sizeof when, "%H:%M:%S", &tm);
            events = str_fmt(scratch.arena, "%.*s%s%s %s", STR_ARG(events), i ? "   " : "", when,
                             e->events[i].action);
        }
        draw_text(r, fs, events, area.x + pad, y + m.baseline, g_theme.syn_operator, area.x,
                  area.x + area.w - pad);
        y += lh + px(app, 4);
    }
    const char *why;
    if (!containers_may_change(app, e, &why)) {
        draw_text(r, fs, str_from_cstr(why), area.x + pad, y + m.baseline, g_theme.dim, area.x,
                  area.x + area.w - pad);
        y += lh + px(app, 4);
    }
    // The views.
    x = area.x + pad;
    for (int i = 0; i < VIEW_COUNT; i++) {
        Str s = str_from_cstr(k_views[i]);
        f32 w = ceilf(text_width(fs, s)) + px(app, 20);
        d->tabs[i] = (RectF){x, y, w, h};
        bool on = d->view == i;
        if (on)
            gfx_rect(r, (RectF){x, y + h - MAX(2, px(app, 2)), w, MAX(2, px(app, 2))},
                     g_theme.accent);
        draw_text(r, fs, s, x + px(app, 10), y + roundf((h - lh) * 0.5f) + m.baseline,
                  on ? g_theme.text : g_theme.dim, x, x + w);
        x += w;
    }
    if (d->view == VIEW_ENV) {
        d->button_action[BTN_COPY] = NULL;
        button(app, &d->buttons[BTN_COPY], area.x + area.w - pad, y, h, "Copy", true, false);
    } else {
        d->buttons[BTN_COPY] = (RectF){0};
    }
    y += h;
    gfx_rect(r, (RectF){area.x, y, area.w, MAX(1, px(app, 1))}, g_theme.gutter_line);
    y += px(app, 6);
    d->body = (RectF){area.x, y, area.w, area.y + area.h - y};
    gfx_clip(r, &d->body);
    f32 top = y - (f32)d->scroll;
    f32 end;
    if (d->view == VIEW_STATS) {
        end = stats_view(app, e, d->body, top);
    } else {
        Rows rows = {0};
        build_rows(app, scratch.arena, &rows, e, d);
        f32 rh = lh + px(app, 4);
        d->row_h = rh;
        d->body_top = top;
        f32 label_w = px(app, 150);
        for (usize i = 0; i < rows.len; i++) {
            f32 ry = top + (f32)i * rh;
            if (ry + rh < d->body.y || ry > d->body.y + d->body.h) continue;
            const Row *rw = &rows.items[i];
            f32 b = ry + roundf((rh - lh) * 0.5f) + m.baseline;
            if (rw->heading) {
                draw_text_styled(r, fs, rw->label, area.x + pad, b, g_theme.dim, area.x,
                                 area.x + area.w, FONT_BOLD);
                continue;
            }
            if (rw->env >= 0 && rect_contains((RectF){area.x, ry, area.w, rh}, app->assist.mouse_x,
                                              app->assist.mouse_y))
                gfx_rect(r, (RectF){area.x, ry, area.w, rh}, g_theme.line_highlight);
            draw_text(r, fs, rw->label, area.x + pad, b, rw->hint ? g_theme.warn : g_theme.dim,
                      area.x, area.x + pad + label_w - px(app, 8));
            draw_text(r, fs, rw->value, area.x + pad + label_w, b, rw->color, area.x,
                      area.x + area.w - pad);
        }
        end = top + (f32)rows.len * rh;
        array_free(&rows);
    }
    d->max_scroll = MAX(0, end + (f32)d->scroll - d->body.y - d->body.h + px(app, 12));
    d->scroll = CLAMP(d->scroll, 0, d->max_scroll);
    gfx_clip(r, NULL);
    scratch_end(scratch);
}

// --- input ---------------------------------------------------------------------------------------

static void copy_env(App *app, const DockerEntry *e, const ContainerDetail *d) {
    if (!e->inspect) return;
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf b = {0};
    for (u32 i = 0; i < e->inspect->env_count; i++) {
        const DockerEnv *v = &e->inspect->env[i];
        bool hide = masked(app, v->name) && d->revealed != (i32)i;
        Str value = hide                    ? dots(v->value)
                    : d->revealed == (i32)i ? v->value
                                            : url_password_masked(scratch.arena, v->value);
        array_append(&b, v->name.ptr, v->name.len);
        array_push(&b, '=');
        array_append(&b, value.ptr, value.len);
        array_push(&b, '\n');
    }
    clipboard_set((Str){(const char *)b.items, b.len});
    array_free(&b);
    scratch_end(scratch);
    app_set_status(app, "copied the environment as shown");
}

void detail_mouse_down(App *app, Tab *t, const Event *ev) {
    ContainerDetail *d = t->cdetail;
    if (!d) return;
    DockerEntry *e = entry_of(app, d);
    if (!e) return;
    for (int i = 0; i < VIEW_COUNT; i++)
        if (rect_contains(d->tabs[i], ev->x, ev->y)) {
            d->view = i;
            d->scroll = 0;
            app->dirty = true;
            return;
        }
    if (rect_contains(d->buttons[BTN_COPY], ev->x, ev->y) && d->view == VIEW_ENV) {
        copy_env(app, e, d);
        return;
    }
    for (int i = 0; i < BTN_COUNT; i++)
        if (rect_contains(d->buttons[i], ev->x, ev->y) && d->button_action[i]) {
            if (menus_enabled(app, d->button_action[i])) app_run_action(app, d->button_action[i]);
            return;
        }
    if (rect_contains(d->port, ev->x, ev->y)) {
        app_run_action(app, "container-open-port");
        return;
    }
    if (d->view == VIEW_ENV && rect_contains(d->body, ev->x, ev->y) && d->row_h > 0 && e->inspect) {
        i32 i = (i32)floorf((ev->y - d->body_top) / d->row_h);
        if (i >= 0 && (u32)i < e->inspect->env_count) {
            // One at a time: another click hides it again.
            d->revealed = d->revealed == i ? -1 : i;
            app->dirty = true;
        }
    }
}

void detail_scroll(App *app, Tab *t, const Event *ev) {
    ContainerDetail *d = t->cdetail;
    if (!d) return;
    d->scroll = CLAMP(d->scroll + ev->scroll_y, 0, d->max_scroll);
    app->dirty = true;
}

void detail_set_view(App *app, int view) {
    Tab *t = active_detail(app);
    Containers *c = cs(app);
    if (!t && c)
        for (usize i = 0; i < c->details.len && !t; i++)
            if (!c->details.items[i]->pinned) t = c->details.items[i];
    if (!t || view < 0 || view >= VIEW_COUNT) return;
    t->cdetail->view = view;
    t->cdetail->scroll = 0;
    app->dirty = true;
}

Str detail_state_text(App *app, Arena *arena) {
    Containers *c = cs(app);
    if (!c) return S("");
    ByteBuf out = {0};
    ArenaMark scratch = scratch_begin(arena);
    for (usize i = 0; i < c->details.len; i++) {
        ContainerDetail *d = c->details.items[i]->cdetail;
        DockerEntry *e = entry_of(app, d);
        Str line = str_fmt(scratch.arena, "detail %s view=%s%s\n", d->name, k_views[d->view],
                           e ? "" : " gone");
        array_append(&out, line.ptr, line.len);
        // Names only, and whether each is masked: never a value.
        for (u32 k = 0; e && e->inspect && k < e->inspect->env_count; k++) {
            const DockerEnv *v = &e->inspect->env[k];
            bool hide = masked(app, v->name) && d->revealed != (i32)k;
            bool url = !hide && d->revealed != (i32)k &&
                       url_password_masked(scratch.arena, v->value).ptr != v->value.ptr;
            Str env = str_fmt(scratch.arena, "env %s %.*s %s\n", d->name, STR_ARG(v->name),
                              hide  ? "masked"
                              : url ? "password-masked"
                                    : "shown");
            array_append(&out, env.ptr, env.len);
        }
    }
    scratch_end(scratch);
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}
