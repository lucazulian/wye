// A query plan in a grid's tab (GRID_PLAN): what EXPLAIN answered for a statement of a console,
// as a tree. Each node is a row with a bar for its share of the whole, its own time, its rows
// against the estimate, and what db/plan.c found worth pointing at; the node selected is spelt
// out beside the tree.
//
// The view holds two plans: the one shown and a baseline, which is the plan shown before it
// unless the person kept one. While comparing, each node is drawn next to what its counterpart
// in the baseline was (plan_compare lines the two up). Everything that can be decided without
// drawing is in db/plan.c, with its tests; this file draws it and moves the selection.
#include "app/database.h"

#include "base/json.h"
#include "db/plan.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct PlanSlot {
    Arena *arena; // owns the plan
    Plan plan;
    char *sql, *json; // the statement, and the answer as the server wrote it
    bool has;
} PlanSlot;

struct PlanView {
    char source[64];
    PlanSlot now, base;
    bool base_kept; // the baseline stays when another plan arrives
    bool compare;
    Arena *diff_arena;
    PlanDiff diff;
    bool running;
    char error[512];
    bool *collapsed; // per node of the plan shown
    u32 selected;
    bool reveal; // the selection moved: it is brought into view at the next frame
    f64 scroll, target, max;
    f64 detail_scroll, detail_max;
    RectF toolbar, list, detail, compare_button, keep_button;
    f32 row_h;
};

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

static void slot_clear(PlanSlot *s) {
    if (s->arena) arena_free(s->arena);
    free(s->sql);
    free(s->json);
    memset(s, 0, sizeof *s);
}

static bool slot_load(PlanSlot *s, Str json, const char *sql, char *error, usize cap) {
    PlanSlot next = {.arena = arena_new(KB(64))};
    Str why = S("");
    if (!plan_parse(next.arena, json, &next.plan, &why)) {
        snprintf(error, cap, "%.*s", (int)MIN(why.len, cap - 1), why.ptr);
        arena_free(next.arena);
        return false;
    }
    next.sql = strdup(sql);
    next.json = malloc(json.len + 1);
    ASSERT(next.sql && next.json);
    memcpy(next.json, json.ptr, json.len);
    next.json[json.len] = 0;
    next.has = true;
    slot_clear(s);
    *s = next;
    return true;
}

PlanView *plan_view_new(const char *source) {
    PlanView *v = calloc(1, sizeof *v);
    ASSERT(v);
    snprintf(v->source, sizeof v->source, "%s", source);
    v->compare = true;
    return v;
}

void plan_view_free(PlanView *v) {
    if (!v) return;
    slot_clear(&v->now);
    slot_clear(&v->base);
    if (v->diff_arena) arena_free(v->diff_arena);
    free(v->collapsed);
    free(v);
}

static bool comparing(const PlanView *v) {
    return v->compare && v->now.has && v->base.has;
}

static void line_up(PlanView *v) {
    if (v->diff_arena) arena_free(v->diff_arena);
    v->diff_arena = NULL;
    if (!v->now.has || !v->base.has) return;
    v->diff_arena = arena_new(KB(16));
    plan_compare(v->diff_arena, &v->base.plan, &v->now.plan, &v->diff);
}

void plan_view_running(PlanView *v) {
    v->running = true;
    v->error[0] = 0;
}

bool plan_view_waiting(const PlanView *v) {
    return v->running;
}

void plan_view_failed(PlanView *v, Str message) {
    v->running = false;
    snprintf(v->error, sizeof v->error, "%.*s", (int)MIN(message.len, sizeof v->error - 1),
             message.ptr);
}

bool plan_view_set(PlanView *v, Str json, const char *sql) {
    v->running = false;
    PlanSlot next = {0};
    if (!slot_load(&next, json, sql, v->error, sizeof v->error)) return false;
    v->error[0] = 0;
    // The plan shown becomes what the new one is compared with, unless one was kept.
    if (v->base_kept || !v->now.has) {
        slot_clear(&v->now);
    } else {
        slot_clear(&v->base);
        v->base = v->now;
    }
    v->now = next;
    free(v->collapsed);
    v->collapsed = calloc(v->now.plan.count, sizeof *v->collapsed);
    ASSERT(v->collapsed);
    // What costs the most is what one looks for first.
    v->selected = v->now.plan.slowest;
    v->reveal = true;
    v->scroll = v->target = v->detail_scroll = 0;
    line_up(v);
    return true;
}

