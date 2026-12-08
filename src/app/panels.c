// Everything around the text views: layout of the window, tab bars, the file
// tree, the picker, the find bar and the status bar.
#include "app/app.h"

#include "base/arena.h"

#include <math.h>
#include <stdio.h>

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

static f32 row_height(const App *app) {
    return fontset_metrics(app->fonts).line_height + px(app, 4);
}

static Str base_name(Str path) {
    usize slash = STR_NPOS;
    for (usize i = 0; i < path.len; i++)
        if (path.ptr[i] == '/') slash = i;
    return slash == STR_NPOS ? path : str_sub(path, slash + 1, path.len);
}

// --- layout -------------------------------------------------------------------

static void layout_pane(App *app, Pane *p, RectF rect) {
    p->rect = rect;
    if (p->split) {
        f32 gap = MAX(1, px(app, 1));
        if (p->dir == UI_ROW) {
            f32 w = roundf((rect.w - gap) * p->ratio);
            p->divider = (RectF){rect.x + w, rect.y, gap, rect.h};
            layout_pane(app, p->a, (RectF){rect.x, rect.y, w, rect.h});
            layout_pane(app, p->b, (RectF){rect.x + w + gap, rect.y, rect.w - w - gap, rect.h});
        } else {
            f32 h = roundf((rect.h - gap) * p->ratio);
            p->divider = (RectF){rect.x, rect.y + h, rect.w, gap};
            layout_pane(app, p->a, (RectF){rect.x, rect.y, rect.w, h});
            layout_pane(app, p->b, (RectF){rect.x, rect.y + h + gap, rect.w, rect.h - h - gap});
        }
        return;
    }
    f32 bar = row_height(app) + px(app, 4);
    p->tabbar = (RectF){rect.x, rect.y, rect.w, MIN(bar, rect.h)};
    p->content = (RectF){rect.x, rect.y + p->tabbar.h, rect.w, MAX(rect.h - p->tabbar.h, 0)};
}

void panels_layout(App *app) {
    FontMetrics m = fontset_metrics(app->fonts);
    UiLayout *l = &app->layout;
    f32 sidebar =
        app->sidebar_visible ? CLAMP(app->sidebar_w, px(app, 120), (f32)app->fb_w * 0.6f) : 0;
    ui_layout_begin(l, (RectF){0, 0, (f32)app->fb_w, (f32)app->fb_h});
    ui_open(l, (UiStyle){UI_COLUMN, UI_GROW(1), UI_GROW(1), 0, 0});
    ui_open(l, (UiStyle){UI_ROW, UI_GROW(1), UI_GROW(1), 0, 0});
    u32 side = ui_leaf(l, (UiStyle){UI_COLUMN, UI_PX(sidebar), UI_GROW(1), 0, 0});
    u32 panes = ui_leaf(l, (UiStyle){UI_COLUMN, UI_GROW(1), UI_GROW(1), 0, 0});
    ui_close(l);
    u32 status = ui_leaf(l, (UiStyle){UI_ROW, UI_GROW(1), UI_PX(m.line_height + px(app, 8)), 0, 0});
    ui_close(l);
    ui_layout_end(l);
    app->sidebar_rect = ui_rect(l, side);
    app->panes_rect = ui_rect(l, panes);
    app->status_rect = ui_rect(l, status);
    layout_pane(app, app->root_pane, app->panes_rect);
}

Pane *pane_at(Pane *p, f32 x, f32 y) {
    if (!rect_contains(p->rect, x, y)) return NULL;
    if (!p->split) return p;
    Pane *hit = pane_at(p->a, x, y);
    return hit ? hit : pane_at(p->b, x, y);
}

static Pane *divider_at(const App *app, Pane *p, f32 x, f32 y) {
    if (!p->split) return NULL;
    f32 slop = px(app, 4);
    RectF grab = {p->divider.x - slop, p->divider.y - slop, p->divider.w + 2 * slop,
                  p->divider.h + 2 * slop};
    if (rect_contains(grab, x, y)) return p;
    Pane *hit = divider_at(app, p->a, x, y);
    return hit ? hit : divider_at(app, p->b, x, y);
}

// --- tab bar ------------------------------------------------------------------

