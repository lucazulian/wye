// The Containers tab and the Podman tab: the containers of the machine drawn as a graph, one
// tinted box per Compose project (or Podman pod), one card per container, and the links between
// them coloured by the kind of service they lead to. The canvas pans and zooms; what is drawn
// depends on the zoom (levels of detail), and only what is in the pane is drawn at all, so a
// machine of two hundred containers costs little more than one of ten.
//
// The engine, and so every request to the Docker socket, lives exactly as long as the tab. The
// headless modules do the work: docker/engine.c talks to Docker, docker/topology.c finds the
// projects and links, docker/layout.c places everything. This file turns their output into
// cards and boxes, draws them, and maps input to the named actions of k_actions.
#include "app/containers.h"

#include "base/json.h"
#include "platform/os.h"
#include "platform/process.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIN_ZOOM 0.05f
#define MAX_ZOOM 3.0f
#define DETAIL_ZOOM 0.6f // above: every text of a card
#define TITLE_ZOOM 0.35f // above: titles, dots and bars; below: tiles
#define DOT_SPACING 24.0f
#define MINIMAP_W 180.0f
#define MINIMAP_H 120.0f

static bool same_str(Str a, const char *b) {
    return str_eq(a, str_from_cstr(b));
}

// What differs between the engines, beyond where the socket is found.
typedef struct EngineInfo {
    const char *name;     // in messages
    const char *tab;      // the graph tab's title
    const char *program;  // run in a terminal: logs, shells, Compose
    const char *host_env; // that program's variable for the socket
    const char *ask;      // how to point Wye at it, when it was not found
    const char *counted;  // the status bar's word: "31/34 containers"
    const char *show;     // the action that opens the tab
} EngineInfo;

static const EngineInfo k_engines[CONTAINER_ENGINES] = {
    [CONTAINER_DOCKER] = {"Docker", "Containers", "docker", "DOCKER_HOST",
                          "Set \"containers\": {\"host\": \"unix:///path\"} or DOCKER_HOST.",
                          "containers", "containers-show"},
    [CONTAINER_PODMAN] = {"Podman", "Podman", "podman", "CONTAINER_HOST",
                          "Set \"podman\": {\"host\": \"unix:///path\"} or CONTAINER_HOST, or "
                          "install podman.",
                          "Podman", "podman-show"},
};

static const EngineInfo *engine_info(const Containers *c) {
    return &k_engines[c->engine_kind];
}

const char *containers_engine_name(const Containers *c) {
    return engine_info(c)->name;
}

// --- fonts --------------------------------------------------------------------------------------

// Three sizes for the cards: the title, the body and the small text, resized with the zoom to
// whole pixels. They share the atlas of the text's set, as the keystrokes overlay's does.
enum { FONT_CARD_TITLE, FONT_CARD_BODY, FONT_CARD_SMALL, CARD_FONTS };
typedef struct CardFonts {
    FontSet *fonts[CARD_FONTS];
    f32 px[CARD_FONTS];
} CardFonts;
static const f32 k_font_pt[CARD_FONTS] = {13, 11, 10};

static void card_fonts_free(void *block) {
    CardFonts *c = block;
    for (u32 i = 0; i < CARD_FONTS; i++) fontset_free(c->fonts[i]);
}

static CardFonts *card_fonts(App *app) {
    return app_font_part(app, FONT_PART_CONTAINERS, sizeof(CardFonts), card_fonts_free);
}

static FontSet *card_font(App *app, u32 which, f32 zoom) {
    CardFonts *c = card_fonts(app);
    f32 size = MAX(4, roundf(k_font_pt[which] * zoom * app->win->scale));
    if (!c->fonts[which]) {
        char own[1024];
        const char *paths[40];
        u32 n = 0;
        if (app_ui_font_path(app, own, sizeof own)) paths[n++] = own;
        n += app_font_paths(app, paths + n, (u32)(ARRAY_LEN(paths) - n));
        c->fonts[which] = fontset_new_shared(app->win->fonts, paths, n, size);
        c->px[which] = size;
        if (!c->fonts[which]) return app->win->ui_fonts;
        fontset_begin_frame(c->fonts[which]);
    } else if (c->px[which] != size) {
        fontset_set_size(c->fonts[which], size);
        c->px[which] = size;
    }
    return c->fonts[which];
}

static void begin_fonts(App *app) {
    CardFonts *c = card_fonts(app);
    for (u32 i = 0; i < CARD_FONTS; i++)
        if (c->fonts[i]) fontset_begin_frame(c->fonts[i]);
}

// --- state --------------------------------------------------------------------------------------

Containers *containers_of(App *app, ContainerEngine engine) {
    Containers **slot = &app->containers[engine];
    if (!*slot) {
        *slot = calloc(1, sizeof **slot);
        ASSERT(*slot);
        (*slot)->engine_kind = engine;
        (*slot)->drag_card = -1;
        (*slot)->last_click_card = -1;
    }
    return *slot;
}

Containers *containers_for_tab(App *app, Tab *t) {
    if (t->kind == TAB_CONTAINER) return detail_owner(t);
    if (t->kind != TAB_CONTAINERS) return NULL;
    for (u32 k = 0; k < CONTAINER_ENGINES; k++)
        if (app->containers[k] && app->containers[k]->tab == t) return app->containers[k];
    return NULL;
}

Containers *containers_current(App *app) {
    Tab *t = app_active_tab(app);
    Containers *c = t ? containers_for_tab(app, t) : NULL;
    return c ? c : app->containers[app->containers_last];
}

// The tab was used: its instance is the one actions from elsewhere are about.
static void used(App *app, Containers *c) {
    app->containers_last = (u8)c->engine_kind;
}

void containers_init(App *app) {
    UNUSED(app); // nothing until the tab is opened
}

static void free_graph(Containers *c) {
    arena_free(c->topo_arena);
    arena_free(c->layout_arena);
    c->topo_arena = c->layout_arena = NULL;
    memset(&c->topo, 0, sizeof c->topo);
    memset(&c->layout, 0, sizeof c->layout);
    array_free(&c->nodes);
    array_free(&c->cards);
    array_free(&c->boxes);
    array_free(&c->links);
    array_free(&c->points);
    array_free(&c->routes);
}

static void stop_engine(Containers *c) {
    docker_engine_free(c->engine);
    c->engine = NULL;
    // The service Wye started for Podman ends with the tab, as the engine does.
    podman_service_free(c->service);
    c->service = NULL;
    docker_machine_free(&c->bench_machine);
    c->bench = false;
    free_graph(c);
    c->built_generation = 0;
}

static void free_instance(Containers *c) {
    stop_engine(c);
    for (usize i = 0; i < c->memory.len; i++) array_free(&c->memory.items[i].pos);
    array_free(&c->memory);
    array_free(&c->pins);
    for (usize i = 0; i < c->hidden.len; i++) free(c->hidden.items[i]);
    array_free(&c->hidden);
    array_free(&c->details);
    free(c);
}

void containers_shutdown(App *app) {
    for (u32 k = 0; k < CONTAINER_ENGINES; k++) {
        if (app->containers[k]) free_instance(app->containers[k]);
        app->containers[k] = NULL;
    }
}

static DockerMachine *machine_of(Containers *c) {
    if (c->engine) return docker_engine_machine(c->engine);
    return c->bench ? &c->bench_machine : NULL;
}

static void wake_window(void *user) {
    platform_wake();
}

static void start_docker_engine(App *app, Containers *c) {
    const ContainersSettings *s = &app->settings.containers;
    DockerEngineOptions o = {.socket = c->endpoint.path,
                             .pods = c->engine_kind == CONTAINER_PODMAN,
                             .stats = s->stats,
                             .stats_interval_ms = s->stats_interval_ms};
    c->engine = docker_engine_new(&o, wake_window, app->win->window);
}

static void find_docker(App *app, Containers *c) {
    const ContainersSettings *s = &app->settings.containers;
    DockerLookup lookup;
    docker_lookup_from_env(&lookup, s->host);
    c->endpoint_found = docker_endpoint_find(&lookup, &c->endpoint);
    if (s->host_refused && !s->host[0]) {
        snprintf(c->endpoint.error, sizeof c->endpoint.error,
                 "\"containers\": \"host\" must be unix:///path; Docker over the network is not "
                 "supported");
        c->endpoint_found = false;
    }
}

static void find_podman(App *app, Containers *c) {
    const PodmanSettings *s = &app->settings.podman;
    DockerLookup lookup;
    docker_lookup_from_env(&lookup, s->host);
    c->endpoint_found = podman_endpoint_find(&lookup, &c->endpoint);
    if (s->host_refused && !s->host[0]) {
        snprintf(c->endpoint.error, sizeof c->endpoint.error,
                 "\"podman\": \"host\" must be unix:///path; Podman over the network is not "
                 "supported");
        c->endpoint_found = false;
        return;
    }
    // No socket: the podman program says where a machine's is, or serves one.
    if (!c->endpoint_found && c->endpoint.rule == DOCKER_RULE_NONE)
        c->service = podman_service_new(s->program, wake_window, app->win->window);
}

static void start_engine(App *app, Containers *c) {
    if (c->engine_kind == CONTAINER_PODMAN)
        find_podman(app, c);
    else
        find_docker(app, c);
    if (c->endpoint_found) start_docker_engine(app, c);
}

// The podman program's answer: the socket, then the engine on it.
static void poll_service(App *app, Containers *c) {
    if (podman_service_poll(c->service, app->now_ns)) app->dirty = true;
    // Failed from the start too, when the program could not be run.
    PodmanServiceState st = podman_service_state(c->service);
    if (st == PODMAN_FAILED)
        snprintf(c->endpoint.error, sizeof c->endpoint.error, "%s",
                 podman_service_error(c->service));
    if (st != PODMAN_READY) return;
    c->endpoint = (DockerEndpoint){.rule = DOCKER_RULE_PROGRAM, .ok = true};
    snprintf(c->endpoint.path, sizeof c->endpoint.path, "%s", podman_service_socket(c->service));
    snprintf(c->endpoint.why, sizeof c->endpoint.why, "%s", podman_service_why(c->service));
    c->endpoint_found = true;
    start_docker_engine(app, c);
}

// --- the graph ----------------------------------------------------------------------------------

i32 containers_card_of(Containers *c, Str id) {
    for (usize i = 0; i < c->cards.len; i++)
        if (str_eq(c->cards.items[i].entry->c.id, id)) return (i32)i;
    return -1;
}

DockerEntry *containers_entry(Containers *c, Str id) {
    DockerMachine *m = machine_of(c);
    return m && id.len ? docker_machine_find(m, id) : NULL;
}

i32 containers_project_of(Containers *c, const DockerEntry *e) {
    for (usize i = 0; e && i < c->nodes.len; i++)
        if (c->nodes.items[i] == e) return (i32)c->topo.project_of[i];
    return -1;
}

static bool project_hidden(Containers *c, Str name) {
    for (usize i = 0; i < c->hidden.len; i++)
        if (same_str(name, c->hidden.items[i])) return true;
    return false;
}

static Color box_tint(Str project) {
    // By a hash of the name, so that a project keeps its colour from run to run.
    return (&g_theme.graph_box0)[str_hash(project) % 6];
}

static Color kind_color(DockerKind k) {
    switch (k) {
    case DOCKER_KIND_DATABASE:
        return g_theme.link_database;
    case DOCKER_KIND_CACHE:
        return g_theme.link_cache;
    case DOCKER_KIND_BROKER:
        return g_theme.link_broker;
    case DOCKER_KIND_PROXY:
        return g_theme.link_proxy;
    default:
        return g_theme.link_other;
    }
}

static Color state_color(const DockerEntry *e) {
    if (e->c.state == DOCKER_RESTARTING) return g_theme.container_restarting;
    if (docker_state_stopped(e->c.state) || e->c.state == DOCKER_CREATED)
        return g_theme.container_stopped;
    if (e->inspect && e->inspect->health == DOCKER_HEALTH_UNHEALTHY)
        return g_theme.container_restarting;
    return e->c.state == DOCKER_PAUSED ? g_theme.dim : g_theme.container_running;
}

static UiIcon icon_of(DockerIcon i) {
    static const UiIcon icons[] = {UI_CONTAINER, UI_DB,     UI_CACHE, UI_BROKER,
                                   UI_PROXY,     UI_WORKER, UI_KEY,   UI_SERVER};
    return (u32)i < ARRAY_LEN(icons) ? icons[i] : UI_CONTAINER;
}

