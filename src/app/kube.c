// The Kubernetes tab: a cluster drawn as a graph, read only. One tinted box per namespace, one
// card per workload, Service and Ingress, coloured by its health, and the links the API states:
// from an Ingress to its Services, from a Service to the workloads it selects. The canvas pans
// and zooms; a card opens a detail in the dock with Info, Pods and Events, and logs, describe
// and the object's YAML open as terminal tabs running kubectl.
//
// The engine, and so kubectl's proxy, lives exactly as long as the tab. The headless modules do
// the work: kube/engine.c follows the cluster through kubectl, kube/topology.c finds the cards
// and links, docker/layout.c (plain geometry) places them. This file draws them and maps input
// to the named actions of k_actions.
#include "app/app.h"

#include "docker/layout.h"
#include "kube/engine.h"
#include "kube/model.h"
#include "kube/topology.h"
#include "platform/command.h"
#include "platform/process.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MIN_ZOOM 0.05f
#define MAX_ZOOM 3.0f
#define DETAIL_ZOOM 0.6f // above: every text of a card
#define TITLE_ZOOM 0.35f // above: titles and the health dot; below: tiles
#define KUBE_KEY 400     // "Kind/namespace/name"

typedef enum KubeView { VIEW_INFO, VIEW_PODS, VIEW_EVENTS, VIEW_COUNT } KubeView;
static const char *const k_views[VIEW_COUNT] = {"Info", "Pods", "Events"};

typedef struct KCard {
    const KubeCard *card; // into topo, rebuilt with the graph
    LayoutRect rect;      // world units
    bool dimmed;          // the filter does not match it
} KCard;

typedef struct Kube {
    KubeEngine *engine; // while the tab is open
    Tab *tab;           // the graph; NULL when closed
    Tab *detail;        // the dock tab that follows the selection; NULL when closed
    char context[256];  // chosen in Choose Context…; empty: the setting's, else kubectl's
    // The graph, rebuilt when the cluster's generation (or a setting) changes.
    u64 built_generation;
    bool rebuild, system_namespaces;
    Arena *arena;
    KubeTopology topo;
    LayoutResult layout;
    Array(KCard) cards;
    // The view.
    char selected[KUBE_KEY]; // the selected card's key; "" for none
    char filter[64];
    bool fitted, panning;
    u64 last_click_ns;
    i32 last_click_card;
    RectF area;
    RectF buttons[3]; // zoom in, zoom out, fit
    RectF context_button;
    // The detail.
    KubeView view;
    f64 scroll, max_scroll;
    RectF body, view_tabs[VIEW_COUNT], actions[3];
} Kube;

static bool same(Str a, const char *b) {
    return str_eq(a, str_from_cstr(b));
}

// --- fonts --------------------------------------------------------------------------------------

// Two sizes for the cards, resized with the zoom to whole pixels, sharing the text's atlas.
// A namespace's title has its own: one set takes one size in a frame, or the atlas mixes them.
enum { FONT_TITLE, FONT_SMALL, FONT_BOX, KUBE_FONTS };
typedef struct KubeFonts {
    FontSet *fonts[KUBE_FONTS];
    f32 px[KUBE_FONTS];
} KubeFonts;
static const f32 k_font_pt[KUBE_FONTS] = {13, 10, 11};

static void fonts_free(void *block) {
    KubeFonts *k = block;
    for (u32 i = 0; i < KUBE_FONTS; i++) fontset_free(k->fonts[i]);
}

static FontSet *card_font(App *app, u32 which, f32 zoom) {
    KubeFonts *k = app_font_part(app, FONT_PART_KUBE, sizeof(KubeFonts), fonts_free);
    f32 size = MAX(4, roundf(k_font_pt[which] * zoom * app->win->scale));
    if (!k->fonts[which]) {
        char own[1024];
        const char *paths[40];
        u32 n = 0;
        if (app_ui_font_path(app, own, sizeof own)) paths[n++] = own;
        n += app_font_paths(app, paths + n, (u32)(ARRAY_LEN(paths) - n));
        k->fonts[which] = fontset_new_shared(app->win->fonts, paths, n, size);
        k->px[which] = size;
        if (!k->fonts[which]) return app->win->ui_fonts;
        fontset_begin_frame(k->fonts[which]);
    } else if (k->px[which] != size) {
        fontset_set_size(k->fonts[which], size);
        k->px[which] = size;
    }
    return k->fonts[which];
}

static void begin_fonts(App *app) {
    KubeFonts *k = app_font_part(app, FONT_PART_KUBE, sizeof(KubeFonts), fonts_free);
    for (u32 i = 0; i < KUBE_FONTS; i++)
        if (k->fonts[i]) fontset_begin_frame(k->fonts[i]);
}

// --- state --------------------------------------------------------------------------------------

static Kube *kube_of(App *app) {
    if (!app->kube) {
        app->kube = calloc(1, sizeof *app->kube);
        ASSERT(app->kube);
        app->kube->last_click_card = -1;
    }
    return app->kube;
}

static void free_graph(Kube *k) {
    arena_free(k->arena);
    k->arena = NULL;
    memset(&k->topo, 0, sizeof k->topo);
    memset(&k->layout, 0, sizeof k->layout);
    array_free(&k->cards);
}

static void stop_engine(Kube *k) {
    kube_engine_free(k->engine);
    k->engine = NULL;
    free_graph(k);
    k->built_generation = 0;
}

void kube_shutdown(App *app) {
    Kube *k = app->kube;
    if (!k) return;
    stop_engine(k);
    free(k);
    app->kube = NULL;
}

static void wake_window(void *user) {
    UNUSED(user);
    platform_wake();
}

static const char *context_wanted(App *app, Kube *k) {
    return k->context[0] ? k->context : app->settings.kubernetes.context;
}

static void start_engine(App *app, Kube *k) {
    KubeEngineOptions o = {.kubectl = app->settings.kubernetes.kubectl,
                           .context = context_wanted(app, k)};
    k->engine = kube_engine_new(&o, wake_window, NULL);
    k->rebuild = true;
    k->fitted = false;
}

static KubeCluster *cluster_of(Kube *k) {
    return k->engine ? kube_engine_cluster(k->engine) : NULL;
}

static void card_key(const KubeObject *o, char *out, usize cap) {
    snprintf(out, cap, "%s/%.*s/%.*s", kube_kind_name(o->kind), STR_ARG(o->ns), STR_ARG(o->name));
}

static i32 card_of_key(const Kube *k, const char *key) {
    char own[KUBE_KEY];
    for (usize i = 0; key[0] && i < k->cards.len; i++) {
        card_key(&k->cards.items[i].card->entry->o, own, sizeof own);
        if (!strcmp(own, key)) return (i32)i;
    }
    return -1;
}

static KCard *selected_card(Kube *k) {
    i32 i = card_of_key(k, k->selected);
    return i >= 0 ? &k->cards.items[i] : NULL;
}

static const KubeObject *selected_object(Kube *k) {
    KCard *c = selected_card(k);
    return c ? &c->card->entry->o : NULL;
}

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool contains_nocase(Str s, Str f) {
    for (usize i = 0; i + f.len <= s.len; i++) {
        usize j = 0;
        while (j < f.len && lower(s.ptr[i + j]) == lower(f.ptr[j])) j++;
        if (j == f.len) return true;
    }
    return false;
}

// Whether the filter matches a card: its name, its kind or an image of it, without case.
static bool filter_matches(const Kube *k, const KubeObject *o) {
    if (!k->filter[0]) return true;
    Str f = str_from_cstr(k->filter);
    if (contains_nocase(o->name, f)) return true;
    if (contains_nocase(str_from_cstr(kube_kind_name(o->kind)), f)) return true;
    for (u32 i = 0; i < o->container_count; i++)
        if (contains_nocase(o->containers[i].image, f)) return true;
    return false;
}

static void apply_filter(Kube *k) {
    for (usize i = 0; i < k->cards.len; i++)
        k->cards.items[i].dimmed = !filter_matches(k, &k->cards.items[i].card->entry->o);
}