static void draw_tabbar(App *app, Pane *p) {
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->fonts);
    gfx_rect(r, p->tabbar, g_theme.tab_inactive);
    array_clear(&p->tab_rects);
    f32 pad = px(app, 10), close_w = px(app, 18);
    f32 x = p->tabbar.x;
    f32 baseline = p->tabbar.y + roundf((p->tabbar.h - m.line_height) * 0.5f) + m.baseline;
    gfx_clip(r, &p->tabbar);
    ArenaMark scratch = scratch_begin(NULL);
    for (usize i = 0; i < p->tabs.len; i++) {
        Tab *t = p->tabs.items[i];
        Str name = base_name(app_display_path(app, t->od, scratch.arena));
        bool dirty = doc_is_dirty(t->od->doc);
        f32 w = pad + ceilf(text_width(app->fonts, name)) + px(app, 8) + close_w + px(app, 4);
        RectF rect = {x, p->tabbar.y, w, p->tabbar.h};
        array_push(&p->tab_rects, rect);
        bool active = i == p->active;
        if (active) {
            gfx_rect(r, rect, g_theme.tab_active);
            // The focused pane's active tab carries the accent.
            if (p == app->active_pane)
                gfx_rect(r, (RectF){x, p->tabbar.y, w, MAX(2, px(app, 2))}, g_theme.accent);
        }
        Color color = t->od->conflict || t->od->missing ? g_theme.warn
                      : active                          ? g_theme.text
                                                        : g_theme.dim;
        draw_text(r, app->fonts, name, x + pad, baseline, color, x, x + w);
        // A dot for unsaved changes, a cross to close otherwise.
        f32 cx = x + w - close_w - px(app, 2);
        if (dirty) {
            f32 d = px(app, 7);
            gfx_rect_styled(
                r, (RectF){cx + (close_w - d) * 0.5f, p->tabbar.y + (p->tabbar.h - d) * 0.5f, d, d},
                color, d * 0.5f, 0, color);
        } else {
            draw_text(r, app->fonts, S("x"), cx + px(app, 5), baseline, g_theme.dim, x, x + w);
        }
        gfx_rect(r, (RectF){x + w - 1, p->tabbar.y, MAX(1, px(app, 1)), p->tabbar.h},
                 g_theme.gutter_line);
        x += w;
    }
    scratch_end(scratch);
    gfx_clip(r, NULL);
    gfx_rect(r,
             (RectF){p->tabbar.x, p->tabbar.y + p->tabbar.h - 1, p->tabbar.w, MAX(1, px(app, 1))},
             g_theme.gutter_line);
}

static void draw_pane(App *app, Pane *p) {
    Renderer *r = app->renderer;
    if (p->split) {
        draw_pane(app, p->a);
        draw_pane(app, p->b);
        gfx_rect(r, p->divider, g_theme.panel_border);
        return;
    }
    draw_tabbar(app, p);
    if (p->tabs.len == 0) {
        FontMetrics m = fontset_metrics(app->fonts);
        draw_text(r, app->fonts, S("No file open. Cmd+P finds a file, Cmd+N starts a new one."),
                  p->content.x + px(app, 24), p->content.y + px(app, 24) + m.baseline, g_theme.dim,
                  p->content.x, p->content.x + p->content.w);
        return;
    }
    Tab *t = p->tabs.items[p->active];
    t->view.lsp = t->od->lsp;
    t->view.tokens = t->od->tokens;
    t->view.token_count = t->od->token_count;
    t->view.focused = p == app->active_pane && app->focus == FOCUS_EDITOR;
    gfx_clip(r, &p->content);
    eview_draw(&t->view, r, app->fonts, app->scale, app->now_ns);
    gfx_clip(r, NULL);
}

// --- file tree ----------------------------------------------------------------