static void load_pins(App *app, Containers *c) {
    if (c->pins_loaded) return;
    c->pins_loaded = true;
    ArenaMark scratch = scratch_begin(NULL);
    Str path =
        str_fmt(scratch.arena, "%.*s/containers/layout.json", STR_ARG(config_dir(scratch.arena)));
    Str text;
    if (os_read_file(scratch.arena, str_cstr(scratch.arena, path), &text)) {
        JsonValue *root = json_parse(scratch.arena, text, NULL);
        JsonValue *pins = json_get(root, "pins");
        for (u32 i = 0; pins && pins->type == JSON_OBJECT && i < pins->member_count; i++) {
            JsonValue *v = pins->members[i].value;
            if (v->type != JSON_ARRAY || v->item_count != 2) continue;
            if (pins->members[i].key.len >= CONTAINER_KEY) continue;
            CPin p = {.x = (f32)json_num(json_at(v, 0), 0), .y = (f32)json_num(json_at(v, 1), 0)};
            if (!isfinite(p.x) || !isfinite(p.y) || fabsf(p.x) > 1e6f || fabsf(p.y) > 1e6f)
                continue;
            snprintf(p.key, sizeof p.key, "%.*s", STR_ARG(pins->members[i].key));
            array_push(&c->pins, p);
        }
    }
    scratch_end(scratch);
}