// --- the rows ----------------------------------------------------------------------------

// The node after `i` among those shown: its first child, or what follows its subtree.
static u32 next_shown(const PlanView *v, u32 i) {
    return v->collapsed[i] ? v->now.plan.nodes[i].end : i + 1;
}

static u32 shown_count(const PlanView *v) {
    u32 n = 0;
    for (u32 i = 0; v->now.has && i < v->now.plan.count; i = next_shown(v, i)) n++;
    return n;
}

static u32 row_of(const PlanView *v, u32 node) {
    u32 row = 0;
    for (u32 i = 0; i < v->now.plan.count && i < node; i = next_shown(v, i)) row++;
    return row;
}

static u32 node_at_row(const PlanView *v, u32 row) {
    u32 i = 0, last = 0;
    for (u32 k = 0; i < v->now.plan.count; i = next_shown(v, i), k++) {
        last = i;
        if (k == row) return i;
    }
    return last;
}

static void select_node(PlanView *v, u32 node) {
    if (node == v->selected) return;
    v->selected = node;
    v->reveal = true;
    v->detail_scroll = 0;
}

void plan_view_move(PlanView *v, int motion) {
    if (!v->now.has) return;
    const Plan *plan = &v->now.plan;
    const PlanNode *n = &plan->nodes[v->selected];
    u32 rows = shown_count(v), row = row_of(v, v->selected);
    u32 page = (u32)MAX(v->list.h / MAX(v->row_h, 1), 1);
    switch (motion) {
    case 0:
        if (row > 0) select_node(v, node_at_row(v, row - 1));
        break;
    case 1:
        if (row + 1 < rows) select_node(v, node_at_row(v, row + 1));
        break;
    case 2: // closes the node, or goes to its parent
        if (n->child_count && !v->collapsed[v->selected])
            v->collapsed[v->selected] = true;
        else if (n->parent != PLAN_NONE)
            select_node(v, n->parent);
        break;
    case 3: // opens the node, or goes to its first child
        if (v->collapsed[v->selected])
            v->collapsed[v->selected] = false;
        else if (n->child_count)
            select_node(v, v->selected + 1);
        break;
    case 4:
        select_node(v, node_at_row(v, row > page ? row - page : 0));
        break;
    case 5:
        select_node(v, node_at_row(v, MIN(row + page, rows - 1)));
        break;
    case 6:
    case 8:
        select_node(v, 0);
        break;
    case 7:
    case 9:
        select_node(v, node_at_row(v, rows - 1));
        break;
    default:
        break;
    }
}

// --- what it says ------------------------------------------------------------------------

// What the node selected was in the baseline, as lines for the detail: nothing when the two
// plans are not being compared.
static Str before_line(const PlanView *v, Arena *arena, u32 node) {
    if (!comparing(v)) return S("");
    u32 was = v->diff.before_of[node];
    if (was == PLAN_NONE) return str_dup(arena, S("not in the baseline"));
    const PlanNode *o = &v->base.plan.nodes[was], *n = &v->now.plan.nodes[node];
    bool timed = v->now.plan.analyzed && v->base.plan.analyzed;
    Str delta = timed ? plan_format_delta(arena, o->self_ms, n->self_ms)
                      : plan_format_delta(arena, o->total_cost, n->total_cost);
    Str amount = timed
                     ? str_fmt(arena, "%.*s in itself", STR_ARG(plan_format_ms(arena, o->self_ms)))
                     : str_fmt(arena, "cost %.2f", o->total_cost);
    return str_fmt(arena, "%.*s, %.*s%s%.*s%s", STR_ARG(plan_node_title(arena, o)), STR_ARG(amount),
                   delta.len ? " (" : "", STR_ARG(delta), delta.len ? ")" : "");
}

// The line of the toolbar: what the plan cost, and against the baseline.
static Str summary(const PlanView *v, Arena *arena, Str *versus) {
    *versus = S("");
    if (!v->now.has) return S("");
    const Plan *plan = &v->now.plan;
    Str head = plan->analyzed ? str_fmt(arena, "Execution %.*s · planning %.*s · %u node%s",
                                        STR_ARG(plan_format_ms(arena, plan->execution_ms)),
                                        STR_ARG(plan_format_ms(arena, plan->planning_ms)),
                                        plan->count, plan->count == 1 ? "" : "s")
                              : str_fmt(arena, "Estimated cost %.2f (not run) · %u node%s",
                                        plan->total_cost, plan->count, plan->count == 1 ? "" : "s");
    if (comparing(v)) {
        const Plan *base = &v->base.plan;
        bool timed = plan->analyzed && base->analyzed;
        Str delta = timed ? plan_format_delta(arena, base->execution_ms, plan->execution_ms)
                          : plan_format_delta(arena, base->total_cost, plan->total_cost);
        Str was = timed ? plan_format_ms(arena, base->execution_ms)
                        : str_fmt(arena, "cost %.2f", base->total_cost);
        *versus =
            str_fmt(arena, "%s %.*s%s%.*s%s", v->base_kept ? "baseline" : "before", STR_ARG(was),
                    delta.len ? " (" : "", STR_ARG(delta), delta.len ? ")" : "");
    }
    return head;
}

