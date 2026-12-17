// What the editor measures about itself, shown to the person who runs it: a button in the
// status bar beside the CPU meter and a panel above it with three pages, the metrics with a
// chart of the one chosen, the event log, and the crash and hang reports. Nothing is sent
// anywhere; recording lives in src/telemetry, this file only reads it.
#include "app/app.h"
#include "platform/os.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>
#include <time.h>

typedef enum TelPage { PAGE_METRICS, PAGE_EVENTS, PAGE_REPORTS, PAGE_COUNT } TelPage;
typedef enum TelHit { HIT_PAGE, HIT_EXPORT, HIT_CLEAR, HIT_SERIES, HIT_REPORT } TelHit;

#define REFRESH_NS 500000000ull // the panel and the button follow the numbers twice a second
#define SLOW_FRAME_MS 250.0

static char *diagnostics_dir(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/diagnostics", STR_ARG(config_data_dir(arena))));
}

// --- configuration --------------------------------------------------------------

static void start_diagnostics(App *app, u32 hang_ms) {
    TelemetryView *t = &app->tel;
    ArenaMark scratch = scratch_begin(NULL);
    char *dir = diagnostics_dir(scratch.arena);
    char version[160], header[512];
    about_version(version, sizeof version);
    struct utsname u;
    if (uname(&u) != 0) memset(&u, 0, sizeof u);
    snprintf(header, sizeof header, "Wye %s\nsystem: %s %s %s\n\n", version, u.sysname, u.release,
             u.machine);
    TelReport previous[ARRAY_LEN(t->previous)];
    u32 n = 0;
    if (!tel_diag_start(dir, header, hang_ms, previous, ARRAY_LEN(previous), &n)) {
        app_set_status(app, "telemetry: cannot write diagnostics to %s", dir);
        scratch_end(scratch);
        return;
    }
    // Kept for the Reports page: the next start of diagnostics finds none.
    if (n) {
        memcpy(t->previous, previous, n * sizeof *previous);
        t->previous_count = n;
        app_set_status(app, "the last session did not end cleanly: Telemetry > Reports");
        for (u32 i = 0; i < n; i++)
            tel_event(TEL_WARN, TEL_APP, "the session of process %d ended %s", previous[i].pid,
                      previous[i].kind == TEL_REPORT_CRASH ? "in a crash"
                                                           : "without closing (no report)");
    }
    tel_event(TEL_INFO, TEL_APP, "diagnostics on; hang reports %s", hang_ms ? "on" : "off");
    scratch_end(scratch);
}

void telemetry_configure(App *app) {
    const TelemetrySettings *s = &app->settings.telemetry;
    TelemetryView *t = &app->tel;
    bool was_on = tel_metrics_on() || tel_diagnostics_on();
    tel_configure(s->metrics, s->diagnostics);
    if (s->diagnostics && !tel_diag_running()) {
        start_diagnostics(app, s->hang_ms);
    } else if (!s->diagnostics && tel_diag_running()) {
        tel_diag_stop();
    } else if (s->diagnostics && s->hang_ms != t->hang_ms) {
        tel_diag_set_hang_ms(s->hang_ms);
    }
    t->hang_ms = s->hang_ms;
    if (!was_on && (s->metrics || s->diagnostics)) {
        char version[160];
        about_version(version, sizeof version);
        tel_event(TEL_INFO, TEL_APP, "telemetry on in Wye %s", version);
    }
    app->dirty = true;
}

void telemetry_shutdown(App *app) {
    UNUSED(app);
    tel_diag_stop(); // a clean end: the session's lock goes with it
}

// --- what the main loop reports -------------------------------------------------

void telemetry_input(App *app) {
    if (!app->tel.input_ns) app->tel.input_ns = tel_now();
}

void telemetry_frame(App *app, f32 work_ms) {
    if (!tel_metrics_on()) {
        app->tel.input_ns = 0;
        return;
    }
    tel_record_ms(TEL_APP, "frame", work_ms);
    if (work_ms > FRAME_BUDGET_MS) tel_count(TEL_APP, "frames over budget", 1);
    if (work_ms > SLOW_FRAME_MS)
        tel_event(TEL_WARN, TEL_APP, "a frame took %.0f ms", (double)work_ms);
    if (app->tel.input_ns) {
        tel_record_since(TEL_EDITOR, "input to frame", app->tel.input_ns);
        app->tel.input_ns = 0;
    }
}

static bool is_problem(const TelEvent *e) {
    return e->level >= TEL_WARN;
}