// Positions only, under keys made of project and service names: nothing of the environment.
static void save_pins(App *app, Containers *c) {
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = str_fmt(scratch.arena, "%.*s/containers", STR_ARG(config_dir(scratch.arena)));
    os_make_dir(str_cstr(scratch.arena, dir));
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "pins");
    json_begin_object(&w);
    for (usize i = 0; i < c->pins.len; i++) {
        json_key(&w, c->pins.items[i].key);
        json_begin_array(&w);
        json_write_num(&w, roundf(c->pins.items[i].x));
        json_write_num(&w, roundf(c->pins.items[i].y));
        json_end_array(&w);
    }
    json_end_object(&w);
    json_end_object(&w);
    array_push(&out, '\n');
    Str path = str_fmt(scratch.arena, "%.*s/layout.json", STR_ARG(dir));
    wye_keep(app->wye, str_cstr(scratch.arena, path), (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
}

static CPin *find_pin(Containers *c, const char *key) {
    for (usize i = 0; i < c->pins.len; i++)
        if (!strcmp(c->pins.items[i].key, key)) return &c->pins.items[i];
    return NULL;
}

static CBoxMemory *find_memory(Containers *c, Str project) {
    for (usize i = 0; i < c->memory.len; i++)
        if (same_str(project, c->memory.items[i].project)) return &c->memory.items[i];
    return NULL;
}

static bool filter_matches(const Containers *c, const DockerEntry *e, Str service) {
    if (!c->filter[0]) return true;
    Str f = str_from_cstr(c->filter);
    // Without regard to case, in the service, the container's name or the image.
    Str fields[] = {service, e->c.name, e->c.image};
    for (usize k = 0; k < ARRAY_LEN(fields); k++) {
        Str s = fields[k];
        for (usize i = 0; i + f.len <= s.len; i++) {
            usize j = 0;
            while (j < f.len) {
                char a = s.ptr[i + j], b = f.ptr[j];
                if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
                if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
                if (a != b) break;
                j++;
            }
            if (j == f.len) return true;
        }
    }
    return false;
}

static void apply_filter(Containers *c) {
    for (usize i = 0; i < c->cards.len; i++) {
        CCard *k = &c->cards.items[i];
        k->dimmed = !filter_matches(c, k->entry, c->topo.service[k->node]);
    }
}

bool containers_may_change(App *app, const DockerEntry *e, const char **why) {
    const char *reason = NULL;
    switch (app->settings.containers.actions) {
    case CONTAINER_ACTIONS_ALL:
        break;
    case CONTAINER_ACTIONS_PROJECT: {
        Str dir;
        Str root = str_from_cstr(app->root);
        bool inside = e && docker_label(&e->c, "com.docker.compose.project.working_dir", &dir) &&
                      str_starts_with(dir, root) &&
                      (dir.len == root.len || dir.ptr[root.len] == '/');
        if (!inside)
            reason = "\"containers\": \"actions\" is \"project\" and its Compose folder is not "
                     "inside this project";
        break;
    }
    default:
        reason = "\"containers\": \"actions\" is \"none\": look only";
    }
    if (why) *why = reason;
    return reason == NULL;
}

static u64 hash_mix(u64 h, Str s) {
    return hash_u64(h ^ str_hash(s)) + 0x9e3779b97f4a7c15ull;
}

static void rebuild(App *app, Containers *c) {
    DockerMachine *m = machine_of(c);
    load_pins(app, c);
    free_graph(c);
    c->rebuild = false;
    if (!m) return;
    c->built_generation = m->generation;
    c->topo_arena = arena_new(KB(64));
    c->layout_arena = arena_new(KB(64));
    bool show_stopped = app->settings.containers.show_stopped;
    for (usize i = 0; i < m->entries.len; i++) {
        DockerEntry *e = m->entries.items[i];
        // A pod's infra container only holds its namespaces: nothing to look at.
        if (e->infra || (!show_stopped && docker_state_stopped(e->c.state))) continue;
        array_push(&c->nodes, e);
    }
    u32 n = (u32)c->nodes.len;
    DockerNode *nodes = arena_alloc_n(c->topo_arena, DockerNode, n + 1);
    for (u32 i = 0; i < n; i++)
        nodes[i] = (DockerNode){&c->nodes.items[i]->c, c->nodes.items[i]->inspect,
                                str_from_cstr(c->nodes.items[i]->pod)};
    docker_topology_build(c->topo_arena, nodes, n, &c->topo);
    // Boxes and cards, for the projects shown.
    i32 *card_of = arena_alloc_n(c->topo_arena, i32, n + 1);
    for (u32 i = 0; i < n; i++) card_of[i] = -1;
    for (u32 p = 0; p < c->topo.project_count; p++) {
        const DockerProject *proj = &c->topo.projects[p];
        if (project_hidden(c, proj->name) || !proj->member_count) continue;
        CBox box = {.project = p,
                    .tint = box_tint(proj->standalone ? S("Standalone") : proj->name)};
        u32 bi = (u32)c->boxes.len;
        array_push(&c->boxes, box);
        for (u32 k = 0; k < proj->member_count; k++) {
            u32 node = proj->members[k];
            CCard card = {.entry = c->nodes.items[node], .node = node, .box = bi};
            Str service = c->topo.service[node];
            u32 same = 0;
            for (u32 j = 0; j < proj->member_count; j++)
                same += str_eq(c->topo.service[proj->members[j]], service);
            if (same > 1)
                snprintf(card.key, sizeof card.key, "%.*s/%.*s/%.*s", STR_ARG(proj->name),
                         STR_ARG(service), STR_ARG(card.entry->c.name));
            else
                snprintf(card.key, sizeof card.key, "%.*s/%.*s", STR_ARG(proj->name),
                         STR_ARG(service));
            card.locked = !containers_may_change(app, card.entry, NULL);
            card_of[node] = (i32)c->cards.len;
            array_push(&c->cards, card);
        }
    }
    for (u32 i = 0; i < c->topo.link_count; i++) {
        const DockerLink *l = &c->topo.links[i];
        if (card_of[l->from] < 0 || card_of[l->to] < 0) continue;
        CLink link = {(u32)card_of[l->from], (u32)card_of[l->to], l->kind, ""};
        snprintf(link.label, sizeof link.label, "%s", l->label);
        array_push(&c->links, link);
    }
    // The layout: a box whose cards are the same as last time keeps them where they were, and a
    // pinned card stays where it was dropped.
    u32 nc = (u32)c->cards.len, nl = (u32)c->links.len;
    LayoutCard *lc = arena_alloc_n(c->layout_arena, LayoutCard, nc + 1);
    LayoutEdge *le = arena_alloc_n(c->layout_arena, LayoutEdge, nl + 1);
    u64 *box_hash = arena_alloc_n(c->layout_arena, u64, c->boxes.len + 1);
    for (u32 i = 0; i < nc; i++)
        box_hash[c->cards.items[i].box] =
            hash_mix(box_hash[c->cards.items[i].box], str_from_cstr(c->cards.items[i].key));
    for (u32 b = 0; b < c->boxes.len; b++) {
        Str name = c->topo.projects[c->boxes.items[b].project].name;
        CBoxMemory *mem = find_memory(c, name);
        u32 first = 0, count = 0;
        for (u32 i = 0; i < nc; i++) {
            if (c->cards.items[i].box != b) continue;
            if (!count) first = i;
            count++;
        }
        bool keep = mem && mem->cards_hash == box_hash[b] && mem->pos.len == count;
        for (u32 k = 0; k < count; k++) {
            CCard *card = &c->cards.items[first + k];
            LayoutCard *l = &lc[first + k];
            l->box = b;
            CPin *pin = find_pin(c, card->key);
            if (pin) {
                *l = (LayoutCard){b, true, pin->x, pin->y};
            } else if (keep) {
                *l = (LayoutCard){b, true, mem->pos.items[k].x, mem->pos.items[k].y};
            }
        }
    }
    for (u32 i = 0; i < nl; i++) le[i] = (LayoutEdge){c->links.items[i].from, c->links.items[i].to};
    f32 aspect = c->area.h > 0 ? c->area.w / c->area.h : 1.6f;
    LayoutInput in = {lc, nc, le, nl, (u32)c->boxes.len, aspect};
    if (!layout_compute(c->layout_arena, &in, &c->layout)) {
        // Too many cards or links for the layout's bounds: nothing is drawn rather than a mess.
        array_clear(&c->cards);
        array_clear(&c->boxes);
        array_clear(&c->links);
        return;
    }
    for (u32 b = 0; b < c->boxes.len; b++) c->boxes.items[b].rect = c->layout.boxes[b];
    for (u32 i = 0; i < nc; i++) c->cards.items[i].rect = c->layout.cards[i];
    for (u32 i = 0; i < nl; i++) {
        LayoutRoute r = c->layout.routes[i];
        LayoutRoute mine = {(u32)c->points.len, r.count};
        for (u32 k = 0; k < r.count && r.first + k < c->layout.point_count; k++)
            array_push(&c->points, c->layout.points[r.first + k]);
        mine.count = (u32)c->points.len - mine.first;
        array_push(&c->routes, mine);
    }
    // What each box looks like now, for the next time.
    for (u32 b = 0; b < c->boxes.len; b++) {
        Str name = c->topo.projects[c->boxes.items[b].project].name;
        CBoxMemory *mem = find_memory(c, name);
        if (!mem) {
            CBoxMemory fresh = {0};
            snprintf(fresh.project, sizeof fresh.project, "%.*s", STR_ARG(name));
            array_push(&c->memory, fresh);
            mem = &array_last(&c->memory);
        }
        mem->cards_hash = box_hash[b];
        array_clear(&mem->pos);
        LayoutRect br = c->boxes.items[b].rect;
        for (u32 i = 0; i < nc; i++) {
            if (c->cards.items[i].box != b) continue;
            LayoutRect r = c->cards.items[i].rect;
            LayoutPoint p = {r.x - br.x - LAYOUT_PAD, r.y - br.y - LAYOUT_TITLE - LAYOUT_PAD};
            array_push(&mem->pos, p);
        }
    }
    apply_filter(c);
}

// --- the view -----------------------------------------------------------------------------------

static f32 zoom_px(App *app, Tab *t) {
    return t->zoom * app->win->scale;
}

static f32 to_sx(App *app, Containers *c, Tab *t, f32 wx) {
    return c->area.x + t->pan_x + wx * zoom_px(app, t);
}
static f32 to_sy(App *app, Containers *c, Tab *t, f32 wy) {
    return c->area.y + t->pan_y + wy * zoom_px(app, t);
}
static f32 to_wx(App *app, Containers *c, Tab *t, f32 sx) {
    return (sx - c->area.x - t->pan_x) / zoom_px(app, t);
}
static f32 to_wy(App *app, Containers *c, Tab *t, f32 sy) {
    return (sy - c->area.y - t->pan_y) / zoom_px(app, t);
}

static RectF to_screen(App *app, Containers *c, Tab *t, LayoutRect r) {
    f32 z = zoom_px(app, t);
    return (RectF){to_sx(app, c, t, r.x), to_sy(app, c, t, r.y), r.w * z, r.h * z};
}

static void fit_rect(App *app, Containers *c, Tab *t, LayoutRect r) {
    if (c->area.w <= 0 || c->area.h <= 0 || r.w <= 0 || r.h <= 0) return;
    f32 margin = 48;
    f32 z = MIN(c->area.w / (r.w + 2 * margin), c->area.h / (r.h + 2 * margin)) / app->win->scale;
    t->zoom = CLAMP(z, MIN_ZOOM, 1.25f);
    f32 zp = zoom_px(app, t);
    t->pan_x = c->area.w * 0.5f - (r.x + r.w * 0.5f) * zp;
    t->pan_y = c->area.h * 0.5f - (r.y + r.h * 0.5f) * zp;
    app->dirty = true;
}

static void zoom_at(App *app, Containers *c, Tab *t, f32 factor, f32 sx, f32 sy) {
    f32 wx = to_wx(app, c, t, sx), wy = to_wy(app, c, t, sy);
    t->zoom = CLAMP(t->zoom * factor, MIN_ZOOM, MAX_ZOOM);
    t->pan_x = sx - c->area.x - wx * zoom_px(app, t);
    t->pan_y = sy - c->area.y - wy * zoom_px(app, t);
    app->dirty = true;
}

static CCard *selected_card(Containers *c) {
    i32 i = containers_card_of(c, str_from_cstr(c->selected));
    return i >= 0 ? &c->cards.items[i] : NULL;
}

static void select_card(App *app, Containers *c, const CCard *card) {
    if (card)
        snprintf(c->selected, sizeof c->selected, "%.*s", STR_ARG(card->entry->c.id));
    else
        c->selected[0] = 0;
    if (card) c->ctx_box = false;
    app->dirty = true;
}

// Brings a card into view when it is outside the pane.
static void reveal_card(App *app, Containers *c, Tab *t, const CCard *card) {
    RectF r = to_screen(app, c, t, card->rect);
    if (r.x >= c->area.x && r.y >= c->area.y && r.x + r.w <= c->area.x + c->area.w &&
        r.y + r.h <= c->area.y + c->area.h)
        return;
    if (t->zoom < TITLE_ZOOM) t->zoom = DETAIL_ZOOM;
    f32 zp = zoom_px(app, t);
    t->pan_x = c->area.w * 0.5f - (card->rect.x + card->rect.w * 0.5f) * zp;
    t->pan_y = c->area.h * 0.5f - (card->rect.y + card->rect.h * 0.5f) * zp;
    app->dirty = true;
}

static void show_tab(App *app, ContainerEngine engine) {
    Containers *c = containers_of(app, engine);
    used(app, c);
    if (c->tab) {
        // One per window: the open one is brought forward.
        Pane *found = NULL;
        u32 index = 0;
        Pane *stack[64];
        u32 top = 0;
        stack[top++] = app->win->root_pane;
        while (top && !found) {
            Pane *p = stack[--top];
            if (p->split) {
                if (top + 2 <= ARRAY_LEN(stack)) {
                    stack[top++] = p->a;
                    stack[top++] = p->b;
                }
                continue;
            }
            for (usize i = 0; i < p->tabs.len; i++)
                if (p->tabs.items[i] == c->tab) {
                    found = p;
                    index = (u32)i;
                }
        }
        if (found) {
            app_activate(app, found, index);
            app->win->focus = FOCUS_EDITOR;
            return;
        }
    }
    OpenDoc *od = app_add_virtual(app, doc_new(1), k_engines[engine].tab);
    Tab *t = app_show_doc(app, od);
    t->kind = TAB_CONTAINERS;
    t->zoom = 1;
    c->tab = t;
    c->fitted = false;
    c->selected[0] = 0;
    c->filter[0] = 0;
    if (!c->engine && !c->bench) start_engine(app, c);
    c->rebuild = true;
}

// --- tick ----------------------------------------------------------------------------------------

// The containers whose stats are wanted: the visible cards and the selected one.
static void want_stats(App *app, Containers *c) {
    Tab *t = c->tab;
    if (!c->engine || !t) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str *ids = arena_alloc_n(scratch.arena, Str, c->cards.len + 1);
    u32 n = 0;
    for (usize i = 0; i < c->cards.len; i++) {
        CCard *k = &c->cards.items[i];
        RectF r = to_screen(app, c, t, k->rect);
        bool visible = r.x + r.w >= c->area.x && r.x <= c->area.x + c->area.w &&
                       r.y + r.h >= c->area.y && r.y <= c->area.y + c->area.h;
        if (visible || same_str(k->entry->c.id, c->selected)) ids[n++] = k->entry->c.id;
    }
    docker_engine_set_visible(c->engine, ids, n);
    scratch_end(scratch);
}

static void tick_one(App *app, Containers *c) {
    if (c->service && !c->engine) poll_service(app, c);
    if (c->engine) {
        const ContainersSettings *s = &app->settings.containers;
        docker_engine_set_stats(c->engine, s->stats, s->stats_interval_ms);
        if (docker_engine_poll(c->engine, app->now_ns)) app->dirty = true;
        DockerNotice notice;
        while (docker_engine_notice(c->engine, &notice)) {
            DockerEntry *e = containers_entry(c, str_from_cstr(notice.id));
            Str name = e ? e->c.name : str_from_cstr(notice.id);
            if (notice.kind == DOCKER_NOTICE_ACTION && !notice.ok)
                app_set_status(app, "%s %.*s: %s", docker_action_name(notice.action), STR_ARG(name),
                               notice.message);
            else if (notice.kind == DOCKER_NOTICE_ACTION)
                app_set_status(app, "%s %.*s: done", docker_action_name(notice.action),
                               STR_ARG(name));
            else
                app_set_status(app, "%s: %s", containers_engine_name(c), notice.message);
        }
    }
    DockerMachine *m = machine_of(c);
    if (c->hides_stopped == app->settings.containers.show_stopped) {
        c->hides_stopped = !app->settings.containers.show_stopped;
        c->rebuild = true;
    }
    if (m && (c->rebuild || m->generation != c->built_generation) && c->tab) {
        rebuild(app, c);
        app->dirty = true;
    }
    want_stats(app, c);
    detail_tick(app, c);
}

void containers_tick(App *app) {
    for (u32 k = 0; k < CONTAINER_ENGINES; k++)
        if (app->containers[k]) tick_one(app, app->containers[k]);
}

bool containers_busy(App *app) {
    for (u32 k = 0; k < CONTAINER_ENGINES; k++) {
        Containers *c = app->containers[k];
        if (c && c->engine && docker_engine_busy(c->engine)) return true;
        if (c && c->service && !c->engine) {
            PodmanServiceState st = podman_service_state(c->service);
            if (st == PODMAN_ASKING || st == PODMAN_STARTING) return true;
        }
    }
    return false;
}

static u32 wait_one(App *app, Containers *c, u32 ms) {
    if (c->service) ms = podman_service_wait_ms(c->service, ms);
    if (c->engine) ms = docker_engine_wait_ms(c->engine, ms, app->now_ns);
    DockerMachine *m = machine_of(c);
    for (usize i = 0; m && c->tab && i < m->entries.len; i++) {
        const DockerEntry *e = m->entries.items[i];
        if (e->flash && app->now_ns - e->flash_ns < DOCKER_FLASH_NS) return MIN(ms, 16);
        if (e->c.state == DOCKER_RESTARTING) ms = MIN(ms, 500); // its timer
    }
    return ms;
}

u32 containers_wait_ms(App *app, u32 ms) {
    for (u32 k = 0; k < CONTAINER_ENGINES; k++)
        if (app->containers[k]) ms = wait_one(app, app->containers[k], ms);
    return ms;
}

bool containers_update(App *app, Tab *t) {
    Containers *c = containers_for_tab(app, t);
    if (!c || t->kind != TAB_CONTAINERS) return false;
    DockerMachine *m = machine_of(c);
    for (usize i = 0; m && i < m->entries.len; i++) {
        const DockerEntry *e = m->entries.items[i];
        if (e->flash && app->now_ns - e->flash_ns < DOCKER_FLASH_NS) return true;
    }
    return false;
}

void containers_tab_free(App *app, Tab *t) {
    Containers *c = containers_for_tab(app, t);
    if (!c) return;
    if (t->kind == TAB_CONTAINER) {
        detail_free(app, t);
        return;
    }
    if (t != c->tab) return;
    c->tab = NULL;
    // The socket is root on the machine: nothing talks to it once the tab is gone.
    stop_engine(c);
    app->dirty = true;
}

// --- drawing
// --------------------------------------------------------------------------------------

static bool visible(const Containers *c, RectF r) {
    return r.x + r.w >= c->area.x && r.x <= c->area.x + c->area.w && r.y + r.h >= c->area.y &&
           r.y <= c->area.y + c->area.h;
}

static void text_centered(App *app, FontSet *fs, Str text, RectF box, Color color) {
    FontMetrics m = fontset_metrics(fs);
    f32 w = text_width(fs, text);
    draw_text(app->win->renderer, fs, text, roundf(box.x + (box.w - w) * 0.5f),
              roundf(box.y + (box.h - m.line_height) * 0.5f) + m.baseline, color, box.x,
              box.x + box.w);
}

static void format_bytes(char *out, usize cap, u64 bytes) {
    f64 mb = (f64)bytes / (1024.0 * 1024.0);
    if (mb >= 1024)
        snprintf(out, cap, "%.1fGB", mb / 1024.0);
    else
        snprintf(out, cap, "%.0fMB", mb);
}

static void draw_dots(App *app, Containers *c, Tab *t) {
    if (t->zoom < 0.5f) return;
    f32 step = DOT_SPACING * zoom_px(app, t);
    f32 dot = MAX(1, roundf(2 * app->win->scale * MIN(t->zoom, 1.0f)));
    f32 x0 = c->area.x + fmodf(t->pan_x, step), y0 = c->area.y + fmodf(t->pan_y, step);
    if (x0 > c->area.x) x0 -= step;
    if (y0 > c->area.y) y0 -= step;
    u32 cols = (u32)(c->area.w / step) + 2, rows = (u32)(c->area.h / step) + 2;
    if ((u64)cols * rows > 12000) return; // too dense to see anyway
    for (u32 j = 0; j < rows; j++)
        for (u32 i = 0; i < cols; i++)
            gfx_rect(app->win->renderer,
                     (RectF){roundf(x0 + (f32)i * step), roundf(y0 + (f32)j * step), dot, dot},
                     g_theme.graph_dot);
}

static void draw_links(App *app, Containers *c, Tab *t) {
    Renderer *r = app->win->renderer;
    f32 z = zoom_px(app, t);
    f32 thick = MAX(1, roundf(1.5f * z));
    bool labels = t->zoom >= TITLE_ZOOM;
    FontSet *small = labels ? card_font(app, FONT_CARD_SMALL, t->zoom) : NULL;
    CCard *sel = selected_card(c);
    for (usize i = 0; i < c->links.len; i++) {
        const CLink *l = &c->links.items[i];
        LayoutRoute route = c->routes.items[i];
        if (route.count < 2) continue;
        bool dim = c->cards.items[l->from].dimmed || c->cards.items[l->to].dimmed;
        bool hot = sel && (sel == &c->cards.items[l->from] || sel == &c->cards.items[l->to]);
        Color color = kind_color(l->kind);
        if (dim)
            color.a *= 0.25f;
        else if (sel && !hot)
            color.a *= 0.55f;
        f32 best = -1;
        RectF label_at = {0};
        for (u32 k = 0; k + 1 < route.count; k++) {
            LayoutPoint a = c->points.items[route.first + k],
                        b = c->points.items[route.first + k + 1];
            f32 ax = to_sx(app, c, t, a.x), ay = to_sy(app, c, t, a.y);
            f32 bx = to_sx(app, c, t, b.x), by = to_sy(app, c, t, b.y);
            RectF seg = {MIN(ax, bx) - thick * 0.5f, MIN(ay, by) - thick * 0.5f,
                         fabsf(bx - ax) + thick, fabsf(by - ay) + thick};
            f32 len = MAX(fabsf(bx - ax), fabsf(by - ay));
            if (len > best) {
                best = len;
                label_at = (RectF){(ax + bx) * 0.5f, (ay + by) * 0.5f, 0, 0};
            }
            if (!visible(c, seg)) continue;
            gfx_rect(r, seg, color);
        }
        if (!labels || !l->label[0] || best < 24 * app->win->scale || !small) continue;
        Str text = str_from_cstr(l->label);
        FontMetrics m = fontset_metrics(small);
        f32 w = ceilf(text_width(small, text)) + roundf(10 * z), h = m.line_height + roundf(4 * z);
        RectF pill = {roundf(label_at.x - w * 0.5f), roundf(label_at.y - h * 0.5f), w, h};
        if (!visible(c, pill)) continue;
        Color fill = g_theme.graph_background;
        gfx_rect_styled(r, pill, fill, h * 0.5f, MAX(1, roundf(z)), color);
        Color tc = color;
        tc.a = dim ? 0.3f : 1;
        text_centered(app, small, text, pill, tc);
    }
}

static void draw_meter(App *app, RectF bar, f32 fraction, Color color) {
    Renderer *r = app->win->renderer;
    gfx_rect_styled(r, bar, color_alpha(color, 0.15f), bar.h * 0.5f, 0, color);
    if (fraction > 0) {
        RectF fill = bar;
        fill.w = MAX(bar.h, roundf(bar.w * CLAMP(fraction, 0, 1)));
        gfx_rect_styled(r, fill, color, bar.h * 0.5f, 0, color);
    }
}

static void draw_card(App *app, Containers *c, Tab *t, const CCard *k, RectF s) {
    Renderer *r = app->win->renderer;
    const DockerEntry *e = k->entry;
    f32 z = zoom_px(app, t);
    Color sc = state_color(e);
    bool stopped = docker_state_stopped(e->c.state) || e->c.state == DOCKER_CREATED;
    bool oneoff = c->topo.oneoff[k->node];
    f32 alpha = k->dimmed ? 0.25f : oneoff ? 0.6f : 1;
    bool selected = same_str(e->c.id, c->selected);
    A11yNode *node = a11y_node(app, e->c.id, A11Y_BUTTON, e->c.name, s);
    if (node) {
        A11yTree *tree = a11y_tree(app);
        node->actions = A11Y_PRESS | A11Y_SHOW_MENU;
        node->value = a11y_str(
            tree, e->c.status.len ? e->c.status : str_from_cstr(docker_state_name(e->c.state)));
        node->description = a11y_str(tree, e->c.image);
        if (selected) node->state |= A11Y_SELECTED;
    }
    // The flash of an event lights the border for a moment.
    Color border = sc;
    f32 bw = MAX(1, roundf(1.5f * z));
    if (e->flash && app->now_ns - e->flash_ns < DOCKER_FLASH_NS) {
        f32 f = 1 - (f32)(app->now_ns - e->flash_ns) / (f32)DOCKER_FLASH_NS;
        border = e->flash == DOCKER_FLASH_START     ? g_theme.container_running
                 : e->flash == DOCKER_FLASH_RESTART ? g_theme.container_restarting
                                                    : g_theme.container_stopped;
        bw = MAX(bw, roundf((1.5f + 3 * f) * z));
    }
    if (selected) {
        border = g_theme.accent;
        bw = MAX(bw, roundf(2.5f * z));
    }
    border.a *= alpha;
    if (t->zoom < TITLE_ZOOM) {
        // A tile in its state colour: the overview of many projects.
        Color fill = sc;
        fill.a = (stopped ? 0.55f : 0.8f) * alpha;
        gfx_rect_styled(r, s, fill, MAX(2, 6 * z), selected ? bw : 0, border);
        return;
    }
    Color fill = g_theme.panel;
    if (stopped) fill = color_alpha(g_theme.container_stopped, 0.08f);
    fill.a = (stopped ? 0.08f : 1) * alpha;
    if (!stopped) fill = color_alpha(g_theme.panel, alpha);
    gfx_rect_styled(r, s, fill, 10 * z, bw, border);
    f32 pad = 12 * z;
    // The kind's icon in a rounded square.
    DockerKind kind = c->topo.kind[k->node];
    Color kc = kind == DOCKER_KIND_OTHER ? g_theme.accent : kind_color(kind);
    RectF square = {roundf(s.x + pad), roundf(s.y + pad), roundf(28 * z), roundf(28 * z)};
    gfx_rect_styled(r, square, color_alpha(kc, 0.18f * alpha), 6 * z, 0, kc);
    f32 isz = roundf(18 * z);
    ui_icon_draw_px(app, icon_of(c->topo.icon[k->node]), square.x + (square.w - isz) * 0.5f,
                    square.y + (square.h - isz) * 0.5f, isz, color_alpha(kc, alpha));
    FontSet *title = card_font(app, FONT_CARD_TITLE, t->zoom);
    FontMetrics tm = fontset_metrics(title);
    f32 tx = square.x + square.w + roundf(8 * z), right = s.x + s.w - pad;
    // A pill with the first published port, at the right.
    char port[16] = "";
    for (u32 i = 0; i < e->c.port_count; i++)
        if (e->c.ports[i].public_port) {
            snprintf(port, sizeof port, ":%u", e->c.ports[i].public_port);
            break;
        }
    FontSet *small = card_font(app, FONT_CARD_SMALL, t->zoom);
    FontMetrics smm = fontset_metrics(small);
    bool all_text = t->zoom >= DETAIL_ZOOM;
    if (port[0] && all_text) {
        Str ps = str_from_cstr(port);
        f32 pw = ceilf(text_width(small, ps)) + roundf(10 * z),
            ph = smm.line_height + roundf(4 * z);
        RectF pill = {roundf(right - pw), roundf(s.y + pad), pw, ph};
        gfx_rect_styled(r, pill, color_alpha(g_theme.bracket, alpha), 4 * z, MAX(1, roundf(z)),
                        color_alpha(g_theme.panel_border, alpha));
        text_centered(app, small, ps, pill, color_alpha(g_theme.text, alpha));
        right = pill.x - roundf(6 * z);
    }
    Str service = c->topo.service[k->node];
    f32 base = roundf(square.y + (all_text ? 0 : (square.h - tm.line_height) * 0.5f)) + tm.baseline;
    f32 end = draw_text_styled(r, title, service, tx, base, color_alpha(g_theme.text, alpha), tx,
                               right - roundf(12 * z), FONT_BOLD);
    // The state dot, and the seconds since a restart began beside it.
    f32 dot = roundf(7 * z);
    RectF dr = {roundf(MIN(end, right - dot) + 6 * z),
                roundf(base - tm.baseline + (tm.line_height - dot) * 0.5f), dot, dot};
    gfx_rect_styled(r, dr, color_alpha(sc, alpha), dot * 0.5f, 0, sc);
    if (e->c.state == DOCKER_RESTARTING && e->restarting_since_ns && all_text) {
        char secs[16];
        snprintf(secs, sizeof secs, "%llus",
                 (unsigned long long)((app->now_ns - e->restarting_since_ns) / 1000000000ull));
        draw_text(r, small, str_from_cstr(secs), dr.x + dot + roundf(4 * z), base,
                  color_alpha(g_theme.container_restarting, alpha), s.x, s.x + s.w);
    }
    if (all_text) {
        f32 nb = base + roundf(tm.line_height - tm.baseline + 2 * z) + smm.baseline;
        draw_text(r, small, e->c.name, tx, nb, color_alpha(g_theme.dim, alpha), tx,
                  s.x + s.w - pad);
    }
    // CPU and memory, a bar each.
    f32 by = s.y + s.h - pad - roundf(5 * z);
    f32 half = (s.w - 3 * pad) * 0.5f;
    RectF cpu_bar = {roundf(s.x + pad), roundf(by), roundf(half), MAX(2, roundf(5 * z))};
    RectF mem_bar = {roundf(s.x + 2 * pad + half), roundf(by), roundf(half), MAX(2, roundf(5 * z))};
    bool running = e->c.state == DOCKER_RUNNING;
    f64 cpu = running ? e->cpu : -1;
    f64 limit_cpu =
        e->inspect && e->inspect->nano_cpus ? (f64)e->inspect->nano_cpus / 1e9 * 100 : 100;
    u64 limit_mem =
        e->inspect && e->inspect->memory_limit ? e->inspect->memory_limit : e->memory_limit;
    if (app->settings.containers.stats) {
        draw_meter(app, cpu_bar, cpu > 0 ? (f32)(cpu / MAX(limit_cpu, 1)) : 0,
                   color_alpha(g_theme.meter_cpu, alpha));
        draw_meter(app, mem_bar, running && limit_mem ? (f32)((f64)e->memory / (f64)limit_mem) : 0,
                   color_alpha(g_theme.meter_memory, alpha));
        if (all_text) {
            char a[32], b[32], mem[24];
            if (cpu >= 0)
                snprintf(a, sizeof a, "CPU %.1f%%", cpu);
            else
                snprintf(a, sizeof a, "CPU –");
            format_bytes(mem, sizeof mem, e->memory);
            snprintf(b, sizeof b, running && e->memory ? "MEM %s" : "MEM –", mem);
            f32 lb = cpu_bar.y - roundf(4 * z) - (smm.line_height - smm.baseline);
            draw_text(r, small, str_from_cstr(a), cpu_bar.x, lb, color_alpha(g_theme.dim, alpha),
                      cpu_bar.x, cpu_bar.x + cpu_bar.w);
            draw_text(r, small, str_from_cstr(b), mem_bar.x, lb, color_alpha(g_theme.dim, alpha),
                      mem_bar.x, mem_bar.x + mem_bar.w);
        }
    } else if (all_text) {
        // State and ports only.
        f32 lb = cpu_bar.y + cpu_bar.h - (smm.line_height - smm.baseline);
        draw_text(r, small, e->c.status, cpu_bar.x, lb, color_alpha(g_theme.dim, alpha), s.x,
                  s.x + s.w - pad);
    }
    if (k->locked && all_text) {
        f32 lsz = roundf(12 * z);
        ui_icon_draw_px(app, UI_LOCK, s.x + s.w - pad - lsz + roundf(4 * z),
                        s.y + s.h - lsz - roundf(4 * z), lsz, color_alpha(g_theme.dim, alpha));
    }
}

static void draw_box(App *app, Containers *c, Tab *t, const CBox *b, RectF s) {
    Renderer *r = app->win->renderer;
    f32 z = zoom_px(app, t);
    const DockerProject *p = &c->topo.projects[b->project];
    bool chosen = c->ctx_box && same_str(p->name, c->ctx_project);
    a11y_node(app, p->name, A11Y_GROUP, p->title, s);
    gfx_rect_styled(r, s, color_alpha(b->tint, 0.06f), 14 * z,
                    MAX(1, roundf((chosen ? 2.5f : 1) * z)),
                    color_alpha(b->tint, chosen ? 0.9f : 0.4f));
    // The title stays readable at every zoom: below the card fonts' sizes it uses the interface's.
    FontSet *fs =
        t->zoom >= TITLE_ZOOM ? card_font(app, FONT_CARD_BODY, t->zoom) : app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fs);
    f32 pad = MAX(4, 14 * z);
    f32 base = s.y + MAX(4, roundf((LAYOUT_TITLE * z - m.line_height) * 0.5f + 4 * z)) + m.baseline;
    if (base - m.baseline + m.line_height > s.y + s.h) return;
    ArenaMark scratch = scratch_begin(NULL);
    // "SHOP / PROD" in capitals, the file in grey, the count at the right.
    char count[24];
    snprintf(count, sizeof count, "%u", p->member_count);
    Str cs = str_from_cstr(count);
    f32 cw = ceilf(text_width(fs, cs));
    f32 right = s.x + s.w - pad;
    f32 isz = roundf(m.line_height * 0.8f);
    draw_text(r, fs, cs, right - cw, base, color_alpha(b->tint, 0.9f), s.x, s.x + s.w);
    ui_icon_draw_px(app, UI_CONTAINER, right - cw - isz - roundf(4 * app->win->scale),
                    base - m.baseline + (m.line_height - isz) * 0.5f, isz,
                    color_alpha(b->tint, 0.9f));
    right -= cw + isz + roundf(10 * app->win->scale);
    Str title = p->title;
    f32 x = draw_text_styled(r, fs, title, s.x + pad, base, b->tint, s.x, right, FONT_BOLD);
    if (p->file.len && t->zoom >= TITLE_ZOOM)
        draw_text(r, fs, p->file, x + roundf(10 * app->win->scale), base, g_theme.dim, s.x, right);
    scratch_end(scratch);
}