Str plan_view_state_text(PlanView *v, Arena *arena) {
    ArenaMark scratch = scratch_begin(arena);
    Arena *tmp = scratch.arena;
    Str out = str_fmt(tmp, "plan %s nodes=%u selected=%u compare=%s baseline=%s%s%s%s\n", v->source,
                      v->now.has ? v->now.plan.count : 0, v->selected, comparing(v) ? "on" : "off",
                      !v->base.has   ? "none"
                      : v->base_kept ? "kept"
                                     : "previous",
                      v->running ? " running" : "", v->error[0] ? " error: " : "", v->error);
    if (v->now.has) {
        bool cmp = comparing(v);
        Str versus;
        out = str_fmt(tmp, "%.*s%.*s", STR_ARG(out), STR_ARG(summary(v, tmp, &versus)));
        out = str_fmt(tmp, "%.*s%s%.*s\n", STR_ARG(out), versus.len ? " · " : "", STR_ARG(versus));
        out = str_concat(
            tmp, out,
            plan_text(tmp, &v->now.plan, cmp ? &v->base.plan : NULL, cmp ? &v->diff : NULL));
        for (u32 i = 0; i < v->now.plan.count; i++)
            if (v->collapsed[i]) out = str_fmt(tmp, "%.*scollapsed %u\n", STR_ARG(out), i);
        out = str_fmt(tmp, "%.*sdetail: %.*s\n", STR_ARG(out),
                      STR_ARG(plan_node_title(tmp, &v->now.plan.nodes[v->selected])));
        PlanDetail *d;
        u32 n = plan_node_details(tmp, &v->now.plan, v->selected, &d);
        for (u32 i = 0; i < n; i++)
            out = str_fmt(tmp, "%.*s  %.*s%s%.*s\n", STR_ARG(out), STR_ARG(d[i].label),
                          d[i].finding ? "! " : ": ", STR_ARG(d[i].value));
        Str was = before_line(v, tmp, v->selected);
        if (was.len) out = str_fmt(tmp, "%.*s  Before: %.*s\n", STR_ARG(out), STR_ARG(was));
    }
    out = str_dup(arena, out);
    scratch_end(scratch);
    return out;
}

void plan_view_copy(PlanView *v) {
    if (!v->now.has) return;
    ArenaMark scratch = scratch_begin(NULL);
    bool cmp = comparing(v);
    clipboard_set(
        plan_text(scratch.arena, &v->now.plan, cmp ? &v->base.plan : NULL, cmp ? &v->diff : NULL));
    scratch_end(scratch);
}

void plan_view_open_text(App *app, PlanView *v) {
    if (!v->now.has) return;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    bool cmp = comparing(v);
    Str text = str_fmt(
        a, "%s\n\n%.*s\n%.*s\n", v->now.sql,
        STR_ARG(plan_text(a, &v->now.plan, cmp ? &v->base.plan : NULL, cmp ? &v->diff : NULL)),
        STR_ARG(plan_node_title(a, &v->now.plan.nodes[v->selected])));
    PlanDetail *d;
    u32 n = plan_node_details(a, &v->now.plan, v->selected, &d);
    for (u32 i = 0; i < n; i++)
        text = str_fmt(a, "%.*s  %.*s%s%.*s\n", STR_ARG(text), STR_ARG(d[i].label),
                       d[i].finding ? "" : ": ", STR_ARG(d[i].value));
    // The answer itself, a member per line.
    const JsonValue *json = json_parse(a, str_from_cstr(v->now.json), NULL);
    if (json) {
        ByteBuf b = {0};
        JsonWriter w = json_writer_pretty(&b, 2);
        json_write_value(&w, json);
        text = str_fmt(a, "%.*s\n%.*s\n", STR_ARG(text), (int)b.len, (const char *)b.items);
        array_free(&b);
    }
    char title[96];
    snprintf(title, sizeof title, "Plan · %s", v->source);
    database_show_text(app, title, text, false);
    scratch_end(scratch);
}