void telemetry_tick(App *app) {
    TelemetryView *t = &app->tel;
    if (!tel_metrics_on() && !tel_diagnostics_on()) {
        t->input_ns = 0;
        return;
    }
    // The meters of the status bar, as gauges, each time they take a sample.
    const UsageMeter *u = &app->usage;
    if (u->count && u->last_ns != t->usage_ns) {
        t->usage_ns = u->last_ns;
        tel_gauge(TEL_SYSTEM, "cpu %", usage_at(u, u->cpu, 1, 0));
        tel_gauge(TEL_SYSTEM, "memory MB", usage_at(u, u->memory, 1, 0));
    }
    u64 generation = tel_generation();
    if (generation == t->checked_generation || app->now_ns - t->checked_ns < REFRESH_NS) return;
    t->checked_generation = generation;
    t->checked_ns = app->now_ns;
    ArenaMark scratch = scratch_begin(NULL);
    TelSnapshot *snap = tel_snapshot(scratch.arena);
    u32 unseen = 0;
    for (u32 i = 0; i < snap->event_count; i++) {
        const TelEvent *e = &snap->events[i];
        if (!is_problem(e)) continue;
        t->problem_uptime = MAX(t->problem_uptime, e->uptime);
        if (e->uptime > t->seen_uptime) unseen++;
    }
    f64 p95 = 0;
    for (u32 i = 0; i < snap->series_count; i++)
        if (snap->series[i].group == TEL_EDITOR && !strcmp(snap->series[i].name, "input to frame"))
            p95 = tel_percentile(&snap->series[i], 0.95);
    scratch_end(scratch);
    // A redraw only for what can be seen: the panel, or the button's numbers changing.
    char before[32], after[32];
    snprintf(before, sizeof before, "%.1f", t->input_p95);
    snprintf(after, sizeof after, "%.1f", p95);
    if (t->open || unseen != t->unseen || strcmp(before, after) != 0) app->dirty = true;
    t->unseen = unseen;
    t->input_p95 = p95;
    if (t->open) t->seen_uptime = t->problem_uptime, t->unseen = 0;
}

// --- formatting -----------------------------------------------------------------

static void format_ms(char *out, usize cap, f64 ms) {
    if (ms < 10)
        snprintf(out, cap, "%.2f ms", ms);
    else if (ms < 100)
        snprintf(out, cap, "%.1f ms", ms);
    else if (ms < 10000)
        snprintf(out, cap, "%.0f ms", ms);
    else
        snprintf(out, cap, "%.1f s", ms / 1000);
}

static void format_value(char *out, usize cap, const TelSeries *s, f64 v) {
    if (s->kind == TEL_LATENCY)
        format_ms(out, cap, v);
    else if (v == floor(v) && fabs(v) < 1e15)
        snprintf(out, cap, "%.0f", v);
    else
        snprintf(out, cap, "%.2f", v);
}

static void format_clock(char *out, usize cap, i64 when, bool date) {
    time_t tt = (time_t)when;
    struct tm tm;
    localtime_r(&tt, &tm);
    strftime(out, cap, date ? "%Y-%m-%d %H:%M:%S" : "%H:%M:%S", &tm);
}

static Color level_color(u8 level) {
    return level == TEL_ERROR ? g_theme.bad : level == TEL_WARN ? g_theme.warn : g_theme.dim;
}

// --- the status bar button ------------------------------------------------------

f32 telemetry_status_item(App *app, f32 right, f32 top, f32 h) {
    if (!app->settings.telemetry.status_bar || (!tel_metrics_on() && !tel_diagnostics_on()))
        return right;
    TelemetryView *t = &app->tel;
    FontSet *fonts = app->win->status_fonts;
    FontMetrics m = fontset_metrics(fonts);
    char label[48];
    Color color = g_theme.text;
    if (tel_metrics_on() && t->input_p95 > 0) {
        char ms[24];
        format_ms(ms, sizeof ms, t->input_p95);
        snprintf(label, sizeof label, "Input %s", ms);
        if (t->input_p95 > 50)
            color = g_theme.bad;
        else if (t->input_p95 > 2 * FRAME_BUDGET_MS)
            color = g_theme.warn;
    } else {
        snprintf(label, sizeof label, "Telemetry");
    }
    char count[16] = "";
    if (t->unseen) snprintf(count, sizeof count, "%u", MIN(t->unseen, 999u));
    // The place of the warning and its count is kept while there is none, when there can be
    // one: the button is as wide with it as without.
    f32 pad = px(app, 6), icon = tel_diagnostics_on() || t->unseen ? px(app, 18) : 0;
    // As wide as the widest reading format_ms gives under ten seconds, so the button and what
    // is left of it stay still while the number changes.
    f32 label_w =
        MAX(text_width(fonts, str_from_cstr(label)),
            MAX(text_width(fonts, S("Input 88.88 ms")), text_width(fonts, S("Input 8888 ms"))));
    f32 w = ceilf(label_w) + 2 * pad;
    if (icon > 0)
        w += icon + pad / 2 +
             ceilf(MAX(text_width(fonts, str_from_cstr(count)), text_width(fonts, S("888"))));
    RectF box = {right - w, top, w, h};
    gfx_rect_styled(app->win->renderer, box, g_theme.panel, px(app, UI_RADIUS_CARD), ui_hair(app),
                    g_theme.panel_border);
    bool hot = rect_contains(box, app->assist.mouse_x, app->assist.mouse_y) &&
               !app->win->picker.open && !app->win->ctx.open;
    if (hot || t->open)
        gfx_rect_styled(app->win->renderer, box, color_alpha(g_theme.panel, 0),
                        px(app, UI_RADIUS_CARD), ui_hair(app), g_theme.accent);
    f32 baseline = top + (h - m.line_height) / 2 + m.baseline;
    f32 x = draw_text(app->win->renderer, fonts, str_from_cstr(label), box.x + pad, baseline, color,
                      box.x, box.x + w);
    if (t->unseen) {
        ui_icon_draw(app, UI_WARNING, (RectF){x + pad / 2, top, icon, h}, g_theme.warn);
        draw_text(app->win->renderer, fonts, str_from_cstr(count), x + pad / 2 + icon, baseline,
                  g_theme.warn, box.x, box.x + w);
    }
    if (app->win->status_count < STATUS_ITEMS)
        app->win->status_items[app->win->status_count++] = (StatusItem){
            box, "toggle-telemetry",
            tel_metrics_on() ? "Telemetry: input to frame, 95th percentile" : "Telemetry"};
    return box.x;
}