// `spoken` is what a screen reader says of it, where the label is a sign or there is none.
static void draw_button(App *app, RectF b, UiIcon icon, const char *label, const char *spoken,
                        bool on) {
    if (label)
        ui_button(app, b, str_from_cstr(label), UI_BUTTON_OUTLINE, on ? UI_ON : 0);
    else
        ui_icon_button(app, b, icon, str_from_cstr(spoken), UI_BUTTON_OUTLINE, on ? UI_ON : 0);
    if (label && spoken) a11y_label_last(app, str_from_cstr(spoken));
}

static void draw_controls(App *app, Containers *c) {
    f32 bs = px(app, 28), gap = px(app, 4), m = px(app, 12);
    f32 x = c->area.x + m, y = c->area.y + c->area.h - m - 4 * bs - 3 * gap;
    static const char *const labels[] = {"+", "−", NULL, NULL};
    static const UiIcon icons[] = {UI_FIT_VIEW, UI_FIT_VIEW, UI_FIT_VIEW, UI_LOCK};
    static const char *const spoken[] = {"Zoom in", "Zoom out", "Fit to the view", "Lock"};
    for (u32 i = 0; i < 4; i++) {
        c->buttons[i] = (RectF){x, y + (f32)i * (bs + gap), bs, bs};
        draw_button(app, c->buttons[i], icons[i], labels[i], spoken[i], i == 3 && c->locked);
    }
}