static void rebuild(App *app, Kube *k) {
    KubeCluster *c = cluster_of(k);
    free_graph(k);
    k->rebuild = false;
    if (!c) return;
    k->built_generation = c->generation;
    k->arena = arena_new(KB(64));
    kube_topology_build(k->arena, c, app->settings.kubernetes.system_namespaces, &k->topo);
    const KubeTopology *t = &k->topo;
    ArenaMark scratch = scratch_begin(k->arena);
    LayoutCard *cards = arena_alloc_n(scratch.arena, LayoutCard, MAX(t->card_count, 1));
    LayoutEdge *edges = arena_alloc_n(scratch.arena, LayoutEdge, MAX(t->link_count, 1));
    for (u32 i = 0; i < t->card_count; i++) cards[i] = (LayoutCard){.box = t->cards[i].box};
    for (u32 i = 0; i < t->link_count; i++)
        edges[i] = (LayoutEdge){t->links[i].from, t->links[i].to};
    f32 aspect = k->area.h > 0 ? k->area.w / k->area.h : 0;
    LayoutInput in = {cards, t->card_count, edges, t->link_count, t->box_count, aspect};
    bool laid = layout_compute(k->arena, &in, &k->layout);
    scratch_end(scratch);
    if (!laid) {
        // More than the layout takes: nothing is drawn, and the tab says so.
        memset(&k->layout, 0, sizeof k->layout);
        return;
    }
    for (u32 i = 0; i < t->card_count; i++) {
        KCard card = {.card = &t->cards[i], .rect = k->layout.cards[i]};
        array_push(&k->cards, card);
    }
    apply_filter(k);
}

// --- the view -----------------------------------------------------------------------------------

static f32 zoom_px(App *app, Tab *t) {
    return t->zoom * app->win->scale;
}

static f32 to_sx(App *app, Kube *k, Tab *t, f32 wx) {
    return k->area.x + t->pan_x + wx * zoom_px(app, t);
}

static f32 to_sy(App *app, Kube *k, Tab *t, f32 wy) {
    return k->area.y + t->pan_y + wy * zoom_px(app, t);
}

static f32 to_wx(App *app, Kube *k, Tab *t, f32 sx) {
    return (sx - k->area.x - t->pan_x) / zoom_px(app, t);
}

static f32 to_wy(App *app, Kube *k, Tab *t, f32 sy) {
    return (sy - k->area.y - t->pan_y) / zoom_px(app, t);
}

static RectF to_screen(App *app, Kube *k, Tab *t, LayoutRect r) {
    f32 z = zoom_px(app, t);
    return (RectF){to_sx(app, k, t, r.x), to_sy(app, k, t, r.y), r.w * z, r.h * z};
}

static bool visible(const Kube *k, RectF r) {
    return r.x + r.w >= k->area.x && r.x <= k->area.x + k->area.w && r.y + r.h >= k->area.y &&
           r.y <= k->area.y + k->area.h;
}

static void fit_rect(App *app, Kube *k, Tab *t, LayoutRect r) {
    if (k->area.w <= 0 || k->area.h <= 0 || r.w <= 0 || r.h <= 0) return;
    f32 margin = 48;
    f32 z = MIN(k->area.w / (r.w + 2 * margin), k->area.h / (r.h + 2 * margin)) / app->win->scale;
    t->zoom = CLAMP(z, MIN_ZOOM, 1.25f);
    f32 zp = zoom_px(app, t);
    t->pan_x = k->area.w * 0.5f - (r.x + r.w * 0.5f) * zp;
    t->pan_y = k->area.h * 0.5f - (r.y + r.h * 0.5f) * zp;
    app->dirty = true;
}

static void zoom_at(App *app, Kube *k, Tab *t, f32 factor, f32 sx, f32 sy) {
    f32 wx = to_wx(app, k, t, sx), wy = to_wy(app, k, t, sy);
    t->zoom = CLAMP(t->zoom * factor, MIN_ZOOM, MAX_ZOOM);
    t->pan_x = sx - k->area.x - wx * zoom_px(app, t);
    t->pan_y = sy - k->area.y - wy * zoom_px(app, t);
    app->dirty = true;
}

static void reveal_card(App *app, Kube *k, Tab *t, const KCard *card) {
    RectF r = to_screen(app, k, t, card->rect);
    if (r.x >= k->area.x && r.y >= k->area.y && r.x + r.w <= k->area.x + k->area.w &&
        r.y + r.h <= k->area.y + k->area.h)
        return;
    if (t->zoom < TITLE_ZOOM) t->zoom = DETAIL_ZOOM;
    f32 zp = zoom_px(app, t);
    t->pan_x = k->area.w * 0.5f - (card->rect.x + card->rect.w * 0.5f) * zp;
    t->pan_y = k->area.h * 0.5f - (card->rect.y + card->rect.h * 0.5f) * zp;
    app->dirty = true;
}

// --- tabs ---------------------------------------------------------------------------------------

static bool tab_in(Pane *p, Tab *t, u32 *index) {
    for (usize i = 0; i < p->tabs.len; i++)
        if (p->tabs.items[i] == t) {
            *index = (u32)i;
            return true;
        }
    return false;
}

static void show_tab(App *app) {
    Kube *k = kube_of(app);
    if (k->tab) {
        app_reveal_tab(app, k->tab);
        app->win->focus = FOCUS_EDITOR;
        return;
    }
    OpenDoc *od = app_add_virtual(app, doc_new(1), "Kubernetes");
    Tab *t = app_show_doc(app, od);
    t->kind = TAB_KUBE;
    t->zoom = 1;
    k->tab = t;
    k->selected[0] = 0;
    k->filter[0] = 0;
    if (!k->engine) start_engine(app, k);
}

static void set_detail_title(Kube *k) {
    if (!k->detail) return;
    const KubeObject *o = selected_object(k);
    char title[300];
    if (o)
        snprintf(title, sizeof title, "%s: %.*s", kube_kind_name(o->kind), STR_ARG(o->name));
    else
        snprintf(title, sizeof title, "Kubernetes object");
    free(k->detail->od->title);
    k->detail->od->title = strdup(title);
}

// The detail in the dock, made or brought forward, for the selection.
static void open_detail(App *app, Kube *k, bool focus) {
    Pane *pane = app->win->active_pane;
    u32 index = pane->active;
    if (!k->detail) {
        OpenDoc *od = app_add_virtual(app, doc_new(1), "Kubernetes object");
        k->detail = app_dock_tab(app, od);
        k->detail->kind = TAB_KUBE_OBJECT;
    } else {
        u32 at;
        app->win->dock_visible = true;
        if (tab_in(app->win->dock, k->detail, &at)) app_activate(app, app->win->dock, at);
    }
    k->scroll = 0;
    set_detail_title(k);
    if (!focus && pane != app->win->dock) {
        // The graph keeps the keyboard.
        app_activate(app, pane, index);
        app->win->focus = FOCUS_EDITOR;
    }
    app->dirty = true;
}

static void select_card(App *app, Kube *k, const KCard *card) {
    if (card)
        card_key(&card->card->entry->o, k->selected, sizeof k->selected);
    else
        k->selected[0] = 0;
    k->scroll = 0;
    set_detail_title(k);
    app->dirty = true;
}

void kube_tab_free(App *app, Tab *t) {
    Kube *k = app->kube;
    if (!k) return;
    if (t == k->detail) {
        k->detail = NULL;
        return;
    }
    if (t != k->tab) return;
    k->tab = NULL;
    // Nothing talks to the cluster once the tab is gone.
    stop_engine(k);
    app->dirty = true;
}

// --- tick ---------------------------------------------------------------------------------------

void kube_tick(App *app) {
    Kube *k = app->kube;
    if (!k || !k->engine) return;
    if (kube_engine_poll(k->engine, app->now_ns)) app->dirty = true;
    if (k->system_namespaces != app->settings.kubernetes.system_namespaces) {
        k->system_namespaces = app->settings.kubernetes.system_namespaces;
        k->rebuild = true;
        k->fitted = false;
    }
    KubeCluster *c = cluster_of(k);
    if (c && k->tab && (k->rebuild || c->generation != k->built_generation)) {
        rebuild(app, k);
        set_detail_title(k);
        app->dirty = true;
    }
}

u32 kube_wait_ms(App *app, u32 ms) {
    Kube *k = app->kube;
    return k && k->engine ? kube_engine_wait_ms(k->engine, ms, app->now_ns) : ms;
}