// --- the panel ------------------------------------------------------------------

static void add_hit(TelemetryView *t, RectF rect, TelHit kind, u32 index, const TelSeries *s) {
    if (t->hit_count >= TEL_VIEW_HITS) return;
    TelViewHit *h = &t->hits[t->hit_count++];
    memset(h, 0, sizeof *h);
    h->rect = rect;
    h->kind = (u8)kind;
    h->index = index;
    if (s) {
        h->group = s->group;
        memcpy(h->name, s->name, sizeof h->name);
    }
}

static void text_at(App *app, Str s, f32 x, f32 y, Color c, f32 clip_r) {
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    draw_text(app->win->renderer, app->win->ui_fonts, s, x, y + m.baseline, c, x, clip_r);
}

// Right-aligned at `right`.
static void text_right(App *app, const char *s, f32 right, f32 y, Color c) {
    Str str = str_from_cstr(s);
    text_at(app, str, right - ceilf(text_width(app->win->ui_fonts, str)), y, c, right + 1);
}

// A small button in the header; returns its left edge.
static f32 header_button(App *app, const char *label, f32 right, f32 y, TelHit kind) {
    TelemetryView *t = &app->tel;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    Str s = str_from_cstr(label);
    f32 w = ui_button_width(app, s, 0);
    RectF box = {right - w, y - px(app, 3), w, m.line_height + px(app, 6)};
    ui_button(app, box, s, UI_BUTTON_OUTLINE, 0);
    add_hit(t, box, kind, 0, NULL);
    return box.x;
}

static const TelSeries *find_series(const TelSnapshot *snap, u8 group, const char *name) {
    for (u32 i = 0; i < snap->series_count; i++)
        if (snap->series[i].group == group && !strcmp(snap->series[i].name, name))
            return &snap->series[i];
    return NULL;
}

// The chosen series, or else the first that says the most: input to frame, the frame, any
// latency, anything.
static const TelSeries *chosen_series(App *app, const TelSnapshot *snap) {
    TelemetryView *t = &app->tel;
    const TelSeries *s = t->sel_name[0] ? find_series(snap, t->sel_group, t->sel_name) : NULL;
    if (!s) s = find_series(snap, TEL_EDITOR, "input to frame");
    if (!s) s = find_series(snap, TEL_APP, "frame");
    for (u32 i = 0; !s && i < snap->series_count; i++)
        if (snap->series[i].kind == TEL_LATENCY) s = &snap->series[i];
    if (!s && snap->series_count) s = &snap->series[0];
    return s;
}

