// The bar at the bottom. On the left the panels, the language servers, the
// problems of the project and what there is to say; on the right the branch,
// the cursor, the language, the terminal and the frame meter. All of it can
// be clicked, and tells what it does under the pointer.
#include "app/app.h"

#include <math.h>
#include <stdio.h>

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

static StatusItem *add_item(App *app, f32 x, f32 w, const char *action, const char *tip) {
    static StatusItem spare;
    StatusItem *it =
        app->status_count < STATUS_ITEMS ? &app->status_items[app->status_count++] : &spare;
    *it = (StatusItem){{x, app->status_rect.y, w, app->status_rect.h}, action, tip};
    if (rect_contains(it->rect, app->assist.mouse_x, app->assist.mouse_y) && !app->picker.open &&
        !app->ctx.open)
        gfx_rect_styled(app->renderer,
                        (RectF){x, it->rect.y + px(app, 3), w, it->rect.h - px(app, 5)},
                        g_theme.bracket, px(app, 4), 0, g_theme.bracket);
    return it;
}

static f32 icon_item(App *app, f32 x, UiIcon icon, Color color, const char *action,
                     const char *tip) {
    f32 w = px(app, 26);
    add_item(app, x, w, action, tip);
    ui_icon_draw(app, icon, (RectF){x, app->status_rect.y, w, app->status_rect.h}, color);
    return x + w + px(app, 2);
}

// Text that ends at `right`; returns where it starts.
static f32 colored_item(App *app, f32 right, f32 min_x, Str text, Color color, const char *action,
                        const char *tip) {
    FontMetrics m = fontset_metrics(app->status_fonts);
    f32 pad = px(app, 6), w = ceilf(text_width(app->status_fonts, text)) + 2 * pad, x = right - w;
    if (x < min_x) return right; // no room in a narrow window
    if (action) add_item(app, x, w, action, tip);
    draw_text(app->renderer, app->status_fonts, text, x + pad,
              app->status_rect.y + px(app, 4) + m.baseline, color, x, right);
    return x;
}

static f32 text_item(App *app, f32 right, f32 min_x, Str text, const char *action,
                     const char *tip) {
    return colored_item(app, right, min_x, text, g_theme.status_bar_text, action, tip);
}

// The model of the edit predictions and its last numbers: in full, or short when the
// window is narrow, or not at all. Its room is taken before the text on the left is laid out.
static f32 predict_item(App *app, f32 right, f32 min_x) {
    for (int narrow = 0; narrow < 2; narrow++) {
        int tone = 0;
        Str text = str_from_cstr(predict_status_text(app, narrow, &tone));
        if (!text.len) return right;
        Color color = tone == 2 ? g_theme.bad : tone == 1 ? g_theme.dim : g_theme.status_bar_text;
        f32 x = colored_item(app, right, min_x, text, color, "prediction-menu", "Edit Predictions");
        if (x < right) return x;
    }
    return right;
}

// Voice input: what it is doing, red while it records. Nothing when it is off.
static f32 voice_item(App *app, f32 right, f32 min_x) {
    int tone = 0;
    Str text = str_from_cstr(voice_status_text(app, &tone));
    if (!text.len) return right;
    Color color = tone == 2 ? g_theme.bad : tone == 1 ? g_theme.dim : g_theme.status_bar_text;
    return colored_item(app, right, min_x, text, color, "voice-menu", "Voice Input");
}

// How many problems of a kind, after its icon.
static f32 count_item(App *app, f32 x, UiIcon icon, Color color, u32 count) {
    FontMetrics m = fontset_metrics(app->status_fonts);
    char text[16];
    snprintf(text, sizeof text, "%u", count);
    ui_icon_draw(app, icon, (RectF){x, app->status_rect.y, px(app, 20), app->status_rect.h}, color);
    return draw_text(app->renderer, app->status_fonts, str_from_cstr(text), x + px(app, 21),
                     app->status_rect.y + px(app, 4) + m.baseline, g_theme.text, 0,
                     (f32)app->fb_w) +
           px(app, 6);
}

// The agent's icon says what its threads do, for when its panel is not in view:
// it pulses towards the accent while one works, and is the warning color while
// one waits for an answer.
static Color agent_icon_color(App *app, Color base) {
    switch (agent_activity(app)) {
    case AGENT_ASKING:
        return g_theme.warn;
    case AGENT_WORKING: {
        f32 t = agent_pulse(app);
        Color c = g_theme.accent;
        return (Color){base.r + (c.r - base.r) * t, base.g + (c.g - base.g) * t,
                       base.b + (c.b - base.b) * t, base.a + (c.a - base.a) * t};
    }
    default:
        return base;
    }
}