static void draw_legend(App *app, Containers *c) {
    Renderer *r = app->win->renderer;
    FontSet *fs = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fs);
    static const struct {
        DockerKind kind;
        UiIcon icon;
        const char *name;
    } items[] = {{DOCKER_KIND_DATABASE, UI_DB, "Database"},
                 {DOCKER_KIND_CACHE, UI_CACHE, "Cache"},
                 {DOCKER_KIND_BROKER, UI_BROKER, "Broker"},
                 {DOCKER_KIND_PROXY, UI_PROXY, "Proxy"},
                 {DOCKER_KIND_OTHER, UI_CONTAINER, "Other"}};
    f32 pad = px(app, UI_PANEL_PAD), gap = px(app, 14), isz = roundf(m.line_height * 0.8f);
    f32 line = px(app, 14);
    Str head = S("Connections");
    f32 w = pad * 2 + ceilf(text_width(fs, head));
    for (usize i = 0; i < ARRAY_LEN(items); i++)
        w += gap + line + px(app, 4) + isz + px(app, 4) +
             ceilf(text_width(fs, str_from_cstr(items[i].name)));
    f32 h = m.line_height + px(app, 12);
    RectF box = {roundf(c->area.x + (c->area.w - w) * 0.5f),
                 c->area.y + c->area.h - h - px(app, 12), w, h};
    // Not over the controls or the minimap.
    if (box.x < c->area.x + px(app, 52) || box.x + box.w > c->minimap.x - px(app, 8)) return;
    gfx_rect_styled(r, box, g_theme.panel, px(app, UI_RADIUS_CARD), ui_hair(app),
                    g_theme.panel_border);
    f32 base = box.y + px(app, 6) + m.baseline, x = box.x + pad;
    x = draw_text(r, fs, head, x, base, g_theme.dim, box.x, box.x + box.w);
    for (usize i = 0; i < ARRAY_LEN(items); i++) {
        Color col = kind_color(items[i].kind);
        x += gap;
        gfx_rect(r, (RectF){x, roundf(box.y + box.h * 0.5f), line, MAX(1, px(app, 2))}, col);
        x += line + px(app, 4);
        ui_icon_draw_px(app, items[i].icon, x, box.y + (box.h - isz) * 0.5f, isz, col);
        x += isz + px(app, 4);
        x = draw_text(r, fs, str_from_cstr(items[i].name), x, base, g_theme.text, box.x,
                      box.x + box.w);
    }
}

static void draw_minimap(App *app, Containers *c, Tab *t) {
    Renderer *r = app->win->renderer;
    f32 w = px(app, MINIMAP_W), h = px(app, MINIMAP_H), m = px(app, 12);
    c->minimap = (RectF){c->area.x + c->area.w - w - m, c->area.y + c->area.h - h - m, w, h};
    if (c->area.w < 3 * w || c->area.h < 2 * h) {
        c->minimap = (RectF){0};
        return;
    }
    gfx_rect_styled(r, c->minimap, color_alpha(g_theme.panel, 0.92f), px(app, UI_RADIUS_CARD),
                    ui_hair(app), g_theme.panel_border);
    LayoutRect content = c->layout.content;
    if (content.w <= 0 || content.h <= 0) return;
    f32 inner = px(app, 8);
    f32 k = MIN((w - 2 * inner) / content.w, (h - 2 * inner) / content.h);
    c->minimap_scale = k;
    f32 ox = c->minimap.x + (w - content.w * k) * 0.5f - content.x * k;
    f32 oy = c->minimap.y + (h - content.h * k) * 0.5f - content.y * k;
    c->minimap_world_rect = (RectF){ox, oy, k, k}; // origin and scale, for clicks
    for (usize i = 0; i < c->boxes.len; i++) {
        LayoutRect b = c->boxes.items[i].rect;
        gfx_rect(r, (RectF){ox + b.x * k, oy + b.y * k, MAX(1, b.w * k), MAX(1, b.h * k)},
                 color_alpha(c->boxes.items[i].tint, 0.12f));
    }
    for (usize i = 0; i < c->cards.len; i++) {
        LayoutRect b = c->cards.items[i].rect;
        Color col = state_color(c->cards.items[i].entry);
        if (c->cards.items[i].dimmed) col.a *= 0.3f;
        gfx_rect(r, (RectF){ox + b.x * k, oy + b.y * k, MAX(1, b.w * k), MAX(1, b.h * k)}, col);
    }
    // The view, as a frame.
    f32 vx = to_wx(app, c, t, c->area.x), vy = to_wy(app, c, t, c->area.y);
    f32 vw = c->area.w / zoom_px(app, t), vh = c->area.h / zoom_px(app, t);
    RectF frame = {ox + vx * k, oy + vy * k, vw * k, vh * k};
    gfx_clip(r, &c->minimap);
    gfx_rect_styled(r, frame, color_alpha(g_theme.accent, 0.08f), px(app, UI_RADIUS_MARK),
                    ui_hair(app), g_theme.accent);
    gfx_clip(r, &c->area);
}

static void draw_top(App *app, Containers *c) {
    Renderer *r = app->win->renderer;
    FontSet *fs = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fs);
    f32 h = m.line_height + px(app, 10), pad = px(app, UI_PANEL_PAD);
    f32 right = c->area.x + c->area.w - px(app, 12), top = c->area.y + px(app, 12);
    char text[96];
    u32 shown = 0, all = c->topo.project_count;
    for (u32 p = 0; p < all; p++) shown += !project_hidden(c, c->topo.projects[p].name);
    snprintf(text, sizeof text, "Projects %u/%u", shown, all);
    Str s = str_from_cstr(text);
    f32 w = ceilf(text_width(fs, s)) + 2 * pad;
    c->projects_button = (RectF){right - w, top, w, h};
    draw_button(app, c->projects_button, UI_CONTAINER, text, NULL, shown < all);
    DockerMachine *mach = machine_of(c);
    if (mach) {
        f64 cpu;
        u64 mem;
        docker_machine_totals(mach, &cpu, &mem);
        char mb[24];
        format_bytes(mb, sizeof mb, mem);
        u32 running, total;
        docker_machine_counts(mach, &running, &total);
        if (app->settings.containers.stats)
            snprintf(text, sizeof text, "%u/%u running   CPU %.1f%%   MEM %s", running, total, cpu,
                     mb);
        else
            snprintf(text, sizeof text, "%u/%u running", running, total);
        s = str_from_cstr(text);
        f32 tw = ceilf(text_width(fs, s)) + 2 * pad;
        RectF box = {c->projects_button.x - tw - px(app, 8), top, tw, h};
        gfx_rect_styled(r, box, g_theme.panel, px(app, UI_RADIUS_CARD), ui_hair(app),
                        g_theme.panel_border);
        text_centered(app, fs, s, box, g_theme.text);
    }
    if (c->filter[0]) {
        snprintf(text, sizeof text, "Filter: %s", c->filter);
        s = str_from_cstr(text);
        f32 fw = ceilf(text_width(fs, s)) + 2 * pad;
        RectF box = {c->area.x + px(app, 12), top, fw, h};
        gfx_rect_styled(r, box, g_theme.panel, px(app, UI_RADIUS_CARD), ui_hair(app),
                        g_theme.accent);
        text_centered(app, fs, s, box, g_theme.text);
    }
}

static void draw_message(App *app, Containers *c, const char *const *lines, u32 count) {
    FontSet *fs = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fs);
    f32 y = c->area.y + c->area.h * 0.38f;
    for (u32 i = 0; i < count; i++) {
        RectF line = {c->area.x + px(app, 16), y, c->area.w - px(app, 32), m.line_height};
        text_centered(app, fs, str_from_cstr(lines[i]), line, i == 0 ? g_theme.text : g_theme.dim);
        y += m.line_height + px(app, 4);
    }
}

// Nothing to draw yet: where the engine was looked for, and why it does not answer.
static bool draw_empty(App *app, Containers *c) {
    char a[600], b[600], d[600];
    const char *lines[3] = {a, b, d};
    const char *name = containers_engine_name(c);
    if (c->bench) return false;
    PodmanServiceState asking = c->service ? podman_service_state(c->service) : PODMAN_FAILED;
    if (!c->endpoint_found && (asking == PODMAN_ASKING || asking == PODMAN_STARTING)) {
        snprintf(a, sizeof a, asking == PODMAN_ASKING ? "Looking for Podman…" : "Starting Podman…");
        snprintf(b, sizeof b,
                 asking == PODMAN_ASKING
                     ? "podman machine inspect"
                     : "podman system service, run by Wye while this tab is open");
        draw_message(app, c, lines, 2);
        return true;
    }
    if (!c->endpoint_found) {
        snprintf(a, sizeof a, "%s was not found.", name);
        snprintf(b, sizeof b, "%s",
                 c->endpoint.error[0] ? c->endpoint.error : "No socket answers.");
        snprintf(d, sizeof d, "%s", engine_info(c)->ask);
        draw_message(app, c, lines, 3);
        return true;
    }
    DockerEngineState st = docker_engine_state(c->engine);
    if (st == DOCKER_READY) {
        DockerMachine *m = machine_of(c);
        if (m && !m->entries.len) {
            snprintf(a, sizeof a, "No containers.");
            snprintf(b, sizeof b, "%s at %s (%s) has none.", name, c->endpoint.path,
                     c->endpoint.why);
            draw_message(app, c, lines, 2);
            return true;
        }
        if (m && !c->cards.len && m->entries.len) {
            snprintf(a, sizeof a, "Every container is hidden.");
            snprintf(b, sizeof b,
                     "Containers > Choose Projects… shows them again; "
                     "\"show_stopped\" shows stopped ones.");
            draw_message(app, c, lines, 2);
            return true;
        }
        return false;
    }
    snprintf(a, sizeof a, st == DOCKER_CONNECTING ? "Connecting to %s…" : "%s does not answer.",
             name);
    snprintf(b, sizeof b, "%s (%s)", c->endpoint.path, c->endpoint.why);
    snprintf(d, sizeof d, "%s", docker_engine_error(c->engine));
    draw_message(app, c, lines, d[0] ? 3 : 2);
    return true;
}

static void graph_draw(App *app, Containers *c, Tab *t, RectF area) {
    Renderer *r = app->win->renderer;
    begin_fonts(app);
    bool resized = area.w != c->area.w || area.h != c->area.h;
    c->area = area;
    gfx_rect(r, area, g_theme.graph_background);
    gfx_clip(r, &area);
    if (draw_empty(app, c)) {
        gfx_clip(r, NULL);
        return;
    }
    if (!c->fitted && c->cards.len) {
        fit_rect(app, c, t, c->layout.content);
        c->fitted = true;
    }
    UNUSED(resized);
    draw_dots(app, c, t);
    for (usize i = 0; i < c->boxes.len; i++) {
        RectF s = to_screen(app, c, t, c->boxes.items[i].rect);
        if (visible(c, s)) draw_box(app, c, t, &c->boxes.items[i], s);
    }
    draw_links(app, c, t);
    for (usize i = 0; i < c->cards.len; i++) {
        RectF s = to_screen(app, c, t, c->cards.items[i].rect);
        if (visible(c, s)) draw_card(app, c, t, &c->cards.items[i], s);
    }
    draw_minimap(app, c, t);
    draw_controls(app, c);
    draw_legend(app, c);
    draw_top(app, c);
    gfx_clip(r, NULL);
}

void containers_draw(App *app, Tab *t, RectF area, bool focused) {
    if (t->kind == TAB_CONTAINER) {
        detail_draw(app, t, area, focused);
        return;
    }
    Containers *c = containers_for_tab(app, t);
    if (c) graph_draw(app, c, t, area);
}

// --- input ---------------------------------------------------------------------------------------

static i32 card_at(App *app, Containers *c, Tab *t, f32 sx, f32 sy) {
    f32 wx = to_wx(app, c, t, sx), wy = to_wy(app, c, t, sy);
    for (usize i = c->cards.len; i-- > 0;) {
        LayoutRect r = c->cards.items[i].rect;
        if (wx >= r.x && wx < r.x + r.w && wy >= r.y && wy < r.y + r.h) return (i32)i;
    }
    return -1;
}

static i32 box_at(App *app, Containers *c, Tab *t, f32 sx, f32 sy) {
    f32 wx = to_wx(app, c, t, sx), wy = to_wy(app, c, t, sy);
    for (usize i = c->boxes.len; i-- > 0;) {
        LayoutRect r = c->boxes.items[i].rect;
        if (wx >= r.x && wx < r.x + r.w && wy >= r.y && wy < r.y + r.h) return (i32)i;
    }
    return -1;
}

static void minimap_go(App *app, Containers *c, Tab *t, f32 sx, f32 sy) {
    if (c->minimap_scale <= 0) return;
    f32 wx = (sx - c->minimap_world_rect.x) / c->minimap_scale;
    f32 wy = (sy - c->minimap_world_rect.y) / c->minimap_scale;
    t->pan_x = c->area.w * 0.5f - wx * zoom_px(app, t);
    t->pan_y = c->area.h * 0.5f - wy * zoom_px(app, t);
    app->dirty = true;
}