bool kube_busy(App *app) {
    Kube *k = app->kube;
    if (!k || !k->engine) return false;
    KubeEngineState st = kube_engine_state(k->engine);
    return st == KUBE_CONFIG || st == KUBE_CONNECTING ||
           (st == KUBE_READY && !kube_engine_synced(k->engine));
}

// --- drawing ------------------------------------------------------------------------------------

static Color health_color(KubeHealth h) {
    switch (h) {
    case KUBE_HEALTH_OK:
        return g_theme.container_running;
    case KUBE_HEALTH_WARNING:
        return g_theme.container_restarting;
    case KUBE_HEALTH_FAILING:
        return g_theme.container_stopped;
    case KUBE_HEALTH_IDLE:
        return g_theme.dim;
    }
    return g_theme.dim;
}

static UiIcon kind_icon(KubeKind kind) {
    switch (kind) {
    case KUBE_STATEFULSET:
        return UI_DB;
    case KUBE_DAEMONSET:
        return UI_SERVER;
    case KUBE_JOB:
    case KUBE_CRONJOB:
        return UI_WORKER;
    case KUBE_SERVICE:
        return UI_BROKER;
    case KUBE_INGRESS:
        return UI_PROXY;
    default:
        return UI_CONTAINER;
    }
}

static Color box_tint(Str ns) {
    // By a hash of the name, so that a namespace keeps its colour from run to run.
    return (&g_theme.graph_box0)[str_hash(ns) % 6];
}

static void text_centered(App *app, FontSet *fs, Str text, RectF box, Color color) {
    FontMetrics m = fontset_metrics(fs);
    f32 w = text_width(fs, text);
    draw_text(app->win->renderer, fs, text, roundf(box.x + (box.w - w) * 0.5f),
              roundf(box.y + (box.h - m.line_height) * 0.5f) + m.baseline, color, box.x,
              box.x + box.w);
}

// What a card says under its title: counts of pods, or of what a Service or Ingress reaches.
static void card_summary(const KubeCard *c, char *out, usize cap) {
    const KubeObject *o = &c->entry->o;
    switch (o->kind) {
    case KUBE_SERVICE:
        if (!o->selector_count)
            snprintf(out, cap, "%.*s, no selector", STR_ARG(o->service_type));
        else
            snprintf(out, cap, "%.*s, %d workload%s", STR_ARG(o->service_type), c->ready,
                     c->ready == 1 ? "" : "s");
        return;
    case KUBE_INGRESS:
        snprintf(out, cap, "%d/%d services", c->ready, c->desired);
        return;
    case KUBE_CRONJOB:
        snprintf(out, cap, "%.*s%s", STR_ARG(o->schedule), o->suspended ? ", suspended" : "");
        return;
    case KUBE_JOB:
        snprintf(out, cap, "%d/%d done", o->succeeded, o->desired);
        return;
    case KUBE_POD:
        snprintf(out, cap, "%.*s", STR_ARG(o->phase));
        return;
    default:
        snprintf(out, cap, "%d/%d ready", c->ready, c->desired);
        return;
    }
}

static void draw_card(App *app, Kube *k, Tab *t, const KCard *kc, RectF s) {
    Renderer *r = app->win->renderer;
    const KubeCard *c = kc->card;
    const KubeObject *o = &c->entry->o;
    f32 z = zoom_px(app, t);
    Color hc = health_color(c->health);
    f32 alpha = kc->dimmed ? 0.25f : 1;
    char key[KUBE_KEY];
    card_key(o, key, sizeof key);
    bool selected = !strcmp(key, k->selected);
    A11yNode *node = a11y_node(app, str_from_cstr(key), A11Y_BUTTON, o->name, s);
    if (node) {
        A11yTree *tree = a11y_tree(app);
        node->actions = A11Y_PRESS | A11Y_SHOW_MENU;
        node->value = a11y_str(tree, str_from_cstr(kube_health_name(c->health)));
        node->description = a11y_str(tree, str_from_cstr(kube_kind_name(o->kind)));
        if (selected) node->state |= A11Y_SELECTED;
    }
    Color border = hc;
    f32 bw = MAX(1, roundf(1.5f * z));
    if (selected) {
        border = g_theme.accent;
        bw = MAX(bw, roundf(2.5f * z));
    }
    border.a *= alpha;
    if (t->zoom < TITLE_ZOOM) {
        gfx_rect_styled(r, s, color_alpha(hc, 0.8f * alpha), MAX(2, 6 * z), selected ? bw : 0,
                        border);
        return;
    }
    gfx_rect_styled(r, s, color_alpha(g_theme.panel, alpha), 10 * z, bw, border);
    f32 pad = 12 * z;
    RectF square = {roundf(s.x + pad), roundf(s.y + pad), roundf(28 * z), roundf(28 * z)};
    gfx_rect_styled(r, square, color_alpha(g_theme.accent, 0.18f * alpha), 6 * z, 0,
                    g_theme.accent);
    f32 isz = roundf(18 * z);
    ui_icon_draw_px(app, kind_icon(o->kind), square.x + (square.w - isz) * 0.5f,
                    square.y + (square.h - isz) * 0.5f, isz, color_alpha(g_theme.accent, alpha));
    FontSet *title = card_font(app, FONT_TITLE, t->zoom);
    FontSet *small = card_font(app, FONT_SMALL, t->zoom);
    FontMetrics tm = fontset_metrics(title), sm = fontset_metrics(small);
    bool all_text = t->zoom >= DETAIL_ZOOM;
    f32 tx = square.x + square.w + roundf(8 * z), right = s.x + s.w - pad;
    f32 base = roundf(square.y + (all_text ? 0 : (square.h - tm.line_height) * 0.5f)) + tm.baseline;
    f32 end = draw_text_styled(r, title, o->name, tx, base, color_alpha(g_theme.text, alpha), tx,
                               right - roundf(12 * z), FONT_BOLD);
    f32 dot = roundf(7 * z);
    RectF dr = {roundf(MIN(end, right - dot) + 6 * z),
                roundf(base - tm.baseline + (tm.line_height - dot) * 0.5f), dot, dot};
    gfx_rect_styled(r, dr, color_alpha(hc, alpha), dot * 0.5f, 0, hc);
    if (!all_text) return;
    f32 nb = base + roundf(tm.line_height - tm.baseline + 2 * z) + sm.baseline;
    draw_text(r, small, str_from_cstr(kube_kind_name(o->kind)), tx, nb,
              color_alpha(g_theme.dim, alpha), tx, right);
    // At the bottom: the counts, then why it fails or waits, in its colour.
    char line[160];
    card_summary(c, line, sizeof line);
    f32 lb = s.y + s.h - pad - (sm.line_height - sm.baseline);
    f32 x = draw_text(r, small, str_from_cstr(line), s.x + pad, lb,
                      color_alpha(g_theme.text, alpha), s.x, right);
    if (c->restarts) {
        snprintf(line, sizeof line, "  %u restart%s", c->restarts, c->restarts == 1 ? "" : "s");
        x = draw_text(r, small, str_from_cstr(line), x, lb, color_alpha(g_theme.dim, alpha), s.x,
                      right);
    }
    if (c->reason.len && c->health != KUBE_HEALTH_OK)
        draw_text(r, small, c->reason, s.x + pad, lb - sm.line_height, color_alpha(hc, alpha), s.x,
                  right);
}

static void draw_links(App *app, Kube *k, Tab *t) {
    Renderer *r = app->win->renderer;
    f32 thick = MAX(1, roundf(1.5f * zoom_px(app, t)));
    KCard *sel = selected_card(k);
    for (u32 i = 0; i < k->topo.link_count && i < k->layout.point_count; i++) {
        const KubeLink *l = &k->topo.links[i];
        LayoutRoute route = k->layout.routes[i];
        if (route.count < 2) continue;
        const KCard *from = &k->cards.items[l->from], *to = &k->cards.items[l->to];
        Color color =
            from->card->entry->o.kind == KUBE_INGRESS ? g_theme.link_proxy : g_theme.link_other;
        bool hot = sel && (sel == from || sel == to);
        if (from->dimmed || to->dimmed)
            color.a *= 0.25f;
        else if (sel && !hot)
            color.a *= 0.55f;
        for (u32 p = 0; p + 1 < route.count; p++) {
            LayoutPoint a = k->layout.points[route.first + p];
            LayoutPoint b = k->layout.points[route.first + p + 1];
            f32 ax = to_sx(app, k, t, a.x), ay = to_sy(app, k, t, a.y);
            f32 bx = to_sx(app, k, t, b.x), by = to_sy(app, k, t, b.y);
            RectF seg = {MIN(ax, bx) - thick * 0.5f, MIN(ay, by) - thick * 0.5f,
                         fabsf(bx - ax) + thick, fabsf(by - ay) + thick};
            if (visible(k, seg)) gfx_rect(r, seg, color);
        }
    }
}