static void draw_sidebar(App *app) {
    if (!app->sidebar_visible) return;
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->fonts);
    RectF rect = app->sidebar_rect;
    FileTree *t = &app->tree;
    gfx_rect(r, rect, g_theme.sidebar);
    gfx_rect(r, (RectF){rect.x + rect.w - 1, rect.y, MAX(1, px(app, 1)), rect.h},
             g_theme.panel_border);
    f32 rh = row_height(app);
    f32 pad = px(app, 10);
    // Header: the project's name.
    const char *name = strrchr(app->root, '/');
    Str title = str_from_cstr(name && name[1] ? name + 1 : app->root);
    f32 head_h = rh + px(app, 6);
    draw_text(r, app->fonts, title, rect.x + pad,
              rect.y + roundf((head_h - m.line_height) * 0.5f) + m.baseline, g_theme.text, rect.x,
              rect.x + rect.w - pad);
    t->rect = (RectF){rect.x, rect.y + head_h, rect.w - 1, rect.h - head_h};
    t->row_h = rh;
    tree_rows(app);
    if (!app->project) {
        draw_text(r, app->fonts, app->no_project ? S("no folder open") : S("scanning..."),
                  rect.x + pad, t->rect.y + m.baseline, g_theme.dim, rect.x, rect.x + rect.w);
        return;
    }
    f64 max_scroll = MAX((f64)t->rows.len * rh - t->rect.h, 0);
    // Keep the selection in view when the keyboard moves it.
    if (app->focus == FOCUS_TREE) {
        f64 y = (f64)t->selected * rh;
        if (y < t->scroll) t->scroll = y;
        if (y + rh > t->scroll + t->rect.h) t->scroll = y + rh - t->rect.h;
    }
    t->scroll = CLAMP(t->scroll, 0, max_scroll);
    gfx_clip(r, &t->rect);
    u32 first = (u32)(t->scroll / rh);
    Tab *active = app_active_tab(app);
    ArenaMark scratch = scratch_begin(NULL);
    Str active_path = active ? app_display_path(app, active->od, scratch.arena) : S("");
    for (u32 row = first; row < t->rows.len; row++) {
        f32 y = t->rect.y + (f32)row * rh - (f32)floor(t->scroll);
        if (y > t->rect.y + t->rect.h) break;
        const ProjectEntry *e = &app->project->entries[t->rows.items[row]];
        bool open_file = !e->is_dir && str_eq(e->path, active_path);
        if (row == t->selected && app->focus == FOCUS_TREE && !t->at_root)
            gfx_rect(r, (RectF){rect.x, y, rect.w - 1, rh}, g_theme.selection);
        else if (open_file)
            gfx_rect(r, (RectF){rect.x, y, rect.w - 1, rh}, g_theme.line_highlight);
        f32 x = rect.x + pad + (f32)e->depth * m.space_width * 2;
        f32 baseline = y + roundf((rh - m.line_height) * 0.5f) + m.baseline;
        if (e->is_dir) {
            bool open = map_get(&t->expanded, str_hash(e->path), NULL);
            draw_text(r, app->fonts, open ? S("v") : S(">"), x, baseline, g_theme.dim, rect.x,
                      rect.x + rect.w);
        }
        draw_text(r, app->fonts, e->name, x + m.space_width * 2, baseline,
                  e->is_dir || open_file ? g_theme.text : g_theme.dim, rect.x, rect.x + rect.w - 2);
    }
    scratch_end(scratch);
    gfx_clip(r, NULL);
}

// --- picker -------------------------------------------------------------------

#define PICKER_ROWS 12

static void draw_picker(App *app) {
    Picker *p = &app->picker;
    if (!p->open) return;
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->fonts);
    f32 pad = px(app, 10);
    f32 rh = row_height(app) + px(app, 2);
    f32 field_h = m.line_height + px(app, 10);
    u32 shown = MIN((u32)p->items.len, PICKER_ROWS);
    bool has_field = p->kind != PICK_CHOICE;
    f32 w = MIN(px(app, 640), (f32)app->fb_w - 4 * pad);
    f32 h = pad + m.line_height + px(app, 6) + (has_field ? field_h + px(app, 8) : 0) +
            (f32)shown * rh + pad;
    f32 x = roundf(((f32)app->fb_w - w) * 0.5f), y = px(app, 60);
    p->rect = (RectF){x, y, w, h};
    p->row_h = rh;
    // Dim what is behind, so it is clear where the keyboard goes.
    gfx_rect(r, (RectF){0, 0, (f32)app->fb_w, (f32)app->fb_h}, (Color){0, 0, 0, 0.25f});
    gfx_rect_styled(r, p->rect, g_theme.panel, px(app, 8), MAX(1, px(app, 1)),
                    g_theme.panel_border);
    f32 cy = y + pad;
    draw_text(r, app->fonts, str_from_cstr(p->title), x + pad, cy + m.baseline, g_theme.dim, x,
              x + w - pad);
    cy += m.line_height + px(app, 6);
    if (has_field) {
        field_draw(r, app->fonts, p->query, (RectF){x + pad, cy, w - 2 * pad, field_h},
                   app->focus == FOCUS_PICKER, S(""), app->now_ns);
        cy += field_h + px(app, 8);
    }
    p->list = (RectF){x, cy, w, (f32)shown * rh};
    if (p->selected < p->first_visible) p->first_visible = p->selected;
    if (p->selected >= p->first_visible + PICKER_ROWS)
        p->first_visible = p->selected + 1 - PICKER_ROWS;
    for (u32 i = 0; i < shown; i++) {
        u32 idx = p->first_visible + i;
        if (idx >= p->items.len) break;
        const PickItem *item = &p->items.items[idx];
        f32 ry = cy + (f32)i * rh;
        if (idx == p->selected)
            gfx_rect_styled(r, (RectF){x + px(app, 4), ry, w - px(app, 8), rh}, g_theme.selection,
                            px(app, 4), 0, g_theme.selection);
        f32 baseline = ry + roundf((rh - m.line_height) * 0.5f) + m.baseline;
        Str detail = str_from_cstr(item->detail);
        f32 detail_w = ceilf(text_width(app->fonts, detail));
        draw_text(r, app->fonts, str_from_cstr(item->label), x + pad + px(app, 4), baseline,
                  g_theme.text, x, x + w - 2 * pad - detail_w);
        if (detail.len)
            draw_text(r, app->fonts, detail, x + w - pad - px(app, 4) - detail_w, baseline,
                      g_theme.dim, x, x + w);
    }
    if (p->items.len == 0 && p->kind != PICK_INPUT && has_field)
        draw_text(r, app->fonts, S("no matches"), x + pad + px(app, 4),
                  cy - px(app, 4) + m.baseline, g_theme.dim, x, x + w);
}