void containers_mouse_down(App *app, Tab *t, const Event *ev) {
    if (t->kind == TAB_CONTAINER) {
        detail_mouse_down(app, t, ev);
        return;
    }
    Containers *c = containers_for_tab(app, t);
    if (!c) return;
    used(app, c);
    for (u32 i = 0; i < 4; i++) {
        if (!rect_contains(c->buttons[i], ev->x, ev->y)) continue;
        static const char *const names[] = {"containers-zoom-in", "containers-zoom-out",
                                            "containers-fit", "containers-lock"};
        app_run_action(app, names[i]);
        return;
    }
    if (rect_contains(c->projects_button, ev->x, ev->y)) {
        app_run_action(app, "containers-choose-projects");
        return;
    }
    if (rect_contains(c->minimap, ev->x, ev->y)) {
        c->minimap_drag = true;
        minimap_go(app, c, t, ev->x, ev->y);
        return;
    }
    c->press_x = ev->x;
    c->press_y = ev->y;
    i32 k = card_at(app, c, t, ev->x, ev->y);
    if (k >= 0) {
        CCard *card = &c->cards.items[k];
        bool again = k == c->last_click_card && ev->clicks >= 2;
        select_card(app, c, card);
        c->last_click_card = k;
        c->drag_card = c->locked ? -1 : k;
        c->card_x0 = card->rect.x;
        c->card_y0 = card->rect.y;
        c->dragging_card = false;
        if (again) {
            app_run_action(app, "containers-open");
        } else if (ev->clicks == 1) {
            // A click shows the detail of what it selected, and the graph
            // keeps the keyboard.
            Pane *pane = app->win->active_pane;
            u32 index = pane->active;
            detail_open(app, c, card->entry, false);
            app_activate(app, pane, index);
            app->win->focus = FOCUS_EDITOR;
        }
        return;
    }
    c->last_click_card = -1;
    i32 b = box_at(app, c, t, ev->x, ev->y);
    if (b >= 0) {
        // A press on a box chooses its project, for the Compose commands.
        snprintf(c->ctx_project, sizeof c->ctx_project, "%.*s",
                 STR_ARG(c->topo.projects[c->boxes.items[b].project].name));
        c->ctx_box = true;
        c->selected[0] = 0;
    } else {
        c->ctx_box = false;
        c->selected[0] = 0;
    }
    c->panning = true;
    t->view.drag_x = ev->x;
    t->view.drag_y = ev->y;
}

void containers_mouse_drag(App *app, Tab *t, f32 x, f32 y) {
    Containers *c = containers_for_tab(app, t);
    if (!c || t->kind != TAB_CONTAINERS) return;
    if (c->minimap_drag) {
        minimap_go(app, c, t, x, y);
        return;
    }
    if (c->drag_card >= 0 && c->drag_card < (i32)c->cards.len) {
        if (!c->dragging_card &&
            fabsf(x - c->press_x) + fabsf(y - c->press_y) < 4 * app->win->scale)
            return;
        c->dragging_card = true;
        CCard *card = &c->cards.items[c->drag_card];
        card->rect.x = c->card_x0 + (x - c->press_x) / zoom_px(app, t);
        card->rect.y = c->card_y0 + (y - c->press_y) / zoom_px(app, t);
        app->dirty = true;
        return;
    }
    if (c->panning) {
        t->pan_x += x - t->view.drag_x;
        t->pan_y += y - t->view.drag_y;
        t->view.drag_x = x;
        t->view.drag_y = y;
        app->dirty = true;
    }
}

void containers_mouse_up(App *app, Tab *t, f32 x, f32 y) {
    UNUSED(x);
    UNUSED(y);
    Containers *c = containers_for_tab(app, t);
    if (!c || t->kind != TAB_CONTAINERS) return;
    if (c->dragging_card && c->drag_card >= 0 && c->drag_card < (i32)c->cards.len) {
        // Dropped: pinned there, relative to its box, and the graph laid out again around it.
        CCard *card = &c->cards.items[c->drag_card];
        LayoutRect box = c->boxes.items[card->box].rect;
        CPin *pin = find_pin(c, card->key);
        if (!pin) {
            CPin fresh = {0};
            snprintf(fresh.key, sizeof fresh.key, "%s", card->key);
            array_push(&c->pins, fresh);
            pin = &array_last(&c->pins);
        }
        pin->x = card->rect.x - box.x - LAYOUT_PAD;
        pin->y = card->rect.y - box.y - LAYOUT_TITLE - LAYOUT_PAD;
        save_pins(app, c);
        c->rebuild = true;
    }
    c->dragging_card = false;
    c->drag_card = -1;
    c->panning = false;
    c->minimap_drag = false;
    app->dirty = true;
}

void containers_scroll(App *app, Tab *t, const Event *ev) {
    if (t->kind == TAB_CONTAINER) {
        detail_scroll(app, t, ev);
        return;
    }
    Containers *c = containers_for_tab(app, t);
    if (!c) return;
    if (ev->mods & (MOD_SUPER | MOD_CTRL)) {
        zoom_at(app, c, t, powf(1.01f, -ev->scroll_y / app->win->scale), ev->x, ev->y);
        return;
    }
    // A wheel without Shift moves up and down; with Shift, sideways.
    if ((ev->mods & MOD_SHIFT) && !ev->scroll_precise) {
        t->pan_x -= ev->scroll_y;
    } else {
        t->pan_x -= ev->scroll_x;
        t->pan_y -= ev->scroll_y;
    }
    app->dirty = true;
}

bool containers_type(App *app, Str text) {
    Tab *t = app_active_tab(app);
    Containers *c = t ? containers_for_tab(app, t) : NULL;
    if (!c || t->kind != TAB_CONTAINERS || app->win->focus != FOCUS_EDITOR) return false;
    if (!c->filter[0] && text.len == 1) {
        // While nothing is typed, these are the zoom keys.
        if (text.ptr[0] == '+' || text.ptr[0] == '=')
            return app_run_action(app, "containers-zoom-in");
        if (text.ptr[0] == '-') return app_run_action(app, "containers-zoom-out");
        if (text.ptr[0] == '0') return app_run_action(app, "containers-fit");
    }
    usize len = strlen(c->filter);
    for (usize i = 0; i < text.len && len + 1 < sizeof c->filter; i++)
        if ((u8)text.ptr[i] >= 0x20) c->filter[len++] = text.ptr[i];
    c->filter[len] = 0;
    apply_filter(c);
    app->dirty = true;
    return true;
}

// --- menus ---------------------------------------------------------------------------------------

static const MenuRowDef k_card_menu[] = {
    {"Start", "container-start"},
    {"Stop", "container-stop"},
    {"Restart", "container-restart"},
    {"Recreate", "container-recreate"},
    {"Rebuild", "container-rebuild"},
    {"-", NULL},
    {"Show Logs", "container-logs"},
    {"Open Shell", "container-shell"},
    {"Open Port in Browser", "container-open-port"},
    {"Open Compose File", "container-open-compose-file"},
    {"-", NULL},
    {"Copy Name", "container-copy-name"},
    {"Copy ID", "container-copy-id"},
    {"-", NULL},
    {"Remove…", "container-remove"},
};

static const MenuRowDef k_box_menu[] = {
    {"Up", "compose-up"},
    {"Restart", "compose-restart"},
    {"Pull", "compose-pull"},
    {"Down…", "compose-down"},
    {"-", NULL},
    {"Open Compose File", "container-open-compose-file"},
    {"Fit Project", "containers-fit-project"},
    {"Reset Layout", "containers-reset-layout"},
};

static const MenuRowDef k_canvas_menu[] = {
    {"Fit", "containers-fit"},
    {"Zoom In", "containers-zoom-in"},
    {"Zoom Out", "containers-zoom-out"},
    {"Lock Layout", "containers-lock"},
    {"Reset Layout", "containers-reset-layout"},
    {"-", NULL},
    {"Choose Projects…", "containers-choose-projects"},
    {"Refresh", "containers-refresh"},
};

void containers_context(App *app, Tab *t, const Event *ev) {
    Containers *c = containers_for_tab(app, t);
    if (!c) return;
    used(app, c);
    if (t->kind == TAB_CONTAINER) {
        menus_open_rows(app, ev->x, ev->y, k_card_menu, ARRAY_LEN(k_card_menu));
        return;
    }
    i32 k = card_at(app, c, t, ev->x, ev->y);
    if (k >= 0) {
        select_card(app, c, &c->cards.items[k]);
        menus_open_rows(app, ev->x, ev->y, k_card_menu, ARRAY_LEN(k_card_menu));
        return;
    }
    i32 b = box_at(app, c, t, ev->x, ev->y);
    if (b >= 0) {
        snprintf(c->ctx_project, sizeof c->ctx_project, "%.*s",
                 STR_ARG(c->topo.projects[c->boxes.items[b].project].name));
        c->ctx_box = true;
        c->selected[0] = 0;
        menus_open_rows(app, ev->x, ev->y, k_box_menu, ARRAY_LEN(k_box_menu));
        return;
    }
    menus_open_rows(app, ev->x, ev->y, k_canvas_menu, ARRAY_LEN(k_canvas_menu));
}

// --- docker in a terminal ------------------------------------------------------------------------

char *containers_docker_path(App *app, Containers *c, Arena *arena) {
    const char *own = c->engine_kind == CONTAINER_PODMAN ? app->settings.podman.program : "";
    return process_find(arena, own[0] ? own : engine_info(c)->program);
}

char **containers_docker_env(Containers *c, Arena *arena) {
    char **env = arena_alloc_n(arena, char *, 2);
    if (c && c->endpoint_found)
        env[0] = str_cstr(
            arena, str_fmt(arena, "%s=unix://%s", engine_info(c)->host_env, c->endpoint.path));
    return env;
}

Str containers_quote(Arena *arena, Str s) {
    bool plain = s.len > 0;
    for (usize i = 0; i < s.len && plain; i++) {
        char ch = s.ptr[i];
        plain = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
                strchr("-_./:=@%+,", ch) != NULL;
    }
    if (plain) return s;
    ByteBuf b = {0};
    array_push(&b, '\'');
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] == '\'')
            array_append(&b, "'\\''", 4);
        else
            array_push(&b, (u8)s.ptr[i]);
    }
    array_push(&b, '\'');
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

// The project a Compose command is about: the box chosen, else the selected card's.
static const DockerProject *target_project(App *app, Containers *c) {
    if (!c) return NULL;
    if (c->ctx_box) {
        for (u32 p = 0; p < c->topo.project_count; p++)
            if (same_str(c->topo.projects[p].name, c->ctx_project)) return &c->topo.projects[p];
    }
    DockerEntry *e = detail_target(app, c);
    i32 p = containers_project_of(c, e);
    return p >= 0 ? &c->topo.projects[p] : NULL;
}

// A Compose command for a project, or for one service of it: run in a terminal tab, in the
// project's working folder, with its project name and files, so the person sees what it does.
static Str compose_command(App *app, Containers *c, Arena *arena, const DockerProject *p,
                           const char *verb, Str service) {
    char *docker = containers_docker_path(app, c, arena);
    if (!docker || p->standalone) return S("");
    Str cmd = str_fmt(arena, "%.*s compose -p %.*s",
                      STR_ARG(containers_quote(arena, str_from_cstr(docker))),
                      STR_ARG(containers_quote(arena, p->name)));
    Str files = p->config_files;
    while (files.len) {
        usize comma = str_find_char(files, ',');
        Str f = str_trim(comma == STR_NPOS ? files : str_sub(files, 0, comma));
        files = comma == STR_NPOS ? S("") : str_sub(files, comma + 1, files.len);
        if (f.len)
            cmd = str_fmt(arena, "%.*s -f %.*s", STR_ARG(cmd), STR_ARG(containers_quote(arena, f)));
    }
    cmd = str_fmt(arena, "%.*s %s", STR_ARG(cmd), verb);
    // Last on the line, where a dash would make it an option.
    if (service.len && !docker_argument_ok(service)) return S("");
    if (service.len)
        cmd = str_fmt(arena, "%.*s %.*s", STR_ARG(cmd), STR_ARG(containers_quote(arena, service)));
    return cmd;
}

static void run_compose_now(App *app) {
    Containers *c = containers_current(app);
    const DockerProject *p = NULL;
    for (u32 i = 0; c && i < c->topo.project_count; i++)
        if (same_str(c->topo.projects[i].name, app->win->asked.compose.project))
            p = &c->topo.projects[i];
    if (!p) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str cmd = compose_command(app, c, scratch.arena, p, app->win->asked.compose.verb,
                              str_from_cstr(app->win->asked.compose.service));
    if (cmd.len) {
        const char *cwd = os_file_info(app->win->asked.compose.dir).is_dir
                              ? app->win->asked.compose.dir
                              : app->root;
        char label[256];
        snprintf(label, sizeof label, "compose %s %s", app->win->asked.compose.project,
                 app->win->asked.compose.verb);
        terminal_run(app, label, cmd, cwd, containers_docker_env(c, scratch.arena));
    }
    scratch_end(scratch);
}