void status_bar_draw(App *app) {
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->status_fonts);
    RectF s = app->status_rect;
    app->status_count = 0;
    gfx_rect(r, s, g_theme.status_bar);
    gfx_rect(r, (RectF){s.x, s.y, s.w, MAX(1, px(app, 1))}, g_theme.status_bar_border);
    ArenaMark scratch = scratch_begin(NULL);
    Tab *tab = app_active_tab(app);
    Color plain = g_theme.status_bar_text, on = g_theme.accent;

    // Left: panels and search.
    f32 x = s.x + px(app, 6);
    x = icon_item(app, x, UI_SIDEBAR, plain, "toggle-sidebar", "Toggle Sidebar");
    if (!app->no_project) {
        x = icon_item(app, x, UI_TREE, app_side_shown(app, SIDE_FILES) ? on : plain,
                      "toggle-file-tree", "File Tree");
        x = icon_item(app, x, UI_BRANCH, app_side_shown(app, SIDE_GIT) ? on : plain,
                      "toggle-git-panel", "Git Panel");
        x = icon_item(app, x, UI_BUG,
                      debug_icon_color(app, app_side_shown(app, SIDE_DEBUG) ? on : plain),
                      "debugger-panel", "Debugger Panel");
        x = icon_item(app, x, UI_PEOPLE, app_side_shown(app, SIDE_COLLAB) ? on : plain,
                      "collab-panel", "Collab Panel");
        x = icon_item(app, x, UI_SPARK,
                      agent_icon_color(app, app_side_shown(app, SIDE_AGENT) ? on : plain),
                      "agent-panel", "Agent Panel");
        x = icon_item(app, x, UI_DATABASE, app_side_shown(app, SIDE_DATABASE) ? on : plain,
                      "database-panel", "Database Panel");
        bool graph = tab && (tab->kind == TAB_CONTAINERS || tab->kind == TAB_CONTAINER);
        x = icon_item(app, x, UI_CONTAINER, graph ? on : plain, "containers-show", "Containers");
        x = icon_item(app, x, UI_SEARCH, tab && tab->od->search_results ? on : plain,
                      "find-in-project", "Find in Project");
    }

    // The language servers, and what they found in the whole project.
    Str busy = S("");
    if (app->lsp) {
        LspServerInfo *servers;
        u32 n = lsp_servers(app->lsp, scratch.arena, &servers), errors, warnings;
        Color bolt = n ? plain : g_theme.dim;
        for (u32 i = 0; i < n; i++) {
            if (servers[i].failed)
                bolt = g_theme.bad;
            else if (!servers[i].ready && bolt.r != g_theme.bad.r)
                bolt = g_theme.warn;
        }
        x = icon_item(app, x, UI_BOLT, bolt, "language-servers", "Language Servers");
        if (tab && tab->od->lsp) {
            busy = lsp_doc_status(tab->od->lsp, scratch.arena);
            if (str_find(busy, S(": ")) == STR_NPOS) busy = S(""); // idle
        }
        lsp_problem_counts(app->lsp, &errors, &warnings);
        StatusItem *it = add_item(app, x, px(app, 26), "problems", "Problems");
        f32 start = x;
        if (errors) x = count_item(app, x, UI_ERROR, g_theme.diagnostic_error, errors);
        if (warnings) x = count_item(app, x, UI_WARNING, g_theme.diagnostic_warning, warnings);
        if (!errors && !warnings) {
            ui_icon_draw(app, UI_CHECK, (RectF){x, s.y, px(app, 26), s.h}, plain);
            x += px(app, 26);
        }
        it->rect.w = x - start;
        x += px(app, 4);
    }

    // Right, from the edge inwards.
    f32 meter_right = s.x + s.w - px(app, 8), top = s.y + px(app, 2);
    f32 meter_left = meter_draw(&app->meter, r, app->status_fonts, meter_right, top, app->scale,
                                FRAME_BUDGET_MS);
    f32 usage_right = meter_left - px(app, 6);
    f32 usage_left = usage_draw(&app->usage, r, app->status_fonts, usage_right, top, app->scale);
    f32 right = usage_left - px(app, 6);
    f32 tel_left = telemetry_status_item(
        app, right, top, fontset_metrics(app->status_fonts).line_height + px(app, 6));
    if (tel_left < right) right = tel_left - px(app, 6);
    // Both open the performance panel; outlined under the pointer and while it is open.
    f32 pill_h = fontset_metrics(app->status_fonts).line_height + px(app, 6);
    RectF pills[2] = {{meter_left, top, meter_right - meter_left, pill_h},
                      {usage_left, top, usage_right - usage_left, pill_h}};
    for (int i = 0; i < 2; i++) {
        if (pills[i].w <= 0 || app->status_count >= STATUS_ITEMS) continue;
        app->status_items[app->status_count++] =
            (StatusItem){pills[i], "toggle-performance", "CPU, memory and frame times"};
        bool hot = rect_contains(pills[i], app->assist.mouse_x, app->assist.mouse_y) &&
                   !app->picker.open && !app->ctx.open;
        if (hot || app->perf_open)
            gfx_rect_styled(r, pills[i], color_alpha(g_theme.panel, 0), px(app, 5),
                            MAX(1, px(app, 1)), g_theme.accent);
    }
    f32 min_x = x + px(app, 40);
    if (right - px(app, 28) > min_x) {
        right -= px(app, 28);
        icon_item(app, right, UI_TERMINAL, app->dock_visible ? on : plain, "toggle-terminal",
                  "Terminal Panel");
    }
    right = predict_item(app, right, min_x + px(app, 120));
    right = voice_item(app, right, min_x + px(app, 120));
    char text[160];
    // Once the Containers tab has been opened: running over all, and a way back to it.
    if (containers_status_text(app, text, sizeof text))
        right = text_item(app, right, min_x, str_from_cstr(text), "containers-show", "Containers");
    if (tab &&
        (tab->kind == TAB_GRID || tab->kind == TAB_CONTAINERS || tab->kind == TAB_CONTAINER)) {
        // The grid and the graph say what they hold in their own bars.
    } else if (tab && tab->kind != TAB_TEXT) {
        preview_status(app, tab, text, sizeof text);
        if (text[0]) right = text_item(app, right, min_x, str_from_cstr(text), NULL, NULL);
    } else if (tab) {
        const Language *lang = app_doc_language(app, tab->od);
        if (!tab->od->multi)
            right = text_item(app, right, min_x, lang ? language_name(lang) : S("plain text"),
                              "choose-language", "Change Language");
        if (!tab->od->multi && console_status_text(app, text, sizeof text))
            right = text_item(app, right, min_x, str_from_cstr(text), "db-choose-source",
                              "Choose Data Source");
        if (tab->view.wrap)
            right = text_item(app, right, min_x, S("wrap"), "toggle-wrap", "Toggle Soft Wrap");
        TextPoint p =
            rope_offset_to_point(buf_text(tab->od->doc->buf), sel_head(editor_primary(tab->ed)));
        int n = snprintf(text, sizeof text, "%u:%u", p.row + 1, p.col + 1);
        if (editor_sel_count(tab->ed) > 1)
            snprintf(text + n, sizeof text - (usize)n, " (%u cursors)", editor_sel_count(tab->ed));
        right = text_item(app, right, min_x, str_from_cstr(text), "go-to-line", "Go to Line");
    }
    if (app->git.repo) {
        // The branch, and how it stands against the one it follows.
        const GitStatus *g = &app->git.status;
        int n = snprintf(text, sizeof text, "%.*s%s", (int)MIN(g->branch.len, 40), g->branch.ptr,
                         g->count ? "*" : "");
        if (g->ahead) n += snprintf(text + n, sizeof text - (usize)n, " +%u", g->ahead);
        if (g->behind) snprintf(text + n, sizeof text - (usize)n, " -%u", g->behind);
        right =
            text_item(app, right, min_x, str_from_cstr(text), "git-switch-branch", "Switch Branch");
    }

    // In between: the last message, the problem at the cursor, what the
    // server is doing, or just which file this is.
    Str note = str_from_cstr(app->status), problem = S("");
    if (!note.len) note = problem = assist_cursor_message(app, scratch.arena);
    Color color = note.len ? g_theme.text : g_theme.dim;
    if (!note.len) note = busy;
    if (!note.len && tab) {
        note = app_display_path(app, tab->od, scratch.arena);
        if (app_is_dirty(tab->od)) note = str_fmt(scratch.arena, "%.*s *", STR_ARG(note));
    }
    f32 pad = px(app, 6), room = right - px(app, 10) - x;
    if (note.len && room > px(app, 20)) {
        if (problem.len) {
            f32 w = MIN(ceilf(text_width(app->status_fonts, note)) + 2 * pad, room);
            add_item(app, x, w, "next-problem", "Next Problem");
        }
        // A message longer than the room ends in an ellipsis rather than under the next item.
        note = text_fit(scratch.arena, app->status_fonts, note, room - 2 * pad);
        draw_text(r, app->status_fonts, note, x + pad, s.y + px(app, 4) + m.baseline, color, x,
                  x + room);
    }
    scratch_end(scratch);
}