void plan_view_toggle_compare(App *app, PlanView *v) {
    if (!v->base.has) {
        app_set_status(app, "nothing to compare with: explain the statement again after a "
                            "change");
        return;
    }
    v->compare = !v->compare;
}

void plan_view_toggle_keep(App *app, PlanView *v) {
    if (v->base_kept) {
        v->base_kept = false;
        app_set_status(app, "the next plan is compared with this one");
        return;
    }
    if (!v->now.has) return;
    // The plan shown is the baseline from now on: read again, so that each has its own.
    char error[64];
    if (!slot_load(&v->base, str_from_cstr(v->now.json), v->now.sql, error, sizeof error)) return;
    v->base_kept = true;
    v->compare = true;
    line_up(v);
    app_set_status(app, "this plan is the baseline: later plans are compared with it");
}

bool plan_view_enabled(const PlanView *v, const char *action) {
    if (!strcmp(action, "db-plan-compare")) return v->base.has;
    if (!strcmp(action, "db-plan-keep-baseline")) return v->now.has;
    if (!strcmp(action, "grid-copy") || !strcmp(action, "grid-view-value")) return v->now.has;
    return false;
}

// --- drawing -----------------------------------------------------------------------------

static f32 button(App *app, f32 x, RectF bar, const char *label, RectF *out, bool on) {
    FontMetrics m = fontset_metrics(app->ui_fonts);
    Str t = str_from_cstr(label);
    f32 w = ceilf(text_width(app->ui_fonts, t)) + px(app, 14);
    *out = (RectF){x, bar.y + px(app, 4), w, bar.h - px(app, 8)};
    bool hover = rect_contains(*out, app->assist.mouse_x, app->assist.mouse_y);
    gfx_rect_styled(app->renderer, *out,
                    hover ? g_theme.line_highlight : color_alpha(g_theme.panel, 0), px(app, 4),
                    MAX(1, px(app, 1)), on ? g_theme.accent : g_theme.panel_border);
    draw_text(app->renderer, app->ui_fonts, t, x + px(app, 7),
              out->y + roundf((out->h - m.line_height) * 0.5f) + m.baseline,
              on ? g_theme.text : g_theme.dim, x, x + w);
    return x + w + px(app, 6);
}

// A small triangle, pointing right or down.
static void chevron(Renderer *r, f32 x, f32 cy, f32 size, bool open, Color c) {
    i32 n = (i32)MAX(size, 3);
    for (i32 i = 0; i < n; i++) {
        if (open) {
            f32 len = (f32)(n - i) * 2 - (f32)i;
            gfx_rect(r, (RectF){x + (f32)i, roundf(cy - size * 0.5f) + (f32)i, len, 1}, c);
        } else {
            f32 h = (f32)(n - i) * 2 - 1;
            gfx_rect(r, (RectF){x + (f32)i, roundf(cy - h * 0.5f), 1, h}, c);
        }
    }
}

// Text drawn with its right end at `right`.
static void draw_right(App *app, Str s, f32 right, f32 baseline, Color color, f32 left) {
    f32 w = text_width(app->ui_fonts, s);
    draw_text(app->renderer, app->ui_fonts, s, MAX(right - w, left), baseline, color, left, right);
}

// Words of `s` on as many lines as `w` asks for; returns the y after the last.
static f32 draw_wrapped(App *app, Str s, f32 x, f32 y, f32 w, f32 line_h, f32 ascent, Color color) {
    usize at = 0;
    while (at < s.len) {
        // The longest run of words that fits; a word wider than the line is cut by the clip.
        usize end = at, fit = at;
        while (end < s.len) {
            usize word = end;
            while (word < s.len && s.ptr[word] == ' ') word++;
            while (word < s.len && s.ptr[word] != ' ') word++;
            if (fit > at && text_width(app->ui_fonts, str_sub(s, at, word)) > w) break;
            fit = end = word;
        }
        draw_text(app->renderer, app->ui_fonts, str_sub(s, at, fit), x, y + ascent, color, x,
                  x + w);
        y += line_h;
        at = fit;
        while (at < s.len && s.ptr[at] == ' ') at++;
    }
    return y;
}

typedef struct PlanColumn {
    const char *title;
    f32 w; // points
} PlanColumn;