static void draw_chart(App *app, const TelSeries *s, RectF box) {
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    char title[160], stats[200], a[24], b[24], c[24], d[24];
    snprintf(title, sizeof title, "%s · %s", tel_group_name((TelGroup)s->group), s->name);
    if (s->kind == TEL_LATENCY) {
        format_ms(a, sizeof a, s->count ? s->sum / (f64)s->count : 0);
        format_ms(b, sizeof b, tel_percentile(s, 0.5));
        format_ms(c, sizeof c, tel_percentile(s, 0.95));
        format_ms(d, sizeof d, s->max);
        snprintf(stats, sizeof stats, "%llu samples   average %s   median %s   p95 %s   max %s",
                 (unsigned long long)s->count, a, b, c, d);
    } else if (s->kind == TEL_COUNTER) {
        format_value(a, sizeof a, s, s->sum);
        snprintf(stats, sizeof stats, "total %s in %llu changes", a, (unsigned long long)s->count);
    } else {
        format_value(a, sizeof a, s, s->last);
        format_value(b, sizeof b, s, s->min);
        format_value(c, sizeof c, s, s->max);
        snprintf(stats, sizeof stats, "now %s   min %s   max %s   %llu samples", a, b, c,
                 (unsigned long long)s->count);
    }
    text_at(app, str_from_cstr(title), box.x, box.y, g_theme.text, box.x + box.w * 0.45f);
    text_right(app, stats, box.x + box.w, box.y, g_theme.dim);

    // The last samples on the left; for a latency, how they spread on the right.
    f32 top = box.y + m.line_height + px(app, 6), h = box.h - (top - box.y);
    bool histogram = s->kind == TEL_LATENCY;
    f32 gap = px(app, 10), plot_w = histogram ? floorf((box.w - gap) * 0.62f) : box.w;
    RectF plot = {box.x, top, plot_w, h};
    gfx_rect_styled(r, plot, color_alpha(g_theme.background, 0.6f), px(app, UI_RADIUS),
                    ui_hair(app), g_theme.panel_border);
    f32 peak = 0;
    for (u32 i = 0; i < s->recent_count; i++) peak = MAX(peak, s->recent[i]);
    f32 full = peak > 0 ? peak * 1.1f : 1;
    f32 inner = plot.h - px(app, 8), base = plot.y + plot.h - px(app, 4);
    f32 bar_w = (plot.w - px(app, 8)) / (f32)TEL_RECENT;
    f32 x0 = plot.x + px(app, 4) + (f32)(TEL_RECENT - s->recent_count) * bar_w;
    f32 p95 = histogram ? (f32)tel_percentile(s, 0.95) : 0;
    for (u32 i = 0; i < s->recent_count; i++) {
        f32 bx = floorf(x0 + (f32)i * bar_w), bw = MAX(1, floorf(x0 + (f32)(i + 1) * bar_w) - bx);
        f32 bh = MAX(1, roundf(inner * CLAMP(s->recent[i] / full, 0, 1)));
        Color col = histogram && s->recent[i] > p95 ? g_theme.warn : g_theme.accent;
        gfx_rect(r, (RectF){bx, base - bh, bw, bh}, col);
    }
    char label[48];
    format_value(label, sizeof label, s, full);
    text_at(app, str_from_cstr(label), plot.x + px(app, 6), plot.y + px(app, 3), g_theme.dim,
            plot.x + plot.w);
    snprintf(label, sizeof label, "last %u", s->recent_count);
    text_right(app, label, plot.x + plot.w - px(app, 6), plot.y + px(app, 3), g_theme.dim);
    if (!histogram) return;

    RectF hist = {plot.x + plot.w + gap, top, box.w - plot_w - gap, h};
    gfx_rect_styled(r, hist, color_alpha(g_theme.background, 0.6f), px(app, UI_RADIUS),
                    ui_hair(app), g_theme.panel_border);
    u32 lo = TEL_BUCKETS, hi = 0, most = 0;
    for (u32 i = 0; i < TEL_BUCKETS; i++) {
        if (!s->buckets[i]) continue;
        lo = MIN(lo, i), hi = MAX(hi, i), most = MAX(most, s->buckets[i]);
    }
    if (!most) return;
    f32 label_h = m.line_height + px(app, 2);
    f32 hb = hist.y + hist.h - px(app, 4) - label_h, hh = hb - hist.y - px(app, 6);
    u32 n = hi - lo + 1;
    f32 w = (hist.w - px(app, 8)) / (f32)n;
    for (u32 i = 0; i < n; i++) {
        u32 v = s->buckets[lo + i];
        if (!v) continue;
        f32 bx = floorf(hist.x + px(app, 4) + (f32)i * w);
        f32 bw = MAX(1, floorf(hist.x + px(app, 4) + (f32)(i + 1) * w) - bx - (w > 3 ? 1 : 0));
        f32 bh = MAX(1, roundf(hh * (f32)v / (f32)most));
        gfx_rect(r, (RectF){bx, hb - bh, bw, bh}, color_alpha(g_theme.syn_type, 0.9f));
    }
    format_ms(a, sizeof a, s->min);
    format_ms(b, sizeof b, s->max);
    text_at(app, str_from_cstr(a), hist.x + px(app, 6), hb + px(app, 2), g_theme.dim,
            hist.x + hist.w / 2);
    text_right(app, b, hist.x + hist.w - px(app, 6), hb + px(app, 2), g_theme.dim);
}

// Scrolls the list so that `scroll` stays inside it; returns the first row to draw.
static u32 list_first(TelemetryView *t, u32 rows, u32 visible) {
    f32 most = rows > visible ? (f32)(rows - visible) : 0;
    t->scroll = CLAMP(t->scroll, 0, most);
    return (u32)t->scroll;
}