static void trust_then_compose(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref != 0) return;
    if (app_trust(app, str_from_cstr(app->win->asked.compose.dir))) run_compose_now(app);
}

static void down_answer(App *app, const PickItem *item, Str text);

static void compose(App *app, Containers *c, const DockerProject *p, const char *verb, Str service,
                    bool ask) {
    if (!p) {
        app_set_status(app, "no Compose project chosen");
        return;
    }
    if (p->standalone) {
        app_set_status(app, "these containers are not from a Compose project");
        return;
    }
    const char *why = NULL;
    for (u32 k = 0; c && k < p->member_count; k++)
        if (!containers_may_change(app, c->nodes.items[p->members[k]], &why)) break;
    if (why) {
        app_set_status(app, "%s", why);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    if (!containers_docker_path(app, c, scratch.arena)) {
        app_set_status(app, "the %s program is not installed: Compose commands need it",
                       engine_info(c)->program);
        scratch_end(scratch);
        return;
    }
    scratch_end(scratch);
    snprintf(app->win->asked.compose.project, sizeof app->win->asked.compose.project, "%.*s",
             STR_ARG(p->name));
    snprintf(app->win->asked.compose.verb, sizeof app->win->asked.compose.verb, "%s", verb);
    snprintf(app->win->asked.compose.service, sizeof app->win->asked.compose.service, "%.*s",
             STR_ARG(service));
    snprintf(app->win->asked.compose.dir, sizeof app->win->asked.compose.dir, "%.*s",
             STR_ARG(p->working_dir));
    if (ask) {
        // Down: what goes is named, and volumes and images stay.
        static char title[160];
        snprintf(title, sizeof title, "Take down %.*s (%u containers)? Volumes and images stay.",
                 STR_ARG(p->title), p->member_count);
        static const char *const choices[] = {"Take Down", "Cancel"};
        app_ask(app, title, choices, 2, down_answer);
        return;
    }
    // A Compose file builds and runs what it says: its folder must be trusted.
    if (!config_is_trusted(str_from_cstr(app->win->asked.compose.dir))) {
        static char title[160];
        snprintf(title, sizeof title, "Run Compose in %.120s? Trust the folder first.",
                 app->win->asked.compose.dir);
        static const char *const choices[] = {"Trust and Run", "Cancel"};
        app_ask(app, title, choices, 2, trust_then_compose);
        return;
    }
    run_compose_now(app);
}

static void down_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref != 0) return;
    if (!config_is_trusted(str_from_cstr(app->win->asked.compose.dir))) {
        static char title[160];
        snprintf(title, sizeof title, "Run Compose in %.120s? Trust the folder first.",
                 app->win->asked.compose.dir);
        static const char *const choices[] = {"Trust and Run", "Cancel"};
        app_ask(app, title, choices, 2, trust_then_compose);
        return;
    }
    run_compose_now(app);
}

// --- actions -------------------------------------------------------------------------------------

static void remove_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Containers *c = containers_current(app);
    if (item->ref != 0 || !c || !c->engine) return;
    docker_engine_action(c->engine, DOCKER_ACT_REMOVE, str_from_cstr(app->win->asked.container));
}

static void choose_projects(App *app);

static void projects_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Containers *c = containers_current(app);
    if (!c) return;
    if (item->ref == UINT32_MAX) {
        for (usize i = 0; i < c->hidden.len; i++) free(c->hidden.items[i]);
        array_clear(&c->hidden);
    } else if (item->ref < c->topo.project_count) {
        Str name = c->topo.projects[item->ref].name;
        bool found = false;
        for (usize i = 0; i < c->hidden.len; i++)
            if (same_str(name, c->hidden.items[i])) {
                free(c->hidden.items[i]);
                array_remove(&c->hidden, i);
                found = true;
                break;
            }
        if (!found) {
            char *copy = malloc(name.len + 1);
            ASSERT(copy);
            memcpy(copy, name.ptr, name.len);
            copy[name.len] = 0;
            array_push(&c->hidden, copy);
        }
    }
    c->rebuild = true;
    c->fitted = false;
    choose_projects(app); // the list stays open, to choose more
}

static void choose_projects(App *app) {
    Containers *c = containers_current(app);
    if (!c || !c->tab) return;
    array_clear(&app->win->picker.all);
    PickItem all = {.ref = UINT32_MAX};
    snprintf(all.label, sizeof all.label, "Show All Projects");
    array_push(&app->win->picker.all, all);
    for (u32 p = 0; p < c->topo.project_count; p++) {
        PickItem it = {.ref = p};
        const DockerProject *proj = &c->topo.projects[p];
        bool hidden = project_hidden(c, proj->name);
        snprintf(it.label, sizeof it.label, "%s %.*s", hidden ? "○" : "●", STR_ARG(proj->title));
        snprintf(it.detail, sizeof it.detail, "%u, %s", proj->member_count,
                 hidden ? "hidden" : "shown");
        array_push(&app->win->picker.all, it);
    }
    picker_open_list(app, "Projects shown (choose one to show or hide it)", projects_answer);
}

void containers_open_logs(App *app, Containers *c, const DockerEntry *e, bool shell) {
    if (!e) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *docker = containers_docker_path(app, c, scratch.arena);
    if (!docker) {
        app_set_status(app, "the %s program is not installed: logs and shells need it",
                       engine_info(c)->program);
        scratch_end(scratch);
        return;
    }
    if (!docker_argument_ok(e->c.id)) {
        app_set_status(app, "the container's id would be read as an option of %s: not run",
                       engine_info(c)->program);
        scratch_end(scratch);
        return;
    }
    Str d = containers_quote(scratch.arena, str_from_cstr(docker));
    Str id = containers_quote(scratch.arena, e->c.id);
    Str cmd = shell ? str_fmt(scratch.arena,
                              "%.*s exec -it %.*s sh -c 'command -v bash >/dev/null && exec bash "
                              "|| exec sh'",
                              STR_ARG(d), STR_ARG(id))
                    : str_fmt(scratch.arena, "%.*s logs --follow --timestamps --tail 500 %.*s",
                              STR_ARG(d), STR_ARG(id));
    char label[200];
    snprintf(label, sizeof label, "%s %.*s", shell ? "shell" : "logs", STR_ARG(e->c.name));
    terminal_run(app, label, cmd, app->root, containers_docker_env(c, scratch.arena));
    scratch_end(scratch);
}

static void move_selection(App *app, Containers *c, Tab *t, int dir) {
    CCard *from = selected_card(c);
    if (!c->cards.len) return;
    if (!from) {
        select_card(app, c, &c->cards.items[0]);
        reveal_card(app, c, t, &c->cards.items[0]);
        return;
    }
    f32 fx = from->rect.x + from->rect.w * 0.5f, fy = from->rect.y + from->rect.h * 0.5f;
    f32 best = INFINITY;
    CCard *pick = NULL;
    for (usize i = 0; i < c->cards.len; i++) {
        CCard *k = &c->cards.items[i];
        if (k == from) continue;
        f32 dx = k->rect.x + k->rect.w * 0.5f - fx, dy = k->rect.y + k->rect.h * 0.5f - fy;
        f32 along = dir == 0 ? -dx : dir == 1 ? dx : dir == 2 ? -dy : dy;
        f32 across = dir < 2 ? fabsf(dy) : fabsf(dx);
        if (along <= 1) continue;
        f32 score = along + 2 * across;
        if (score < best) {
            best = score;
            pick = k;
        }
    }
    if (!pick) return;
    select_card(app, c, pick);
    reveal_card(app, c, t, pick);
}

static void reset_layout(App *app, Containers *c) {
    const DockerProject *p = c->ctx_box ? target_project(app, c) : NULL;
    // A box chosen: its pins and memory; otherwise all of them.
    for (usize i = c->pins.len; i-- > 0;) {
        if (p) {
            usize n = p->name.len;
            if (strncmp(c->pins.items[i].key, p->name.ptr, n) != 0 ||
                c->pins.items[i].key[n] != '/')
                continue;
        }
        array_remove(&c->pins, i);
    }
    for (usize i = c->memory.len; i-- > 0;) {
        if (p && !same_str(p->name, c->memory.items[i].project)) continue;
        array_free(&c->memory.items[i].pos);
        array_remove(&c->memory, i);
    }
    save_pins(app, c);
    c->rebuild = true;
    app->dirty = true;
}

bool containers_select_named(App *app, const char *name) {
    Containers *c = containers_current(app);
    if (!c || !c->tab) {
        app_set_status(app, "the Containers tab is not open");
        return false;
    }
    if (c->rebuild && machine_of(c)) rebuild(app, c);
    for (usize i = 0; i < c->cards.len; i++) {
        CCard *k = &c->cards.items[i];
        if (!same_str(k->entry->c.name, name) && !same_str(k->entry->c.id, name)) continue;
        select_card(app, c, k);
        reveal_card(app, c, c->tab, k);
        return true;
    }
    app_set_status(app, "no container named %s", name);
    return false;
}

static void container_action(App *app, Containers *c, DockerAction a) {
    DockerEntry *e = detail_target(app, c);
    if (!c || !c->engine || !e) {
        app_set_status(app, "no container chosen");
        return;
    }
    const char *why;
    if (!containers_may_change(app, e, &why)) {
        app_set_status(app, "%s", why);
        return;
    }
    if (a == DOCKER_ACT_REMOVE) {
        static char title[160];
        snprintf(title, sizeof title, "Remove the container %.*s? Its volumes stay.",
                 STR_ARG(e->c.name));
        snprintf(app->win->asked.container, sizeof app->win->asked.container, "%.*s",
                 STR_ARG(e->c.id));
        static const char *const choices[] = {"Remove", "Cancel"};
        app_ask(app, title, choices, 2, remove_answer);
        return;
    }
    docker_engine_action(c->engine, a, e->c.id);
    app_set_status(app, "%s %.*s…", docker_action_name(a), STR_ARG(e->c.name));
}

static void service_compose(App *app, Containers *c, const char *verb) {
    DockerEntry *e = detail_target(app, c);
    i32 p = c ? containers_project_of(c, e) : -1;
    if (!e || p < 0) {
        app_set_status(app, "no container chosen");
        return;
    }
    Str service;
    if (!docker_label(&e->c, "com.docker.compose.service", &service)) {
        app_set_status(app, "%.*s is not a Compose service", STR_ARG(e->c.name));
        return;
    }
    if (!docker_argument_ok(service)) {
        app_set_status(app, "the service's name would be read as an option of %s: not run",
                       engine_info(c)->program);
        return;
    }
    compose(app, c, &c->topo.projects[p], verb, service, false);
}