enum { COL_OWN, COL_BAR, COL_TOTAL, COL_ROWS, COL_ESTIMATE, COL_LOOPS, COL_CHANGE, COL_COUNT };

// The columns right of the node's name, in points; a width of 0 leaves one out.
static void columns(const PlanView *v, PlanColumn out[COL_COUNT]) {
    bool analyzed = v->now.plan.analyzed;
    out[COL_OWN] = (PlanColumn){analyzed ? "Own time" : "Own cost", 76};
    out[COL_BAR] = (PlanColumn){"", 70};
    out[COL_TOTAL] = (PlanColumn){analyzed ? "Total" : "Total cost", 76};
    out[COL_ROWS] = (PlanColumn){"Rows", 56};
    out[COL_ESTIMATE] = (PlanColumn){"Estimate", analyzed ? 88.0f : 0.0f};
    out[COL_LOOPS] = (PlanColumn){"Loops", analyzed ? 50.0f : 0.0f};
    out[COL_CHANGE] = (PlanColumn){"Change", comparing(v) ? 66.0f : 0.0f};
}

// In a narrow tab the name keeps its room: the columns the detail repeats go first.
static void fit_columns(PlanColumn cols[COL_COUNT], f32 room) {
    static const u32 k_order[] = {COL_LOOPS, COL_TOTAL, COL_ESTIMATE, COL_ROWS};
    for (u32 k = 0; k < ARRAY_LEN(k_order); k++) {
        f32 used = 0;
        for (u32 c = 0; c < COL_COUNT; c++) used += cols[c].w;
        if (room - used >= 230) return;
        cols[k_order[k]].w = 0;
    }
}

static Color share_color(f64 share) {
    return share >= 0.25 ? g_theme.bad : share >= 0.1 ? g_theme.warn : g_theme.accent;
}

static void draw_detail(App *app, PlanView *v, RectF box) {
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->ui_fonts);
    gfx_rect(r, box, g_theme.panel);
    gfx_rect(r, (RectF){box.x, box.y, MAX(1, px(app, 1)), box.h}, g_theme.panel_border);
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    f32 pad = px(app, 10), line_h = m.line_height + px(app, 3);
    f32 x = box.x + pad, w = box.w - 2 * pad;
    f32 y = box.y + px(app, 8) - (f32)v->detail_scroll;
    gfx_clip(r, &box);
    const PlanNode *n = &v->now.plan.nodes[v->selected];
    draw_text_styled(r, app->ui_fonts, plan_node_title(a, n), x, y + m.baseline, g_theme.text, x,
                     x + w, FONT_BOLD);
    y += line_h + px(app, 4);
    PlanDetail *d;
    u32 count = plan_node_details(a, &v->now.plan, v->selected, &d);
    f32 label_w = px(app, 118);
    for (u32 i = 0; i < count; i++) {
        if (d[i].finding) {
            y = draw_wrapped(app, d[i].value, x, y + px(app, 4), w, line_h, m.baseline,
                             g_theme.warn);
            continue;
        }
        draw_text(r, app->ui_fonts, d[i].label, x, y + m.baseline, g_theme.dim, x, x + label_w);
        y = draw_wrapped(app, d[i].value, x + label_w, y, w - label_w, line_h, m.baseline,
                         g_theme.text);
    }
    Str was = before_line(v, a, v->selected);
    if (was.len) {
        y += px(app, 4);
        draw_text(r, app->ui_fonts, v->base_kept ? S("Baseline") : S("Before"), x, y + m.baseline,
                  g_theme.dim, x, x + label_w);
        y = draw_wrapped(app, was, x + label_w, y, w - label_w, line_h, m.baseline, g_theme.text);
    }
    gfx_clip(r, NULL);
    v->detail_max = MAX((f64)(y + (f32)v->detail_scroll - box.y) + px(app, 8) - box.h, 0);
    v->detail_scroll = CLAMP(v->detail_scroll, 0, v->detail_max);
    scratch_end(scratch);
}