static void draw_box(App *app, Tab *t, const KubeBox *b, RectF s) {
    Renderer *r = app->win->renderer;
    f32 z = zoom_px(app, t);
    Color tint = box_tint(b->ns);
    a11y_node(app, b->ns, A11Y_GROUP, b->ns.len ? b->ns : S("No namespace"), s);
    gfx_rect_styled(r, s, color_alpha(tint, 0.06f), 14 * z, MAX(1, roundf(z)),
                    color_alpha(tint, 0.4f));
    FontSet *fs = t->zoom >= TITLE_ZOOM ? card_font(app, FONT_BOX, t->zoom) : app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fs);
    f32 pad = MAX(4, 14 * z);
    f32 base = s.y + MAX(4, roundf((LAYOUT_TITLE * z - m.line_height) * 0.5f + 4 * z)) + m.baseline;
    if (base - m.baseline + m.line_height > s.y + s.h) return;
    char count[24];
    snprintf(count, sizeof count, "%u", b->card_count);
    Str cs = str_from_cstr(count);
    f32 cw = ceilf(text_width(fs, cs));
    draw_text(r, fs, cs, s.x + s.w - pad - cw, base, color_alpha(tint, 0.9f), s.x, s.x + s.w);
    draw_text_styled(r, fs, b->ns, s.x + pad, base, tint, s.x, s.x + s.w - pad - cw - pad,
                     FONT_BOLD);
}

static void draw_controls(App *app, Kube *k) {
    f32 bs = px(app, 28), gap = px(app, 4), m = px(app, 12);
    f32 x = k->area.x + m, y = k->area.y + k->area.h - m - 3 * bs - 2 * gap;
    static const char *const labels[] = {"+", "−", NULL};
    for (u32 i = 0; i < 3; i++) {
        k->buttons[i] = (RectF){x, y + (f32)i * (bs + gap), bs, bs};
        if (labels[i]) {
            ui_button(app, k->buttons[i], str_from_cstr(labels[i]), UI_BUTTON_OUTLINE, 0);
            a11y_label_last(app, i == 0 ? S("Zoom in") : S("Zoom out"));
        } else
            ui_icon_button(app, k->buttons[i], UI_FIT_VIEW, S("Fit to the view"), UI_BUTTON_OUTLINE,
                           0);
    }
}

// At the top: the context (a button that chooses another), what the cluster holds, the filter.
static void draw_top(App *app, Kube *k) {
    Renderer *r = app->win->renderer;
    FontSet *fs = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fs);
    f32 h = m.line_height + px(app, 10), pad = px(app, UI_PANEL_PAD);
    f32 right = k->area.x + k->area.w - px(app, 12), top = k->area.y + px(app, 12);
    char text[400];
    const char *ctx = k->engine ? kube_engine_context(k->engine) : "";
    snprintf(text, sizeof text, "Context: %s", ctx[0] ? ctx : context_wanted(app, k));
    Str s = str_from_cstr(text);
    f32 w = ui_button_width(app, s, UI_DROPDOWN);
    k->context_button = (RectF){right - w, top, w, h};
    ui_button(app, k->context_button, s, UI_BUTTON_OUTLINE, UI_DROPDOWN);
    u32 failing = 0, pods = 0;
    for (u32 i = 0; i < k->topo.card_count; i++) {
        failing += k->topo.cards[i].health == KUBE_HEALTH_FAILING;
        pods += k->topo.cards[i].pods;
    }
    snprintf(text, sizeof text, "%u namespaces   %u pods   %u failing   read only",
             k->topo.box_count, pods, failing);
    s = str_from_cstr(text);
    f32 tw = ceilf(text_width(fs, s)) + 2 * pad;
    RectF box = {k->context_button.x - tw - px(app, 8), top, tw, h};
    gfx_rect_styled(r, box, g_theme.panel, px(app, UI_RADIUS_CARD), ui_hair(app),
                    g_theme.panel_border);
    text_centered(app, fs, s, box, failing ? g_theme.container_stopped : g_theme.text);
    if (k->filter[0]) {
        snprintf(text, sizeof text, "Filter: %s", k->filter);
        s = str_from_cstr(text);
        f32 fw = ceilf(text_width(fs, s)) + 2 * pad;
        RectF fb = {k->area.x + px(app, 12), top, fw, h};
        gfx_rect_styled(r, fb, g_theme.panel, px(app, UI_RADIUS_CARD), ui_hair(app),
                        g_theme.accent);
        text_centered(app, fs, s, fb, g_theme.text);
    }
}

static void draw_lines(App *app, Kube *k, const char *const *lines, u32 count) {
    FontSet *fs = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fs);
    f32 y = k->area.y + k->area.h * 0.38f;
    for (u32 i = 0; i < count; i++) {
        RectF line = {k->area.x + px(app, 16), y, k->area.w - px(app, 32), m.line_height};
        text_centered(app, fs, str_from_cstr(lines[i]), line, i == 0 ? g_theme.text : g_theme.dim);
        y += m.line_height + px(app, 4);
    }
}

// Nothing to draw yet: what the engine is doing, or why the cluster does not answer.
static bool draw_empty(App *app, Kube *k) {
    char a[600], b[700], d[600];
    const char *lines[3] = {a, b, d};
    KubeEngineState st = kube_engine_state(k->engine);
    const char *ctx = kube_engine_context(k->engine);
    if (st == KUBE_READY && !kube_engine_synced(k->engine) && !k->cards.len) {
        snprintf(a, sizeof a, "Reading the cluster of %s…", ctx);
        draw_lines(app, k, lines, 1);
        return true;
    }
    if (st == KUBE_READY) {
        if (k->cards.len) return false;
        snprintf(a, sizeof a, "Nothing to show in %s.", ctx);
        snprintf(b, sizeof b, "%s",
                 app->settings.kubernetes.system_namespaces
                     ? "The cluster has no workloads, Services or Ingresses this account may list."
                     : "\"kubernetes\": {\"system_namespaces\": true} shows kube-system as well.");
        draw_lines(app, k, lines, 2);
        return true;
    }
    if (st == KUBE_CONFIG || st == KUBE_CONNECTING) {
        snprintf(a, sizeof a, "Starting kubectl proxy%s%s…", ctx[0] ? " for " : "", ctx);
        draw_lines(app, k, lines, 1);
        return true;
    }
    snprintf(a, sizeof a, "The cluster does not answer.");
    snprintf(b, sizeof b, "%s", kube_engine_error(k->engine));
    snprintf(d, sizeof d, "Kubernetes > Choose Context… picks another; it is tried again shortly.");
    draw_lines(app, k, lines, 3);
    return true;
}

static void graph_draw(App *app, Tab *t, RectF area) {
    Kube *k = kube_of(app);
    Renderer *r = app->win->renderer;
    begin_fonts(app);
    k->area = area;
    gfx_rect(r, area, g_theme.graph_background);
    gfx_clip(r, &area);
    if (!k->engine) {
        const char *lines[] = {"Kubernetes is closed."};
        draw_lines(app, k, lines, 1);
        gfx_clip(r, NULL);
        return;
    }
    bool empty = draw_empty(app, k);
    if (!empty) {
        if (!k->fitted) {
            fit_rect(app, k, t, k->layout.content);
            k->fitted = true;
        }
        for (u32 i = 0; i < k->topo.box_count && k->layout.boxes; i++) {
            RectF s = to_screen(app, k, t, k->layout.boxes[i]);
            if (visible(k, s)) draw_box(app, t, &k->topo.boxes[i], s);
        }
        draw_links(app, k, t);
        for (usize i = 0; i < k->cards.len; i++) {
            RectF s = to_screen(app, k, t, k->cards.items[i].rect);
            if (visible(k, s)) draw_card(app, k, t, &k->cards.items[i], s);
        }
        draw_controls(app, k);
    }
    draw_top(app, k);
    gfx_clip(r, NULL);
}