static const StatusItem *item_at(const App *app, f32 x, f32 y) {
    for (u32 i = 0; i < app->status_count; i++)
        if (rect_contains(app->status_items[i].rect, x, y)) return &app->status_items[i];
    return NULL;
}

// What the item under the pointer does, and its keys.
void status_bar_draw_tip(App *app) {
    const StatusItem *it = item_at(app, app->assist.mouse_x, app->assist.mouse_y);
    if (!it || app->ctx.open || app->picker.open) return;
    char keys[32], text[96];
    const char *of = !strcmp(it->action, "toggle-file-tree")   ? "focus-file-tree"
                     : !strcmp(it->action, "toggle-git-panel") ? "git-panel"
                                                               : it->action;
    menus_keys(app, of, keys, sizeof keys);
    snprintf(text, sizeof text, "%s%s%s", it->tip, keys[0] ? "  " : "", keys);
    FontMetrics m = fontset_metrics(app->ui_fonts);
    f32 pad = px(app, 8), w = ceilf(text_width(app->ui_fonts, str_from_cstr(text))) + 2 * pad;
    f32 h = m.line_height + px(app, 8);
    f32 x = CLAMP(it->rect.x, px(app, 4), MAX((f32)app->fb_w - w - px(app, 4), px(app, 4)));
    RectF box = {roundf(x), app->status_rect.y - h - px(app, 4), w, h};
    Color fill = g_theme.popup;
    fill.a = 1;
    gfx_rect_styled(app->renderer, box, fill, px(app, 5), MAX(1, px(app, 1)), g_theme.popup_border);
    draw_text(app->renderer, app->ui_fonts, str_from_cstr(text), box.x + pad,
              box.y + px(app, 4) + m.baseline, g_theme.text, box.x, box.x + w);
}