static void draw_off(App *app, RectF body, const char *what, const char *key) {
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    char line[200];
    snprintf(line, sizeof line, "%s are off.", what);
    text_at(app, str_from_cstr(line), body.x, body.y, g_theme.text, body.x + body.w);
    snprintf(line, sizeof line, "Turn them on in settings.json:  \"telemetry\": { \"%s\": true }",
             key);
    text_at(app, str_from_cstr(line), body.x, body.y + m.line_height * 1.5f, g_theme.dim,
            body.x + body.w);
    text_at(app, S("Nothing is sent anywhere: it stays in memory, and on disk for reports."),
            body.x, body.y + m.line_height * 2.7f, g_theme.dim, body.x + body.w);
}

static void draw_metrics(App *app, const TelSnapshot *snap, RectF body) {
    TelemetryView *t = &app->tel;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    if (!snap->metrics) {
        draw_off(app, body, "Metrics", "metrics");
        return;
    }
    if (!snap->series_count) {
        text_at(app, S("Nothing measured yet."), body.x, body.y, g_theme.dim, body.x + body.w);
        return;
    }
    const TelSeries *chosen = chosen_series(app, snap);
    f32 chart_h = MIN(px(app, 170), body.h * 0.45f);
    if (chosen) draw_chart(app, chosen, (RectF){body.x, body.y, body.w, chart_h});

    // The table: a header, then one row per series under the name of its group.
    f32 y = body.y + chart_h + px(app, 12), row_h = m.line_height + px(app, 4);
    f32 cols[6] = {body.w * 0.40f, body.w * 0.49f, body.w * 0.60f,
                   body.w * 0.71f, body.w * 0.82f, body.w * 0.93f};
    static const char *const heads[] = {"count", "average", "median", "p95", "max"};
    text_at(app, S("series"), body.x, y, g_theme.dim, body.x + cols[0]);
    for (u32 i = 0; i < ARRAY_LEN(heads); i++)
        text_right(app, heads[i], body.x + cols[i + 1], y, g_theme.dim);
    y += row_h;
    gfx_rect(r, (RectF){body.x, y - px(app, 2), body.w, ui_hair(app)}, g_theme.panel_border);
    RectF list = {body.x, y, body.w, body.y + body.h - y};
    t->list = list;
    t->row_h = row_h;

    // Rows: a group header is the series' index with the top bit set.
    u32 rows = 0;
    ArenaMark scratch = scratch_begin(NULL);
    u32 *row = arena_push(scratch.arena, sizeof(u32) * 2 * (snap->series_count + 1), 4);
    for (u32 i = 0; i < snap->series_count; i++) {
        if (i == 0 || snap->series[i].group != snap->series[i - 1].group)
            row[rows++] = 0x80000000u | i;
        row[rows++] = i;
    }
    u32 visible = (u32)MAX(1, floorf(list.h / row_h));
    u32 first = list_first(t, rows, visible);
    gfx_clip(r, &list);
    for (u32 k = first; k < rows && k < first + visible + 1; k++) {
        f32 ry = list.y + (f32)(k - first) * row_h;
        u32 i = row[k] & 0x7fffffffu;
        const TelSeries *s = &snap->series[i];
        if (row[k] & 0x80000000u) {
            text_at(app, str_from_cstr(tel_group_name((TelGroup)s->group)), list.x, ry + px(app, 2),
                    g_theme.accent, list.x + cols[0]);
            continue;
        }
        RectF hit = {list.x, ry, list.w, row_h};
        bool on = s == chosen;
        bool hot = rect_contains(hit, app->assist.mouse_x, app->assist.mouse_y);
        if (on || hot)
            gfx_rect_styled(r, hit, on ? g_theme.selection : g_theme.line_highlight,
                            px(app, UI_RADIUS), 0, g_theme.selection);
        add_hit(t, hit, HIT_SERIES, i, s);
        f32 ty = ry + px(app, 2);
        text_at(app, str_from_cstr(s->name), list.x + px(app, 12), ty, g_theme.text,
                list.x + cols[0]);
        char v[5][24];
        snprintf(v[0], sizeof v[0], "%llu", (unsigned long long)s->count);
        if (s->kind == TEL_LATENCY) {
            format_ms(v[1], sizeof v[1], s->count ? s->sum / (f64)s->count : 0);
            format_ms(v[2], sizeof v[2], tel_percentile(s, 0.5));
            format_ms(v[3], sizeof v[3], tel_percentile(s, 0.95));
            format_ms(v[4], sizeof v[4], s->max);
        } else {
            // A counter's total and a gauge's latest value, where a latency has its average.
            format_value(v[1], sizeof v[1], s, s->kind == TEL_COUNTER ? s->sum : s->last);
            v[2][0] = v[3][0] = 0;
            format_value(v[4], sizeof v[4], s, s->max);
        }
        for (u32 c = 0; c < 5; c++) text_right(app, v[c], list.x + cols[c + 1], ty, g_theme.text);
        // Its recent samples, in a line of small bars.
        f32 sx = list.x + cols[5] + px(app, 6), sw = list.w - cols[5] - px(app, 6);
        u32 n = MIN(s->recent_count, 40u);
        f32 peak = 0;
        for (u32 j = s->recent_count - n; j < s->recent_count; j++) peak = MAX(peak, s->recent[j]);
        f32 bw = sw / 40, base = ry + row_h - px(app, 3), bh_full = row_h - px(app, 6);
        for (u32 j = 0; j < n && peak > 0; j++) {
            f32 val = s->recent[s->recent_count - n + j];
            f32 bh = MAX(1, roundf(bh_full * val / peak));
            gfx_rect(
                r, (RectF){floorf(sx + (f32)(40 - n + j) * bw), base - bh, MAX(1, floorf(bw)), bh},
                color_alpha(g_theme.accent, 0.8f));
        }
    }
    gfx_clip(r, NULL);
    scratch_end(scratch);
}