void act_containers(App *app, int what, int b) {
    if (what == CONTAINERS_SHOW) {
        show_tab(app, (ContainerEngine)b);
        return;
    }
    Containers *c = containers_current(app);
    Tab *t = c ? c->tab : NULL;
    DockerEntry *e = detail_target(app, c);
    switch (what) {
    case CONTAINERS_FIT:
        if (!c || !t) return;
        if (selected_card(c)) {
            fit_rect(app, c, t, c->boxes.items[selected_card(c)->box].rect);
        } else if (c->ctx_box) {
            for (usize i = 0; i < c->boxes.len; i++)
                if (same_str(c->topo.projects[c->boxes.items[i].project].name, c->ctx_project))
                    fit_rect(app, c, t, c->boxes.items[i].rect);
        } else {
            fit_rect(app, c, t, c->layout.content);
        }
        return;
    case CONTAINERS_FIT_PROJECT: {
        const DockerProject *p = target_project(app, c);
        for (usize i = 0; p && t && i < c->boxes.len; i++)
            if (&c->topo.projects[c->boxes.items[i].project] == p)
                fit_rect(app, c, t, c->boxes.items[i].rect);
        return;
    }
    case CONTAINERS_ZOOM_IN:
    case CONTAINERS_ZOOM_OUT:
        if (!c || !t) return;
        zoom_at(app, c, t, what == CONTAINERS_ZOOM_IN ? 1.25f : 0.8f, c->area.x + c->area.w * 0.5f,
                c->area.y + c->area.h * 0.5f);
        return;
    case CONTAINERS_LOCK:
        if (!c) return;
        c->locked = !c->locked;
        app_set_status(app, c->locked ? "layout locked: cards stay where they are"
                                      : "layout unlocked: cards can be dragged");
        return;
    case CONTAINERS_RESET_LAYOUT:
        if (c) reset_layout(app, c);
        return;
    case CONTAINERS_CHOOSE_PROJECTS:
        choose_projects(app);
        return;
    case CONTAINERS_REFRESH:
        if (c && c->engine) docker_engine_refresh(c->engine);
        return;
    case CONTAINERS_MOVE:
        if (c && t) move_selection(app, c, t, b);
        return;
    case CONTAINERS_OPEN: {
        CCard *card = c ? selected_card(c) : NULL;
        if (!card) return;
        // The detail first; when it already shows this container, the logs.
        detail_open(app, c, card->entry, detail_showing(app, card->entry));
        return;
    }
    case CONTAINERS_ERASE:
        if (c && c->filter[0]) {
            usize len = strlen(c->filter);
            while (len && ((u8)c->filter[len - 1] & 0xC0) == 0x80) len--;
            if (len) len--;
            c->filter[len] = 0;
            apply_filter(c);
        }
        return;
    case CONTAINERS_ESCAPE:
        if (!c) return;
        if (c->filter[0]) {
            c->filter[0] = 0;
            apply_filter(c);
        } else {
            c->selected[0] = 0;
            c->ctx_box = false;
        }
        return;
    case CONTAINERS_CONTEXT_MENU: {
        // The menu of the selection, from the keyboard: where the card is, or the box.
        if (!c || !t) return;
        CCard *card = selected_card(c);
        if (card) {
            RectF s = to_screen(app, c, t, card->rect);
            menus_open_rows(app, s.x + s.w * 0.5f, s.y + s.h * 0.5f, k_card_menu,
                            ARRAY_LEN(k_card_menu));
        } else if (c->ctx_box) {
            menus_open_rows(app, c->area.x + c->area.w * 0.5f, c->area.y + c->area.h * 0.5f,
                            k_box_menu, ARRAY_LEN(k_box_menu));
        } else {
            menus_open_rows(app, c->area.x + c->area.w * 0.5f, c->area.y + c->area.h * 0.5f,
                            k_canvas_menu, ARRAY_LEN(k_canvas_menu));
        }
        return;
    }
    case CONTAINER_START:
        container_action(app, c, DOCKER_ACT_START);
        return;
    case CONTAINER_STOP:
        container_action(app, c, DOCKER_ACT_STOP);
        return;
    case CONTAINER_RESTART:
        container_action(app, c, DOCKER_ACT_RESTART);
        return;
    case CONTAINER_REMOVE:
        container_action(app, c, DOCKER_ACT_REMOVE);
        return;
    case CONTAINER_RECREATE:
        service_compose(app, c, "up -d --force-recreate --no-deps");
        return;
    case CONTAINER_REBUILD:
        service_compose(app, c, "up -d --build --force-recreate --no-deps");
        return;
    case CONTAINER_LOGS:
    case CONTAINER_SHELL: {
        const char *why;
        if (what == CONTAINER_SHELL && e && !containers_may_change(app, e, &why)) {
            app_set_status(app, "%s", why);
            return;
        }
        containers_open_logs(app, c, e, what == CONTAINER_SHELL);
        return;
    }
    case CONTAINER_OPEN_PORT:
        for (u32 i = 0; e && i < e->c.port_count; i++) {
            if (!e->c.ports[i].public_port) continue;
            char url[64];
            snprintf(url, sizeof url, "http://localhost:%u", e->c.ports[i].public_port);
            window_open_url(app->win->window, url);
            return;
        }
        app_set_status(app, "no published port");
        return;
    case CONTAINER_OPEN_COMPOSE_FILE: {
        const DockerProject *p = target_project(app, c);
        if (!p || !p->config_files.len) {
            app_set_status(app, "no Compose file");
            return;
        }
        ArenaMark scratch = scratch_begin(NULL);
        usize comma = str_find_char(p->config_files, ',');
        Str first =
            str_trim(comma == STR_NPOS ? p->config_files : str_sub(p->config_files, 0, comma));
        char *path = str_cstr(scratch.arena, first);
        if (os_file_info(path).exists)
            app_open_path(app, path);
        else
            app_set_status(app, "%s is not on this machine", path);
        scratch_end(scratch);
        return;
    }
    case CONTAINER_COPY_NAME:
    case CONTAINER_COPY_ID:
        if (!e) return;
        clipboard_set(what == CONTAINER_COPY_NAME ? e->c.name : e->c.id);
        app_set_status(app, "copied %s", what == CONTAINER_COPY_NAME ? "the name" : "the id");
        return;
    case COMPOSE_UP:
        compose(app, c, target_project(app, c), "up -d", S(""), false);
        return;
    case COMPOSE_RESTART:
        compose(app, c, target_project(app, c), "restart", S(""), false);
        return;
    case COMPOSE_PULL:
        compose(app, c, target_project(app, c), "pull", S(""), false);
        return;
    case COMPOSE_DOWN:
        compose(app, c, target_project(app, c), "down", S(""), true);
        return;
    case CONTAINER_DETAIL_VIEW:
        if (e && !detail_showing(app, e)) detail_open(app, c, e, false);
        detail_set_view(app, c, b);
        return;
    }
}

bool containers_enabled(App *app, const char *action) {
    if (!strcmp(action, "containers-show") || !strcmp(action, "podman-show")) return true;
    Containers *c = containers_current(app);
    if (!c || !c->tab) return false;
    if (!strncmp(action, "containers-", 11)) {
        if (!strcmp(action, "containers-refresh")) return c->engine != NULL;
        if (!strcmp(action, "containers-fit-project")) return target_project(app, c) != NULL;
        return true;
    }
    DockerEntry *e = detail_target(app, c);
    if (!strncmp(action, "compose-", 8)) {
        const DockerProject *p = target_project(app, c);
        return p && !p->standalone && p->working_dir.len;
    }
    if (!strcmp(action, "container-open-compose-file")) {
        const DockerProject *p = target_project(app, c);
        return p && p->config_files.len;
    }
    if (!e) return false;
    bool may = containers_may_change(app, e, NULL);
    bool stopped = docker_state_stopped(e->c.state) || e->c.state == DOCKER_CREATED;
    if (!strcmp(action, "container-start")) return may && stopped && c->engine;
    if (!strcmp(action, "container-stop") || !strcmp(action, "container-restart"))
        return may && !stopped && c->engine;
    if (!strcmp(action, "container-remove")) return may && c->engine;
    if (!strcmp(action, "container-recreate") || !strcmp(action, "container-rebuild")) {
        Str s;
        return may && docker_label(&e->c, "com.docker.compose.service", &s);
    }
    if (!strcmp(action, "container-shell")) return may && e->c.state == DOCKER_RUNNING;
    if (!strcmp(action, "container-open-port")) {
        for (u32 i = 0; i < e->c.port_count; i++)
            if (e->c.ports[i].public_port) return true;
        return false;
    }
    return true;
}

bool containers_status_text(App *app, ContainerEngine engine, char *out, usize cap) {
    Containers *c = app->containers[engine];
    DockerMachine *m = c ? machine_of(c) : NULL;
    if (!m) return false;
    u32 running, total;
    docker_machine_counts(m, &running, &total);
    snprintf(out, cap, "%u/%u %s", running, total, engine_info(c)->counted);
    return true;
}

ContainerEngine containers_tab_engine(App *app, Tab *t) {
    Containers *c = t ? containers_for_tab(app, t) : NULL;
    return c ? c->engine_kind : CONTAINER_ENGINES;
}

// --- state text ----------------------------------------------------------------------------------

static int cmp_str(const void *a, const void *b) {
    return str_cmp(*(const Str *)a, *(const Str *)b);
}

Str containers_state_text(App *app, ContainerEngine engine, Arena *arena) {
    Containers *c = app->containers[engine];
    if (!c || !c->tab)
        return c && c->engine_kind == CONTAINER_PODMAN ? S("podman closed\n")
                                                       : S("containers closed\n");
    ArenaMark scratch = scratch_begin(arena);
    Array(Str) lines = {0};
    Str head;
    const DockerVersion *v = c->engine ? docker_engine_version(c->engine) : NULL;
    if (!c->endpoint_found && c->service && podman_service_state(c->service) != PODMAN_FAILED)
        head = S("endpoint asking podman\n");
    else if (!c->endpoint_found && !c->bench)
        head = str_fmt(scratch.arena, "endpoint none: %s\n", c->endpoint.error);
    else if (c->bench)
        head = S("endpoint bench\n");
    else
        head =
            str_fmt(scratch.arena, "endpoint %s %s (%s)\nversion %.*s\nstate %s%s%s\n",
                    docker_rule_name(c->endpoint.rule), c->endpoint.path, c->endpoint.why,
                    STR_ARG(v ? v->version : S("-")),
                    docker_engine_state(c->engine) == DOCKER_READY        ? "ready"
                    : docker_engine_state(c->engine) == DOCKER_CONNECTING ? "connecting"
                    : docker_engine_state(c->engine) == DOCKER_TOO_OLD    ? "too-old"
                                                                          : "failed",
                    docker_engine_error(c->engine)[0] ? " " : "", docker_engine_error(c->engine));
    for (usize i = 0; i < c->boxes.len; i++) {
        const DockerProject *p = &c->topo.projects[c->boxes.items[i].project];
        array_push(&lines,
                   str_fmt(scratch.arena, "box %.*s count=%u", STR_ARG(p->title), p->member_count));
        if (p->file.len)
            array_push(&lines, str_fmt(scratch.arena, "file %.*s %.*s", STR_ARG(p->title),
                                       STR_ARG(p->file)));
    }
    for (usize i = 0; i < c->cards.len; i++) {
        const CCard *k = &c->cards.items[i];
        const DockerProject *p = &c->topo.projects[c->boxes.items[k->box].project];
        LayoutRect b = c->boxes.items[k->box].rect, r = k->rect;
        bool inside = r.x >= b.x && r.y >= b.y && r.x + r.w <= b.x + b.w && r.y + r.h <= b.y + b.h;
        array_push(&lines, str_fmt(scratch.arena, "card %.*s %.*s %.*s %s x=%d y=%d%s%s%s",
                                   STR_ARG(p->standalone ? S("Standalone") : p->name),
                                   STR_ARG(c->topo.service[k->node]), STR_ARG(k->entry->c.name),
                                   docker_state_name(k->entry->c.state), (int)lroundf(r.x),
                                   (int)lroundf(r.y), inside ? " inside" : " outside",
                                   k->dimmed ? " dimmed" : "", k->locked ? " locked" : ""));
    }
    for (usize i = 0; i < c->links.len; i++) {
        const CLink *l = &c->links.items[i];
        array_push(&lines, str_fmt(scratch.arena, "link %.*s -> %.*s %s %s",
                                   STR_ARG(c->cards.items[l->from].entry->c.name),
                                   STR_ARG(c->cards.items[l->to].entry->c.name),
                                   docker_kind_name(l->kind), l->label));
    }
    qsort(lines.items, lines.len, sizeof *lines.items, cmp_str);
    ByteBuf out = {0};
    array_append(&out, head.ptr, head.len);
    for (usize i = 0; i < lines.len; i++) {
        array_append(&out, lines.items[i].ptr, lines.items[i].len);
        array_push(&out, '\n');
    }
    CCard *sel = selected_card(c);
    Str tail = str_fmt(scratch.arena, "selected %.*s\nfilter %s\nlocked %s\nzoom %.2f\n",
                       STR_ARG(sel ? sel->entry->c.name : S("-")), c->filter[0] ? c->filter : "-",
                       c->locked ? "yes" : "no", (double)c->tab->zoom);
    array_append(&out, tail.ptr, tail.len);
    Str detail = detail_state_text(app, c, scratch.arena);
    array_append(&out, detail.ptr, detail.len);
    array_free(&lines);
    scratch_end(scratch);
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return result;
}

// --- benchmark -----------------------------------------------------------------------------------

void containers_bench_start(App *app) {
    Containers *c = containers_of(app, CONTAINER_DOCKER);
    c->bench = true;
    docker_machine_generate(&c->bench_machine, 20, 10, app->now_ns);
    show_tab(app, CONTAINER_DOCKER);
}

void containers_bench_step(App *app, u64 frame) {
    Containers *c = app->containers[CONTAINER_DOCKER];
    Tab *t = c ? c->tab : NULL;
    if (!t || !c->cards.len || c->area.w <= 0) return;
    // Two seconds at the overview, two at zoom 1 panning across the scene, and so on.
    u64 phase = (frame / 120) % 2;
    if (phase == 0) {
        fit_rect(app, c, t, c->layout.content);
    } else {
        t->zoom = 1;
        f32 f = (f32)(frame % 120) / 120.0f;
        LayoutRect r = c->layout.content;
        f32 zp = zoom_px(app, t);
        t->pan_x = c->area.w * 0.5f - (r.x + r.w * f) * zp;
        t->pan_y = c->area.h * 0.5f - (r.y + r.h * 0.5f) * zp;
    }
    app->dirty = true;
}