void plan_view_draw(App *app, Tab *t, PlanView *v, RectF area, bool focused) {
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->ui_fonts);
    f32 rh = m.line_height + px(app, 6);
    v->row_h = rh;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;

    RectF bar = {area.x, area.y, area.w, rh + px(app, 4)};
    v->toolbar = bar;
    gfx_rect(r, bar, g_theme.panel);
    gfx_rect(r, (RectF){bar.x, bar.y + bar.h - 1, bar.w, MAX(1, px(app, 1))}, g_theme.gutter_line);
    f32 x = bar.x + px(app, 8);
    f32 baseline = bar.y + roundf((bar.h - m.line_height) * 0.5f) + m.baseline;
    f32 bar_right = bar.x + bar.w;
    v->compare_button = v->keep_button = (RectF){0};
    if (v->error[0]) {
        x = draw_text(r, app->ui_fonts, str_from_cstr(v->error), x, baseline, g_theme.bad, bar.x,
                      bar_right) +
            px(app, 10);
    } else if (v->running) {
        x = draw_text(r, app->ui_fonts, S("Running EXPLAIN…"), x, baseline, g_theme.dim, bar.x,
                      bar_right) +
            px(app, 10);
    }
    if (v->now.has) {
        Str versus;
        Str head = summary(v, a, &versus);
        x = draw_text(r, app->ui_fonts, head, x, baseline, g_theme.text, bar.x, bar_right);
        if (versus.len) {
            // Faster or cheaper than the baseline is good news.
            bool better = str_find(versus, S("(-")) != STR_NPOS;
            bool worse = str_find(versus, S("(+")) != STR_NPOS;
            x = draw_text(r, app->ui_fonts, S(" · "), x, baseline, g_theme.dim, bar.x, bar_right);
            x = draw_text(r, app->ui_fonts, versus, x, baseline,
                          better  ? g_theme.good
                          : worse ? g_theme.bad
                                  : g_theme.dim,
                          bar.x, bar_right);
            if (v->diff.removed) {
                Str gone = str_fmt(a, " · %u node%s gone", v->diff.removed,
                                   v->diff.removed == 1 ? "" : "s");
                x = draw_text(r, app->ui_fonts, gone, x, baseline, g_theme.dim, bar.x, bar_right);
            }
        }
        x += px(app, 10);
        if (v->base.has) x = button(app, x, bar, "Compare", &v->compare_button, v->compare);
        button(app, x, bar, v->base_kept ? "Baseline Kept" : "Keep as Baseline", &v->keep_button,
               v->base_kept);
    }
    f32 top = bar.y + bar.h;
    RectF body = {area.x, top, area.w, MAX(area.y + area.h - top, 0)};
    if (!v->now.has) {
        v->list = v->detail = (RectF){0};
        if (!v->error[0] && !v->running)
            draw_text(r, app->ui_fonts, S("No plan."), area.x + px(app, 12),
                      top + px(app, 8) + m.baseline, g_theme.dim, area.x, area.x + area.w);
        scratch_end(scratch);
        return;
    }
    const Plan *plan = &v->now.plan;
    // The node selected, spelt out on the right while there is room for both.
    f32 detail_w =
        body.w >= px(app, 700) ? CLAMP(roundf(body.w * 0.3f), px(app, 240), px(app, 420)) : 0;
    v->detail = (RectF){body.x + body.w - detail_w, body.y, detail_w, body.h};
    RectF header = {body.x, body.y, body.w - detail_w, rh};
    v->list = (RectF){body.x, body.y + rh, header.w, MAX(body.h - rh, 0)};

    PlanColumn cols[COL_COUNT];
    columns(v, cols);
    fit_columns(cols, v->list.w / MAX(app->scale, 0.1f));
    f32 right_w = 0;
    for (u32 c = 0; c < COL_COUNT; c++) right_w += px(app, cols[c].w);
    f32 name_w = MAX(v->list.w - right_w, px(app, 160));
    f32 pad = px(app, 6);

    gfx_rect(r, header, g_theme.panel);
    gfx_clip(r, &header);
    draw_text(r, app->ui_fonts, S("Node"), header.x + pad,
              header.y + roundf((rh - m.line_height) * 0.5f) + m.baseline, g_theme.dim, header.x,
              header.x + name_w);
    f32 cx = header.x + name_w;
    for (u32 c = 0; c < COL_COUNT; c++) {
        f32 w = px(app, cols[c].w);
        if (w > 0)
            draw_right(app, str_from_cstr(cols[c].title), cx + w - pad,
                       header.y + roundf((rh - m.line_height) * 0.5f) + m.baseline, g_theme.dim,
                       cx);
        cx += w;
    }
    gfx_clip(r, NULL);
    gfx_rect(r, (RectF){header.x, header.y + rh - 1, header.w, MAX(1, px(app, 1))},
             g_theme.panel_border);

    u32 rows = shown_count(v);
    v->max = MAX((f64)rows * rh - v->list.h, 0);
    if (v->reveal && v->list.h > 0) {
        f64 y = (f64)row_of(v, v->selected) * rh;
        if (y < v->target) v->target = y;
        if (y + rh > v->target + v->list.h) v->target = y + rh - v->list.h;
        v->scroll = v->target;
        v->reveal = false;
    }
    v->scroll = CLAMP(v->scroll, 0, v->max);
    v->target = CLAMP(v->target, 0, v->max);

    Color sel = focused ? g_theme.selection : color_alpha(g_theme.selection, 0.5f);
    bool timed = comparing(v) && plan->analyzed && v->base.plan.analyzed;
    gfx_clip(r, &v->list);
    u32 row = 0;
    for (u32 i = 0; i < plan->count; i = next_shown(v, i), row++) {
        f32 y = v->list.y + (f32)((f64)row * rh - v->scroll);
        if (y + rh < v->list.y) continue;
        if (y > v->list.y + v->list.h) break;
        const PlanNode *n = &plan->nodes[i];
        f32 base = y + roundf((rh - m.line_height) * 0.5f) + m.baseline;
        if (i == v->selected)
            gfx_rect(r, (RectF){v->list.x, y, v->list.w, rh}, sel);
        else if (row % 2)
            gfx_rect(r, (RectF){v->list.x, y, v->list.w, rh},
                     color_alpha(g_theme.line_highlight, 0.5f));
        // The name, indented by its depth, with what was found after it.
        f32 name_right = v->list.x + name_w - pad;
        f32 nx = v->list.x + pad + px(app, 14) * (f32)MIN(n->depth, 24u);
        if (n->child_count)
            chevron(r, nx, y + rh * 0.5f, px(app, 5), !v->collapsed[i], g_theme.dim);
        nx += px(app, 13);
        bool ran = n->executed || !plan->analyzed;
        nx = draw_text(r, app->ui_fonts, plan_node_title(a, n), nx, base,
                       ran ? g_theme.text : g_theme.dim, v->list.x, name_right);
        if (n->flags & PLAN_SLOW)
            nx = draw_text(r, app->ui_fonts, S("  slow"), nx, base, g_theme.bad, v->list.x,
                           name_right);
        if (n->flags & PLAN_MISESTIMATE)
            nx = draw_text(r, app->ui_fonts, S("  estimate"), nx, base, g_theme.warn, v->list.x,
                           name_right);
        if (n->flags & PLAN_FILTER)
            nx = draw_text(r, app->ui_fonts, S("  filter"), nx, base, g_theme.warn, v->list.x,
                           name_right);
        if (n->flags & PLAN_DISK)
            draw_text(r, app->ui_fonts, S("  disk"), nx, base, g_theme.warn, v->list.x, name_right);

        Str cell[COL_COUNT];
        Color color[COL_COUNT];
        for (u32 c = 0; c < COL_COUNT; c++) {
            cell[c] = S("");
            color[c] = g_theme.text;
        }
        if (!plan->analyzed) {
            cell[COL_OWN] = str_fmt(a, "%.2f", n->self_cost);
            cell[COL_TOTAL] = str_fmt(a, "%.2f", n->total_cost);
            cell[COL_ROWS] = plan_format_count(a, n->plan_rows);
        } else if (n->executed) {
            cell[COL_OWN] = plan_format_ms(a, n->self_ms);
            cell[COL_TOTAL] = plan_format_ms(a, n->time_ms);
            cell[COL_ROWS] = plan_format_count(a, n->rows);
            cell[COL_LOOPS] = plan_format_count(a, n->loops);
            // Within a factor of two the planner was right enough: its number is shown.
            if (n->estimate_factor >= 2)
                cell[COL_ESTIMATE] = str_fmt(a, "%.0f× %s", MIN(n->estimate_factor, 1e6),
                                             n->underestimated ? "under" : "over");
            else
                cell[COL_ESTIMATE] = plan_format_count(a, n->plan_rows * n->loops);
            color[COL_ESTIMATE] = n->flags & PLAN_MISESTIMATE ? g_theme.warn
                                  : n->estimate_factor >= 2   ? g_theme.text
                                                              : g_theme.dim;
        } else {
            cell[COL_OWN] = S("never ran");
            color[COL_OWN] = g_theme.dim;
        }
        color[COL_TOTAL] = color[COL_LOOPS] = g_theme.dim;
        if (comparing(v)) {
            u32 was = v->diff.before_of[i];
            if (was == PLAN_NONE) {
                cell[COL_CHANGE] = S("new");
                color[COL_CHANGE] = g_theme.accent;
            } else {
                const PlanNode *o = &v->base.plan.nodes[was];
                Str delta = timed ? plan_format_delta(a, o->self_ms, n->self_ms)
                                  : plan_format_delta(a, o->total_cost, n->total_cost);
                cell[COL_CHANGE] = delta;
                color[COL_CHANGE] = delta.len && delta.ptr[0] == '-'   ? g_theme.good
                                    : delta.len && delta.ptr[0] == '+' ? g_theme.bad
                                                                       : g_theme.dim;
            }
        }
        cx = v->list.x + name_w;
        for (u32 c = 0; c < COL_COUNT; c++) {
            f32 w = px(app, cols[c].w);
            if (c == COL_BAR) {
                // The node's share of the whole: its own time, or its own cost.
                RectF track = {cx + pad, y + roundf(rh * 0.5f) - px(app, 3), w - 2 * pad,
                               px(app, 6)};
                gfx_rect_styled(r, track, color_alpha(g_theme.dim, 0.18f), px(app, 3), 0,
                                g_theme.dim);
                f32 fill = roundf(track.w * (f32)n->share);
                if (n->share > 0) fill = MAX(fill, px(app, 2));
                if (fill > 0)
                    gfx_rect_styled(r, (RectF){track.x, track.y, fill, track.h},
                                    share_color(n->share), px(app, 3), 0, g_theme.dim);
            } else if (w > 0 && cell[c].len) {
                draw_right(app, cell[c], cx + w - pad, base, color[c], cx);
            }
            cx += w;
        }
    }
    gfx_clip(r, NULL);
    f32 thick = px(app, g_look.scrollbar_width > 0 ? g_look.scrollbar_width : 8);
    f32 alpha = app_scrollbar_alpha(app, t);
    if (alpha > 0 && v->max > 0) {
        Color thumb = color_alpha(g_theme.scrollbar, alpha);
        f32 len = MAX(px(app, 24), v->list.h * v->list.h / (f32)(v->max + v->list.h));
        f32 at = v->list.y + (v->list.h - len) * (f32)(v->scroll / v->max);
        gfx_rect_styled(r, (RectF){v->list.x + v->list.w - thick - px(app, 3), at, thick, len},
                        thumb, thick * 0.5f, 0, thumb);
    }
    if (detail_w > 0) draw_detail(app, v, v->detail);
    scratch_end(scratch);
}