static void draw_events(App *app, const TelSnapshot *snap, RectF body) {
    TelemetryView *t = &app->tel;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    if (!snap->diagnostics && !snap->event_count) {
        draw_off(app, body, "Diagnostics", "diagnostics");
        return;
    }
    f32 row_h = m.line_height + px(app, 4);
    RectF list = body;
    if (snap->events_dropped) {
        char note[96];
        snprintf(note, sizeof note, "%llu older events were pushed out of the log",
                 (unsigned long long)snap->events_dropped);
        text_at(app, str_from_cstr(note), body.x, body.y, g_theme.dim, body.x + body.w);
        list.y += row_h;
        list.h -= row_h;
    }
    if (!snap->event_count) {
        text_at(app, S("Nothing logged yet."), list.x, list.y, g_theme.dim, list.x + list.w);
        return;
    }
    t->list = list;
    t->row_h = row_h;
    u32 visible = (u32)MAX(1, floorf(list.h / row_h));
    u32 first = list_first(t, snap->event_count, visible);
    f32 time_w = ceilf(text_width(app->win->ui_fonts, S("00:00:00"))) + px(app, 12);
    f32 level_w = ceilf(text_width(app->win->ui_fonts, S("error"))) + px(app, 12);
    f32 group_w = ceilf(text_width(app->win->ui_fonts, S("project"))) + px(app, 12);
    gfx_clip(r, &list);
    // Newest first.
    for (u32 k = first; k < snap->event_count && k < first + visible + 1; k++) {
        const TelEvent *e = &snap->events[snap->event_count - 1 - k];
        f32 y = list.y + (f32)(k - first) * row_h + px(app, 2), x = list.x;
        char clock[16];
        format_clock(clock, sizeof clock, e->time, false);
        text_at(app, str_from_cstr(clock), x, y, g_theme.dim, x + time_w);
        x += time_w;
        text_at(app, str_from_cstr(tel_level_name((TelLevel)e->level)), x, y, level_color(e->level),
                x + level_w);
        x += level_w;
        text_at(app, str_from_cstr(tel_group_name((TelGroup)e->group)), x, y, g_theme.dim,
                x + group_w);
        x += group_w;
        text_at(app, str_from_cstr(e->text), x, y,
                e->level == TEL_INFO ? g_theme.text : level_color(e->level), list.x + list.w);
    }
    gfx_clip(r, NULL);
}