// --- find bar and status ------------------------------------------------------

static void draw_find_bar(App *app) {
    FindBar *f = &app->find;
    Tab *tab = app_active_tab(app);
    if (!f->open || !tab) return;
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->fonts);
    RectF area = app->active_pane->content;
    f32 pad = px(app, 8);
    f32 field_h = m.line_height + px(app, 8);
    f32 w = MIN(px(app, 520), area.w - 4 * pad);
    if (w < px(app, 160)) return;
    f32 h = 2 * field_h + 3 * pad;
    f32 x = area.x + area.w - w - px(app, 22), y = area.y + pad;
    gfx_rect_styled(r, (RectF){x, y, w, h}, g_theme.panel, px(app, 6), MAX(1, px(app, 1)),
                    g_theme.panel_border);
    char info[96];
    u32 count = editor_find_count(tab->ed);
    i32 current = editor_find_current(tab->ed);
    if (f->error)
        snprintf(info, sizeof info, "%s", f->error);
    else if (current >= 0)
        snprintf(info, sizeof info, "%d/%u", current + 1, count);
    else
        snprintf(info, sizeof info, "%u found", count);
    char flags[32];
    snprintf(flags, sizeof flags, "%s %s %s", (f->flags & FIND_CASE) ? "Aa" : "aa",
             (f->flags & FIND_WORD) ? "[w]" : " w ", (f->flags & FIND_REGEX) ? ".*" : "  ");
    f32 info_w = roundf(m.space_width * 22);
    RectF q = {x + pad, y + pad, w - 3 * pad - info_w, field_h};
    RectF rp = {x + pad, y + 2 * pad + field_h, q.w, field_h};
    field_draw(r, app->fonts, f->query, q, app->focus == FOCUS_FIND, S("Find"), app->now_ns);
    field_draw(r, app->fonts, f->replace, rp, app->focus == FOCUS_REPLACE, S("Replace"),
               app->now_ns);
    f32 tx = q.x + q.w + pad;
    draw_text(r, app->fonts, str_from_cstr(info), tx, q.y + px(app, 4) + m.baseline,
              f->error ? g_theme.bad : g_theme.dim, tx, x + w - pad);
    draw_text(r, app->fonts, str_from_cstr(flags), tx, rp.y + px(app, 4) + m.baseline, g_theme.dim,
              tx, x + w - pad);
}