void status_bar_click(App *app, f32 x, f32 y) {
    const StatusItem *it = item_at(app, x, y);
    if (!it) return;
    // A panel's button hides the panel it shows. Its key does not: that one goes to the
    // panel and back to the text.
    static const struct {
        const char *action;
        SidePanel panel;
    } k_panels[] = {
        {"debugger-panel", SIDE_DEBUG}, {"collab-panel", SIDE_COLLAB}, {"agent-panel", SIDE_AGENT}};
    for (usize i = 0; i < ARRAY_LEN(k_panels); i++) {
        if (strcmp(it->action, k_panels[i].action) != 0 || !app_side_shown(app, k_panels[i].panel))
            continue;
        app_hide_side(app, k_panels[i].panel);
        return;
    }
    app_run_action(app, it->action);
}

// Redraws when the pointer enters, leaves or moves along the bar.
void status_bar_mouse_move(App *app, f32 x, f32 y) {
    bool over = rect_contains(app->status_rect, x, y);
    if (over || app->status_hover) app->dirty = true;
    app->status_hover = over;
}

void act_status(App *app, int what, int b) {
    UNUSED(b);
    if (what == STATUS_SERVERS) {
        // Above its icon, wherever it was asked for.
        f32 x = px(app, 8);
        for (u32 i = 0; i < app->status_count; i++)
            if (!strcmp(app->status_items[i].action, "language-servers"))
                x = app->status_items[i].rect.x;
        menus_open_servers(app, x, app->status_rect.y);
        return;
    }
    // A panel's button hides the panel it shows.
    bool git = what == STATUS_GIT;
    bool shown = app_side_shown(app, git ? SIDE_GIT : SIDE_FILES);
    if (shown) {
        app_hide_side(app, git ? SIDE_GIT : SIDE_FILES);
    } else {
        app->focus = FOCUS_EDITOR; // so that these open rather than close
        app_run_action(app, git ? "git-panel" : "focus-file-tree");
    }
}

// --- performance panel ----------------------------------------------------------
//
// The meters of the status bar in full: two minutes of frame times, frames per
// second, CPU and memory, each with its scale, average and peak.

