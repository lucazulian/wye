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
    ui_icon_draw(app, icon, (RectF){x, app->status_rect.y, w, app->status_rect.h},
                 color);
    return x + w + px(app, 2);
}

// Text that ends at `right`; returns where it starts.
static f32 text_item(App *app, f32 right, f32 min_x, Str text, const char *action,
                     const char *tip) {
    FontMetrics m = fontset_metrics(app->ui_fonts);
    f32 pad = px(app, 6), w = ceilf(text_width(app->ui_fonts, text)) + 2 * pad, x = right - w;
    if (x < min_x) return right; // no room in a narrow window
    if (action) add_item(app, x, w, action, tip);
    draw_text(app->renderer, app->ui_fonts, text, x + pad,
              app->status_rect.y + px(app, 4) + m.baseline, g_theme.inlay, x, right);
    return x;
}

// How many problems of a kind, after its icon.
static f32 count_item(App *app, f32 x, UiIcon icon, Color color, u32 count) {
    FontMetrics m = fontset_metrics(app->ui_fonts);
    char text[16];
    snprintf(text, sizeof text, "%u", count);
    ui_icon_draw(app, icon,
                 (RectF){x, app->status_rect.y, px(app, 20), app->status_rect.h},
                 color);
    return draw_text(app->renderer, app->ui_fonts, str_from_cstr(text), x + px(app, 21),
                     app->status_rect.y + px(app, 4) + m.baseline, g_theme.text, 0,
                     (f32)app->fb_w) +
           px(app, 6);
}

void status_bar_draw(App *app) {
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->ui_fonts);
    RectF s = app->status_rect;
    app->status_count = 0;
    gfx_rect(r, s, g_theme.panel);
    gfx_rect(r, (RectF){s.x, s.y, s.w, MAX(1, px(app, 1))}, g_theme.gutter_line);
    ArenaMark scratch = scratch_begin(NULL);
    Tab *tab = app_active_tab(app);
    Color plain = g_theme.inlay, on = g_theme.accent;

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
        x = icon_item(app, x, UI_SPARK, app_side_shown(app, SIDE_AGENT) ? on : plain,
                      "agent-panel", "Agent Panel");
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
        if (errors) x = count_item(app, x, UI_ERROR, g_theme.bad, errors);
        if (warnings) x = count_item(app, x, UI_WARNING, g_theme.warn, warnings);
        if (!errors && !warnings) {
            ui_icon_draw(app, UI_CHECK, (RectF){x, s.y, px(app, 26), s.h}, plain);
            x += px(app, 26);
        }
        it->rect.w = x - start;
        x += px(app, 4);
    }

    // Right, from the edge inwards.
    f32 right = meter_draw(&app->meter, r, app->ui_fonts, s.x + s.w - px(app, 8), s.y + px(app, 2),
                           app->scale, FRAME_BUDGET_MS) -
                px(app, 6);
    f32 min_x = x + px(app, 40);
    if (right - px(app, 28) > min_x) {
        right -= px(app, 28);
        icon_item(app, right, UI_TERMINAL, app->dock_visible ? on : plain, "toggle-terminal",
                  "Terminal Panel");
    }
    char text[160];
    if (tab && tab->kind != TAB_TEXT) {
        preview_status(app, tab, text, sizeof text);
        if (text[0]) right = text_item(app, right, min_x, str_from_cstr(text), NULL, NULL);
    } else if (tab) {
        const Language *lang = app_doc_language(app, tab->od);
        if (!tab->od->multi)
            right = text_item(app, right, min_x, lang ? language_name(lang) : S("plain text"),
                              "choose-language", "Change Language");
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
            f32 w = MIN(ceilf(text_width(app->ui_fonts, note)) + 2 * pad, room);
            add_item(app, x, w, "next-problem", "Next Problem");
        }
        draw_text(r, app->ui_fonts, note, x + pad, s.y + px(app, 4) + m.baseline, color, x, x + room);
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
    Color fill = g_theme.panel;
    fill.a = 1;
    gfx_rect_styled(app->renderer, box, fill, px(app, 5), MAX(1, px(app, 1)), g_theme.panel_border);
    draw_text(app->renderer, app->ui_fonts, str_from_cstr(text), box.x + pad,
              box.y + px(app, 4) + m.baseline, g_theme.text, box.x, box.x + w);
}

void status_bar_click(App *app, f32 x, f32 y) {
    const StatusItem *it = item_at(app, x, y);
    if (it) app_run_action(app, it->action);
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