// --- the detail ---------------------------------------------------------------------------------

typedef struct Row {
    Str key, value;
    Color color; // of the value
} Row;

typedef Array(Row) Rows;

static void row(Rows *rows, Arena *a, const char *key, Str value) {
    Row r = {str_from_cstr(key), str_dup(a, value), g_theme.text};
    array_push(rows, r);
}

static void rowf(Rows *rows, Arena *a, const char *key, const char *fmt, ...) WYE_PRINTF(4, 5);
static void rowf(Rows *rows, Arena *a, const char *key, const char *fmt, ...) {
    char buf[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    row(rows, a, key, str_from_cstr(buf));
}

static Str labels_text(Arena *a, const KubeLabel *labels, u32 n) {
    ByteBuf b = {0};
    for (u32 i = 0; i < n; i++) {
        if (i) array_append(&b, ", ", 2);
        array_append(&b, labels[i].key.ptr, labels[i].key.len);
        array_push(&b, '=');
        array_append(&b, labels[i].value.ptr, labels[i].value.len);
    }
    Str s = str_dup(a, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return s;
}

static void age_text(i64 since, char *out, usize cap) {
    i64 now = (i64)time(NULL), d = since > 0 && now > since ? now - since : 0;
    if (since <= 0)
        snprintf(out, cap, "–");
    else if (d < 120)
        snprintf(out, cap, "%llds", (long long)d);
    else if (d < 7200)
        snprintf(out, cap, "%lldm", (long long)(d / 60));
    else if (d < 172800)
        snprintf(out, cap, "%lldh", (long long)(d / 3600));
    else
        snprintf(out, cap, "%lldd", (long long)(d / 86400));
}

static void info_rows(Rows *rows, Arena *a, const KubeCard *card) {
    const KubeObject *o = &card->entry->o;
    char age[32];
    age_text(o->created, age, sizeof age);
    row(rows, a, "Kind", str_from_cstr(kube_kind_name(o->kind)));
    row(rows, a, "Namespace", o->ns);
    rowf(rows, a, "Age", "%s", age);
    if (o->label_count) row(rows, a, "Labels", labels_text(a, o->labels, o->label_count));
    if (o->selector_count) row(rows, a, "Selector", labels_text(a, o->selector, o->selector_count));
    switch (o->kind) {
    case KUBE_SERVICE:
        rowf(rows, a, "Type", "%.*s", STR_ARG(o->service_type));
        rowf(rows, a, "Cluster IP", "%.*s", STR_ARG(o->cluster_ip));
        for (u32 i = 0; i < o->port_count; i++) {
            const KubePort *p = &o->ports[i];
            if (p->target)
                rowf(rows, a, "Port", "%d -> %d %.*s", p->port, p->target, STR_ARG(p->protocol));
            else
                rowf(rows, a, "Port", "%d -> %.*s %.*s", p->port, STR_ARG(p->name),
                     STR_ARG(p->protocol));
        }
        break;
    case KUBE_INGRESS:
        for (u32 i = 0; i < o->route_count; i++) {
            const KubeRoute *rt = &o->routes[i];
            rowf(rows, a, "Route", "%.*s%.*s -> %.*s:%d", STR_ARG(rt->host), STR_ARG(rt->path),
                 STR_ARG(rt->service), rt->port);
        }
        break;
    case KUBE_CRONJOB:
        rowf(rows, a, "Schedule", "%.*s%s", STR_ARG(o->schedule),
             o->suspended ? " (suspended)" : "");
        rowf(rows, a, "Active jobs", "%d", o->available);
        break;
    case KUBE_POD:
        rowf(rows, a, "Phase", "%.*s", STR_ARG(o->phase));
        rowf(rows, a, "Node", "%.*s", STR_ARG(o->node));
        rowf(rows, a, "Pod IP", "%.*s", STR_ARG(o->pod_ip));
        break;
    default:
        rowf(rows, a, "Ready", "%d of %d", card->ready, card->desired);
        if (o->kind != KUBE_JOB)
            rowf(rows, a, "Updated", "%d, available %d", o->updated, o->available);
        else
            rowf(rows, a, "Succeeded", "%d, failed %d", o->succeeded, o->failed);
        break;
    }
    for (u32 i = 0; i < o->container_count; i++)
        rowf(rows, a, "Image", "%.*s (%.*s)", STR_ARG(o->containers[i].image),
             STR_ARG(o->containers[i].name));
    for (u32 i = 0; i < o->condition_count; i++) {
        const KubeCondition *c = &o->conditions[i];
        rowf(rows, a, "Condition", "%.*s %.*s%s%.*s", STR_ARG(c->type), STR_ARG(c->status),
             c->reason.len ? ", " : "", STR_ARG(c->reason));
        if (str_eq(c->status, S("False"))) rows->items[rows->len - 1].color = g_theme.warn;
    }
}

static void pod_rows(Rows *rows, Arena *a, KubeCluster *c, const KubeCard *card) {
    const KubeEntry **pods;
    u32 n = kube_card_pods(a, c, card->entry, &pods);
    if (!n) {
        row(rows, a, "", S("No pods."));
        return;
    }
    for (u32 i = 0; i < n; i++) {
        const KubeObject *p = &pods[i]->o;
        u32 ready = 0, restarts = 0;
        for (u32 k = 0; k < p->container_count; k++) {
            ready += p->containers[k].ready;
            restarts += p->containers[k].restarts;
        }
        char age[32];
        age_text(p->created, age, sizeof age);
        Str value =
            str_fmt(a, "%.*s  %u/%u ready  %u restarts  %.*s  %s  %.*s", STR_ARG(p->phase), ready,
                    p->container_count, restarts, STR_ARG(p->node), age, STR_ARG(p->reason));
        Row r = {p->name, value, g_theme.text};
        bool failing =
            str_eq(p->phase, S("Failed")) || (p->reason.len && ready < p->container_count);
        if (failing) r.color = g_theme.container_stopped;
        array_push(rows, r);
    }
}

// Events about the object, or one of its pods, the latest first.
static void event_rows(Rows *rows, Arena *a, KubeCluster *c, const KubeCard *card) {
    const KubeObject *o = &card->entry->o;
    const KubeEntry **pods;
    u32 n = kube_card_pods(a, c, card->entry, &pods);
    Array(const KubeEntry *) found = {0};
    for (usize i = 0; i < c->objects[KUBE_EVENT].len; i++) {
        const KubeEntry *e = c->objects[KUBE_EVENT].items[i];
        if (!str_eq(e->o.ns, o->ns)) continue;
        bool about = same(e->o.involved_kind, kube_kind_name(o->kind)) &&
                     str_eq(e->o.involved_name, o->name);
        for (u32 p = 0; p < n && !about; p++)
            about = same(e->o.involved_kind, "Pod") && str_eq(e->o.involved_name, pods[p]->o.name);
        if (about) array_push(&found, e);
    }
    // Latest first: a simple insertion sort, the lists are short.
    for (usize i = 1; i < found.len; i++)
        for (usize j = i; j > 0 && found.items[j - 1]->o.last_seen < found.items[j]->o.last_seen;
             j--) {
            const KubeEntry *tmp = found.items[j];
            found.items[j] = found.items[j - 1];
            found.items[j - 1] = tmp;
        }
    if (!found.len) row(rows, a, "", S("No events: the cluster keeps them for an hour."));
    for (usize i = 0; i < found.len; i++) {
        const KubeObject *e = &found.items[i]->o;
        char age[32];
        age_text(e->last_seen, age, sizeof age);
        Str key = str_fmt(a, "%s %.*s", age, STR_ARG(e->event_reason));
        Str value =
            e->count > 1 ? str_fmt(a, "%.*s (x%u)", STR_ARG(e->message), e->count) : e->message;
        Row r = {key, value, same(e->event_type, "Warning") ? g_theme.warn : g_theme.text};
        array_push(rows, r);
    }
    array_free(&found);
}

static const KubeCard *selected_kube_card(Kube *k) {
    KCard *c = selected_card(k);
    return c ? c->card : NULL;
}

// What the actions of the detail run, or NULL when the object has nothing of the kind: logs
// for what has pods.
static bool has_logs(const KubeObject *o) {
    return o->kind != KUBE_SERVICE && o->kind != KUBE_INGRESS && o->kind != KUBE_CRONJOB;
}

static void detail_draw(App *app, Tab *t, RectF area) {
    UNUSED(t);
    Kube *k = kube_of(app);
    Renderer *r = app->win->renderer;
    FontSet *fs = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fs);
    gfx_rect(r, area, g_theme.background);
    f32 pad = px(app, UI_PANEL_PAD), lh = m.line_height;
    const KubeCard *card = selected_kube_card(k);
    memset(k->actions, 0, sizeof k->actions);
    memset(k->view_tabs, 0, sizeof k->view_tabs);
    if (!card) {
        draw_text(r, fs,
                  k->tab ? S("Select a card of the Kubernetes tab.")
                         : S("Open the Kubernetes tab to follow an object."),
                  area.x + pad, area.y + pad + m.baseline, g_theme.dim, area.x, area.x + area.w);
        return;
    }
    const KubeObject *o = &card->entry->o;
    gfx_clip(r, &area);
    // The header: health, kind and name, namespace, the counts and the reason; the actions.
    f32 bh = lh + px(app, 8), y = area.y + pad;
    f32 right = area.x + area.w - pad;
    static const char *const labels[3] = {"YAML", "Describe", "Logs"};
    for (u32 i = 0; i < 3; i++) {
        bool enabled = i != 2 || has_logs(o);
        Str label = str_from_cstr(labels[i]);
        f32 w = ui_button_width(app, label, 0);
        k->actions[i] = (RectF){right - w, y, w, bh};
        ui_button(app, k->actions[i], label, UI_BUTTON_OUTLINE, enabled ? 0 : UI_DISABLED);
        right -= w + px(app, UI_GAP);
    }
    f32 base = ui_text_base(fs, y, bh);
    Color hc = health_color(card->health);
    f32 dot = roundf(lh * 0.5f);
    gfx_rect_styled(r, (RectF){area.x + pad, roundf(y + (bh - dot) * 0.5f), dot, dot}, hc,
                    dot * 0.5f, 0, hc);
    f32 x = area.x + pad + dot + px(app, 8);
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    x = draw_text_styled(r, fs, str_fmt(a, "%s %.*s", kube_kind_name(o->kind), STR_ARG(o->name)), x,
                         base, g_theme.text, area.x, right, FONT_BOLD);
    char summary[200];
    card_summary(card, summary, sizeof summary);
    x = draw_text(r, fs, str_fmt(a, "   %.*s   %s", STR_ARG(o->ns), summary), x, base, g_theme.dim,
                  area.x, right);
    if (card->reason.len && card->health != KUBE_HEALTH_OK)
        draw_text(r, fs, str_fmt(a, "   %.*s", STR_ARG(card->reason)), x, base, hc, area.x, right);
    y += bh + px(app, 6);
    // The views.
    f32 vx = area.x + pad;
    for (u32 i = 0; i < VIEW_COUNT; i++) {
        Str label = str_from_cstr(k_views[i]);
        f32 w = ui_button_width(app, label, 0);
        k->view_tabs[i] = (RectF){vx, y, w, bh};
        ui_button(app, k->view_tabs[i], label, UI_BUTTON_FLAT, k->view == i ? UI_ON : 0);
        vx += w + px(app, 2);
    }
    y += bh + px(app, 6);
    gfx_rect(r, (RectF){area.x, y, area.w, ui_hair(app)}, g_theme.panel_border);
    y += px(app, 6);
    k->body = (RectF){area.x, y, area.w, area.y + area.h - y};
    Rows rows = {0};
    KubeCluster *c = cluster_of(k);
    if (k->view == VIEW_INFO) info_rows(&rows, a, card);
    if (k->view == VIEW_PODS && c) pod_rows(&rows, a, c, card);
    if (k->view == VIEW_EVENTS && c) event_rows(&rows, a, c, card);
    f32 key_w = 0;
    for (usize i = 0; i < rows.len; i++)
        key_w = MAX(key_w, ceilf(text_width(fs, rows.items[i].key)));
    key_w = MIN(key_w, area.w * 0.4f);
    gfx_clip(r, &k->body);
    f32 ry = y - (f32)k->scroll;
    for (usize i = 0; i < rows.len; i++, ry += lh + px(app, 4)) {
        if (ry + lh < k->body.y || ry > k->body.y + k->body.h) continue;
        const Row *rw = &rows.items[i];
        f32 b = ry + m.baseline;
        draw_text(r, fs, rw->key, area.x + pad, b, g_theme.dim, area.x, area.x + pad + key_w);
        draw_text(r, fs, rw->value, area.x + pad + key_w + px(app, 16), b, rw->color, area.x,
                  area.x + area.w - pad);
    }
    f32 content = (f32)rows.len * (lh + px(app, 4));
    k->max_scroll = MAX(0, content - k->body.h + pad);
    k->scroll = CLAMP(k->scroll, 0, k->max_scroll);
    array_free(&rows);
    scratch_end(scratch);
    gfx_clip(r, NULL);
}

void kube_draw(App *app, Tab *t, RectF area, bool focused) {
    UNUSED(focused);
    if (t->kind == TAB_KUBE_OBJECT)
        detail_draw(app, t, area);
    else
        graph_draw(app, t, area);
}

// --- input --------------------------------------------------------------------------------------

static i32 card_at(App *app, Kube *k, Tab *t, f32 sx, f32 sy) {
    f32 wx = to_wx(app, k, t, sx), wy = to_wy(app, k, t, sy);
    for (usize i = k->cards.len; i-- > 0;) {
        LayoutRect r = k->cards.items[i].rect;
        if (wx >= r.x && wx < r.x + r.w && wy >= r.y && wy < r.y + r.h) return (i32)i;
    }
    return -1;
}

void kube_mouse_down(App *app, Tab *t, const Event *ev) {
    Kube *k = kube_of(app);
    if (t->kind == TAB_KUBE_OBJECT) {
        static const char *const actions[3] = {"kube-yaml", "kube-describe", "kube-logs"};
        for (u32 i = 0; i < 3; i++)
            if (rect_contains(k->actions[i], ev->x, ev->y)) app_run_action(app, actions[i]);
        static const char *const views[VIEW_COUNT] = {"kube-info", "kube-pods", "kube-events"};
        for (u32 i = 0; i < VIEW_COUNT; i++)
            if (rect_contains(k->view_tabs[i], ev->x, ev->y)) app_run_action(app, views[i]);
        return;
    }
    static const char *const names[3] = {"kube-zoom-in", "kube-zoom-out", "kube-fit"};
    for (u32 i = 0; i < 3; i++)
        if (rect_contains(k->buttons[i], ev->x, ev->y)) {
            app_run_action(app, names[i]);
            return;
        }
    if (rect_contains(k->context_button, ev->x, ev->y)) {
        app_run_action(app, "kube-choose-context");
        return;
    }
    i32 c = card_at(app, k, t, ev->x, ev->y);
    if (c >= 0) {
        bool again = c == k->last_click_card && ev->clicks >= 2;
        select_card(app, k, &k->cards.items[c]);
        k->last_click_card = c;
        open_detail(app, k, again);
        return;
    }
    k->last_click_card = -1;
    select_card(app, k, NULL);
    k->panning = true;
    t->view.drag_x = ev->x;
    t->view.drag_y = ev->y;
}

void kube_mouse_drag(App *app, Tab *t, f32 x, f32 y) {
    Kube *k = app->kube;
    if (!k || t->kind != TAB_KUBE || !k->panning) return;
    t->pan_x += x - t->view.drag_x;
    t->pan_y += y - t->view.drag_y;
    t->view.drag_x = x;
    t->view.drag_y = y;
    app->dirty = true;
}

void kube_mouse_up(App *app, Tab *t, f32 x, f32 y) {
    UNUSED(t);
    UNUSED(x);
    UNUSED(y);
    if (app->kube) app->kube->panning = false;
}

void kube_scroll(App *app, Tab *t, const Event *ev) {
    Kube *k = kube_of(app);
    if (t->kind == TAB_KUBE_OBJECT) {
        k->scroll = CLAMP(k->scroll + ev->scroll_y, 0, k->max_scroll);
        app->dirty = true;
        return;
    }
    if (ev->mods & (MOD_SUPER | MOD_CTRL)) {
        zoom_at(app, k, t, powf(1.01f, -ev->scroll_y / app->win->scale), ev->x, ev->y);
        return;
    }
    if ((ev->mods & MOD_SHIFT) && !ev->scroll_precise) {
        t->pan_x -= ev->scroll_y;
    } else {
        t->pan_x -= ev->scroll_x;
        t->pan_y -= ev->scroll_y;
    }
    app->dirty = true;
}

bool kube_type(App *app, Str text) {
    Tab *t = app_active_tab(app);
    Kube *k = app->kube;
    if (!k || !t || t->kind != TAB_KUBE || app->win->focus != FOCUS_EDITOR) return false;
    if (!k->filter[0] && text.len == 1) {
        // While nothing is typed, these are the zoom keys.
        if (text.ptr[0] == '+' || text.ptr[0] == '=') return app_run_action(app, "kube-zoom-in");
        if (text.ptr[0] == '-') return app_run_action(app, "kube-zoom-out");
        if (text.ptr[0] == '0') return app_run_action(app, "kube-fit");
    }
    usize len = strlen(k->filter);
    for (usize i = 0; i < text.len && len + 1 < sizeof k->filter; i++)
        if ((u8)text.ptr[i] >= 0x20) k->filter[len++] = text.ptr[i];
    k->filter[len] = 0;
    apply_filter(k);
    app->dirty = true;
    return true;
}

static const MenuRowDef k_card_menu[] = {
    {"Show Detail", "kube-open"},
    {"Show Logs", "kube-logs"},
    {"Describe", "kube-describe"},
    {"Show YAML", "kube-yaml"},
    {"-", NULL},
    {"Copy Name", "kube-copy-name"},
};

static const MenuRowDef k_canvas_menu[] = {
    {"Fit", "kube-fit"},
    {"Zoom In", "kube-zoom-in"},
    {"Zoom Out", "kube-zoom-out"},
    {"-", NULL},
    {"Choose Context…", "kube-choose-context"},
    {"Refresh", "kube-refresh"},
};

void kube_context(App *app, Tab *t, const Event *ev) {
    Kube *k = kube_of(app);
    if (t->kind == TAB_KUBE_OBJECT) {
        menus_open_rows(app, ev->x, ev->y, k_card_menu, ARRAY_LEN(k_card_menu));
        return;
    }
    i32 c = card_at(app, k, t, ev->x, ev->y);
    if (c >= 0) {
        select_card(app, k, &k->cards.items[c]);
        menus_open_rows(app, ev->x, ev->y, k_card_menu, ARRAY_LEN(k_card_menu));
        return;
    }
    menus_open_rows(app, ev->x, ev->y, k_canvas_menu, ARRAY_LEN(k_canvas_menu));
}

// --- kubectl in a terminal ----------------------------------------------------------------------

// The program the terminal runs: the setting's, else kubectl on the PATH.
static char *kubectl_path(App *app, Arena *a) {
    const char *own = app->settings.kubernetes.kubectl;
    if (own[0]) return str_cstr(a, str_from_cstr(own));
    return process_find(a, "kubectl");
}

// `kubectl VERB ... KIND/NAME -n NS --context CTX`, read-only verbs only, in a terminal tab.
static void run_kubectl(App *app, const KubeObject *o, const char *verb) {
    Kube *k = app->kube;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    char *kubectl = kubectl_path(app, a);
    const char *ctx = k && k->engine ? kube_engine_context(k->engine) : "";
    if (!kubectl) {
        app_set_status(app, "kubectl is not installed: logs, describe and YAML need it");
        scratch_end(scratch);
        return;
    }
    if (!ctx[0] || !o->name.len || o->name.ptr[0] == '-' || (o->ns.len && o->ns.ptr[0] == '-')) {
        app_set_status(app, "no object of a known context chosen");
        scratch_end(scratch);
        return;
    }
    // Names in the API are DNS labels: quoted anyway, as words for the shell.
    Str target = command_quote(a, str_fmt(a, "%s/%.*s", kube_kind_name(o->kind), STR_ARG(o->name)));
    Str ns = command_quote(a, o->ns.len ? o->ns : S("default"));
    Str context = command_quote(a, str_from_cstr(ctx));
    Str program = command_quote(a, str_from_cstr(kubectl));
    Str cmd;
    if (!strcmp(verb, "logs"))
        cmd = str_fmt(a,
                      "%.*s logs --follow --tail=500 --all-containers --prefix --timestamps "
                      "--context %.*s -n %.*s %.*s",
                      STR_ARG(program), STR_ARG(context), STR_ARG(ns), STR_ARG(target));
    else if (!strcmp(verb, "describe"))
        cmd = str_fmt(a, "%.*s describe --context %.*s -n %.*s %.*s", STR_ARG(program),
                      STR_ARG(context), STR_ARG(ns), STR_ARG(target));
    else
        cmd = str_fmt(a, "%.*s get --context %.*s -n %.*s -o yaml %.*s", STR_ARG(program),
                      STR_ARG(context), STR_ARG(ns), STR_ARG(target));
    char label[300];
    snprintf(label, sizeof label, "%s %.*s", verb, STR_ARG(o->name));
    terminal_run(app, label, cmd, app->root, NULL);
    scratch_end(scratch);
}

// --- actions ------------------------------------------------------------------------------------

static void context_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Kube *k = app->kube;
    const KubeConfig *config = k && k->engine ? kube_engine_config(k->engine) : NULL;
    if (!config || item->ref >= config->count) return;
    snprintf(k->context, sizeof k->context, "%.*s", STR_ARG(config->contexts[item->ref].name));
    stop_engine(k);
    k->selected[0] = 0;
    start_engine(app, k);
    app->dirty = true;
}