// --- input -------------------------------------------------------------------------------

void plan_view_mouse_down(App *app, PlanView *v, const Event *ev) {
    f32 x = ev->x, y = ev->y;
    if (rect_contains(v->compare_button, x, y)) {
        plan_view_toggle_compare(app, v);
        return;
    }
    if (rect_contains(v->keep_button, x, y)) {
        plan_view_toggle_keep(app, v);
        return;
    }
    if (!v->now.has || !rect_contains(v->list, x, y) || v->row_h <= 0) return;
    u32 row = (u32)(((f64)(y - v->list.y) + v->scroll) / v->row_h);
    if (row >= shown_count(v)) return;
    u32 node = node_at_row(v, row);
    const PlanNode *n = &v->now.plan.nodes[node];
    // The triangle, or a second click on the row, opens and closes it.
    f32 tri = v->list.x + px(app, 6) + px(app, 14) * (f32)MIN(n->depth, 24u);
    bool on_triangle = x >= tri - px(app, 4) && x < tri + px(app, 13);
    if (n->child_count && (on_triangle || ev->clicks >= 2))
        v->collapsed[node] = !v->collapsed[node];
    select_node(v, node);
}

void plan_view_scroll(App *app, PlanView *v, const Event *ev) {
    if (rect_contains(v->detail, app->assist.mouse_x, app->assist.mouse_y)) {
        v->detail_scroll = CLAMP(v->detail_scroll + ev->scroll_y, 0, v->detail_max);
        return;
    }
    v->target = CLAMP(v->target + ev->scroll_y, 0, v->max);
    // A trackpad already moves smoothly; a wheel notch glides there in plan_view_update.
    if (ev->scroll_precise) v->scroll = v->target;
}

bool plan_view_update(PlanView *v, f64 dt) {
    f64 d = v->target - v->scroll;
    if (fabs(d) <= 0.5) {
        v->scroll = v->target;
        return false;
    }
    v->scroll += d * (1.0 - exp(-dt * 24.0));
    return true;
}