static void draw_reports(App *app, const TelSnapshot *snap, RectF body) {
    TelemetryView *t = &app->tel;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    if (!snap->diagnostics) {
        draw_off(app, body, "Diagnostics", "diagnostics");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    char *dir = diagnostics_dir(scratch.arena);
    f32 row_h = m.line_height + px(app, 4), y = body.y;
    char line[700];
    snprintf(line, sizeof line, "In %s; the newest %d are kept.", dir, TEL_KEEP_REPORTS);
    text_at(app, str_from_cstr(line), body.x, y, g_theme.dim, body.x + body.w);
    y += row_h * 1.4f;
    for (u32 i = 0; i < t->previous_count; i++) {
        const TelReport *p = &t->previous[i];
        char when[32];
        format_clock(when, sizeof when, p->time, true);
        snprintf(line, sizeof line, "The session of %s (process %d) did not end cleanly%s.", when,
                 p->pid, p->kind == TEL_REPORT_CRASH ? ": it crashed" : "");
        text_at(app, str_from_cstr(line), body.x, y, g_theme.warn, body.x + body.w);
        y += row_h;
    }
    if (t->previous_count) y += row_h * 0.4f;
    TelReport reports[TEL_KEEP_REPORTS];
    u32 n = tel_diag_reports(dir, reports, ARRAY_LEN(reports));
    if (!n) {
        text_at(app, S("No crash or hang reports."), body.x, y, g_theme.dim, body.x + body.w);
        scratch_end(scratch);
        return;
    }
    RectF list = {body.x, y, body.w, body.y + body.h - y};
    t->list = list;
    t->row_h = row_h;
    u32 visible = (u32)MAX(1, floorf(list.h / row_h));
    u32 first = list_first(t, n, visible);
    gfx_clip(r, &list);
    for (u32 k = first; k < n && k < first + visible + 1; k++) {
        const TelReport *rep = &reports[k];
        RectF hit = {list.x, list.y + (f32)(k - first) * row_h, list.w, row_h};
        if (rect_contains(hit, app->assist.mouse_x, app->assist.mouse_y))
            gfx_rect_styled(r, hit, g_theme.line_highlight, px(app, UI_RADIUS), 0,
                            g_theme.line_highlight);
        add_hit(t, hit, HIT_REPORT, k, NULL);
        char when[32];
        format_clock(when, sizeof when, rep->time, true);
        f32 ty = hit.y + px(app, 2);
        bool crash = rep->kind == TEL_REPORT_CRASH;
        text_at(app, crash ? S("crash") : S("hang"), list.x + px(app, 4), ty,
                crash ? g_theme.bad : g_theme.warn, list.x + px(app, 60));
        text_at(app, str_from_cstr(when), list.x + px(app, 64), ty, g_theme.text,
                list.x + px(app, 220));
        const char *name = strrchr(rep->path, '/');
        text_at(app, str_from_cstr(name ? name + 1 : rep->path), list.x + px(app, 224), ty,
                g_theme.dim, list.x + list.w);
    }
    gfx_clip(r, NULL);
    scratch_end(scratch);
}

void telemetry_draw(App *app) {
    TelemetryView *t = &app->tel;
    t->hit_count = 0;
    if (!t->open) {
        t->rect = (RectF){0};
        return;
    }
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    ArenaMark scratch = scratch_begin(NULL);
    TelSnapshot *snap = tel_snapshot(scratch.arena);
    f32 pad = px(app, UI_CARD_PAD);
    f32 w = MIN(px(app, 820), (f32)app->win->fb_w - px(app, 16));
    f32 h = MIN(px(app, 600), app->win->status_rect.y - px(app, 16));
    f32 x = app->win->status_rect.x + app->win->status_rect.w - px(app, 8) - w;
    f32 y = app->win->status_rect.y - px(app, 6) - h;
    t->rect = (RectF){x, y, w, h};
    Color fill = g_theme.panel;
    fill.a = 1;
    Color shadow = color_alpha(color_rgb(0), 0.25f);
    gfx_rect_styled(r, (RectF){x + px(app, 2), y + px(app, 4), w, h}, shadow,
                    px(app, UI_RADIUS_CARD), 0, shadow);
    gfx_rect_styled(r, t->rect, fill, px(app, UI_RADIUS_CARD), ui_hair(app), g_theme.panel_border);

    // Title, what is on, and the two buttons.
    f32 cy = y + pad, right = x + w - pad;
    text_at(app, S("Telemetry"), x + pad, cy, g_theme.text, x + w);
    right = header_button(app, "Clear", right, cy, HIT_CLEAR) - px(app, 6);
    right = header_button(app, "Export", right, cy, HIT_EXPORT) - px(app, 10);
    char state[160], since[16];
    format_clock(since, sizeof since, snap->started, false);
    snprintf(state, sizeof state, "metrics %s · diagnostics %s · since %s · stays on this machine",
             snap->metrics ? "on" : "off", snap->diagnostics ? "on" : "off", since);
    text_right(app, state, right, cy, g_theme.dim);
    cy += m.line_height + px(app, 12);

    // The pages, as tabs.
    u32 counts[PAGE_COUNT] = {snap->series_count, snap->event_count, 0};
    if (snap->diagnostics) {
        TelReport reports[TEL_KEEP_REPORTS];
        counts[PAGE_REPORTS] =
            tel_diag_reports(diagnostics_dir(scratch.arena), reports, ARRAY_LEN(reports));
    }
    static const char *const names[PAGE_COUNT] = {"Metrics", "Events", "Reports"};
    f32 tx = x + pad;
    for (u32 i = 0; i < PAGE_COUNT; i++) {
        char label[48];
        snprintf(label, sizeof label, "%s %u", names[i], counts[i]);
        Str s = str_from_cstr(label);
        f32 tw = ceilf(text_width(app->win->ui_fonts, s)) + px(app, 16);
        RectF tab = {tx, cy - px(app, 4), tw, m.line_height + px(app, 10)};
        bool on = t->page == i;
        text_at(app, s, tx + px(app, 8), cy, on ? g_theme.text : g_theme.dim, tx + tw);
        if (on)
            gfx_rect(r, (RectF){tab.x, tab.y + tab.h - px(app, 2), tab.w, px(app, 2)},
                     g_theme.accent);
        add_hit(t, tab, HIT_PAGE, i, NULL);
        tx += tw + px(app, 4);
    }
    cy += m.line_height + px(app, 6);
    gfx_rect(r, (RectF){x + pad, cy, w - 2 * pad, ui_hair(app)}, g_theme.panel_border);
    cy += px(app, 10);

    RectF body = {x + pad, cy, w - 2 * pad, y + h - pad - cy};
    t->list = (RectF){0};
    if (t->page == PAGE_METRICS)
        draw_metrics(app, snap, body);
    else if (t->page == PAGE_EVENTS)
        draw_events(app, snap, body);
    else
        draw_reports(app, snap, body);
    t->checked_generation = tel_generation();
    scratch_end(scratch);
}

// --- input ----------------------------------------------------------------------

static void set_open(App *app, bool open) {
    TelemetryView *t = &app->tel;
    t->open = open;
    if (open) {
        app->perf_open = false; // the two panels take the same place
        t->seen_uptime = t->problem_uptime;
        t->unseen = 0;
        t->checked_ns = 0;
    }
    app->dirty = true;
}

static void open_report(App *app, u32 index) {
    ArenaMark scratch = scratch_begin(NULL);
    TelReport reports[TEL_KEEP_REPORTS];
    u32 n = tel_diag_reports(diagnostics_dir(scratch.arena), reports, ARRAY_LEN(reports));
    if (index < n) {
        set_open(app, false);
        app_open_path(app, reports[index].path);
    }
    scratch_end(scratch);
}

bool telemetry_mouse_down(App *app, f32 x, f32 y) {
    TelemetryView *t = &app->tel;
    if (!t->open) return false;
    if (!rect_contains(t->rect, x, y)) {
        // A click on its button toggles it; anywhere else closes the panel and goes on.
        for (u32 i = 0; i < app->win->status_count; i++)
            if (rect_contains(app->win->status_items[i].rect, x, y) &&
                !strcmp(app->win->status_items[i].action, "toggle-telemetry"))
                return false;
        set_open(app, false);
        return false;
    }
    for (u32 i = 0; i < t->hit_count; i++) {
        if (!rect_contains(t->hits[i].rect, x, y)) continue;
        switch ((TelHit)t->hits[i].kind) {
        case HIT_PAGE:
            t->page = (u8)t->hits[i].index;
            t->scroll = 0;
            break;
        case HIT_EXPORT:
            act_telemetry(app, TELEMETRY_EXPORT, 0);
            break;
        case HIT_CLEAR:
            act_telemetry(app, TELEMETRY_CLEAR, 0);
            break;
        case HIT_SERIES:
            t->sel_group = t->hits[i].group;
            memcpy(t->sel_name, t->hits[i].name, sizeof t->sel_name);
            break;
        case HIT_REPORT:
            open_report(app, t->hits[i].index);
            break;
        }
        break;
    }
    app->dirty = true;
    return true;
}

bool telemetry_scroll(App *app, f32 x, f32 y, f32 dy) {
    TelemetryView *t = &app->tel;
    if (!t->open || !rect_contains(t->rect, x, y)) return false;
    if (t->row_h > 0) t->scroll += dy / t->row_h; // clamped when drawn
    app->dirty = true;
    return true;
}

// --- actions --------------------------------------------------------------------

static void export_snapshot(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    TelSnapshot *snap = tel_snapshot(scratch.arena);
    Str json = tel_snapshot_encode(scratch.arena, snap);
    char *dir = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/telemetry",
                                                STR_ARG(config_data_dir(scratch.arena))));
    char stamp[32];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
    char *path =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/telemetry-%s.json", dir, stamp));
    if (!os_make_dir(dir) || !os_write_file(path, json)) {
        app_set_status(app, "telemetry: cannot write %s", path);
    } else {
        set_open(app, false);
        app_open_path(app, path);
        app_set_status(app, "telemetry written to %s", path);
    }
    scratch_end(scratch);
}

void act_telemetry(App *app, int what, int b) {
    UNUSED(b);
    TelemetryView *t = &app->tel;
    switch (what) {
    case TELEMETRY_TOGGLE:
        set_open(app, !t->open);
        break;
    case TELEMETRY_REPORTS:
        t->page = PAGE_REPORTS;
        t->scroll = 0;
        set_open(app, true);
        break;
    case TELEMETRY_EXPORT:
        export_snapshot(app);
        break;
    case TELEMETRY_CLEAR:
        tel_reset();
        t->sel_name[0] = 0;
        t->scroll = 0;
        t->seen_uptime = t->problem_uptime = 0;
        t->unseen = 0;
        t->input_p95 = 0;
        app_set_status(app, "telemetry cleared");
        break;
    }
    app->dirty = true;
}
