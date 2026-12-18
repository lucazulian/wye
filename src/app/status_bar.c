// The bar at the bottom. On the left the panels, the language servers, the
// problems of the project and what there is to say; on the right the branch,
// the cursor, the language, the terminal and the frame meter. All of it can
// be clicked, and tells what it does under the pointer.
#include "app/app.h"

#include <math.h>
#include <stdio.h>

static StatusItem *add_item(App *app, f32 x, f32 w, const char *action, const char *tip) {
    static StatusItem spare;
    StatusItem *it = app->win->status_count < STATUS_ITEMS
                         ? &app->win->status_items[app->win->status_count++]
                         : &spare;
    *it = (StatusItem){{x, app->win->status_rect.y, w, app->win->status_rect.h}, action, tip};
    if (rect_contains(it->rect, app->assist.mouse_x, app->assist.mouse_y) &&
        !app->win->picker.open && !app->win->ctx.open)
        gfx_rect_styled(app->win->renderer,
                        (RectF){x, it->rect.y + px(app, 3), w, it->rect.h - px(app, 5)},
                        g_theme.bracket, px(app, UI_RADIUS), 0, g_theme.bracket);
    return it;
}

static f32 icon_item(App *app, f32 x, UiIcon icon, Color color, const char *action,
                     const char *tip) {
    f32 w = px(app, 26);
    add_item(app, x, w, action, tip);
    ui_icon_draw(app, icon, (RectF){x, app->win->status_rect.y, w, app->win->status_rect.h}, color);
    return x + w + px(app, 2);
}