void perf_toggle(App *app) {
    app->perf_open = !app->perf_open;
    if (app->perf_open) app->tel.open = false; // the two panels take the same place
    app->dirty = true;
}

bool perf_mouse_down(App *app, f32 x, f32 y) {
    if (!app->perf_open) return false;
    if (rect_contains(app->perf_rect, x, y)) return true;
    // A click on a meter toggles it; anywhere else closes the panel and goes on.
    const StatusItem *it = item_at(app, x, y);
    if (it && !strcmp(it->action, "toggle-performance")) return false;
    app->perf_open = false;
    app->dirty = true;
    return false;
}

typedef struct Chart {
    const char *title, *unit;
    const f32 *series, *peaks; // peaks may be NULL: drawn behind, fainter
    f32 floor_full;            // the scale is at least this
    f32 budget;                // a line across, 0 for none
    Color color;
    u32 decimals;
} Chart;

static void format_value(char *out, usize cap, f32 v, const Chart *c) {
    if (!strcmp(c->unit, "MB") && v >= 1024)
        snprintf(out, cap, "%.2f GB", (double)v / 1024);
    else
        snprintf(out, cap, "%.*f%s%s", (int)c->decimals, (double)v, strcmp(c->unit, "%") ? " " : "",
                 c->unit);
}

static void draw_chart(App *app, const Chart *c, RectF box) {
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->ui_fonts);
    const UsageMeter *u = &app->usage;
    u32 n = u->count;
    f32 now = n ? usage_at(u, c->series, n, n - 1) : 0, sum = 0, peak = 0;
    for (u32 i = 0; i < n; i++) {
        f32 v = usage_at(u, c->series, n, i);
        sum += v;
        peak = MAX(peak, c->peaks ? usage_at(u, c->peaks, n, i) : v);
    }
    // Title and the value now on the first line, average and peak dim after it.
    char value[48], avg[48], top[48], line[160];
    format_value(value, sizeof value, now, c);
    format_value(avg, sizeof avg, n ? sum / (f32)n : 0, c);
    format_value(top, sizeof top, peak, c);
    f32 baseline = box.y + m.baseline;
    f32 x = draw_text(r, app->ui_fonts, str_from_cstr(c->title), box.x, baseline, g_theme.text,
                      box.x, box.x + box.w);
    x = draw_text(r, app->ui_fonts, str_from_cstr(value), x + px(app, 10), baseline, c->color,
                  box.x, box.x + box.w);
    snprintf(line, sizeof line, "average %s   peak %s", avg, top);
    f32 lw = text_width(app->ui_fonts, str_from_cstr(line));
    draw_text(r, app->ui_fonts, str_from_cstr(line), box.x + box.w - lw, baseline, g_theme.dim, x,
              box.x + box.w);
    // The plot: bars over a faint ground, scaled so the peak fits.
    RectF plot = {box.x, box.y + m.line_height + px(app, 4), box.w,
                  box.h - m.line_height - px(app, 4)};
    gfx_rect_styled(r, plot, color_alpha(g_theme.background, 0.6f), px(app, 4), MAX(1, px(app, 1)),
                    g_theme.panel_border);
    f32 full = MAX(c->floor_full, peak * 1.1f);
    if (c->budget > 0) full = MAX(full, c->budget * 1.25f);
    f32 inner_h = plot.h - px(app, 8), base = plot.y + plot.h - px(app, 4);
    f32 bar_w = (plot.w - px(app, 8)) / (f32)USAGE_HISTORY;
    f32 x0 = plot.x + px(app, 4) + (f32)(USAGE_HISTORY - n) * bar_w;
    for (u32 i = 0; i < n; i++) {
        f32 bx = floorf(x0 + (f32)i * bar_w), bw = MAX(1, floorf(x0 + (f32)(i + 1) * bar_w) - bx);
        if (c->peaks) {
            f32 ph = roundf(inner_h * CLAMP(usage_at(u, c->peaks, n, i) / full, 0, 1));
            if (ph > 0) gfx_rect(r, (RectF){bx, base - ph, bw, ph}, color_alpha(c->color, 0.3f));
        }
        f32 bh = roundf(inner_h * CLAMP(usage_at(u, c->series, n, i) / full, 0, 1));
        bh = MAX(bh, 1);
        Color col =
            c->budget > 0 && usage_at(u, c->series, n, i) > c->budget ? g_theme.bad : c->color;
        gfx_rect(r, (RectF){bx, base - bh, bw, bh}, col);
    }
    // Lines at half and at the top of the scale, and the budget, with their values.
    f32 marks[3] = {full * 0.5f, full, c->budget};
    // The half line gives way to the budget when their labels would collide.
    if (c->budget > 0 && fabsf(marks[0] - c->budget) * inner_h / full < m.line_height * 1.2f)
        marks[0] = 0;
    for (int i = 0; i < 3; i++) {
        if (marks[i] <= 0) continue;
        f32 y = roundf(base - inner_h * marks[i] / full);
        Color lc =
            i == 2 ? color_alpha(g_theme.warn, 0.8f) : color_alpha(g_theme.panel_border, 0.9f);
        gfx_rect(r, (RectF){plot.x + px(app, 4), y, plot.w - px(app, 8), MAX(1, px(app, 1))}, lc);
        char label[48];
        format_value(label, sizeof label, marks[i], c);
        if (i == 2) snprintf(label + strlen(label), sizeof label - strlen(label), " budget");
        // Under its line, inside the plot.
        draw_text(r, app->ui_fonts, str_from_cstr(label), plot.x + px(app, 8),
                  y + m.baseline + px(app, 1), i == 2 ? g_theme.warn : g_theme.dim, plot.x,
                  plot.x + plot.w);
    }
}