static void draw_status(App *app) {
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->fonts);
    RectF s = app->status_rect;
    gfx_rect(r, s, g_theme.panel);
    gfx_rect(r, (RectF){s.x, s.y, s.w, MAX(1, px(app, 1))}, g_theme.gutter_line);
    f32 baseline = s.y + px(app, 4) + m.baseline;
    char left[640] = "";
    Tab *tab = app_active_tab(app);
    ArenaMark scratch = scratch_begin(NULL);
    if (tab) {
        const Rope *rope = buf_text(tab->od->doc->buf);
        TextPoint p = rope_offset_to_point(rope, sel_head(editor_primary(tab->ed)));
        u32 sels = editor_sel_count(tab->ed);
        char cursors[32] = "";
        if (sels > 1) snprintf(cursors, sizeof cursors, "  %u cursors", sels);
        Str path = app_display_path(app, tab->od, scratch.arena);
        const Language *lang = syntax_language(tab->od->syntax);
        Str lang_name = lang ? language_name(lang) : S("plain text");
        // The language server: what it is doing, and what it found.
        char server[160] = "";
        if (tab->od->lsp) {
            u32 errors, warnings;
            lsp_diagnostic_counts(tab->od->lsp, &errors, &warnings);
            Str state = lsp_doc_status(tab->od->lsp, scratch.arena);
            int n =
                snprintf(server, sizeof server, "[%.*s]  ", (int)MIN(state.len, 120), state.ptr);
            if (errors || warnings)
                snprintf(server + n, sizeof server - (usize)n, "%uE %uW  ", errors, warnings);
        }
        Str note =
            app->status[0] ? str_from_cstr(app->status) : assist_cursor_message(app, scratch.arena);
        snprintf(left, sizeof left, "%.*s%s   Ln %u, Col %u%s   %.*s  %s%s%.*s", STR_ARG(path),
                 doc_is_dirty(tab->od->doc) ? " *" : "", p.row + 1, p.col + 1, cursors,
                 STR_ARG(lang_name), tab->view.wrap ? "wrap  " : "", server, STR_ARG(note));
    } else {
        snprintf(left, sizeof left, "%s", app->status);
    }
    scratch_end(scratch);
    f32 meter_right = s.x + s.w - px(app, 8);
    draw_text(r, app->fonts, str_from_cstr(left), s.x + px(app, 10), baseline, g_theme.dim, 0,
              meter_right - px(app, 330));
    meter_draw(&app->meter, r, app->fonts, meter_right, s.y + px(app, 2), app->scale,
               FRAME_BUDGET_MS);
}

void panels_draw(App *app) {
    draw_pane(app, app->root_pane);
    draw_sidebar(app);
    draw_find_bar(app);
    draw_status(app);
    assist_draw(app);
    menus_draw(app);
    draw_picker(app);
}

// --- mouse --------------------------------------------------------------------

bool panels_mouse_down(App *app, const Event *ev) {
    f32 x = ev->x, y = ev->y;
    Picker *p = &app->picker;
    if (p->open) {
        // A click on a row picks it; a click outside closes the picker.
        if (rect_contains(p->list, x, y)) {
            u32 row = p->first_visible + (u32)((y - p->list.y) / p->row_h);
            if (row < p->items.len) {
                p->selected = row;
                picker_accept(app);
            }
        } else if (!rect_contains(p->rect, x, y)) {
            picker_close(app);
        }
        return true;
    }
    if (rect_contains(app->status_rect, x, y)) return true;
    f32 slop = px(app, 4);
    if (app->sidebar_visible) {
        f32 edge = app->sidebar_rect.x + app->sidebar_rect.w;
        if (fabsf(x - edge) <= slop) {
            app->drag_sidebar = true;
            return true;
        }
        if (rect_contains(app->sidebar_rect, x, y)) {
            FileTree *t = &app->tree;
            app->focus = FOCUS_TREE;
            if (rect_contains(t->rect, x, y)) {
                u32 row = (u32)(((f64)(y - t->rect.y) + t->scroll) / t->row_h);
                if (row < t->rows.len) tree_activate(app, row);
            }
            return true;
        }
    }
    Pane *divider = divider_at(app, app->root_pane, x, y);
    if (divider) {
        app->drag_divider = divider;
        return true;
    }
    Pane *pane = pane_at(app->root_pane, x, y);
    if (!pane) return true;
    if (rect_contains(pane->tabbar, x, y)) {
        for (usize i = 0; i < pane->tab_rects.len; i++) {
            RectF tr = pane->tab_rects.items[i];
            if (!rect_contains(tr, x, y)) continue;
            // The right end of a tab is its close button; so is a middle click.
            bool close = ev->button == 2 || x > tr.x + tr.w - px(app, 22);
            if (close)
                app_close_tab(app, pane, (u32)i, false);
            else
                app_activate(app, pane, (u32)i);
            app->focus = app->picker.open ? FOCUS_PICKER : FOCUS_EDITOR;
            return true;
        }
        app_activate(app, pane, pane->active);
        return true;
    }
    return false;
}