// Text that ends at `right`; returns where it starts.
static f32 colored_item(App *app, f32 right, f32 min_x, Str text, Color color, const char *action,
                        const char *tip) {
    FontMetrics m = fontset_metrics(app->win->status_fonts);
    f32 pad = px(app, 6), w = ceilf(text_width(app->win->status_fonts, text)) + 2 * pad,
        x = right - w;
    if (x < min_x) return right; // no room in a narrow window
    if (action) add_item(app, x, w, action, tip);
    draw_text(app->win->renderer, app->win->status_fonts, text, x + pad,
              app->win->status_rect.y + px(app, 4) + m.baseline, color, x, right);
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

// Screen recording. Idle: a record button, whose menu starts one (unless the settings hide
// it). Recording: from the right, Stop, Pause, and the red mark with the elapsed time, which
// blinks once a second and stops the recording when clicked. Paused: Resume instead of Pause,
// and the mark in amber. While one runs they are at the bar's right end, before anything else.
static f32 record_items(App *app, f32 right, f32 min_x) {
    bool paused, lit;
    char elapsed[32];
    Color plain = g_theme.status_bar_text;
    if (!record_status(app, &paused, elapsed, sizeof elapsed, &lit)) {
        if (!app->settings.record.button || right - px(app, 28) <= min_x) return right;
        right -= px(app, 28);
        // Red, as a record button is everywhere.
        icon_item(app, right, UI_RECORD, g_theme.bad, "record-menu", "Record Screen");
        return right;
    }
    Color red = paused ? g_theme.warn : g_theme.bad;
    right -= px(app, 28);
    icon_item(app, right, UI_STOP, g_theme.bad, "record-stop", "Stop Recording");
    right -= px(app, 28);
    icon_item(app, right, paused ? UI_PLAY : UI_PAUSE, plain, "record-pause",
              paused ? "Resume Recording" : "Pause Recording");
    char text[48];
    snprintf(text, sizeof text, "%s %s", paused ? "Paused" : "REC", elapsed);
    FontMetrics m = fontset_metrics(app->win->status_fonts);
    f32 pad = px(app, 6), dot = px(app, 8);
    f32 w = ceilf(text_width(app->win->status_fonts, str_from_cstr(text))) + dot + 3 * pad;
    f32 x = right - w - px(app, 2);
    RectF s = app->win->status_rect;
    add_item(app, x, w, "record-stop", paused ? "Paused: Stop Recording" : "Stop Recording");
    // A tinted pill, so that it reads as a state and not as one more label.
    gfx_rect_styled(app->win->renderer, (RectF){x, s.y + px(app, 3), w, s.h - px(app, 5)},
                    color_alpha(red, 0.16f), px(app, UI_RADIUS), 0, red);
    gfx_rect_styled(app->win->renderer,
                    (RectF){x + pad, s.y + (s.h - dot) / 2 + px(app, 1), dot, dot},
                    color_alpha(red, lit ? 1.0f : 0.3f), dot / 2, 0, red);
    draw_text(app->win->renderer, app->win->status_fonts, str_from_cstr(text), x + 2 * pad + dot,
              s.y + px(app, 4) + m.baseline, red, x, x + w);
    return x - px(app, 2);
}

// How many problems of a kind, after its icon.
static f32 count_item(App *app, f32 x, UiIcon icon, Color color, u32 count) {
    FontMetrics m = fontset_metrics(app->win->status_fonts);
    char text[16];
    snprintf(text, sizeof text, "%u", count);
    ui_icon_draw(app, icon,
                 (RectF){x, app->win->status_rect.y, px(app, 20), app->win->status_rect.h}, color);
    return draw_text(app->win->renderer, app->win->status_fonts, str_from_cstr(text),
                     x + px(app, 21), app->win->status_rect.y + px(app, 4) + m.baseline,
                     g_theme.text, 0, (f32)app->win->fb_w) +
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

// The buttons of the side panels, the file tree first: the sidebar's own button goes where
// the tree is.
static const struct {
    UiIcon icon;
    SidePanel panel;
    u32 placed; // PANEL_*
    const char *action, *tip;
} k_panel_buttons[] = {
    {UI_TREE, SIDE_FILES, PANEL_FILES, "toggle-file-tree", "File Tree"},
    {UI_BRANCH, SIDE_GIT, PANEL_GIT, "toggle-git-panel", "Git Panel"},
    {UI_BUG, SIDE_DEBUG, PANEL_DEBUG, "debugger-panel", "Debugger Panel"},
    {UI_PEOPLE, SIDE_COLLAB, PANEL_COLLAB, "collab-panel", "Collab Panel"},
    {UI_SPARK, SIDE_AGENT, PANEL_AGENT, "agent-panel", "Agent Panel"},
    {UI_DATABASE, SIDE_DATABASE, PANEL_DATABASE, "database-panel", "Database Panel"},
};

static f32 panel_item(App *app, f32 x, usize i, Color plain, Color on) {
    SidePanel panel = k_panel_buttons[i].panel;
    Color color = app_side_shown(app, panel) ? on : plain;
    if (panel == SIDE_DEBUG) color = debug_icon_color(app, color);
    if (panel == SIDE_AGENT) color = agent_icon_color(app, color);
    return icon_item(app, x, k_panel_buttons[i].icon, color, k_panel_buttons[i].action,
                     k_panel_buttons[i].tip);
}

void status_bar_draw(App *app) {
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->status_fonts);
    RectF s = app->win->status_rect;
    app->win->status_count = 0;
    // Hidden by the settings or by zen mode: no icons hanging at the window's bottom edge.
    if (s.h <= 0) return;
    gfx_rect(r, s, g_theme.status_bar);
    gfx_rect(r, (RectF){s.x, s.y, s.w, ui_hair(app)}, g_theme.status_bar_border);
    ArenaMark scratch = scratch_begin(NULL);
    Tab *tab = app_active_tab(app);
    Color plain = g_theme.status_bar_text, on = g_theme.accent;

    // The panels: each button on the side of the bar its panel opens on, so that a panel at
    // the right or below has its button at the right. The Containers tab and the project
    // search open among the editors, and stay at the left.
    bool right_side[ARRAY_LEN(k_panel_buttons)];
    f32 x = s.x + px(app, 6), edge = s.x + s.w - px(app, 6);
    for (usize i = 0; i < ARRAY_LEN(k_panel_buttons); i++) {
        DockSide side = app_panel_dock(app, k_panel_buttons[i].placed);
        right_side[i] = side == DOCK_RIGHT || side == DOCK_BOTTOM;
    }
    if (!right_side[0])
        x = icon_item(app, x, UI_SIDEBAR, plain, "toggle-sidebar", "Toggle Sidebar");
    for (usize i = 0; i < ARRAY_LEN(k_panel_buttons) && !app->no_project; i++)
        if (!right_side[i]) x = panel_item(app, x, i, plain, on);
    if (!app->no_project) {
        bool graph = tab && (tab->kind == TAB_CONTAINERS || tab->kind == TAB_CONTAINER);
        x = icon_item(app, x, UI_CONTAINER, graph ? on : plain, "containers-show", "Containers");
        x = icon_item(app, x, UI_SEARCH, tab && tab->od->search_results ? on : plain,
                      "find-in-project", "Find in Project");
    }
    // From the right edge inwards, so that they read in the same order as at the left.
    for (usize i = ARRAY_LEN(k_panel_buttons); i-- > 0 && !app->no_project;) {
        if (!right_side[i]) continue;
        edge -= px(app, 28);
        panel_item(app, edge, i, plain, on);
    }
    if (right_side[0]) {
        edge -= px(app, 28);
        icon_item(app, edge, UI_SIDEBAR, plain, "toggle-sidebar", "Toggle Sidebar");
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

    // Right, from the edge inwards: a recording's controls, always there while one runs; then
    // the meters when the settings ask for them.
    f32 right = edge, top = s.y + px(app, 2);
    if (record_active(app)) right = record_items(app, right, s.x) - px(app, 4);
    f32 pill_h = fontset_metrics(app->win->status_fonts).line_height + px(app, 6);
    if (app->settings.status_meters) {
        f32 meter_right = right - px(app, 2);
        f32 meter_left = meter_draw(&app->meter, r, app->win->status_fonts, meter_right, top,
                                    app->win->scale, FRAME_BUDGET_MS);
        f32 usage_right = meter_left - px(app, 6);
        f32 usage_left =
            usage_draw(&app->usage, r, app->win->status_fonts, usage_right, top, app->win->scale);
        right = usage_left - px(app, 6);
        // Both open the performance panel; outlined under the pointer and while it is open.
        RectF pills[2] = {{meter_left, top, meter_right - meter_left, pill_h},
                          {usage_left, top, usage_right - usage_left, pill_h}};
        for (int i = 0; i < 2; i++) {
            if (pills[i].w <= 0 || app->win->status_count >= STATUS_ITEMS) continue;
            app->win->status_items[app->win->status_count++] =
                (StatusItem){pills[i], "toggle-performance", "CPU, memory and frame times"};
            bool hot = rect_contains(pills[i], app->assist.mouse_x, app->assist.mouse_y) &&
                       !app->win->picker.open && !app->win->ctx.open;
            if (hot || app->perf_open)
                gfx_rect_styled(r, pills[i], color_alpha(g_theme.panel, 0), px(app, UI_RADIUS),
                                ui_hair(app), g_theme.accent);
        }
    }
    f32 tel_left = telemetry_status_item(app, right, top, pill_h);
    if (tel_left < right) right = tel_left - px(app, 6);
    f32 min_x = x + px(app, 40);
    if (right - px(app, 28) > min_x) {
        right -= px(app, 28);
        icon_item(app, right, UI_TERMINAL, app->win->dock_visible ? on : plain, "toggle-terminal",
                  "Terminal Panel");
    }
    if (right - px(app, 28) > min_x) {
        right -= px(app, 28);
        icon_item(app, right, UI_ZEN, app->win->zen.on ? on : plain, "toggle-zen-mode", "Zen Mode");
    }
    if (!record_active(app)) right = record_items(app, right, min_x); // the button that starts one
    right = predict_item(app, right, min_x + px(app, 120));
    right = voice_item(app, right, min_x + px(app, 120));
    // A macro being recorded, in red as a recording is; a click stops it.
    if (macro_recording(app))
        right = colored_item(app, right, min_x, S("Recording macro"), g_theme.bad,
                             "macro-toggle-recording", "Stop Recording the Macro");
    char text[160];
    // Once the Containers tab has been opened: running over all, and a way back to it.
    if (containers_status_text(app, text, sizeof text))
        right = text_item(app, right, min_x, str_from_cstr(text), "containers-show", "Containers");
    if (tab &&
        (tab->kind == TAB_GRID || tab->kind == TAB_CONTAINERS || tab->kind == TAB_CONTAINER ||
         tab->kind == TAB_STATS || tab->kind == TAB_SETTINGS || tab->kind == TAB_NOTEBOOK)) {
        // The grid and the graph say what they hold in their own bars.
    } else if (tab && tab->kind != TAB_TEXT) {
        preview_status(app, tab, text, sizeof text);
        if (text[0]) right = text_item(app, right, min_x, str_from_cstr(text), NULL, NULL);
    } else if (tab) {
        const Language *lang = app_doc_language(app, tab->od);
        if (!tab->od->multi)
            right = text_item(app, right, min_x, lang ? language_name(lang) : S("plain text"),
                              "choose-language", "Change Language");
        if (!tab->od->multi && app_encoding_status(tab->od, text, sizeof text))
            right = text_item(app, right, min_x, str_from_cstr(text), "reopen-with-encoding",
                              "Reopen with Encoding");
        if (!tab->od->multi && python_status_text(app, tab->od, text, sizeof text))
            right = text_item(app, right, min_x, str_from_cstr(text), "python-choose-interpreter",
                              "Python Interpreter");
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
    // A newer Wye, in the color of good news; nothing while there is none.
    if (update_status_text(app, text, sizeof text))
        right = colored_item(app, right, min_x, str_from_cstr(text), g_theme.good, "toggle-update",
                             "What is new in it");

    // In between: the last message, the problem at the cursor, what the
    // server is doing, or just which file this is.
    Str note = str_from_cstr(app->win->status), problem = S("");
    if (!note.len) note = problem = assist_cursor_message(app, scratch.arena);
    Color color = note.len ? g_theme.text : g_theme.dim;
    if (!note.len) note = busy;
    if (!note.len && tab) {
        note = app_display_path(app, tab->od, scratch.arena);
        if (app_is_dirty(tab->od)) note = str_fmt(scratch.arena, "%.*s *", STR_ARG(note));
        Str large = large_status(app, tab->od, scratch.arena);
        if (large.len) note = str_fmt(scratch.arena, "%.*s  (%.*s)", STR_ARG(note), STR_ARG(large));
    }
    f32 pad = px(app, 6), room = right - px(app, 10) - x;
    if (note.len && room > px(app, 20)) {
        if (problem.len) {
            f32 w = MIN(ceilf(text_width(app->win->status_fonts, note)) + 2 * pad, room);
            add_item(app, x, w, "next-problem", "Next Problem");
        }
        // A message longer than the room ends in an ellipsis rather than under the next item.
        note = text_fit(scratch.arena, app->win->status_fonts, note, room - 2 * pad);
        draw_text(r, app->win->status_fonts, note, x + pad, s.y + px(app, 4) + m.baseline, color, x,
                  x + room);
    }
    scratch_end(scratch);
}

static const StatusItem *item_at(const App *app, f32 x, f32 y) {
    for (u32 i = 0; i < app->win->status_count; i++)
        if (rect_contains(app->win->status_items[i].rect, x, y)) return &app->win->status_items[i];
    return NULL;
}

// What the item under the pointer does, and its keys.
void status_bar_draw_tip(App *app) {
    const StatusItem *it = item_at(app, app->assist.mouse_x, app->assist.mouse_y);
    if (!it || app->win->ctx.open || app->win->picker.open) return;
    char keys[32], text[96];
    const char *of = !strcmp(it->action, "toggle-file-tree")   ? "focus-file-tree"
                     : !strcmp(it->action, "toggle-git-panel") ? "git-panel"
                                                               : it->action;
    menus_keys(app, of, keys, sizeof keys);
    snprintf(text, sizeof text, "%s%s%s", it->tip, keys[0] ? "  " : "", keys);
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    f32 pad = px(app, UI_PAD),
        w = ceilf(text_width(app->win->ui_fonts, str_from_cstr(text))) + 2 * pad;
    f32 h = m.line_height + px(app, 8);
    f32 x = CLAMP(it->rect.x, px(app, 4), MAX((f32)app->win->fb_w - w - px(app, 4), px(app, 4)));
    RectF box = {roundf(x), app->win->status_rect.y - h - px(app, 4), w, h};
    Color fill = g_theme.popup;
    fill.a = 1;
    gfx_rect_styled(app->win->renderer, box, fill, px(app, UI_RADIUS_CARD), ui_hair(app),
                    g_theme.popup_border);
    draw_text(app->win->renderer, app->win->ui_fonts, str_from_cstr(text), box.x + pad,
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
    zen_mouse_move(app, x, y);
    bool over = rect_contains(app->win->status_rect, x, y);
    if (over || app->win->status_hover) app->dirty = true;
    app->win->status_hover = over;
}

void act_status(App *app, int what, int b) {
    UNUSED(b);
    if (what == STATUS_SERVERS) {
        // Above its icon, wherever it was asked for.
        f32 x = px(app, 8);
        for (u32 i = 0; i < app->win->status_count; i++)
            if (!strcmp(app->win->status_items[i].action, "language-servers"))
                x = app->win->status_items[i].rect.x;
        menus_open_servers(app, x, app->win->status_rect.y);
        return;
    }
    // A panel's button hides the panel it shows.
    bool git = what == STATUS_GIT;
    bool shown = app_side_shown(app, git ? SIDE_GIT : SIDE_FILES);
    if (shown) {
        app_hide_side(app, git ? SIDE_GIT : SIDE_FILES);
    } else {
        app->win->focus = FOCUS_EDITOR; // so that these open rather than close
        app_run_action(app, git ? "git-panel" : "focus-file-tree");
    }
}

// --- performance panel ----------------------------------------------------------
//
// The meters of the status bar in full: two minutes of frame times, frames per
// second, CPU and memory, each with its scale, average and peak.

void perf_toggle(App *app) {
    app->perf_open = !app->perf_open;
    usage_parts_reset(&app->usage);
    if (app->perf_open) app->tel.open = false; // the two panels take the same place
    app->dirty = true;
}

bool perf_mouse_down(App *app, f32 x, f32 y) {
    if (!app->perf_open) return false;
    if (rect_contains(app->win->perf_rect, x, y)) return true;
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
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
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
    f32 x = draw_text(r, app->win->ui_fonts, str_from_cstr(c->title), box.x, baseline, g_theme.text,
                      box.x, box.x + box.w);
    x = draw_text(r, app->win->ui_fonts, str_from_cstr(value), x + px(app, 10), baseline, c->color,
                  box.x, box.x + box.w);
    snprintf(line, sizeof line, "average %s   peak %s", avg, top);
    f32 lw = text_width(app->win->ui_fonts, str_from_cstr(line));
    draw_text(r, app->win->ui_fonts, str_from_cstr(line), box.x + box.w - lw, baseline, g_theme.dim,
              x, box.x + box.w);
    // The plot: bars over a faint ground, scaled so the peak fits.
    RectF plot = {box.x, box.y + m.line_height + px(app, 4), box.w,
                  box.h - m.line_height - px(app, 4)};
    gfx_rect_styled(r, plot, color_alpha(g_theme.background, 0.6f), px(app, UI_RADIUS),
                    ui_hair(app), g_theme.panel_border);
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
        gfx_rect(r, (RectF){plot.x + px(app, 4), y, plot.w - px(app, 8), ui_hair(app)}, lc);
        char label[48];
        format_value(label, sizeof label, marks[i], c);
        if (i == 2) snprintf(label + strlen(label), sizeof label - strlen(label), " budget");
        // Under its line, inside the plot.
        draw_text(r, app->win->ui_fonts, str_from_cstr(label), plot.x + px(app, 8),
                  y + m.baseline + px(app, 1), i == 2 ? g_theme.warn : g_theme.dim, plot.x,
                  plot.x + plot.w);
    }
}

// The rows of "CPU by part" and "Memory by part": at most this many each.
#define PERF_PARTS 10

// A row of a breakdown: its name, a bar filled to its share of the largest, its value.
typedef struct PartRow {
    const char *name;
    bool program;   // a program Wye started, told apart by a dim note after its name
    f32 fill;       // 0..1
    char value[24]; // with "≈ " before it when it is an estimate
    Color color;
} PartRow;

// A breakdown in box: its title, a dim note at its right (the totals), then the rows, or empty
// when there are none.
static void draw_part_rows(App *app, RectF box, const char *title, const char *note,
                           const PartRow *rows, u32 n, const char *empty) {
    Renderer *r = app->win->renderer;
    FontSet *fonts = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fonts);
    f32 row_h = m.line_height + px(app, 6);
    f32 baseline = box.y + m.baseline;
    f32 tw = draw_text(r, fonts, str_from_cstr(title), box.x, baseline, g_theme.text, box.x,
                       box.x + box.w) -
             box.x;
    ArenaMark scratch = scratch_begin(NULL);
    Str fit = text_fit(scratch.arena, fonts, str_from_cstr(note), box.w - tw - px(app, 12));
    f32 lw = text_width(fonts, fit);
    draw_text(r, fonts, fit, box.x + box.w - lw, baseline, g_theme.dim, box.x, box.x + box.w);
    f32 y = box.y + m.line_height + px(app, 8);
    if (!n) {
        draw_text(r, fonts, str_from_cstr(empty), box.x, y + m.baseline, g_theme.dim, box.x,
                  box.x + box.w);
        scratch_end(scratch);
        return;
    }
    f32 value_w = 0;
    for (u32 i = 0; i < n; i++)
        value_w = MAX(value_w, ceilf(text_width(fonts, str_from_cstr(rows[i].value))));
    f32 name_w = MIN(box.w * 0.42f, px(app, 220));
    f32 bar_x = box.x + name_w + px(app, 8), bar_w = MAX(0, box.w - name_w - value_w - px(app, 16));
    f32 note_w = ceilf(text_width(fonts, S("  program")));
    for (u32 i = 0; i < n; i++, y += row_h) {
        const PartRow *row = &rows[i];
        f32 b = y + roundf((row_h - m.line_height) * 0.5f) + m.baseline;
        Str name = text_fit(scratch.arena, fonts, str_from_cstr(row->name),
                            name_w - (row->program ? note_w : 0));
        f32 after = draw_text(r, fonts, name, box.x, b, g_theme.text, box.x, box.x + name_w);
        if (row->program)
            draw_text(r, fonts, S("  program"), after, b, g_theme.dim, box.x, box.x + name_w);
        f32 bh = roundf(row_h * 0.45f), by = y + roundf((row_h - bh) * 0.5f);
        Color ground = color_alpha(g_theme.background, 0.6f);
        gfx_rect_styled(r, (RectF){bar_x, by, bar_w, bh}, ground, px(app, UI_RADIUS_MARK), 0,
                        ground);
        f32 fill = MAX(1, roundf(bar_w * CLAMP(row->fill, 0, 1)));
        gfx_rect_styled(r, (RectF){bar_x, by, fill, bh}, row->color, px(app, UI_RADIUS_MARK), 0,
                        row->color);
        f32 vw = text_width(fonts, str_from_cstr(row->value));
        draw_text(r, fonts, str_from_cstr(row->value), box.x + box.w - vw, b, g_theme.dim, box.x,
                  box.x + box.w);
    }
    scratch_end(scratch);
}

// Who used the processor over the last two seconds: the parts of Wye and the programs it
// started, the largest first, each with a bar on the scale of the largest (or of one core).
static void draw_cpu_parts(App *app, RectF box) {
    const UsageMeter *u = &app->usage;
    PartRow rows[PERF_PARTS];
    u32 n = 0;
    f32 full = u->share_count ? MAX(100, u->shares[0].percent) : 100;
    for (u32 i = 0; i < u->share_count && n < PERF_PARTS; i++) {
        const CpuShare *s = &u->shares[i];
        if (s->percent < 0.1f) break; // sorted: the rest are smaller
        PartRow *row = &rows[n++];
        *row = (PartRow){.name = s->name,
                         .program = s->group == CPU_PROCESS,
                         .fill = s->percent / full,
                         .color = s->group == CPU_PROCESS ? g_theme.syn_type : g_theme.accent};
        snprintf(row->value, sizeof row->value, s->percent < 10 ? "%.1f%%" : "%.0f%%",
                 (double)s->percent);
    }
    char note[96];
    snprintf(note, sizeof note, "Wye %.0f%%   programs %.0f%%", (double)u->wye_percent,
             (double)u->processes_percent);
    draw_part_rows(app, box, "CPU by part", note, rows, n,
                   u->parts_count > 1 ? "Nothing busy." : "Measuring\xe2\x80\xa6");
}

// Sizes as the Memory chart writes them: kilobytes, megabytes, gigabytes.
static void format_bytes(char *out, usize cap, u64 bytes) {
    f64 mb = (f64)bytes / (1024.0 * 1024.0);
    if (mb >= 1024)
        snprintf(out, cap, "%.2f GB", mb / 1024);
    else if (mb >= 10)
        snprintf(out, cap, "%.0f MB", mb);
    else if (mb >= 1)
        snprintf(out, cap, "%.1f MB", mb);
    else
        snprintf(out, cap, "%.0f KB", (f64)bytes / 1024);
}

// What holds the memory now: the parts of Wye, mostly estimated, what its footprint holds
// beyond them as "Other", and the programs it started, measured.
static void draw_memory_parts(App *app, RectF box) {
    const UsageMeter *u = &app->usage;
    PartRow rows[PERF_PARTS];
    u32 n = 0;
    u64 full = u->memory_count ? MAX(1, u->memory_parts[0].bytes) : 1;
    for (u32 i = 0; i < u->memory_count && n < PERF_PARTS; i++) {
        const MemoryPart *p = &u->memory_parts[i];
        PartRow *row = &rows[n++];
        *row = (PartRow){.name = p->name,
                         .program = p->group == MEMORY_PROCESS,
                         .fill = (f32)((f64)p->bytes / (f64)full),
                         .color = p->group == MEMORY_PROCESS ? g_theme.syn_type : g_theme.accent};
        char size[20];
        format_bytes(size, sizeof size, p->bytes);
        snprintf(row->value, sizeof row->value, "%s%s", p->estimated ? "\xe2\x89\x88 " : "", size);
    }
    char wye[20], programs[20], note[96];
    format_bytes(wye, sizeof wye, u->last_memory);
    format_bytes(programs, sizeof programs, u->memory_programs);
    snprintf(note, sizeof note, "Wye %s   programs %s", wye, programs);
    draw_part_rows(app, box, "Memory by part", note, rows, n, "Measuring\xe2\x80\xa6");
}

void perf_sample_memory(App *app) {
    UsageMeter *u = &app->usage;
    MemoryPart parts[MEMORY_PARTS_MAX];
    u32 n = 0;
    // Wye's own, each counted from what it holds: an estimate, but for the syntax trees, whose
    // allocations are counted.
    u64 docs = 0, images = 0, fonts = 0;
    for (usize i = 0; i < app->docs.len; i++) docs += buf_memory(app->docs.items[i]->doc->buf);
    for (usize i = 0; i < app->images.len; i++) {
        const Image *im = app->images.items[i];
        if (im->state == IMAGE_READY) images += (u64)im->w * (u64)im->h * 4;
    }
    // The glyph atlases, once each however many sets draw into them: an image in memory and its
    // copy on the graphics card.
    FontSet *sets[] = {app->win->fonts,      app->win->ui_fonts,     app->win->tab_fonts,
                       app->win->tree_fonts, app->win->status_fonts, app->win->term_fonts};
    const u8 *seen[ARRAY_LEN(sets)];
    u32 seen_count = 0;
    for (u32 i = 0; i < ARRAY_LEN(sets); i++) {
        if (!sets[i]) continue;
        int w, h, y0, y1;
        const u8 *atlas = fontset_atlas(sets[i], &w, &h, &y0, &y1);
        bool again = false;
        for (u32 k = 0; k < seen_count && !again; k++) again = seen[k] == atlas;
        if (!atlas || again) continue;
        seen[seen_count++] = atlas;
        fonts += (u64)w * (u64)h * 4 * 2;
    }
    const struct {
        const char *name;
        u64 bytes;
        bool estimated;
    } wye[] = {
        {"Documents", docs, true}, {"Syntax", syntax_memory(), false},
        {"Images", images, true},  {"Terminals", terminal_memory(app), true},
        {"Fonts", fonts, true},    {"Agent", agent_memory(app), true},
    };
    for (u32 i = 0; i < ARRAY_LEN(wye); i++) {
        parts[n] =
            (MemoryPart){.group = MEMORY_WYE, .bytes = wye[i].bytes, .estimated = wye[i].estimated};
        snprintf(parts[n++].name, MEMORY_NAME_MAX, "%s", wye[i].name);
    }
    // The programs it started, measured by the system.
    u->memory_programs = 0;
    for (u32 i = 0; i < u->child_count && n < MEMORY_PARTS_MAX; i++) {
        parts[n] = (MemoryPart){.group = MEMORY_PROCESS, .bytes = u->children[i].memory};
        snprintf(parts[n++].name, MEMORY_NAME_MAX, "%s", u->children[i].name);
        u->memory_programs += u->children[i].memory;
    }
    u->memory_count =
        memory_parts(parts, n, u->last_memory, u->memory_parts, ARRAY_LEN(u->memory_parts));
}

void perf_draw(App *app) {
    if (!app->perf_open) {
        app->win->perf_rect = (RectF){0};
        return;
    }
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    UsageMeter *u = &app->usage;
    f32 pad = px(app, UI_CARD_PAD), chart_h = px(app, 92), gap = px(app, 14);
    const Chart charts[] = {
        {"Frame time", "ms", u->frame_ms, u->frame_max_ms, FRAME_BUDGET_MS * 0.5f, FRAME_BUDGET_MS,
         g_theme.good, 2},
        {"Frames per second", "fps", u->fps, NULL, 60, 0, g_theme.syn_function, 0},
        {"CPU", "%", u->cpu, NULL, 100, 0, g_theme.accent, 0},
        {"Memory", "MB", u->memory, NULL, 64, 0, g_theme.syn_type, 0},
    };
    u32 count = ARRAY_LEN(charts);
    f32 w = MIN(px(app, 720), (f32)app->win->fb_w - px(app, 16));
    f32 parts_h = gap + m.line_height + px(app, 8) + PERF_PARTS * (m.line_height + px(app, 6));
    f32 h = 2 * pad + (f32)count * chart_h + (f32)(count - 1) * gap + m.line_height * 2 +
            px(app, 8) + parts_h;
    f32 x = app->win->status_rect.x + app->win->status_rect.w - px(app, 8) - w;
    f32 y = app->win->status_rect.y - px(app, 6) - h;
    if (y < px(app, 8)) y = px(app, 8);
    app->win->perf_rect = (RectF){x, y, w, h};
    Color fill = g_theme.panel;
    fill.a = 1;
    Color shadow = color_alpha(color_rgb(0), 0.25f);
    gfx_rect_styled(r, (RectF){x + px(app, 2), y + px(app, 4), w, h}, shadow,
                    px(app, UI_RADIUS_CARD), 0, shadow);
    gfx_rect_styled(r, app->win->perf_rect, fill, px(app, UI_RADIUS_CARD), ui_hair(app),
                    g_theme.panel_border);
    f32 cy = y + pad;
    draw_text(r, app->win->ui_fonts, S("Performance"), x + pad, cy + m.baseline, g_theme.text, x,
              x + w);
    char note[96];
    snprintf(note, sizeof note, "the last %.0f s, every %.1f s", USAGE_HISTORY * USAGE_PERIOD_S,
             USAGE_PERIOD_S);
    f32 nw = text_width(app->win->ui_fonts, str_from_cstr(note));
    draw_text(r, app->win->ui_fonts, str_from_cstr(note), x + w - pad - nw, cy + m.baseline,
              g_theme.dim, x, x + w);
    cy += m.line_height + px(app, 8);
    for (u32 i = 0; i < count; i++) {
        draw_chart(app, &charts[i], (RectF){x + pad, cy, w - 2 * pad, chart_h});
        cy += chart_h + gap;
    }
    // The time axis, under the last chart.
    cy -= gap - px(app, 4);
    char ago[32];
    snprintf(ago, sizeof ago, "%.0f s ago", USAGE_HISTORY * USAGE_PERIOD_S);
    draw_text(r, app->win->ui_fonts, str_from_cstr(ago), x + pad, cy + m.baseline, g_theme.dim, x,
              x + w);
    f32 now_w = text_width(app->win->ui_fonts, S("now"));
    draw_text(r, app->win->ui_fonts, S("now"), x + w - pad - now_w, cy + m.baseline, g_theme.dim, x,
              x + w);
    cy += m.line_height + gap;
    // The two breakdowns side by side.
    f32 col_gap = px(app, 24), col_w = floorf((w - 2 * pad - col_gap) * 0.5f);
    draw_cpu_parts(app, (RectF){x + pad, cy, col_w, parts_h - gap});
    draw_memory_parts(app, (RectF){x + w - pad - col_w, cy, col_w, parts_h - gap});
}