static void choose_context(App *app) {
    Kube *k = app->kube;
    const KubeConfig *config = k && k->engine ? kube_engine_config(k->engine) : NULL;
    if (!config || !config->count) {
        app_set_status(app, "kubectl's contexts are not known yet");
        return;
    }
    const char *now = kube_engine_context(k->engine);
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < config->count; i++) {
        const KubeContext *c = &config->contexts[i];
        PickItem it = {.ref = i};
        snprintf(it.label, sizeof it.label, "%s %.*s", same(c->name, now) ? "●" : "○",
                 STR_ARG(c->name));
        snprintf(it.detail, sizeof it.detail, "%.*s%s%.*s", STR_ARG(c->cluster),
                 c->ns.len ? ", namespace " : "", STR_ARG(c->ns));
        array_push(&app->win->picker.all, it);
    }
    picker_open_list(app, "Kubernetes context", context_answer);
}

static void move_selection(App *app, Kube *k, Tab *t, int dir) {
    if (!k->cards.len) return;
    KCard *from = selected_card(k);
    if (!from) {
        select_card(app, k, &k->cards.items[0]);
        reveal_card(app, k, t, &k->cards.items[0]);
        return;
    }
    // The nearest card whose centre lies in that direction.
    f32 fx = from->rect.x + from->rect.w * 0.5f, fy = from->rect.y + from->rect.h * 0.5f;
    i32 best = -1;
    f32 best_d = 0;
    for (usize i = 0; i < k->cards.len; i++) {
        const KCard *c = &k->cards.items[i];
        f32 dx = c->rect.x + c->rect.w * 0.5f - fx, dy = c->rect.y + c->rect.h * 0.5f - fy;
        bool ahead = dir == 0   ? dx < -1 && fabsf(dy) <= fabsf(dx)
                     : dir == 1 ? dx > 1 && fabsf(dy) <= fabsf(dx)
                     : dir == 2 ? dy < -1 && fabsf(dx) <= fabsf(dy)
                                : dy > 1 && fabsf(dx) <= fabsf(dy);
        f32 d = dx * dx + dy * dy;
        if (ahead && (best < 0 || d < best_d)) {
            best = (i32)i;
            best_d = d;
        }
    }
    if (best < 0) return;
    select_card(app, k, &k->cards.items[best]);
    reveal_card(app, k, t, &k->cards.items[best]);
    if (k->detail) set_detail_title(k);
}