void perf_draw(App *app) {
    if (!app->perf_open) {
        app->perf_rect = (RectF){0};
        return;
    }
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->ui_fonts);
    UsageMeter *u = &app->usage;
    f32 pad = px(app, 12), chart_h = px(app, 92), gap = px(app, 14);
    const Chart charts[] = {
        {"Frame time", "ms", u->frame_ms, u->frame_max_ms, FRAME_BUDGET_MS * 0.5f, FRAME_BUDGET_MS,
         g_theme.good, 2},
        {"Frames per second", "fps", u->fps, NULL, 60, 0, g_theme.syn_function, 0},
        {"CPU", "%", u->cpu, NULL, 100, 0, g_theme.accent, 0},
        {"Memory", "MB", u->memory, NULL, 64, 0, g_theme.syn_type, 0},
    };
    u32 count = ARRAY_LEN(charts);
    f32 w = MIN(px(app, 640), (f32)app->fb_w - px(app, 16));
    f32 h =
        2 * pad + (f32)count * chart_h + (f32)(count - 1) * gap + m.line_height * 2 + px(app, 8);
    f32 x = app->status_rect.x + app->status_rect.w - px(app, 8) - w;
    f32 y = app->status_rect.y - px(app, 6) - h;
    if (y < px(app, 8)) y = px(app, 8);
    app->perf_rect = (RectF){x, y, w, h};
    Color fill = g_theme.panel;
    fill.a = 1;
    Color shadow = color_alpha(color_rgb(0), 0.25f);
    gfx_rect_styled(r, (RectF){x + px(app, 2), y + px(app, 4), w, h}, shadow, px(app, 8), 0,
                    shadow);
    gfx_rect_styled(r, app->perf_rect, fill, px(app, 8), MAX(1, px(app, 1)), g_theme.panel_border);
    f32 cy = y + pad;
    draw_text(r, app->ui_fonts, S("Performance"), x + pad, cy + m.baseline, g_theme.text, x, x + w);
    char note[96];
    snprintf(note, sizeof note, "the last %.0f s, every %.1f s", USAGE_HISTORY * USAGE_PERIOD_S,
             USAGE_PERIOD_S);
    f32 nw = text_width(app->ui_fonts, str_from_cstr(note));
    draw_text(r, app->ui_fonts, str_from_cstr(note), x + w - pad - nw, cy + m.baseline, g_theme.dim,
              x, x + w);
    cy += m.line_height + px(app, 8);
    for (u32 i = 0; i < count; i++) {
        draw_chart(app, &charts[i], (RectF){x + pad, cy, w - 2 * pad, chart_h});
        cy += chart_h + gap;
    }
    // The time axis, under the last chart.
    cy -= gap - px(app, 4);
    char ago[32];
    snprintf(ago, sizeof ago, "%.0f s ago", USAGE_HISTORY * USAGE_PERIOD_S);
    draw_text(r, app->ui_fonts, str_from_cstr(ago), x + pad, cy + m.baseline, g_theme.dim, x,
              x + w);
    f32 now_w = text_width(app->ui_fonts, S("now"));
    draw_text(r, app->ui_fonts, S("now"), x + w - pad - now_w, cy + m.baseline, g_theme.dim, x,
              x + w);
}