bool kube_select_named(App *app, const char *name) {
    Kube *k = app->kube;
    if (!k || !k->tab) {
        app_set_status(app, "the Kubernetes tab is not open");
        return false;
    }
    if (k->rebuild && cluster_of(k)) rebuild(app, k);
    // "Kind/namespace/name", "namespace/name" or a name.
    for (usize i = 0; i < k->cards.len; i++) {
        const KubeObject *o = &k->cards.items[i].card->entry->o;
        char key[KUBE_KEY];
        card_key(o, key, sizeof key);
        const char *slash = strchr(key, '/');
        if (strcmp(key, name) != 0 && strcmp(slash ? slash + 1 : key, name) != 0 &&
            !same(o->name, name))
            continue;
        select_card(app, k, &k->cards.items[i]);
        reveal_card(app, k, k->tab, &k->cards.items[i]);
        open_detail(app, k, false);
        return true;
    }
    app_set_status(app, "no card named %s", name);
    return false;
}

bool kube_use_context(App *app, const char *name) {
    Kube *k = kube_of(app);
    snprintf(k->context, sizeof k->context, "%s", name);
    if (!k->tab) {
        show_tab(app);
        return true;
    }
    stop_engine(k);
    k->selected[0] = 0;
    start_engine(app, k);
    return true;
}

void act_kube(App *app, int what, int b) {
    UNUSED(b);
    if (what == KUBE_SHOW) {
        show_tab(app);
        return;
    }
    Kube *k = app->kube;
    if (!k) return;
    Tab *t = k->tab;
    const KubeObject *o = selected_object(k);
    switch (what) {
    case KUBE_FIT:
        if (!t) return;
        if (selected_card(k))
            fit_rect(app, k, t, k->layout.boxes[selected_card(k)->card->box]);
        else
            fit_rect(app, k, t, k->layout.content);
        return;
    case KUBE_ZOOM_IN:
    case KUBE_ZOOM_OUT:
        if (t)
            zoom_at(app, k, t, what == KUBE_ZOOM_IN ? 1.25f : 0.8f, k->area.x + k->area.w * 0.5f,
                    k->area.y + k->area.h * 0.5f);
        return;
    case KUBE_REFRESH:
        if (!t) return;
        stop_engine(k);
        start_engine(app, k);
        app_set_status(app, "Kubernetes: listing again");
        return;
    case KUBE_CHOOSE_CONTEXT:
        choose_context(app);
        return;
    case KUBE_OPEN:
        if (o) open_detail(app, k, true);
        return;
    case KUBE_VIEW_INFO:
    case KUBE_VIEW_PODS:
    case KUBE_VIEW_EVENTS:
        k->view = what == KUBE_VIEW_INFO   ? VIEW_INFO
                  : what == KUBE_VIEW_PODS ? VIEW_PODS
                                           : VIEW_EVENTS;
        k->scroll = 0;
        if (o) open_detail(app, k, false);
        app->dirty = true;
        return;
    case KUBE_LOGS:
        if (o && has_logs(o)) run_kubectl(app, o, "logs");
        return;
    case KUBE_DESCRIBE:
        if (o) run_kubectl(app, o, "describe");
        return;
    case KUBE_YAML:
        if (o) run_kubectl(app, o, "yaml");
        return;
    case KUBE_COPY_NAME:
        if (!o) return;
        clipboard_set(o->name);
        app_set_status(app, "copied the name");
        return;
    case KUBE_LEFT:
    case KUBE_RIGHT:
    case KUBE_UP:
    case KUBE_DOWN:
        if (t) move_selection(app, k, t, what - KUBE_LEFT);
        return;
    case KUBE_ESCAPE:
        if (k->filter[0]) {
            k->filter[0] = 0;
            apply_filter(k);
        } else {
            select_card(app, k, NULL);
        }
        app->dirty = true;
        return;
    case KUBE_BACKSPACE: {
        usize len = strlen(k->filter);
        if (len) k->filter[len - 1] = 0;
        apply_filter(k);
        app->dirty = true;
        return;
    }
    default:
        return;
    }
}

bool kube_enabled(App *app, const char *action) {
    if (!strcmp(action, "kube-show")) return true;
    Kube *k = app->kube;
    if (!k || !k->tab) return false;
    const KubeObject *o = selected_object(k);
    if (!strcmp(action, "kube-choose-context"))
        return k->engine && kube_engine_config(k->engine) != NULL;
    if (!strcmp(action, "kube-logs")) return o && has_logs(o);
    if (!strcmp(action, "kube-open") || !strcmp(action, "kube-describe") ||
        !strcmp(action, "kube-yaml") || !strcmp(action, "kube-copy-name") ||
        !strncmp(action, "kube-info", 9) || !strcmp(action, "kube-pods") ||
        !strcmp(action, "kube-events"))
        return o != NULL;
    return true;
}

// --- state text ---------------------------------------------------------------------------------

Str kube_state_text(App *app, Arena *arena) {
    Kube *k = app->kube;
    if (!k || !k->tab) return S("kubernetes closed\n");
    ByteBuf out = {0};
    ArenaMark scratch = scratch_begin(arena);
    Arena *a = scratch.arena;
    static const char *const k_states[] = {"config", "connecting", "ready", "failed"};
    KubeEngineState st = k->engine ? kube_engine_state(k->engine) : KUBE_FAILED;
    Str head = str_fmt(a, "kubernetes context=%s state=%s%s version=%s\n",
                       k->engine ? kube_engine_context(k->engine) : "", k_states[st],
                       k->engine && kube_engine_synced(k->engine) ? " synced" : "",
                       k->engine ? kube_engine_server_version(k->engine) : "");
    array_append(&out, head.ptr, head.len);
    if (k->engine && kube_engine_error(k->engine)[0]) {
        Str e = str_fmt(a, "error %s\n", kube_engine_error(k->engine));
        array_append(&out, e.ptr, e.len);
    }
    for (u32 kind = 0; k->engine && kind < KUBE_KIND_COUNT; kind++) {
        const char *why = kube_engine_kind_error(k->engine, (KubeKind)kind);
        if (!why[0]) continue;
        Str e = str_fmt(a, "kind %s %s\n", kube_kind_name((KubeKind)kind), why);
        array_append(&out, e.ptr, e.len);
    }
    for (u32 b = 0; b < k->topo.box_count; b++) {
        Str line = str_fmt(a, "box %.*s cards=%u\n", STR_ARG(k->topo.boxes[b].ns),
                           k->topo.boxes[b].card_count);
        array_append(&out, line.ptr, line.len);
    }
    for (usize i = 0; i < k->cards.len; i++) {
        const KCard *kc = &k->cards.items[i];
        const KubeCard *c = kc->card;
        char key[KUBE_KEY];
        card_key(&c->entry->o, key, sizeof key);
        Str line =
            str_fmt(a, "card %s %s ready=%d/%d pods=%u restarts=%u%s%.*s%s%s\n", key,
                    kube_health_name(c->health), c->ready, c->desired, c->pods, c->restarts,
                    c->reason.len ? " reason=" : "", STR_ARG(c->reason),
                    kc->dimmed ? " dimmed" : "", !strcmp(key, k->selected) ? " selected" : "");
        array_append(&out, line.ptr, line.len);
    }
    for (u32 i = 0; i < k->topo.link_count; i++) {
        char from[KUBE_KEY], to[KUBE_KEY];
        card_key(&k->topo.cards[k->topo.links[i].from].entry->o, from, sizeof from);
        card_key(&k->topo.cards[k->topo.links[i].to].entry->o, to, sizeof to);
        Str line = str_fmt(a, "link %s -> %s\n", from, to);
        array_append(&out, line.ptr, line.len);
    }
    if (k->filter[0]) {
        Str line = str_fmt(a, "filter %s\n", k->filter);
        array_append(&out, line.ptr, line.len);
    }
    const KubeCard *card = selected_kube_card(k);
    if (k->detail && card) {
        Str line = str_fmt(a, "detail %s view=%s\n", k->selected, k_views[k->view]);
        array_append(&out, line.ptr, line.len);
        Rows rows = {0};
        KubeCluster *c = cluster_of(k);
        if (k->view == VIEW_INFO) info_rows(&rows, a, card);
        if (k->view == VIEW_PODS && c) pod_rows(&rows, a, c, card);
        if (k->view == VIEW_EVENTS && c) event_rows(&rows, a, c, card);
        for (usize i = 0; i < rows.len; i++) {
            Str r = str_fmt(a, "row %.*s: %.*s\n", STR_ARG(rows.items[i].key),
                            STR_ARG(rows.items[i].value));
            array_append(&out, r.ptr, r.len);
        }
        array_free(&rows);
    }
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
    return s;
}
