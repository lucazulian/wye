// Everything around the text views: layout of the window, tab bars, the file
// tree, the picker, the find bar and the status bar.
#include "app/app.h"
#include "app/icon.h"

#include "base/arena.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static f32 row_height(const App *app) {
    return fontset_metrics(app->win->ui_fonts).line_height + px(app, g_look.row_padding);
}

// How far the tree scrolls, from its rows and its height when last drawn.
static f64 tree_max_scroll(const FileTree *t) {
    return MAX((f64)t->rows.len * t->row_h - t->rect.h, 0);
}

static f32 tree_row_height(const App *app) {
    return fontset_metrics(app->win->tree_fonts).line_height + px(app, g_look.row_padding);
}

// The room the sizes take at the right of the tree, with the gap that parts them from the
// names: 0 when they are not shown, or when the panel is too narrow to show names as well.
static f32 tree_sizes_width(App *app, f32 pad) {
    if (!tree_sizes_shown(app)) return 0;
    f32 w = text_width(app->win->tree_fonts, S("1023 MB")) + 2 * pad;
    return w * 2 <= app->win->tree.rect.w ? w : 0;
}

// How far the tree scrolls sideways: its widest row, measured again only when the rows, the
// font, the scale or the indent change, against the panel's width.
static f64 tree_max_scroll_x(App *app, f32 indent, f32 pad) {
    FileTree *t = &app->win->tree;
    FontSet *fonts = app->win->tree_fonts;
    union {
        f32 f[3];
        u32 u[3];
    } k = {{indent, fontset_metrics(fonts).line_height, app->win->scale}};
    u64 key =
        hash_u64(t->rows_stamp ^ ((u64)k.u[0] << 32 | k.u[1]) ^ ((u64)k.u[2] << 17) ^
                 (u64)app->settings.file_icons ^ ((u64)(tree_sizes_width(app, pad) > 0) << 1)) |
        1;
    if (key != t->content_key) {
        t->content_key = key;
        f32 widest = 0, icon = app->settings.file_icons ? file_icon_width(app) : 0;
        if (!icon) icon = digit_width(fonts) * 2;
        ArenaMark scratch = scratch_begin(NULL);
        for (u32 row = 0; row < t->rows.len; row++) {
            const ProjectEntry *e = &app->project->entries[t->rows.items[row]];
            u32 depth = row < t->row_depth.len ? t->row_depth.items[row] : e->depth;
            f32 w = (f32)depth * indent + icon +
                    text_width(fonts, tree_row_name(app, row, scratch.arena));
            widest = MAX(widest, w);
        }
        scratch_end(scratch);
        // Names end where the sizes start: the column is room they do not have.
        t->content_w = widest + 2 * pad + tree_sizes_width(app, pad);
    }
    return MAX((f64)t->content_w - t->rect.w, 0);
}

// The lines between panes and around the docks; "ui": { "border_width": 0 } hides them.
// The worst problem the language servers report in a file of the tree, or in the files of a
// folder: LSP_ERROR, LSP_WARNING, or 0 for none that "file_tree": { "diagnostics" } marks.
static u32 tree_problem(const App *app, const ProjectEntry *e, const LspProblem *problems, u32 n) {
    u32 worst = 0, level = app->settings.tree_diagnostics;
    Str root = str_from_cstr(app->root);
    for (u32 i = 0; i < n && worst != LSP_ERROR; i++) {
        Str path = problems[i].path;
        u32 severity = problems[i].severity;
        if (severity > LSP_WARNING || (severity == LSP_WARNING && level != TREE_DIAG_ALL)) continue;
        if (path.len <= root.len + 1 || !str_starts_with(path, root) || path.ptr[root.len] != '/')
            continue;
        path = str_sub(path, root.len + 1, path.len);
        bool in = e->is_dir ? path.len > e->path.len && str_starts_with(path, e->path) &&
                                  path.ptr[e->path.len] == '/'
                            : str_eq(path, e->path);
        if (in && (!worst || severity < worst)) worst = severity;
    }
    return worst;
}

static u32 tree_problems_of(App *app, Arena *arena, LspProblem **out) {
    *out = NULL;
    if (!app->lsp || app->settings.tree_diagnostics == TREE_DIAG_OFF) return 0;
    return lsp_problems(app->lsp, arena, out);
}

Str tree_problems_text(App *app, Arena *arena) {
    const FileTree *t = &app->win->tree;
    LspProblem *problems;
    u32 n = tree_problems_of(app, arena, &problems);
    Str text = S("");
    for (u32 row = 0; n && app->project && row < t->rows.len; row++) {
        const ProjectEntry *e = &app->project->entries[t->rows.items[row]];
        u32 worst = tree_problem(app, e, problems, n);
        if (worst)
            text = str_fmt(arena, "%.*s%s%.*s:%s", STR_ARG(text), text.len ? " " : "",
                           STR_ARG(e->path), worst == LSP_ERROR ? "error" : "warning");
    }
    return text;
}

static f32 border(const App *app) {
    f32 w = app->settings.border_width;
    return w > 0 ? MAX(1, px(app, w)) : 0;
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
        f32 gap = border(app);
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
    f32 bar = zen_tab_bar_shown(app) ? fontset_metrics(app->win->tab_fonts).line_height +
                                           px(app, g_look.row_padding) + px(app, 4)
                                     : 0;
    p->tabbar = (RectF){rect.x, rect.y, rect.w, MIN(bar, rect.h)};
    p->content = (RectF){rect.x, rect.y + p->tabbar.h, rect.w, MAX(rect.h - p->tabbar.h, 0)};
    // In zen mode the text, and the bars above it, stand in a column in the middle.
    p->content = zen_text_rect(app, p, p->content);
    p->header = (RectF){0};
    p->crumbs = (RectF){0};
    Tab *shown = p->tabs.len ? p->tabs.items[MIN(p->active, (u32)p->tabs.len - 1)] : NULL;
    if (shown && shown->od->search_results) {
        f32 h = MIN(project_find_height(app), p->content.h);
        p->header = (RectF){p->content.x, p->content.y, p->content.w, h};
        p->content.y += h;
        p->content.h -= h;
    } else if (app->settings.breadcrumbs && p != app->win->dock && shown &&
               shown->kind == TAB_TEXT && !shown->od->multi) {
        f32 h = MIN(crumbs_height(app), p->content.h);
        p->crumbs = (RectF){p->content.x, p->content.y, p->content.w, h};
        p->content.y += h;
        p->content.h -= h;
    }
}

// A dock shows a panel that belongs to it: after the settings moved panels
// about, it falls back to the first one it holds. False when it holds none.
static bool dock_fix_side(App *app, SideDock *d) {
    if (app_side_dock(app, d->side) == d) return true;
    for (u32 p = 0; p < SIDE_COUNT; p++) {
        if (app_side_dock(app, (SidePanel)p) == d) {
            d->side = (SidePanel)p;
            return true;
        }
    }
    return false;
}

static bool dock_across(const App *app, const SideDock *d) {
    u32 side = (u32)(d - app->win->docks) + 1;
    return side == DOCK_TOP || side == DOCK_BOTTOM;
}

// The size a dock gets, 0 when hidden.
static f32 dock_size(App *app, SideDock *d) {
    if (!d->visible || !dock_fix_side(app, d)) return 0;
    if (dock_across(app, d)) return CLAMP(d->size, px(app, 80), (f32)app->win->fb_h * 0.6f);
    return CLAMP(d->size, px(app, 120), (f32)app->win->fb_w * 0.6f);
}

// The terminals beside the editors, on the side the settings give them.
static void layout_dock(App *app, RectF *all) {
    if (!app->win->dock_visible) {
        app->win->dock->rect = (RectF){0};
        return;
    }
    f32 gap = border(app), min = px(app, 80);
    DockSide side = app_panel_dock(app, PANEL_TERMINAL);
    bool across = side == DOCK_TOP || side == DOCK_BOTTOM;
    f32 room = across ? all->h : all->w;
    f32 n = CLAMP(roundf(app->win->dock_h), min, MAX(room - min, min));
    RectF r = *all;
    switch (side) {
    case DOCK_TOP:
        r.h = n;
        all->y += n + gap;
        all->h -= n + gap;
        break;
    case DOCK_LEFT:
        r.w = n;
        all->x += n + gap;
        all->w -= n + gap;
        break;
    case DOCK_RIGHT:
        r.x += all->w - n;
        r.w = n;
        all->w -= n + gap;
        break;
    default:
        r.y += all->h - n;
        r.h = n;
        all->h -= n + gap;
    }
    layout_pane(app, app->win->dock, r);
}

// The line between the terminals and the editors, which drags; none while they are not both shown.
static RectF dock_edge(const App *app) {
    if (!app->win->dock_visible || app->win->zoom.pane) return (RectF){0};
    RectF d = app->win->dock->rect;
    f32 gap = border(app);
    switch (app_panel_dock(app, PANEL_TERMINAL)) {
    case DOCK_TOP:
        return (RectF){d.x, d.y + d.h, d.w, gap};
    case DOCK_LEFT:
        return (RectF){d.x + d.w, d.y, gap, d.h};
    case DOCK_RIGHT:
        return (RectF){d.x - gap, d.y, gap, d.h};
    default:
        return (RectF){d.x, d.y - gap, d.w, gap};
    }
}

// Whether x, y is on the line between the terminals and the editors, or `slop` from it.
static bool on_dock_edge(const App *app, f32 x, f32 y, f32 slop) {
    RectF e = dock_edge(app);
    return e.w > 0 && e.h > 0 &&
           rect_contains((RectF){e.x - slop, e.y - slop, e.w + 2 * slop, e.h + 2 * slop}, x, y);
}

// The zoomed pane, after ending a zoom that no longer holds: another pane took the focus, the
// pane was split, or a dock was shown or hidden.
static Pane *zoomed_pane(App *app) {
    AppWindow *w = app->win;
    Pane *p = w->zoom.pane;
    if (!p) return NULL;
    bool holds = p == w->active_pane && !p->split && w->dock_visible == w->zoom.terminal;
    for (u32 i = 0; i < SIDE_DOCKS; i++) holds = holds && w->docks[i].visible == w->zoom.docks[i];
    if (!holds) {
        w->zoom.pane = NULL;
        app->dirty = true;
    }
    return w->zoom.pane;
}

f32 status_bar_height(const App *app) {
    return fontset_metrics(app->win->status_fonts).line_height + px(app, 8);
}

void panels_layout(App *app) {
    UiLayout *l = &app->win->layout;
    Pane *zoomed = zoomed_pane(app);
    f32 size[SIDE_DOCKS];
    for (u32 i = 0; i < SIDE_DOCKS; i++) size[i] = zoomed ? 0 : dock_size(app, &app->win->docks[i]);
    // The docks at the left and the right take the whole height; those above
    // and below go between them.
    f32 buttons = 0;
    f32 title_h = px(app, window_titlebar_height(app->win->window, &buttons));
    app->win->title_inset = px(app, buttons);
    ui_layout_begin(l, (RectF){0, 0, (f32)app->win->fb_w, (f32)app->win->fb_h});
    ui_open(l, (UiStyle){UI_COLUMN, UI_GROW(1), UI_GROW(1), 0, 0});
    u32 title = ui_leaf(l, (UiStyle){UI_ROW, UI_GROW(1), UI_PX(title_h), 0, 0});
    ui_open(l, (UiStyle){UI_ROW, UI_GROW(1), UI_GROW(1), 0, 0});
    u32 leaf[SIDE_DOCKS];
    leaf[DOCK_LEFT - 1] =
        ui_leaf(l, (UiStyle){UI_COLUMN, UI_PX(size[DOCK_LEFT - 1]), UI_GROW(1), 0, 0});
    ui_open(l, (UiStyle){UI_COLUMN, UI_GROW(1), UI_GROW(1), 0, 0});
    leaf[DOCK_TOP - 1] = ui_leaf(l, (UiStyle){UI_ROW, UI_GROW(1), UI_PX(size[DOCK_TOP - 1]), 0, 0});
    u32 panes = ui_leaf(l, (UiStyle){UI_COLUMN, UI_GROW(1), UI_GROW(1), 0, 0});
    leaf[DOCK_BOTTOM - 1] =
        ui_leaf(l, (UiStyle){UI_ROW, UI_GROW(1), UI_PX(size[DOCK_BOTTOM - 1]), 0, 0});
    ui_close(l);
    leaf[DOCK_RIGHT - 1] =
        ui_leaf(l, (UiStyle){UI_COLUMN, UI_PX(size[DOCK_RIGHT - 1]), UI_GROW(1), 0, 0});
    ui_close(l);
    f32 status_h = zen_status_bar_shown(app) ? status_bar_height(app) : 0;
    u32 status = ui_leaf(l, (UiStyle){UI_ROW, UI_GROW(1), UI_PX(status_h), 0, 0});
    ui_close(l);
    ui_layout_end(l);
    for (u32 i = 0; i < SIDE_DOCKS; i++)
        app->win->docks[i].rect = size[i] > 0 ? ui_rect(l, leaf[i]) : (RectF){0};
    app->win->panes_rect = ui_rect(l, panes);
    app->win->status_rect = ui_rect(l, status);
    // Hidden by zen mode, it comes back over the text while the pointer is at the bottom.
    if (status_h == 0 && app->win->zen.reveal) {
        f32 h = status_bar_height(app);
        app->win->status_rect = (RectF){0, (f32)app->win->fb_h - h, (f32)app->win->fb_w, h};
    }
    app->win->title_rect = title_h > 0 ? ui_rect(l, title) : (RectF){0};
    RectF all = app->win->panes_rect;
    if (zoomed) {
        // The other panes keep their tabs, with no room.
        layout_pane(app, app->win->root_pane, (RectF){0});
        layout_pane(app, app->win->dock, (RectF){0});
        layout_pane(app, zoomed, all);
        return;
    }
    layout_dock(app, &all);
    layout_pane(app, app->win->root_pane, all);
}

Pane *app_pane_at(App *app, f32 x, f32 y) {
    Pane *zoomed = app->win->zoom.pane;
    if (zoomed) return rect_contains(zoomed->rect, x, y) ? zoomed : NULL;
    if (app->win->dock_visible && rect_contains(app->win->dock->rect, x, y)) return app->win->dock;
    return pane_at(app->win->root_pane, x, y);
}

Pane *pane_at(Pane *p, f32 x, f32 y) {
    if (!rect_contains(p->rect, x, y)) return NULL;
    if (!p->split) return p;
    Pane *hit = pane_at(p->a, x, y);
    return hit ? hit : pane_at(p->b, x, y);
}

static Pane *divider_at(const App *app, Pane *p, f32 x, f32 y) {
    // A split with no room, under a zoomed pane, has no line to drag.
    if (!p->split || p->rect.w <= 0) return NULL;
    f32 slop = px(app, 4);
    RectF grab = {p->divider.x - slop, p->divider.y - slop, p->divider.w + 2 * slop,
                  p->divider.h + 2 * slop};
    if (rect_contains(grab, x, y)) return p;
    Pane *hit = divider_at(app, p->a, x, y);
    return hit ? hit : divider_at(app, p->b, x, y);
}

// --- tab bar ------------------------------------------------------------------

const char *const k_tab_bar_actions[TAB_BAR_BUTTONS] = {"go-back", "go-forward", "new-file",
                                                        "split-right", "toggle-zoom"};

// The zoom button's four corners: at the edges of a square to zoom, near its middle to go back.
static void draw_zoom_corners(App *app, f32 cx, f32 cy, bool zoomed, f32 thick, Color c) {
    Renderer *r = app->win->renderer;
    f32 half = roundf(px(app, 6)), arm = roundf(px(app, 4));
    f32 at = zoomed ? roundf(px(app, 2)) : half;
    for (int corner = 0; corner < 4; corner++) {
        f32 sx = corner & 1 ? 1.0f : -1.0f, sy = corner & 2 ? 1.0f : -1.0f;
        // The vertex, and arms that point along the square's edges, or away from its middle.
        f32 vx = cx + sx * at, vy = cy + sy * at;
        f32 ax = zoomed ? sx : -sx, ay = zoomed ? sy : -sy;
        f32 hx = ax > 0 ? vx : vx - arm, vy0 = ay > 0 ? vy : vy - arm;
        gfx_rect(r, (RectF){hx, vy - thick * 0.5f, arm, thick}, c);
        gfx_rect(r, (RectF){vx - thick * 0.5f, vy0, thick, arm}, c);
    }
}

// A button of the tab bar, drawn with bars so that it is the same whatever the font: an arrow
// back or forward, a plus, two panes side by side, the corners of zoom.
static void draw_bar_button(App *app, RectF box, int which) {
    Renderer *r = app->win->renderer;
    bool hover = rect_contains(box, app->assist.mouse_x, app->assist.mouse_y) &&
                 !app->win->ctx.open && !app->win->picker.open;
    if (hover)
        gfx_rect_styled(
            r,
            (RectF){box.x + px(app, 2), box.y + px(app, 4), box.w - px(app, 4), box.h - px(app, 8)},
            g_theme.line_highlight, px(app, UI_RADIUS), 0, g_theme.line_highlight);
    Color c = hover ? g_theme.text : g_theme.dim;
    f32 thick = MAX(1, roundf(px(app, 1.5f)));
    f32 cx = roundf(box.x + box.w * 0.5f), cy = roundf(box.y + box.h * 0.5f);
    if (which < 2) {
        // The head of an arrow and its shaft.
        i32 n = (i32)MAX(roundf(px(app, 4)), 2);
        f32 len = roundf(px(app, 11)), tip = which == 0 ? cx - len * 0.5f : cx + len * 0.5f;
        f32 dir = which == 0 ? 1.0f : -1.0f;
        gfx_rect(r, (RectF){cx - len * 0.5f, cy - thick * 0.5f, len, thick}, c);
        for (i32 i = 0; i <= n; i++) {
            f32 hx = which == 0 ? tip + (f32)i * dir : tip + (f32)i * dir - thick + 1;
            gfx_rect(r, (RectF){hx, cy - thick * 0.5f - (f32)i, thick, thick}, c);
            gfx_rect(r, (RectF){hx, cy - thick * 0.5f + (f32)i, thick, thick}, c);
        }
    } else if (which == 2) {
        f32 len = roundf(px(app, 10));
        gfx_rect(r, (RectF){cx - len * 0.5f, cy - thick * 0.5f, len, thick}, c);
        gfx_rect(r, (RectF){cx - thick * 0.5f, cy - len * 0.5f, thick, len}, c);
    } else if (which == 4) {
        draw_zoom_corners(app, cx, cy, app->win->zoom.pane != NULL, thick, c);
    } else {
        f32 w = roundf(px(app, 13)), h = roundf(px(app, 11));
        gfx_rect_styled(r, (RectF){cx - w * 0.5f, cy - h * 0.5f, w, h}, (Color){0},
                        px(app, UI_RADIUS_MARK), thick, c);
        gfx_rect(r, (RectF){cx - thick * 0.5f, cy - h * 0.5f, thick, h}, c);
    }
}

static void draw_tabbar(App *app, Pane *p) {
    Renderer *r = app->win->renderer;
    FontSet *fonts = app->win->tab_fonts;
    FontMetrics m = fontset_metrics(fonts);
    const Settings *set = &app->settings;
    gfx_rect(r, p->tabbar, g_theme.tab_bar);
    array_clear(&p->tab_rects);
    f32 pad = px(app, UI_PANEL_PAD), close_w = px(app, 18);
    f32 x = p->tabbar.x;
    f32 baseline = p->tabbar.y + roundf((p->tabbar.h - m.line_height) * 0.5f) + m.baseline;
    // A Markdown file can be switched between its text and how it reads.
    Tab *shown = p->tabs.len ? p->tabs.items[MIN(p->active, (u32)p->tabs.len - 1)] : NULL;
    f32 button = shown && preview_available_for(shown) ? px(app, 34) : 0;
    p->preview_button =
        (RectF){p->tabbar.x + p->tabbar.w - button, p->tabbar.y, button, p->tabbar.h};
    // The dock's terminals: + at the right for one more.
    f32 plus = p == app->win->dock ? px(app, 30) : 0;
    p->new_button =
        (RectF){p->tabbar.x + p->tabbar.w - button - plus, p->tabbar.y, plus, p->tabbar.h};
    if (plus > 0) {
        bool hover = rect_contains(p->new_button, app->assist.mouse_x, app->assist.mouse_y);
        if (hover)
            gfx_rect_styled(r,
                            (RectF){p->new_button.x + px(app, 3), p->tabbar.y + px(app, 4),
                                    plus - px(app, 6), p->tabbar.h - px(app, 8)},
                            g_theme.line_highlight, px(app, UI_RADIUS), 0, g_theme.line_highlight);
        // Drawn with bars: the same at every size, whatever the font.
        f32 len = roundf(px(app, 10)), thick = MAX(1, roundf(px(app, 1.5f)));
        f32 cx = roundf(p->new_button.x + plus * 0.5f),
            cy = roundf(p->tabbar.y + p->tabbar.h * 0.5f);
        Color c = hover ? g_theme.text : g_theme.dim;
        gfx_rect(r, (RectF){cx - len * 0.5f, cy - thick * 0.5f, len, thick}, c);
        gfx_rect(r, (RectF){cx - thick * 0.5f, cy - len * 0.5f, thick, len}, c);
    }
    app_hint(app, p->preview_button, "markdown-preview");
    app_hint(app, p->new_button, "new-terminal");
    // An editor pane with tabs: back and forward before them, new file and split after.
    bool editors = p != app->win->dock && p->tabs.len > 0 && p->tabbar.h > 0;
    f32 bw = px(app, 28), nav = editors && set->tab_nav_buttons ? 2 * bw + px(app, 4) : 0;
    f32 more = editors && set->tab_bar_buttons ? 3 * bw + px(app, 4) : 0;
    // A pane too narrow for them keeps its tabs.
    if (p->tabbar.w < nav + more + button + px(app, 160)) nav = more = 0;
    for (int i = 0; i < TAB_BAR_BUTTONS; i++) {
        bool left = i < 2;
        f32 bx = left ? p->tabbar.x + px(app, 2) + (f32)i * bw
                      : p->tabbar.x + p->tabbar.w - button - more + (f32)(i - 2) * bw;
        p->bar_button[i] =
            (left ? nav : more) > 0 ? (RectF){bx, p->tabbar.y, bw, p->tabbar.h} : (RectF){0};
        if (p->bar_button[i].w <= 0) continue;
        draw_bar_button(app, p->bar_button[i], i);
        app_hint(app, p->bar_button[i], k_tab_bar_actions[i]);
    }
    if (nav > 0)
        gfx_rect(r,
                 (RectF){p->tabbar.x + nav - ui_hair(app), p->tabbar.y, ui_hair(app), p->tabbar.h},
                 g_theme.tab_border);
    x += nav;
    RectF room = {p->tabbar.x + nav, p->tabbar.y, p->tabbar.w - nav - button - plus - more,
                  p->tabbar.h};
    if (button > 0) {
        bool hover = rect_contains(p->preview_button, app->assist.mouse_x, app->assist.mouse_y);
        preview_icon_draw(app, shown->kind == TAB_TEXT, p->preview_button,
                          hover ? g_theme.accent : g_theme.text);
    }
    gfx_clip(r, &room);
    ArenaMark scratch = scratch_begin(NULL);
    a11y_group(app, S("tabs"), A11Y_TAB_LIST, S("Tabs"), room);
    for (usize i = 0; i < p->tabs.len; i++) {
        Tab *t = p->tabs.items[i];
        Str name = base_name(app_display_path(app, t->od, scratch.arena));
        if (preview_is_shown(t)) name = str_concat(scratch.arena, S("Preview "), name);
        // A grid or a SQL file of a data source carries its colour, and says PROD.
        Color source_color;
        bool production = false;
        bool colored = database_tab_color(app, t, &source_color, &production);
        if (production) name = str_concat(scratch.arena, S("PROD "), name);
        bool dirty = app_is_dirty(t->od);
        f32 icon = app->settings.tab_icons ? file_icon_width(app) : 0;
        f32 w = pad + icon + ceilf(text_width(fonts, name)) + px(app, 8) + close_w + px(app, 4);
        RectF rect = {x, p->tabbar.y, w, p->tabbar.h};
        array_push(&p->tab_rects, rect);
        bool active = i == p->active;
        A11yNode *node = a11y_node(app, S(""), A11Y_TAB, name, rect);
        if (node) {
            node->actions = A11Y_PRESS | A11Y_SHOW_MENU;
            node->index = (u32)i + 1;
            node->count = (u32)p->tabs.len;
            if (active) node->state |= A11Y_SELECTED;
            node->description = a11y_str(a11y_tree(app), dirty       ? S("modified")
                                                         : t->pinned ? S("pinned")
                                                                     : S(""));
        }
        bool hover = rect_contains(rect, app->assist.mouse_x, app->assist.mouse_y);
        gfx_rect(r, rect, active ? g_theme.tab_active : g_theme.tab_inactive);
        // The focused pane's active tab carries the accent.
        if (active && p == app->win->active_pane && set->tab_indicator != TAB_INDICATOR_NONE) {
            f32 h = MAX(2, px(app, 2));
            f32 y = set->tab_indicator == TAB_INDICATOR_BOTTOM ? p->tabbar.y + p->tabbar.h - h
                                                               : p->tabbar.y;
            gfx_rect(r, (RectF){x, y, w, h}, g_theme.tab_indicator);
        }
        Color color = t->od->conflict || t->od->missing ? g_theme.warn
                      : active                          ? g_theme.tab_active_text
                                                        : g_theme.tab_inactive_text;
        Color name_color = color;
        if (set->tab_git_status && t->od->path && !t->od->conflict && !t->od->missing)
            name_color = git_tree_color(app, str_from_cstr(t->od->path), false, color);
        // "close_position": "left" puts the cross, the dot and the pin before the name.
        bool close_left = set->tab_close_position == TAB_CLOSE_LEFT;
        f32 lead = close_left ? close_w : 0;
        if (icon > 0)
            file_icon_draw(app, app_display_path(app, t->od, scratch.arena), false, false,
                           x + lead + pad, p->tabbar.y, p->tabbar.h, color);
        // A preview that was edited is one to keep.
        if (t->preview && dirty) t->preview = false;
        draw_text_styled(r, fonts, name, x + lead + pad + icon, baseline, name_color, x, x + w,
                         t->preview ? FONT_ITALIC : FONT_REGULAR);
        if (colored)
            gfx_rect(r,
                     (RectF){x, p->tabbar.y + p->tabbar.h - MAX(2, px(app, 2)) - 1, w - 1,
                             MAX(2, px(app, 2))},
                     source_color);
        // A dot for unsaved changes, a cross to close otherwise. The pointer on a
        // tab with unsaved changes turns its dot into the cross.
        f32 cx = close_left ? x + px(app, 2) : x + w - close_w - px(app, 2);
        bool cross = set->tab_close_button == TAB_CLOSE_ALWAYS ||
                     (set->tab_close_button == TAB_CLOSE_HOVER && hover);
        if (t->pinned) {
            ui_icon_draw(app, UI_PIN, (RectF){cx, p->tabbar.y, close_w, p->tabbar.h}, color);
        } else if (dirty && !(hover && set->tab_close_button != TAB_CLOSE_HIDDEN)) {
            f32 d = px(app, 7);
            gfx_rect_styled(
                r, (RectF){cx + (close_w - d) * 0.5f, p->tabbar.y + (p->tabbar.h - d) * 0.5f, d, d},
                color, d * 0.5f, 0, color);
        } else if (cross || dirty) {
            // A square behind the cross while the pointer is on it, as for the + of the dock.
            f32 side = MIN(close_w, p->tabbar.h - px(app, 8));
            RectF box = {roundf(cx + (close_w - side) * 0.5f),
                         roundf(p->tabbar.y + (p->tabbar.h - side) * 0.5f), side, side};
            bool on = rect_contains(box, app->assist.mouse_x, app->assist.mouse_y);
            Color shade = color_alpha(g_theme.dim, 0.2f);
            if (on) gfx_rect_styled(r, box, shade, px(app, UI_RADIUS), 0, shade);
            draw_cross(r, box.x + side * 0.5f, box.y + side * 0.5f, px(app, 3.5f), px(app, 1),
                       on || active ? g_theme.tab_active_text : g_theme.tab_inactive_text);
        }
        gfx_rect(r, (RectF){x + w - 1, p->tabbar.y, ui_hair(app), p->tabbar.h}, g_theme.tab_border);
        x += w;
    }
    a11y_group_end(app);
    scratch_end(scratch);
    gfx_clip(r, NULL);
    // The line under the bar stops at the active tab, which opens onto its text.
    f32 line_y = p->tabbar.y + p->tabbar.h - 1, line_h = ui_hair(app);
    RectF open = p->active < p->tab_rects.len ? p->tab_rects.items[p->active] : (RectF){0};
    f32 open_l = CLAMP(open.x, room.x, room.x + room.w),
        open_r = CLAMP(open.x + open.w - 1, room.x, room.x + room.w);
    if (open_r <= open_l) open_l = open_r = p->tabbar.x;
    gfx_rect(r, (RectF){p->tabbar.x, line_y, open_l - p->tabbar.x, line_h}, g_theme.tab_border);
    gfx_rect(r, (RectF){open_r, line_y, p->tabbar.x + p->tabbar.w - open_r, line_h},
             g_theme.tab_border);
}

// "active_pane_modifiers": a line around the focused pane and the others faded, once the
// editors are split or the terminals are open beside them.
static void draw_pane_modifiers(App *app, Pane *p) {
    const Settings *s = &app->settings;
    bool several = !app->win->zoom.pane && (app->win->root_pane->split || app->win->dock_visible);
    if (!several || p->split) return;
    if (p == app->win->active_pane && s->active_pane_border > 0)
        gfx_rect_styled(app->win->renderer, p->rect, (Color){0}, 0,
                        MAX(1, px(app, s->active_pane_border)), g_theme.pane_focused_border);
    if (p != app->win->active_pane && s->inactive_pane_opacity < 1)
        gfx_rect(app->win->renderer, p->rect,
                 color_alpha(g_theme.background, 1 - s->inactive_pane_opacity));
}

static void draw_pane(App *app, Pane *p);

// Wye's logo for the empty pane, kept in the atlas and made again when the atlas or the scale
// changes; drawn faint, as the pane only waits.
static AtlasGlyph empty_logo(App *app, f32 size) {
    struct EmptyLogo {
        AtlasGlyph logo;
        u32 generation;
        f32 made_at;
    } *kept = app_font_part(app, FONT_PART_LOGO, sizeof *kept, NULL);
    if (kept->logo.w && kept->generation == fontset_atlas_generation(app->win->fonts) &&
        kept->made_at == size)
        return kept->logo;
    int n = (int)size;
    u8 *rgba = malloc((usize)n * (usize)n * 4);
    ASSERT(rgba);
    icon_render(rgba, n);
    // The atlas is premultiplied; the alpha is lowered first, so the logo stays in the back.
    for (int i = 0; i < n * n; i++) {
        u8 a = (u8)(rgba[i * 4 + 3] * 0.45f);
        rgba[i * 4 + 3] = a;
        for (int c = 0; c < 3; c++) rgba[i * 4 + c] = (u8)(rgba[i * 4 + c] * a / 255);
    }
    kept->logo = fontset_add_image(app->win->fonts, rgba, n, n);
    free(rgba);
    kept->generation = fontset_atlas_generation(app->win->fonts);
    kept->made_at = size;
    return kept->logo;
}

// A path that fits in room: whole, or with its first folders given up for "…/", since its end
// says most. Cut at the end as a last resort.
static Str path_fit(Arena *arena, FontSet *fonts, Str path, f32 room) {
    if (text_width(fonts, path) <= room) return path;
    for (usize i = 1; i < path.len; i++) {
        if (path.ptr[i - 1] != '/') continue;
        Str tail = str_concat(arena, S("\xe2\x80\xa6/"), str_sub(path, i, path.len));
        if (text_width(fonts, tail) <= room) return tail;
    }
    return text_fit(arena, fonts, path, room);
}

// A folder as a person writes it: ~ for the home folder.
static Str home_short(Arena *arena, const char *path) {
    const char *home = getenv("HOME");
    usize n = home ? strlen(home) : 0;
    if (n > 1 && !strncmp(path, home, n) && (path[n] == '/' || !path[n]))
        return str_fmt(arena, "~%s", path + n);
    return str_from_cstr(path);
}

// A pane with no tab, in its middle: the logo, what starts something with its keys,
// and the projects opened lately. Each row can be clicked. What does not fit is left out,
// the recent projects first, then the logo.
static void draw_empty_pane(App *app, Pane *p) {
    static const struct {
        const char *label, *action;
    } k_hints[] = {
        {"Find a File", "find-file"},
        {"New File", "new-file"},
        {"Open a File", "open-file"},
        {"Find in Project", "find-in-project"},
        {"New Agent Thread", "agent-new-thread"},
        {"Terminal", "toggle-terminal"},
        {"Command Palette", "command-palette"},
    };
    enum { RECENT_MAX = 5 };
    _Static_assert(ARRAY_LEN(k_hints) + RECENT_MAX <= ARRAY_LEN(p->hints), "room for every row");
    RectF area = p->content;
    Renderer *r = app->win->renderer;
    FontSet *fonts = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fonts);
    ArenaMark scratch = scratch_begin(NULL);
    char keys[ARRAY_LEN(k_hints)][32];
    f32 label_w = 0, keys_w = 0, gap = px(app, 32), row_h = m.line_height + px(app, 10);
    f32 pad = px(app, UI_PANEL_PAD);
    for (usize i = 0; i < ARRAY_LEN(k_hints); i++) {
        menus_keys(app, k_hints[i].action, keys[i], sizeof keys[i]);
        label_w = MAX(label_w, ceilf(text_width(fonts, str_from_cstr(k_hints[i].label))));
        keys_w = MAX(keys_w, ceilf(text_width(fonts, str_from_cstr(keys[i]))));
    }
    // The recent projects, but the one open.
    const char *recent[RECENT_MAX];
    u32 recents = 0;
    for (usize i = 0; i < app->recent.len && recents < RECENT_MAX; i++)
        if (strcmp(app->recent.items[i], app->root) != 0) recent[recents++] = app->recent.items[i];
    f32 w = MAX(label_w + gap + keys_w, px(app, 300));
    f32 logo_size = px(app, 64), logo_h = logo_size + px(app, 28);
    f32 section = px(app, 18), head_h = m.line_height + px(app, 6);
    f32 actions_h = row_h * (f32)ARRAY_LEN(k_hints);
    f32 recent_h = recents ? section + head_h + row_h * (f32)recents : 0;
    f32 room = area.h - px(app, 32);
    if (w + 2 * pad > area.w - px(app, 32) || actions_h > room) {
        scratch_end(scratch);
        return;
    }
    if (actions_h + recent_h > room) recents = 0, recent_h = 0;
    bool logo = actions_h + recent_h + logo_h <= room;
    f32 h = actions_h + recent_h + (logo ? logo_h : 0);
    f32 x = roundf(area.x + (area.w - w) * 0.5f);
    // A little above the middle, where the eye falls first.
    f32 y = roundf(area.y + (area.h - h) * 0.42f);
    if (logo) {
        AtlasGlyph g = empty_logo(app, logo_size);
        if (g.w)
            gfx_glyph(r, roundf(area.x + (area.w - g.w) * 0.5f), y, g.w, g.h, g.x, g.y,
                      g_theme.text, true);
        y += logo_h;
    }
    Color shade = color_alpha(g_theme.dim, 0.15f), faint = color_alpha(g_theme.dim, 0.7f);
    for (usize i = 0; i < ARRAY_LEN(k_hints); i++, y += row_h) {
        RectF row = {x - pad, y, w + 2 * pad, row_h};
        p->hints[p->hint_count] = row;
        p->hint_project[p->hint_count] = false;
        p->hint_actions[p->hint_count++] = k_hints[i].action;
        bool hover = rect_contains(row, app->assist.mouse_x, app->assist.mouse_y);
        if (hover) gfx_rect_styled(r, row, shade, px(app, UI_RADIUS), 0, shade);
        f32 baseline = row.y + roundf((row_h - m.line_height) * 0.5f) + m.baseline;
        draw_text(r, fonts, str_from_cstr(k_hints[i].label), x, baseline,
                  hover ? g_theme.text : g_theme.dim, area.x, area.x + area.w);
        Str k = str_from_cstr(keys[i]);
        draw_text(r, fonts, k, x + w - ceilf(text_width(fonts, k)), baseline, faint, area.x,
                  area.x + area.w);
    }
    if (recents) {
        y += section;
        draw_text(r, fonts, S("Recent"), x, y + m.baseline, faint, area.x, area.x + area.w);
        y += head_h;
        for (u32 i = 0; i < recents; i++, y += row_h) {
            RectF row = {x - pad, y, w + 2 * pad, row_h};
            p->hints[p->hint_count] = row;
            p->hint_project[p->hint_count] = true;
            p->hint_actions[p->hint_count++] = recent[i];
            bool hover = rect_contains(row, app->assist.mouse_x, app->assist.mouse_y);
            if (hover) gfx_rect_styled(r, row, shade, px(app, UI_RADIUS), 0, shade);
            f32 baseline = row.y + roundf((row_h - m.line_height) * 0.5f) + m.baseline;
            // The folder's name, and where it is.
            Str path = str_from_cstr(recent[i]);
            usize slash = path.len;
            while (slash > 0 && path.ptr[slash - 1] != '/') slash--;
            Str name = str_sub(path, slash, path.len);
            f32 name_w = ceilf(text_width(fonts, name));
            draw_text(r, fonts, name, x, baseline, hover ? g_theme.text : g_theme.dim, area.x,
                      area.x + area.w);
            Str where = path_fit(scratch.arena, fonts, home_short(scratch.arena, recent[i]),
                                 w - name_w - gap);
            draw_text(r, fonts, where, x + w - ceilf(text_width(fonts, where)), baseline, faint,
                      area.x, area.x + area.w);
        }
    }
    scratch_end(scratch);
}

// The action of the row under (x, y) in a pane with no tab, or NULL. A recent project's row
// gives "open-project:FOLDER", in arena.
const char *pane_hint_at(const Pane *p, f32 x, f32 y, Arena *arena) {
    if (!p || p->tabs.len) return NULL;
    for (u32 i = 0; i < p->hint_count; i++) {
        if (!rect_contains(p->hints[i], x, y)) continue;
        if (!p->hint_project[i]) return p->hint_actions[i];
        return str_cstr(arena, str_fmt(arena, "open-project:%s", p->hint_actions[i]));
    }
    return NULL;
}

// The tab's name for a screen reader, as its tab says it.
static Str tab_spoken_name(App *app, Tab *t, Arena *arena) {
    return base_name(app_display_path(app, t->od, arena));
}

// What a tab other than a text editor shows, for a screen reader: a group named after it.
static void declare_tab_content(App *app, Pane *p, Tab *t) {
    if (!a11y_tree(app)) return;
    ArenaMark scratch = scratch_begin(NULL);
    A11yNode *n =
        a11y_node(app, S("content"), t->kind == TAB_TERMINAL ? A11Y_TEXT_AREA : A11Y_GROUP,
                  tab_spoken_name(app, t, scratch.arena), p->content);
    if (p == app->win->active_pane && app->win->focus == FOCUS_EDITOR) n->state |= A11Y_FOCUSED;
    n->state |= A11Y_READ_ONLY;
    scratch_end(scratch);
}

static void draw_pane_content(App *app, Pane *p) {
    Renderer *r = app->win->renderer;
    if (p->split) {
        draw_pane(app, p->a);
        draw_pane(app, p->b);
        gfx_rect(r, p->divider, g_theme.pane_divider);
        return;
    }
    draw_tabbar(app, p);
    if (p->tabs.len) {
        Tab *shown = p->tabs.items[p->active];
        if (shown->kind != TAB_TEXT || review_is(shown) || compare_is(shown))
            declare_tab_content(app, p, shown);
    }
    p->hint_count = 0;
    if (p->tabs.len == 0) {
        draw_empty_pane(app, p);
        return;
    }
    Tab *t = p->tabs.items[p->active];
    if (t->kind == TAB_TERMINAL) {
        terminal_draw(app, t, p == app->win->active_pane && app->win->focus == FOCUS_EDITOR);
        return;
    }
    if (t->kind == TAB_GRID) {
        sheet_view_draw(app, t, p->content,
                        p == app->win->active_pane && app->win->focus == FOCUS_EDITOR);
        return;
    }
    if (t->kind == TAB_CONTAINERS || t->kind == TAB_CONTAINER) {
        containers_draw(app, t, p->content,
                        p == app->win->active_pane && app->win->focus == FOCUS_EDITOR);
        return;
    }
    if (t->kind == TAB_KUBE || t->kind == TAB_KUBE_OBJECT) {
        kube_draw(app, t, p->content,
                  p == app->win->active_pane && app->win->focus == FOCUS_EDITOR);
        return;
    }
    if (t->kind == TAB_STATS) {
        stats_draw(app, t, p->content);
        return;
    }
    if (t->kind == TAB_BROWSER) {
        agent_browser_draw(app, t, p->content);
        return;
    }
    if (t->kind == TAB_SETTINGS) {
        settings_view_draw(app, t, p->content);
        return;
    }
    if (t->kind == TAB_NOTEBOOK) {
        notebook_draw(app, t, p->content,
                      p == app->win->active_pane && app->win->focus == FOCUS_EDITOR);
        return;
    }
    if (t->kind == TAB_HEX) {
        hex_view_draw(app, t, p->content,
                      p == app->win->active_pane && app->win->focus == FOCUS_EDITOR);
        return;
    }
    if (t->kind != TAB_TEXT) {
        preview_draw(app, t, p->content);
        return;
    }
    if (review_is(t)) {
        review_draw(app, t, p == app->win->active_pane);
        return;
    }
    if (compare_is(t)) {
        compare_draw(app, t, p == app->win->active_pane);
        return;
    }
    if (large_draw(app, t, p->content)) return; // still loading
    if (p->header.h > 0) project_find_draw(app, p->header);
    crumbs_draw(app, p);
    if (t->od->multi && !t->view.hooks) t->view.hooks = multi_view_hooks(app);
    t->view.lsp = t->od->lsp;
    t->view.tokens = t->od->tokens;
    t->view.token_count = t->od->token_count;
    t->view.focused = p == app->win->active_pane && app->win->focus == FOCUS_EDITOR;
    t->view.scrollbar_alpha = app_scrollbar_alpha(app, t);
    t->view.pointer_x = app->assist.mouse_x;
    t->view.pointer_y = app->assist.mouse_y;
    agent_mark_of(app, t->od, &t->view.agent);
    modal_editing_view(app, t);
    gfx_clip(r, &p->content);
    eview_draw(&t->view, r, app->win->fonts, app->win->scale, app->now_ns);
    if (a11y_tree(app)) {
        ArenaMark scratch = scratch_begin(NULL);
        a11y_editor(app, S("text"), A11Y_TEXT_AREA, tab_spoken_name(app, t, scratch.arena), t->ed,
                    &t->view, p->content, t->view.focused);
        scratch_end(scratch);
    }
    agent_label_draw(app, &t->view, p->content);
    predict_draw(app, t);
    gfx_clip(r, NULL);
    merge_draw(app, t);
}

static void draw_pane(App *app, Pane *p) {
    // Each pane of tabs is a group; a split is only the panes it holds.
    bool group = !p->split && a11y_tree(app);
    if (group) a11y_group(app, S("pane"), A11Y_GROUP, S("Pane"), p->rect);
    draw_pane_content(app, p);
    if (group) a11y_group_end(app);
    draw_pane_modifiers(app, p);
}

// --- file tree ----------------------------------------------------------------

// The part of a dock inside the line that parts it from the editors.
static RectF dock_inner(const App *app, const SideDock *d) {
    RectF r = d->rect;
    f32 b = border(app);
    switch ((u32)(d - app->win->docks) + 1) {
    case DOCK_LEFT:
        return (RectF){r.x, r.y, r.w - b, r.h};
    case DOCK_RIGHT:
        return (RectF){r.x + b, r.y, r.w - b, r.h};
    case DOCK_TOP:
        return (RectF){r.x, r.y, r.w, r.h - b};
    default:
        return (RectF){r.x, r.y + b, r.w, r.h - b};
    }
}

// The edge of a dock that drags, where it meets the editors.
static f32 dock_grab(const App *app, const SideDock *d, f32 x, f32 y) {
    RectF r = d->rect;
    switch ((u32)(d - app->win->docks) + 1) {
    case DOCK_LEFT:
        return fabsf(x - (r.x + r.w));
    case DOCK_RIGHT:
        return fabsf(x - r.x);
    case DOCK_TOP:
        return x >= r.x && x <= r.x + r.w ? fabsf(y - (r.y + r.h)) : INFINITY;
    default:
        return x >= r.x && x <= r.x + r.w ? fabsf(y - r.y) : INFINITY;
    }
}

bool app_dock_header_hover(App *app, SideDock *d, f32 x, f32 y) {
    int now = -1;
    for (u32 i = 1; i < d->tab_count; i++)
        if (rect_contains(d->tabs[i], x, y)) now = (int)i;
    bool changed = now != d->tab_hovered;
    d->tab_hovered = now;
    return changed;
}

static void declare_tree_row(App *app, u32 row, const ProjectEntry *e, RectF box) {
    A11yTree *tree = a11y_tree(app);
    if (!tree) return;
    FileTree *t = &app->win->tree;
    A11yNode *n = a11y_node(app, e->path, A11Y_TREE_ITEM, e->name, box);
    n->actions = A11Y_PRESS | A11Y_SHOW_MENU;
    n->level = (row < t->row_depth.len ? t->row_depth.items[row] : e->depth) + 1;
    n->index = row + 1;
    n->count = (u32)t->rows.len;
    if (e->is_dir) n->state |= tree_is_open(app, e) ? A11Y_EXPANDED : A11Y_COLLAPSED;
    if (row == t->selected && !t->at_root) {
        n->state |= A11Y_SELECTED;
        if (app->win->focus == FOCUS_TREE) n->state |= A11Y_FOCUSED;
    }
}

static void draw_side_dock(App *app, SideDock *d) {
    if (!d->visible || d->rect.w <= 0 || d->rect.h <= 0) return;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    RectF rect = dock_inner(app, d);
    FileTree *t = &app->win->tree;
    gfx_rect(r, d->rect, g_theme.sidebar_border);
    gfx_rect(r, rect, g_theme.sidebar);
    f32 rh = row_height(app);
    f32 pad = px(app, UI_PANEL_PAD);
    // Header: the files of the project and what git has to say about them,
    // when they are in this dock. Another panel puts its name first, and the
    // files go next to git.
    static const char *const panel_titles[SIDE_COUNT] = {
        NULL, NULL, "Debugger", "Collab", "Agent", "Extensions", "Outline", "Database"};
    const char *name = strrchr(app->root, '/');
    f32 head_h = rh + px(app, 6), hx = rect.x + pad;
    char changes[32];
    snprintf(changes, sizeof changes, app->git.status.count ? "Git %u" : "Git",
             app->git.status.count);
    Str titles[SIDE_COUNT];
    u32 tabs = 0;
    bool extra = d->side > SIDE_GIT;
    if (extra) {
        titles[tabs] = str_from_cstr(panel_titles[d->side]);
        d->tab_panel[tabs++] = d->side;
    }
    if (app_side_dock(app, SIDE_FILES) == d) {
        titles[tabs] = extra ? S("Files") : str_from_cstr(name && name[1] ? name + 1 : app->root);
        d->tab_panel[tabs++] = SIDE_FILES;
    }
    if (app_side_dock(app, SIDE_GIT) == d) {
        titles[tabs] = str_from_cstr(changes);
        d->tab_panel[tabs++] = SIDE_GIT;
    }
    // The agent's panel has a row of threads of its own: alone in its dock, its name
    // above that row would say nothing.
    if (tabs == 1 && d->side == SIDE_AGENT) {
        tabs = 0;
        head_h = 0;
    }
    d->tab_count = tabs;
    // The first tab says the project's name, or the panel's; the others are icons: the tree
    // for the files, a branch for git with the number of changed files beside it.
    f32 tab_icon = file_icon_width(app);
    f32 tab_w[SIDE_COUNT] = {0}, rest_w = 0;
    char count[16] = "";
    if (app->git.status.count) snprintf(count, sizeof count, "%u", app->git.status.count);
    for (u32 i = 1; i < tabs; i++) {
        tab_w[i] = tab_icon + px(app, 8);
        if (d->tab_panel[i] == SIDE_GIT && count[0])
            tab_w[i] += text_width(app->win->ui_fonts, str_from_cstr(count)) + px(app, 3);
        rest_w += tab_w[i];
    }
    for (u32 i = 0; i < tabs; i++) {
        bool on = d->side == d->tab_panel[i];
        f32 w = i ? tab_w[i] : rect.w - rest_w - 2 * pad;
        d->tabs[i] = (RectF){hx, rect.y, w, head_h};
        Color tone = on ? g_theme.text : g_theme.dim;
        f32 base = rect.y + roundf((head_h - m.line_height) * 0.5f) + m.baseline;
        if (i == 0) {
            draw_text(r, app->win->ui_fonts, titles[i], hx, base, tone, hx, hx + w);
        } else {
            bool hot = rect_contains(d->tabs[i], app->assist.mouse_x, app->assist.mouse_y);
            if (hot || on)
                gfx_rect_styled(r, (RectF){hx, rect.y + px(app, 3), w, head_h - px(app, 6)},
                                color_alpha(g_theme.dim, on ? 0.18f : 0.12f), px(app, UI_RADIUS), 0,
                                g_theme.sidebar);
            UiIcon icon = d->tab_panel[i] == SIDE_GIT ? UI_BRANCH : UI_TREE;
            ui_icon_draw(app, icon, (RectF){hx + px(app, 4), rect.y, tab_icon, head_h},
                         hot ? g_theme.text : tone);
            if (d->tab_panel[i] == SIDE_GIT && count[0])
                draw_text(r, app->win->ui_fonts, str_from_cstr(count),
                          hx + px(app, 4) + tab_icon + px(app, 3), base, hot ? g_theme.text : tone,
                          hx, hx + w);
        }
        static const char *const k_side_actions[SIDE_COUNT] = {
            [SIDE_FILES] = "focus-file-tree",  [SIDE_GIT] = "git-panel",
            [SIDE_AGENT] = "agent-panel",      [SIDE_DEBUG] = "debugger-panel",
            [SIDE_COLLAB] = "collab-panel",    [SIDE_OUTLINE] = "outline-panel",
            [SIDE_DATABASE] = "database-panel"};
        f32 title_w = i ? w : MIN(w, ceilf(text_width(app->win->ui_fonts, titles[i])) + px(app, 4));
        RectF title = {hx, rect.y, title_w, head_h};
        A11yNode *node =
            a11y_node(app, S(""), A11Y_TAB, str_from_cstr(app_panel_name(d->tab_panel[i])), title);
        if (node) {
            node->actions = A11Y_PRESS;
            node->value = a11y_str(a11y_tree(app), titles[i]);
            if (on) node->state |= A11Y_SELECTED;
        }
        app_hint(app, title, k_side_actions[d->tab_panel[i]]);
        hx += w;
    }
    if (d->side != SIDE_FILES) {
        RectF area = {rect.x, rect.y + head_h, rect.w, rect.h - head_h};
        switch (d->side) {
        case SIDE_GIT:
            git_panel_draw(app, area);
            break;
        case SIDE_DEBUG:
            debug_panel_draw(app, area);
            break;
        case SIDE_COLLAB:
            collab_panel_draw(app, area);
            break;
        case SIDE_AGENT:
            agent_panel_draw(app, area);
            break;
        case SIDE_OUTLINE:
            outline_panel_draw(app, area);
            break;
        case SIDE_DATABASE:
            database_panel_draw(app, area);
            break;
        default:
            ext_panel_draw(app, area);
        }
        return;
    }
    t->rect = (RectF){rect.x, rect.y + head_h, rect.w, rect.h - head_h};
    // The tree's rows in its own font, from "file_tree".
    FontSet *fonts = app->win->tree_fonts;
    m = fontset_metrics(fonts);
    rh = tree_row_height(app);
    t->row_h = rh;
    tree_rows(app);
    if (!app->project) {
        draw_text(r, fonts, app->no_project ? S("no folder open") : S("scanning..."), rect.x + pad,
                  t->rect.y + m.baseline, g_theme.dim, rect.x, rect.x + rect.w);
        return;
    }
    f64 max_scroll = tree_max_scroll(t);
    // Keep the selection in view when the keyboard moves it.
    if (app->win->focus == FOCUS_TREE && t->selected != t->followed) {
        t->followed = t->selected;
        f64 y = (f64)t->selected * rh;
        if (y < t->scroll) t->scroll = t->target = y;
        if (y + rh > t->scroll + t->rect.h) t->scroll = t->target = y + rh - t->rect.h;
    } else if (app->win->focus != FOCUS_TREE) {
        t->followed = UINT32_MAX; // coming back to the tree shows the selection
    }
    t->scroll = CLAMP(t->scroll, 0, max_scroll);
    t->target = CLAMP(t->target, 0, max_scroll);
    f32 indent =
        app->settings.tree_indent > 0 ? px(app, app->settings.tree_indent) : digit_width(fonts) * 2;
    f64 max_x = tree_max_scroll_x(app, indent, pad);
    t->scroll_x = CLAMP(t->scroll_x, 0, max_x);
    t->target_x = CLAMP(t->target_x, 0, max_x);
    // Names are drawn this far to the left; backgrounds and lines keep to the panel.
    f32 sx = (f32)floor(t->scroll_x);
    gfx_clip(r, &t->rect);
    u32 first = (u32)(t->scroll / rh);
    Tab *active = app_active_tab(app);
    ArenaMark scratch = scratch_begin(NULL);
    Str active_path = active ? app_display_path(app, active->od, scratch.arena) : S("");
    // The folder an entry being dragged would go into.
    u32 drop_row = UINT32_MAX;
    bool dropping = app->win->tree_press &&
                    tree_drop_row(app, app->assist.mouse_x, app->assist.mouse_y, &drop_row) &&
                    (u32)(((f64)(app->assist.mouse_y - t->rect.y) + t->scroll) / rh) !=
                        app->win->tree_press - 1;
    if (dropping && drop_row == UINT32_MAX)
        gfx_rect_styled(r, t->rect, (Color){0}, 0, ui_hair(app), g_theme.accent);
    // Sizes stay at the right edge whatever the names are scrolled to; names stop before them.
    f32 sizes_w = tree_sizes_width(app, pad);
    f32 names_end = rect.x + rect.w - 2 - sizes_w;
    // A dot at the right of a file with problems, and of the folders it is in.
    LspProblem *problems;
    u32 problem_count = tree_problems_of(app, scratch.arena, &problems);
    f32 dot = px(app, 6), dot_room = problem_count ? dot + pad : 0;
    // For a screen reader the rows on screen, each saying where it is among all of them.
    a11y_group(app, S("tree"), A11Y_TREE, S("Files"), t->rect);
    for (u32 row = first; row < t->rows.len; row++) {
        f32 y = t->rect.y + (f32)row * rh - (f32)floor(t->scroll);
        if (y > t->rect.y + t->rect.h) break;
        const ProjectEntry *e = &app->project->entries[t->rows.items[row]];
        declare_tree_row(app, row, e, (RectF){rect.x, y, rect.w, rh});
        if (dropping && row == drop_row)
            gfx_rect_styled(r, (RectF){rect.x, y, rect.w, rh}, g_theme.line_highlight, 0,
                            ui_hair(app), g_theme.accent);
        bool open_file = !e->is_dir && str_eq(e->path, active_path);
        if (app->win->focus == FOCUS_TREE &&
            ((row == t->selected && !t->at_root) || tree_row_marked(app, row)))
            gfx_rect(r, (RectF){rect.x, y, rect.w, rh}, g_theme.tree_selection);
        else if (open_file)
            gfx_rect(r, (RectF){rect.x, y, rect.w, rh}, g_theme.tree_open_file);
        u32 depth = row < t->row_depth.len ? t->row_depth.items[row] : e->depth;
        f32 x = rect.x + pad + (f32)depth * indent - sx;
        // A folder added to the project starts a group of its own.
        if (e->mount && e->depth == 0 && row > 0)
            gfx_rect(r, (RectF){rect.x + pad, y, rect.w - 2 * pad, ui_hair(app)},
                     g_theme.panel_border);
        // Indent guides: a line under each open folder, through
        // everything inside it, at the middle of the folder's icon.
        if (app->settings.tree_indent_guides) {
            f32 icon_w = app->settings.file_icons ? file_icon_width(app) : indent;
            f32 line_w = ui_hair(app);
            for (u32 level = 0; level < depth; level++)
                gfx_rect(r,
                         (RectF){roundf(rect.x + pad + (f32)level * indent + icon_w * 0.5f) - sx, y,
                                 line_w, rh},
                         g_theme.tree_indent_guide);
        }
        f32 baseline = y + roundf((rh - m.line_height) * 0.5f) + m.baseline;
        // The folder icon, open or closed, takes the place of the arrow.
        bool open = tree_is_open(app, e);
        f32 icon = file_icon_draw(app, e->name, e->is_dir, open, x, y, rh,
                                  open_file ? g_theme.text : g_theme.inlay);
        if (!icon) icon = digit_width(fonts) * 2;
        if (e->is_dir && !app->settings.file_icons) {
            draw_text(r, fonts, open ? S("v") : S(">"), x, baseline, g_theme.dim, rect.x,
                      rect.x + rect.w);
        }
        u32 worst = problem_count ? tree_problem(app, e, problems, problem_count) : 0;
        Str abs = project_abs_path(app->project, app->root, scratch.arena, e->path);
        // The part of its lines the tests ran ("coverage.show_in_tree"): the name stops
        // before it.
        char covered[16];
        Color covered_color;
        f32 name_end = names_end - (worst ? dot_room : 0);
        if (!e->mount &&
            coverage_tree_text(app, e->path, covered, sizeof covered, &covered_color)) {
            Str label = str_from_cstr(covered);
            f32 end = name_end - px(app, UI_INSET);
            name_end = end - ceilf(text_width(fonts, label)) - px(app, 4);
            draw_text(r, fonts, label, name_end + px(app, 4), baseline, covered_color, rect.x, end);
        }
        draw_text(r, fonts, tree_row_name(app, row, scratch.arena), x + icon, baseline,
                  git_tree_color(app, abs, e->is_dir, g_theme.ui_text), rect.x, name_end);
        if (worst) {
            Color c = worst == LSP_ERROR ? g_theme.diagnostic_error : g_theme.diagnostic_warning;
            gfx_rect_styled(r,
                            (RectF){names_end - dot - px(app, UI_INSET),
                                    y + roundf((rh - dot) * 0.5f), dot, dot},
                            c, dot * 0.5f, 0, c);
        }
        if (sizes_w > 0) {
            // The size, at the right; behind it a bar as long as the entry's part of the
            // folder that holds it, so that what makes a folder heavy is seen at a glance.
            f32 col_w = sizes_w - 2 * pad, col_x = rect.x + rect.w - pad - col_w;
            u64 bytes = 0;
            f32 share = -1;
            char size[16] = "…";
            if (tree_row_size(app, row, &bytes, &share)) disk_size_text(bytes, size, sizeof size);
            // A part too small for one pixel has no bar: a row of ticks would say nothing.
            f32 bar = share > 0 ? roundf(col_w * share) : 0;
            if (bar >= 1) {
                f32 inset = roundf(rh * 0.18f);
                gfx_rect_styled(r, (RectF){col_x + col_w - bar, y + inset, bar, rh - 2 * inset},
                                color_alpha(g_theme.accent, 0.22f), px(app, UI_RADIUS_MARK), 0,
                                (Color){0});
            }
            Str label = str_from_cstr(size);
            draw_text(r, fonts, label, col_x + col_w - text_width(fonts, label) - px(app, 3),
                      baseline, share >= 0.5f ? g_theme.text : g_theme.dim, col_x, col_x + col_w);
        }
    }
    a11y_group_end(app);
    scratch_end(scratch);
    scrollbar_draw(app, t, t->rect, t->scroll, max_scroll, t->scroll_x, max_x);
    gfx_clip(r, NULL);
}

static f32 scrollbar_px(const App *app) {
    return roundf((g_look.scrollbar_width > 0 ? g_look.scrollbar_width : 8) * app->win->scale);
}

void scrollbar_draw(App *app, const void *what, RectF area, f64 y, f64 max_y, f64 x, f64 max_x) {
    // Moved since the last frame, whatever moved it (the wheel, the keyboard, a selection
    // followed, a glide): the bars show, as an editor's do.
    for (u32 i = 0; i < app->win->bars.last_count; i++) {
        const ScrollArea *s = &app->win->bars.last[i];
        if (s->what == what && (s->y != y || s->x != x)) app_scrollbar_touch(app, what);
    }
    if (app->win->bars.seen_count < ARRAY_LEN(app->win->bars.seen))
        app->win->bars.seen[app->win->bars.seen_count++] =
            (ScrollArea){what, area, y, x, max_y > 0, max_x > 0};
    f32 alpha = app_scrollbar_alpha(app, what);
    if (alpha <= 0 || (max_y <= 0 && max_x <= 0)) return;
    Renderer *r = app->win->renderer;
    f32 w = scrollbar_px(app), inset = px(app, 3);
    Color c = color_alpha(g_theme.scrollbar, alpha);
    // Each bar stops short of the corner where the other would be.
    f32 room = max_y > 0 && max_x > 0 ? w + inset : 0;
    gfx_clip(r, &area);
    if (max_y > 0) {
        f32 track = area.h - room;
        f32 len = MAX(px(app, 24), track * track / (f32)(max_y + track));
        f32 at = area.y + (track - len) * (f32)(y / max_y);
        gfx_rect_styled(r, (RectF){area.x + area.w - w - inset, at, w, len}, c, w * 0.5f, 0, c);
    }
    if (max_x > 0) {
        f32 track = area.w - room;
        f32 len = MAX(px(app, 24), track * track / (f32)(max_x + track));
        f32 at = area.x + (track - len) * (f32)(x / max_x);
        gfx_rect_styled(r, (RectF){at, area.y + area.h - w - inset, len, w}, c, w * 0.5f, 0, c);
    }
    gfx_clip(r, NULL);
}

void app_scrollbar_touch_at(App *app, f32 x, f32 y) {
    for (u32 i = 0; i < app->win->bars.last_count; i++)
        if (rect_contains(app->win->bars.last[i].area, x, y)) {
            app_scrollbar_touch(app, app->win->bars.last[i].what);
            return;
        }
}

void app_scrollbar_hover(App *app, f32 x, f32 y) {
    if (g_look.scrollbar_show != SCROLLBAR_AUTO) return;
    // The scroll bar and a little room to find it with the pointer.
    f32 edge = px(app, (g_look.scrollbar_width > 0 ? g_look.scrollbar_width : 8) + 6);
    const void *over = NULL;
    SideDock *d = app_dock_at(app, x, y);
    if (d) {
        for (u32 i = 0; i < app->win->bars.last_count && !over; i++) {
            const ScrollArea *s = &app->win->bars.last[i];
            if (rect_contains(s->area, x, y) &&
                ((s->down && x >= s->area.x + s->area.w - edge) ||
                 (s->sideways && y >= s->area.y + s->area.h - edge)))
                over = s->what;
        }
    } else {
        Pane *p = app_pane_at(app, x, y);
        const Tab *t = p && p->tabs.len ? p->tabs.items[p->active] : NULL;
        // The right edge, or the bottom one of text that goes sideways.
        if (t && rect_contains(p->content, x, y) &&
            (x >= p->content.x + p->content.w - edge ||
             (t->kind == TAB_TEXT && t->view.max_x > 0 && y >= p->content.y + p->content.h - edge)))
            over = p->tabs.items[p->active];
    }
    if (over) {
        app->win->bars.hover = true;
        app_scrollbar_touch(app, over);
    } else if (app->win->bars.hover) {
        // It lingers from when the pointer left, as from a scroll.
        app->win->bars.hover = false;
        app_scrollbar_touch(app, app->win->bars.what);
    }
}

void tree_scroll(App *app, const Event *ev) {
    FileTree *t = &app->win->tree;
    // Clamped now, not only when drawn: a gesture that went past an end would otherwise have
    // to be undone before the tree moved back.
    t->target = CLAMP(t->target + ev->scroll_y, 0, tree_max_scroll(t));
    // Sideways: the widest row as last drawn bounds it.
    t->target_x = CLAMP(t->target_x + ev->scroll_x, 0, MAX(t->content_w - t->rect.w, 0));
    // A trackpad already moves smoothly; a wheel notch glides there in tree_update.
    if (ev->scroll_precise) {
        t->scroll = t->target;
        t->scroll_x = t->target_x;
    }
    app->dirty = true;
}

bool tree_update(App *app, f64 dt) {
    FileTree *t = &app->win->tree;
    f64 d = t->target - t->scroll, dx = t->target_x - t->scroll_x;
    if (fabs(d) <= 0.5 && fabs(dx) <= 0.5) {
        t->scroll = t->target;
        t->scroll_x = t->target_x;
        return false;
    }
    // The editor's ease-out, independent of the frame rate.
    f64 k = 1.0 - exp(-dt * 24.0);
    t->scroll += d * k;
    t->scroll_x += dx * k;
    return true;
}

// --- picker -------------------------------------------------------------------

static u32 picker_rows(const Picker *p) {
    return p->two_lines ? PICKER_ROWS * 2 / 3 : PICKER_ROWS;
}

// Tabs as one segmented control, the chosen one lit; their rects are kept for clicks.
static f32 draw_picker_tabs(App *app, f32 x, f32 y) {
    Picker *p = &app->win->picker;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    f32 h = m.line_height + px(app, 10), inner = px(app, 3), gap = px(app, 12);
    f32 w = 2 * inner;
    for (u32 i = 0; i < p->tab_count; i++)
        w += ceilf(text_width(app->win->ui_fonts, str_from_cstr(p->tabs[i]))) + 2 * gap;
    gfx_rect_styled(r, (RectF){x, y, w, h}, g_theme.background, px(app, UI_RADIUS_CARD),
                    ui_hair(app), g_theme.popup_border);
    f32 tx = x + inner;
    for (u32 i = 0; i < p->tab_count; i++) {
        Str name = str_from_cstr(p->tabs[i]);
        f32 tw = ceilf(text_width(app->win->ui_fonts, name)) + 2 * gap;
        RectF t = {tx, y + inner, tw, h - 2 * inner};
        p->tab_rects[i] = t;
        A11yNode *node = a11y_node(app, S(""), A11Y_TAB, name, t);
        if (node) {
            node->actions = A11Y_PRESS;
            if (i == p->tab) node->state |= A11Y_SELECTED;
        }
        if (i == p->tab)
            gfx_rect_styled(r, t, g_theme.selection, px(app, UI_RADIUS), 0, g_theme.selection);
        draw_text(r, app->win->ui_fonts, name, tx + gap,
                  t.y + roundf((t.h - m.line_height) * 0.5f) + m.baseline,
                  i == p->tab ? g_theme.accent : g_theme.text, tx, tx + tw);
        tx += tw;
    }
    return h;
}

// Whether an item is the first of its group among those listed.
static bool picker_group_starts(const Picker *p, u32 idx) {
    u8 group = p->items.items[idx].group;
    return group && group <= ARRAY_LEN(p->groups) && p->groups[group - 1] &&
           (idx == 0 || p->items.items[idx - 1].group != group);
}

// The buttons of one row, at its right: of the row under the pointer, so that a click reaches
// those of any row, and else of the selected one, for the keyboard.
static void draw_picker_row_buttons(App *app) {
    Picker *p = &app->win->picker;
    if (!p->alt_label && !p->remove) return;
    u32 on = p->selected;
    for (u32 i = 0; i < p->row_count; i++)
        if (ui_hot(app, p->rows[i])) on = p->first_visible + i;
    RectF row;
    if (on >= p->items.len || !p->items.items[on].buttons || !picker_row_rect(p, on, &row)) return;
    p->button_item = on;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    f32 bh = m.line_height + px(app, 6), by = row.y + roundf((row.h - bh) * 0.5f);
    // Under what a row of two lines says at its right, not over it.
    if (p->two_lines && p->items.items[on].detail[0]) by = row.y + row.h - bh - px(app, 2);
    f32 right = row.x + row.w - px(app, UI_PANEL_PAD);
    if (p->remove) {
        p->remove_rect = (RectF){right - bh, by, bh, bh};
        bool hot = ui_hot(app, p->remove_rect);
        if (hot)
            gfx_rect_styled(app->win->renderer, p->remove_rect, g_theme.line_highlight,
                            px(app, UI_RADIUS), 0, g_theme.line_highlight);
        draw_cross(app->win->renderer, roundf(right - bh * 0.5f), roundf(by + bh * 0.5f),
                   px(app, 4), ui_hair(app), hot ? g_theme.text : g_theme.dim);
        A11yNode *n =
            a11y_node(app, S("remove"), A11Y_BUTTON, S("Remove from the list"), p->remove_rect);
        if (n) n->actions = A11Y_PRESS;
        right -= bh + px(app, UI_GAP);
    }
    if (p->alt_label) {
        Str label = str_from_cstr(p->alt_label);
        f32 bw = ui_button_width(app, label, 0);
        p->alt_rect = (RectF){right - bw, by, bw, bh};
        ui_button(app, p->alt_rect, label, UI_BUTTON_OUTLINE, 0);
    }
}

// The buttons under the list, above a line that sets them apart from it.
static void draw_picker_footer(App *app, RectF area) {
    Picker *p = &app->win->picker;
    memset(p->footer_rects, 0, sizeof p->footer_rects);
    if (!p->footer_count) return;
    gfx_rect(app->win->renderer, (RectF){area.x, area.y + px(app, 4), area.w, ui_hair(app)},
             g_theme.popup_border);
    f32 bx = area.x + px(app, UI_PANEL_PAD), bh = area.h - px(app, 16);
    for (u32 i = 0; i < p->footer_count; i++) {
        Str label = str_from_cstr(p->footer[i].label);
        RectF box = {bx, area.y + px(app, 12), ui_button_width(app, label, 0), bh};
        // The first is what the list is most often left for.
        ui_button(app, box, label, i == 0 ? UI_BUTTON_PRIMARY : UI_BUTTON_OUTLINE, 0);
        p->footer_rects[i] = box;
        bx += box.w + px(app, UI_GAP);
    }
}

static void draw_picker(App *app) {
    Picker *p = &app->win->picker;
    if (!p->open) return;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    f32 pad = px(app, UI_PANEL_PAD);
    f32 rh = p->two_lines ? roundf(2 * m.line_height + px(app, 12)) : row_height(app) + px(app, 2);
    f32 field_h = m.line_height + px(app, 10);
    u32 rows = picker_rows(p);
    u32 shown = MIN((u32)p->items.len, rows);
    bool has_field = p->kind != PICK_CHOICE;
    bool anchored = p->anchor.w > 0;
    // With tabs, or hanging from what opened it, the title is the field's placeholder.
    bool title_line = !p->tab_count && !anchored;
    f32 tabs_h = p->tab_count ? m.line_height + px(app, 10) + px(app, 8) : 0;
    f32 header_h = p->header[0] ? m.line_height + px(app, 10) : 0;
    // With nothing to list, a row says so, or shows what Enter would create; it is inside the
    // box, not over its edge.
    bool says_none = !p->items.len && has_field && p->kind != PICK_INPUT && p->kind != PICK_SECRET;
    u32 slots = shown ? shown : p->two_lines || says_none ? 1 : 0;
    f32 color_h = p->color.on ? color_picker_height(app) : 0;
    if (p->selected < p->first_visible) p->first_visible = p->selected;
    if (p->selected >= p->first_visible + rows) p->first_visible = p->selected + 1 - rows;
    // A group's title is above its first row, while the list is in the order it was given.
    bool grouped = p->groups[0] && rope_len(buf_text(p->buf)) == 0;
    f32 group_h = m.line_height + px(app, 8);
    u32 titles = 0;
    for (u32 i = 0; grouped && i < shown && p->first_visible + i < p->items.len; i++)
        titles += picker_group_starts(p, p->first_visible + i);
    f32 footer_h = p->footer_count ? field_h + px(app, 16) : 0;
    f32 h = pad + (title_line ? m.line_height + px(app, 6) : 0) + tabs_h +
            (has_field ? field_h + px(app, 8) : 0) + header_h + (f32)slots * rh +
            (f32)titles * group_h + color_h + footer_h + pad;
    f32 w, x, y;
    if (anchored) {
        // A color picker is narrow, and moves left to stay in the window.
        w = p->color.on ? px(app, 300) : px(app, 600);
        x = MAX(pad, p->color.on ? MIN(p->anchor.x - pad, (f32)app->win->fb_w - w - pad)
                                 : p->anchor.x - pad);
        w = MIN(w, (f32)app->win->fb_w - x - pad);
        y = p->anchor.y + p->anchor.h + px(app, 2);
    } else {
        w = MIN(px(app, 640), (f32)app->win->fb_w - 4 * pad);
        x = roundf(((f32)app->win->fb_w - w) * 0.5f);
        y = app->win->title_rect.h + px(app, 60);
    }
    p->rect = (RectF){x, y, w, h};
    p->row_h = rh;
    // A dialog for a screen reader: nothing outside it is reachable while it is open.
    A11yNode *dialog = a11y_group(app, S("picker"), A11Y_DIALOG,
                                  str_from_cstr(p->title[0] ? p->title : "Picker"), p->rect);
    if (dialog) dialog->state |= A11Y_MODAL;
    // Dim what is behind, so it is clear where the keyboard goes; a popup hanging from the
    // title bar shows where it came from instead.
    if (!anchored)
        gfx_rect(r, (RectF){0, 0, (f32)app->win->fb_w, (f32)app->win->fb_h},
                 (Color){0, 0, 0, 0.25f});
    gfx_rect_styled(r, p->rect, g_theme.popup, px(app, UI_RADIUS_CARD), ui_hair(app),
                    g_theme.popup_border);
    f32 cy = y + pad;
    if (title_line) {
        draw_text(r, app->win->ui_fonts, str_from_cstr(p->title), x + pad, cy + m.baseline,
                  g_theme.dim, x, x + w - pad);
        cy += m.line_height + px(app, 6);
    }
    if (p->tab_count) cy += draw_picker_tabs(app, x + pad, cy) + px(app, 8);
    if (has_field && p->kind == PICK_SECRET) {
        // One dot per character typed; the characters themselves are never drawn.
        RectF box = {x + pad, cy, w - 2 * pad, field_h};
        gfx_rect_styled(r, box, g_theme.background, px(app, UI_RADIUS), ui_hair(app),
                        g_theme.cursor);
        u32 chars = 0;
        for (u32 i = 0; i < p->secret_len; i++) chars += ((u8)p->secret[i] & 0xC0) != 0x80;
        char dots[3 * 64 + 1];
        u32 n = 0;
        for (u32 i = 0; i < MIN(chars, 64u); i++) {
            memcpy(dots + n, "\xe2\x80\xa2", 3); // U+2022
            n += 3;
        }
        f32 tx = box.x + px(app, UI_PAD);
        f32 ty = roundf(box.y + (box.h - m.line_height) * 0.5f);
        f32 end = draw_text(r, app->win->ui_fonts, (Str){dots, n}, tx, ty + m.baseline,
                            g_theme.text, box.x, box.x + box.w - 2);
        if ((app->now_ns / 500000000ull) % 2 == 0)
            gfx_rect(r, (RectF){MIN(end, box.x + box.w - 4), ty, 2, m.line_height}, g_theme.cursor);
        cy += field_h + px(app, 8);
    } else if (has_field) {
        p->field =
            field_draw(app, r, app->win->ui_fonts, p->query,
                       (RectF){x + pad, cy, w - 2 * pad, field_h}, app->win->focus == FOCUS_PICKER,
                       title_line ? S("") : str_from_cstr(p->title), app->win->scale, app->now_ns);
        // Under a line that says the title the field shows no placeholder: it is still its name.
        if (title_line && p->title[0]) a11y_label_last(app, str_from_cstr(p->title));
        cy += field_h + px(app, 8);
    }
    if (p->header[0]) {
        gfx_rect(r, (RectF){x, cy - px(app, 2), w, ui_hair(app)}, g_theme.popup_border);
        draw_text(r, app->win->ui_fonts, str_from_cstr(p->header), x + pad + px(app, 4),
                  cy + px(app, 4) + m.baseline, g_theme.dim, x, x + w - pad);
        cy += header_h;
    }
    if (p->color.on) {
        color_picker_draw(app, (RectF){x + pad, cy, w - 2 * pad, color_h - px(app, 8)});
        cy += color_h;
    }
    p->list = (RectF){x, cy, w, (f32)slots * rh + (f32)titles * group_h};
    p->none_row = says_none ? (RectF){x, cy, w, rh} : (RectF){0};
    p->row_count = 0;
    p->alt_rect = p->remove_rect = (RectF){0};
    f32 icon_w = roundf(m.line_height);
    a11y_group(app, S("list"), A11Y_LIST, S("Results"), p->list);
    f32 ry = cy;
    for (u32 i = 0; i < shown; i++, ry += rh) {
        u32 idx = p->first_visible + i;
        if (idx >= p->items.len) break;
        const PickItem *item = &p->items.items[idx];
        if (grouped && picker_group_starts(p, idx)) {
            draw_text(r, app->win->ui_fonts, str_from_cstr(p->groups[item->group - 1]),
                      x + pad + px(app, 4), ry + px(app, 6) + m.baseline, g_theme.dim, x,
                      x + w - pad);
            ry += group_h;
        }
        p->rows[p->row_count++] = (RectF){x, ry, w, rh};
        A11yNode *node = a11y_node(app, S(""), A11Y_LIST_ITEM, str_from_cstr(item->label),
                                   (RectF){x, ry, w, rh});
        if (node) {
            node->actions = A11Y_PRESS;
            node->index = idx + 1;
            node->count = (u32)p->items.len;
            node->value = a11y_str(a11y_tree(app), str_from_cstr(item->detail));
            node->description = a11y_str(a11y_tree(app), str_from_cstr(item->sub));
            if (idx == p->selected) node->state |= A11Y_SELECTED;
        }
        if (idx == p->selected)
            gfx_rect_styled(r, (RectF){x + px(app, 4), ry, w - px(app, 8), rh}, g_theme.selection,
                            px(app, UI_RADIUS), 0, g_theme.selection);
        f32 baseline = p->two_lines ? ry + px(app, 6) + m.baseline
                                    : ry + roundf((rh - m.line_height) * 0.5f) + m.baseline;
        Str detail = str_from_cstr(item->detail);
        f32 detail_w = ceilf(text_width(app->win->ui_fonts, detail));
        f32 tx = x + pad + px(app, 4);
        if (item->icon) {
            ui_icon_draw(app, (UiIcon)(item->icon - 1), (RectF){tx, ry, icon_w, rh},
                         idx == p->selected ? g_theme.text : g_theme.dim);
            tx += icon_w + px(app, 8);
        } else if (p->kind == PICK_FILES) {
            tx += file_icon_draw(app, str_from_cstr(item->label), false, false, tx, ry, rh,
                                 g_theme.inlay);
        }
        draw_text(r, app->win->ui_fonts, str_from_cstr(item->label), tx, baseline, g_theme.text, x,
                  x + w - 2 * pad - detail_w);
        if (p->two_lines && item->sub[0])
            draw_text(r, app->win->ui_fonts, str_from_cstr(item->sub), tx, baseline + m.line_height,
                      g_theme.dim, x, x + w - pad);
        if (detail.len)
            draw_text(r, app->win->ui_fonts, detail, x + w - pad - px(app, 4) - detail_w, baseline,
                      g_theme.dim, x, x + w);
    }
    a11y_group_end(app);
    draw_picker_row_buttons(app);
    draw_picker_footer(app, (RectF){x, y + h - pad - footer_h, w, footer_h});
    if (!says_none) {
        a11y_group_end(app);
        return;
    }
    a11y_node(app, S("none"), A11Y_STATIC_TEXT, S("no matches"), p->none_row);
    if (!p->two_lines) {
        draw_text(r, app->win->ui_fonts, S("no matches"), x + pad + px(app, 4),
                  cy + roundf((rh - m.line_height) * 0.5f) + m.baseline, g_theme.dim, x,
                  x + w - pad);
        a11y_group_end(app);
        return;
    }
    // Free text that matches nothing is what Enter, or a click here, makes.
    ArenaMark scratch = scratch_begin(NULL);
    Str typed = str_trim(rope_to_str(buf_text(p->buf), scratch.arena));
    Str say = p->free_text && p->create_hint[0] && typed.len
                  ? str_fmt(scratch.arena, "%s \"%.*s\"", p->create_hint, STR_ARG(typed))
                  : S("no matches");
    f32 baseline = cy + roundf((rh - m.line_height) * 0.5f) + m.baseline;
    draw_text(r, app->win->ui_fonts, say, x + pad + px(app, 4), baseline,
              typed.len && p->create_hint[0] ? g_theme.text : g_theme.dim, x, x + w - pad);
    scratch_end(scratch);
    a11y_group_end(app);
}

// --- find bar and status ------------------------------------------------------

f32 app_find_bar_height(App *app, bool replace) {
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    f32 pad = px(app, UI_PAD), field_h = m.line_height + px(app, 8);
    return replace ? 2 * field_h + 3 * pad : field_h + 2 * pad;
}

static void draw_find_bar(App *app) {
    FindBar *f = &app->win->find;
    Tab *tab = app_active_tab(app);
    f->rect = (RectF){0};
    if (!f->open || (!tab && !f->agent)) return;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    RectF area = f->agent ? agent_find_area(app) : app->win->active_pane->content;
    f32 pad = px(app, UI_PAD);
    f32 field_h = m.line_height + px(app, 8);
    // Over the top right of a tab; the agent panel keeps a strip of its own for it.
    f32 w = f->agent ? area.w : MIN(px(app, 520), area.w - 4 * pad);
    if (w < px(app, 160)) return;
    // A terminal and a conversation are only searched: one row, without the replace field.
    bool term = !f->agent && tab->kind == TAB_TERMINAL;
    bool searched = term || f->agent;
    Str title = f->agent ? S("Find in thread") : term ? S("Find in terminal") : S("Find");
    f32 h = app_find_bar_height(app, !searched);
    f32 x = area.x + area.w - w - px(app, 22), y = area.y + pad;
    if (f->agent) x = area.x, y = area.y;
    f->rect = (RectF){x, y, w, h};
    a11y_group(app, S("find"), A11Y_GROUP, title, f->rect);
    gfx_rect_styled(r, f->rect, g_theme.popup, px(app, UI_RADIUS_CARD), ui_hair(app),
                    g_theme.popup_border);
    char info[96];
    u32 count = f->agent ? agent_find_count(app)
                : term   ? terminal_find_count(tab)
                         : editor_find_count(tab->ed);
    i32 current = f->agent ? agent_find_current(app)
                  : term   ? terminal_find_current(tab)
                           : editor_find_current(tab->ed);
    if (f->error)
        snprintf(info, sizeof info, "%s", f->error);
    else if (current >= 0)
        snprintf(info, sizeof info, "%d/%u", current + 1, count);
    else
        snprintf(info, sizeof info, "%u found", count);
    // Room for the widest count, so the fields keep their width while it changes.
    f32 options_w = ui_find_options_width(app), inset = px(app, UI_INSET);
    f32 info_w = ceilf(text_width(app->win->ui_fonts, S("0000/0000 found"))) + px(app, 4);
    RectF q = {x + pad, y + pad, w - 3 * pad - info_w, field_h};
    RectF rp = {x + pad, y + 2 * pad + field_h, q.w, field_h};
    f->field[0] = q;
    f->field[1] = searched ? (RectF){0} : rp;
    // The options are inside the field they change the meaning of, at its right end.
    field_draw_inset(app, r, app->win->ui_fonts, f->query, q, options_w + inset,
                     app->win->focus == FOCUS_FIND, title, app->win->scale, app->now_ns);
    ui_find_options(app, q.x + q.w - options_w - inset, q.y + inset, field_h - 2 * inset, f->flags,
                    f->option);
    if (!searched)
        field_draw(app, r, app->win->ui_fonts, f->replace, rp, app->win->focus == FOCUS_REPLACE,
                   S("Replace"), app->win->scale, app->now_ns);
    f32 tx = q.x + q.w + pad;
    draw_text(r, app->win->ui_fonts, str_from_cstr(info), tx,
              ui_text_base(app->win->ui_fonts, q.y, field_h), f->error ? g_theme.bad : g_theme.dim,
              tx, x + w - pad);
    A11yNode *said = a11y_node(app, S("matches"), A11Y_STATIC_TEXT, S("Matches"),
                               (RectF){tx, q.y, x + w - pad - tx, field_h});
    if (said) said->value = a11y_str(a11y_tree(app), str_from_cstr(info));
    a11y_group_end(app);
}

// --- title bar ----------------------------------------------------------------

// The folder git looks at, which is the project's own unless another was added to it.
void app_title(App *app, Str *project, Str *branch) {
    *project = app->no_project ? S("") : base_name(str_from_cstr(git_folder(app)));
    *branch = !app->no_project && app->git.repo ? app->git.status.branch : S("");
}

// The folder, then the branch with its icon, after the window's buttons. Each opens a list
// that hangs from it, and is lit while that list is open.
static void draw_title_bar(App *app) {
    RectF b = app->win->title_rect;
    app->win->title_branch = app->win->title_project = (RectF){0};
    if (b.h <= 0) return;
    Renderer *r = app->win->renderer;
    gfx_rect(r, b, g_theme.status_bar);
    gfx_rect(r, (RectF){b.x, b.y + b.h - ui_hair(app), b.w, ui_hair(app)},
             g_theme.status_bar_border);
    Str project, branch;
    app_title(app, &project, &branch);
    // A window on no folder says what a click there does.
    if (!project.len) project = S("Open Recent Project");
    FontSet *fonts = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fonts);
    f32 right = b.x + b.w - px(app, 12);
    f32 baseline = b.y + roundf((b.h - m.line_height) * 0.5f) + m.baseline;
    f32 x = b.x + MAX(app->win->title_inset, px(app, 70)) + px(app, 12);
    const Picker *picker = &app->win->picker;
    f32 pw = MIN(ceilf(text_width(fonts, project)), MAX(right - x, 0));
    f32 inset = px(app, UI_GAP), bh = MIN(m.line_height + px(app, 8), b.h);
    RectF name = {x - inset, b.y + roundf((b.h - bh) * 0.5f), pw + 2 * inset, bh};
    app->win->title_project = name;
    bool name_open = picker->open && picker->anchor.w > 0 && picker->anchor.x == name.x;
    if (name_open || ui_hot(app, name))
        gfx_rect_styled(r, name, g_theme.line_highlight, px(app, UI_RADIUS), 0,
                        g_theme.line_highlight);
    A11yNode *pn = a11y_node(app, S("project"), A11Y_BUTTON, S("Open Project"), name);
    if (pn) {
        pn->actions = A11Y_PRESS;
        pn->value = a11y_str(a11y_tree(app), project);
    }
    x = draw_text(r, fonts, project, x, baseline, g_theme.text, x, right);
    if (!branch.len) return;
    x += px(app, 14);
    f32 icon = roundf(m.line_height);
    if (x + icon >= right) return;
    f32 start = x;
    // Lit while its picker is open, as the thing the picker hangs from.
    bool lit = picker->open && picker->anchor.w > 0 && picker->anchor.x == start;
    ui_icon_draw(app, UI_BRANCH, (RectF){x, b.y, icon, b.h}, lit ? g_theme.accent : g_theme.dim);
    x += icon + px(app, 4);
    f32 end =
        draw_text(r, fonts, branch, x, baseline, lit ? g_theme.accent : g_theme.dim, x, right);
    app->win->title_branch = (RectF){start, b.y, MIN(end, right) - start, b.h};
    A11yNode *n =
        a11y_node(app, S("branch"), A11Y_BUTTON, S("Switch Branch"), app->win->title_branch);
    if (n) {
        n->actions = A11Y_PRESS;
        n->value = a11y_str(a11y_tree(app), branch);
    }
}

void panels_draw(App *app) {
    // What scrolled last frame, for scrollbar_draw to compare against and the pointer to find.
    memcpy(app->win->bars.last, app->win->bars.seen,
           app->win->bars.seen_count * sizeof app->win->bars.seen[0]);
    app->win->bars.last_count = app->win->bars.seen_count;
    app->win->bars.seen_count = 0;
    app->win->multi_head_count = 0;
    draw_title_bar(app);
    // The regions a screen reader moves between, each a group under the window.
    if (app->win->zoom.pane) {
        a11y_group(app, S("Editors"), A11Y_GROUP, S("Editors"), app->win->zoom.pane->rect);
        draw_pane(app, app->win->zoom.pane);
        a11y_group_end(app);
    } else {
        a11y_group(app, S("Editors"), A11Y_GROUP, S("Editors"), app->win->root_pane->rect);
        draw_pane(app, app->win->root_pane);
        a11y_group_end(app);
        if (app->win->dock_visible) {
            gfx_rect(app->win->renderer, dock_edge(app), g_theme.pane_divider);
            a11y_group(app, S("Terminal"), A11Y_GROUP, S("Terminal"), app->win->dock->rect);
            draw_pane(app, app->win->dock);
            a11y_group_end(app);
        }
    }
    // The file tree's rect says whether it is on screen; a zoomed pane covers its dock.
    if (!app_side_shown(app, SIDE_FILES) || app->win->zoom.pane) app->win->tree.rect = (RectF){0};
    for (u32 i = 0; i < SIDE_DOCKS; i++) {
        SideDock *d = &app->win->docks[i];
        bool shown = d->visible && d->rect.w > 0 && !app->win->zoom.pane;
        if (shown) {
            Str name = str_from_cstr(app_panel_name(d->side));
            a11y_group(app, name, A11Y_GROUP, name, d->rect);
        }
        draw_side_dock(app, d);
        if (shown) a11y_group_end(app);
    }
    draw_find_bar(app);
    status_bar_draw(app);
    record_draw(app);
    assist_draw(app);
    perf_draw(app);
    telemetry_draw(app);
    update_draw(app);
    status_bar_draw_tip(app);
    tab_drag_draw(app);
    menus_draw(app);
    draw_picker(app);
    about_draw(app);
}

// --- dragging tabs ---------------------------------------------------------------

// Where a dragged tab would land: in a tab bar before `index`, in the middle of a pane
// (edge DOCK_DEFAULT, at its end), or at one of its edges (a new split). `hint` is what to
// light up.
typedef struct TabDrop {
    Pane *pane;
    bool in_bar;
    DockSide edge;
    u32 index;
    RectF hint;
} TabDrop;

static bool tab_drop_at(App *app, f32 x, f32 y, TabDrop *out) {
    Pane *from = app->win->tab_drag.from;
    Pane *p = app_pane_at(app, x, y);
    if (!p || p->split || (p == app->win->dock) != (from == app->win->dock)) return false;
    *out = (TabDrop){.pane = p};
    if (rect_contains(p->tabbar, x, y)) {
        u32 i = 0;
        while (i < p->tab_rects.len && p->tab_rects.items[i].x + p->tab_rects.items[i].w * 0.5f < x)
            i++;
        f32 at = i < p->tab_rects.len ? p->tab_rects.items[i].x
                 : p->tab_rects.len   ? p->tab_rects.items[i - 1].x + p->tab_rects.items[i - 1].w
                                      : p->tabbar.x;
        out->in_bar = true;
        out->index = i;
        out->hint = (RectF){at - px(app, 1), p->tabbar.y, MAX(2, px(app, 2)), p->tabbar.h};
        return true;
    }
    RectF c = p->content;
    if (!rect_contains(p->rect, x, y) || c.w <= 0 || c.h <= 0) return false;
    // The outer quarter of each side splits; the dock does not split.
    f32 fx = (x - c.x) / c.w, fy = (y - c.y) / c.h;
    f32 best = 0.25f;
    out->edge = DOCK_DEFAULT;
    if (p != app->win->dock) {
        if (fx < best) best = fx, out->edge = DOCK_LEFT;
        if (1 - fx < best) best = 1 - fx, out->edge = DOCK_RIGHT;
        if (fy < best) best = fy, out->edge = DOCK_TOP;
        if (1 - fy < best) best = 1 - fy, out->edge = DOCK_BOTTOM;
    }
    switch (out->edge) {
    case DOCK_LEFT:
        out->hint = (RectF){c.x, c.y, c.w * 0.5f, c.h};
        break;
    case DOCK_RIGHT:
        out->hint = (RectF){c.x + c.w * 0.5f, c.y, c.w * 0.5f, c.h};
        break;
    case DOCK_TOP:
        out->hint = (RectF){c.x, c.y, c.w, c.h * 0.5f};
        break;
    case DOCK_BOTTOM:
        out->hint = (RectF){c.x, c.y + c.h * 0.5f, c.w, c.h * 0.5f};
        break;
    default:
        out->hint = c;
    }
    // Into the middle of its own pane, or splitting a pane holding only it, changes nothing.
    if (p == from && (out->edge == DOCK_DEFAULT || p->tabs.len == 1)) return false;
    out->index = (u32)p->tabs.len;
    return true;
}

void tab_drag_move(App *app, f32 x, f32 y) {
    if (!app->win->tab_drag.tab) return;
    f32 dx = x - app->win->tab_drag.x0, dy = y - app->win->tab_drag.y0;
    if (!app->win->tab_drag.moving && dx * dx + dy * dy < px(app, 6) * px(app, 6)) return;
    app->win->tab_drag.moving = true;
    app->win->tab_drag.x = x;
    app->win->tab_drag.y = y;
    app->dirty = true;
}

// A tab let go outside its window: onto another window of the project it goes there, into the
// tab bar or the pane under the pointer; onto nothing it gets a window of its own. A window
// of another project does not take it: a document belongs to one project.
static void tab_drop_outside(App *app, Pane *from, u32 index, f32 x, f32 y) {
    AppWindow *src = app->win;
    int fx, fy, fw, fh;
    window_frame(src->window, &fx, &fy, &fw, &fh, NULL);
    // Where the pointer is on the desktop, in points.
    f32 gx = (f32)fx + x / MAX(src->scale, 1), gy = (f32)fy + y / MAX(src->scale, 1);
    App *other;
    AppWindow *under = NULL, *w;
    for (u32 n = 1; (w = wye_window_at(app->wye, n, &other)) != NULL; n++) {
        if (w == src) continue;
        window_frame(w->window, &fx, &fy, &fw, &fh, NULL);
        if (gx < (f32)fx || gy < (f32)fy || gx >= (f32)(fx + fw) || gy >= (f32)(fy + fh)) continue;
        // Of two that are there, the project's own; a window of another project only says no.
        if (!under || other == app) under = w;
        if (other == app) break;
    }
    if (under && under->app != app) {
        app_set_status(app, "a tab stays in its project: open the file in that window instead");
        return;
    }
    Pane *pane = NULL;
    u32 at = 0;
    if (under) {
        window_frame(under->window, &fx, &fy, &fw, &fh, NULL);
        f32 lx = (gx - (f32)fx) * under->scale, ly = (gy - (f32)fy) * under->scale;
        // Its panes are where it last drew them, whichever window the project's panels follow.
        app->win = under;
        TabDrop drop;
        if (tab_drop_at(app, lx, ly, &drop) && drop.pane != under->dock) {
            pane = drop.pane;
            at = drop.in_bar ? drop.index : (u32)pane->tabs.len;
        }
        app->win = src;
    }
    app_move_tab_to_window(app, from, index, under, pane, pane ? at : UINT32_MAX);
}

void tab_drag_drop(App *app, f32 x, f32 y) {
    bool moving = app->win->tab_drag.moving;
    Tab *t = app->win->tab_drag.tab;
    Pane *from = app->win->tab_drag.from;
    TabDrop drop;
    bool ok = moving && t && tab_drop_at(app, x, y, &drop);
    memset(&app->win->tab_drag, 0, sizeof app->win->tab_drag);
    bool outside = x < 0 || y < 0 || x >= (f32)app->win->fb_w || y >= (f32)app->win->fb_h;
    if (!ok && !(moving && t && outside)) return;
    u32 index = 0;
    while (index < from->tabs.len && from->tabs.items[index] != t) index++;
    if (index == from->tabs.len) return; // closed meanwhile
    if (!ok) {
        tab_drop_outside(app, from, index, x, y);
        return;
    }
    if (drop.in_bar || drop.edge == DOCK_DEFAULT)
        app_move_tab(app, from, index, drop.pane, drop.index);
    else
        app_split_with_tab(app, from, index, drop.pane, drop.edge);
    app->win->focus = FOCUS_EDITOR;
    app->dirty = true;
}

void tab_drag_draw(App *app) {
    if (!app->win->tab_drag.tab || !app->win->tab_drag.moving) return;
    Renderer *r = app->win->renderer;
    f32 x = app->win->tab_drag.x, y = app->win->tab_drag.y;
    TabDrop drop;
    if (tab_drop_at(app, x, y, &drop)) {
        if (drop.in_bar) {
            gfx_rect(r, drop.hint, g_theme.accent);
        } else {
            Color fill = g_theme.accent;
            fill.a *= 0.18f;
            gfx_rect_styled(r, drop.hint, fill, px(app, UI_RADIUS), ui_hair(app), g_theme.accent);
        }
    }
    // The title follows the pointer.
    ArenaMark scratch = scratch_begin(NULL);
    Str name = base_name(app_display_path(app, app->win->tab_drag.tab->od, scratch.arena));
    FontMetrics m = fontset_metrics(app->win->tab_fonts);
    f32 pad = px(app, UI_PAD), w = ceilf(text_width(app->win->tab_fonts, name)) + 2 * pad;
    RectF box = {x + px(app, 10), y + px(app, 10), w, m.line_height + px(app, 8)};
    Color bg = g_theme.tab_active;
    bg.a = 1;
    gfx_rect_styled(r, box, bg, px(app, UI_RADIUS), ui_hair(app), g_theme.popup_border);
    draw_text(r, app->win->tab_fonts, name, box.x + pad, box.y + px(app, 4) + m.baseline,
              g_theme.tab_active_text, box.x, box.x + box.w);
    scratch_end(scratch);
}

// --- mouse --------------------------------------------------------------------

// The same edges, in the same order, as panels_mouse_down below.
MouseCursor panels_cursor_at(App *app, f32 x, f32 y) {
    DockSide terminals = app_panel_dock(app, PANEL_TERMINAL);
    bool terminals_beside = terminals == DOCK_LEFT || terminals == DOCK_RIGHT;
    // While an edge is dragged the pointer may run ahead of it.
    if (app->win->drag_side)
        return app->win->drag_side == DOCK_LEFT || app->win->drag_side == DOCK_RIGHT
                   ? MOUSE_RESIZE_COLUMNS
                   : MOUSE_RESIZE_ROWS;
    if (app->win->drag_dock) return terminals_beside ? MOUSE_RESIZE_COLUMNS : MOUSE_RESIZE_ROWS;
    if (app->win->drag_divider)
        return app->win->drag_divider->dir == UI_ROW ? MOUSE_RESIZE_COLUMNS : MOUSE_RESIZE_ROWS;
    if (app->win->drag_tab || app->win->picker.open || app->win->ctx.open || app->win->about_open ||
        rect_contains(app->win->status_rect, x, y))
        return MOUSE_ARROW;
    f32 slop = px(app, 4);
    for (u32 i = 0; i < SIDE_DOCKS; i++) {
        SideDock *d = &app->win->docks[i];
        if (d->visible && d->rect.w > 0 && dock_grab(app, d, x, y) <= slop)
            return i + 1 == DOCK_LEFT || i + 1 == DOCK_RIGHT ? MOUSE_RESIZE_COLUMNS
                                                             : MOUSE_RESIZE_ROWS;
    }
    if (app_dock_at(app, x, y)) return MOUSE_ARROW;
    if (on_dock_edge(app, x, y, slop))
        return terminals_beside ? MOUSE_RESIZE_COLUMNS : MOUSE_RESIZE_ROWS;
    Pane *divider = rect_contains(app->win->dock->rect, x, y)
                        ? NULL
                        : divider_at(app, app->win->root_pane, x, y);
    if (divider) return divider->dir == UI_ROW ? MOUSE_RESIZE_COLUMNS : MOUSE_RESIZE_ROWS;
    return MOUSE_ARROW;
}

// A press on the find bar: its options are buttons, and the rest of it is not the text under it.
static bool find_bar_click(App *app, f32 x, f32 y) {
    static const char *const k_actions[3] = {"find-toggle-case", "find-toggle-word",
                                             "find-toggle-regex"};
    FindBar *f = &app->win->find;
    if (!f->open || !rect_contains(f->rect, x, y)) return false;
    for (int i = 0; i < 3; i++)
        if (rect_contains(f->option[i], x, y)) app_run_action(app, k_actions[i]);
    if (rect_contains(f->field[0], x, y)) app->win->focus = FOCUS_FIND;
    if (rect_contains(f->field[1], x, y)) app->win->focus = FOCUS_REPLACE;
    app->dirty = true;
    return true;
}

bool panels_mouse_down(App *app, const Event *ev) {
    f32 x = ev->x, y = ev->y;
    Picker *p = &app->win->picker;
    if (p->open) {
        if (color_picker_mouse_down(app, x, y)) return true;
        // A click on a row picks it; a click outside closes the picker.
        for (u32 i = 0; i < p->tab_count; i++)
            if (rect_contains(p->tab_rects[i], x, y)) {
                picker_set_tab(app, i);
                return true;
            }
        for (u32 i = 0; i < p->footer_count; i++)
            if (rect_contains(p->footer_rects[i], x, y)) {
                const char *action = p->footer[i].action;
                picker_close(app);
                app_run_action(app, action);
                return true;
            }
        if (rect_contains(p->remove_rect, x, y)) {
            picker_remove(app, p->button_item);
            return true;
        }
        if (rect_contains(p->alt_rect, x, y)) {
            p->selected = p->button_item;
            p->alt = true;
            picker_accept(app);
            return true;
        }
        if (rect_contains(p->list, x, y)) {
            u32 row = 0;
            while (row < p->row_count && !rect_contains(p->rows[row], x, y)) row++;
            if (row < p->row_count) {
                p->selected = p->first_visible + row;
                picker_accept(app);
            } else if (!p->items.len && p->free_text && p->two_lines) {
                picker_accept(app); // the row that says what Enter would create
            }
        } else if (!rect_contains(p->rect, x, y)) {
            picker_close(app);
        }
        return true;
    }
    if (find_bar_click(app, x, y)) return true;
    if (ev->button == 1 && rect_contains(app->win->title_branch, x, y)) {
        app_run_action(app, "git-switch-branch");
        return true;
    }
    if (ev->button == 1 && rect_contains(app->win->title_project, x, y)) {
        app_run_action(app, "open-recent");
        return true;
    }
    if (perf_mouse_down(app, x, y)) return true;
    if (telemetry_mouse_down(app, x, y)) return true;
    if (update_mouse_down(app, x, y)) return true;
    if (record_mouse_down(app, x, y)) return true;
    if (rect_contains(app->win->status_rect, x, y)) {
        if (ev->button == 1) status_bar_click(app, x, y);
        return true;
    }
    f32 slop = px(app, 4);
    // The bars of changed lines touch the divider on their left: they come first.
    Pane *under = app_pane_at(app, x, y);
    ArenaMark hint_scratch = scratch_begin(NULL);
    const char *hint = ev->button == 1 ? pane_hint_at(under, x, y, hint_scratch.arena) : NULL;
    if (hint) {
        app_activate(app, under, 0);
        app->win->focus = FOCUS_EDITOR;
        app_run_action(app, hint);
        scratch_end(hint_scratch);
        return true;
    }
    scratch_end(hint_scratch);
    Tab *text = under && under->tabs.len ? under->tabs.items[under->active] : NULL;
    if (review_is(text)) text = NULL; // its gutter starts comments
    // The buttons above a conflict.
    if (ev->button == 1 && text && text->kind == TAB_TEXT && conflict_click(app, text, x, y)) {
        app_activate(app, under, under->active);
        app->win->focus = FOCUS_EDITOR;
        return true;
    }
    // The code lenses above a line.
    if (ev->button == 1 && text && text->kind == TAB_TEXT && lspx_lens_click(app, text, x, y)) {
        app_activate(app, under, under->active);
        return true;
    }
    if (ev->button == 1 && text && text->kind == TAB_TEXT && x <= text->view.area.x + px(app, 14) &&
        git_peek_click(app, text, x, y)) {
        app_activate(app, under, under->active);
        app->win->focus = FOCUS_EDITOR;
        return true;
    }
    // A ▶: what it stands for runs in the dock, from the file's folder.
    const ViewRun *run = ev->button == 1 && text && text->kind == TAB_TEXT
                             ? eview_run_at(&text->view, x, y, app->win->scale)
                             : NULL;
    if (run && text->od->path) {
        ViewRun copy = *run; // running may refresh the view's list
        // With Alt, under the coverage tool, when the runnable has one.
        tests_run(app, text->od->path, &copy, (ev->mods & MOD_ALT) != 0 && copy.coverage[0]);
        return true;
    }
    u32 cell_row;
    if (ev->button == 1 && text && text->kind == TAB_TEXT &&
        eview_cell_at(&text->view, x, y, app->win->scale, &cell_row)) {
        python_run_cell_at(app, text, cell_row);
        return true;
    }
    // The rest of the gutter sets breakpoints.
    if (ev->button == 1 && text && text->kind == TAB_TEXT && debug_gutter_click(app, text, x, y)) {
        app_activate(app, under, under->active);
        app->win->focus = FOCUS_EDITOR;
        return true;
    }
    for (u32 i = 0; i < SIDE_DOCKS; i++) {
        SideDock *d = &app->win->docks[i];
        if (d->visible && d->rect.w > 0 && dock_grab(app, d, x, y) <= slop) {
            app->win->drag_side = (u8)(i + 1);
            return true;
        }
    }
    SideDock *sd = app_dock_at(app, x, y);
    if (sd) {
        FileTree *t = &app->win->tree;
        static const Focus panel_focus[SIDE_COUNT] = {
            FOCUS_TREE,  FOCUS_GIT,        FOCUS_DEBUG,   FOCUS_COLLAB,
            FOCUS_AGENT, FOCUS_EXTENSIONS, FOCUS_OUTLINE, FOCUS_DATABASE};
        for (u32 i = 0; i < sd->tab_count; i++) {
            if (!rect_contains(sd->tabs[i], x, y)) continue;
            sd->side = sd->tab_panel[i];
            app->win->focus = panel_focus[sd->side];
            return true;
        }
        if (sd->side != SIDE_FILES) app->win->focus = panel_focus[sd->side];
        switch (sd->side) {
        case SIDE_GIT:
            git_panel_click(app, x, y, ev->clicks);
            return true;
        case SIDE_DEBUG:
            debug_panel_click(app, ev);
            return true;
        case SIDE_COLLAB:
            collab_panel_click(app, ev);
            return true;
        case SIDE_AGENT:
            agent_panel_click(app, ev);
            return true;
        case SIDE_EXTENSIONS:
            ext_panel_click(app, ev);
            return true;
        case SIDE_OUTLINE:
            outline_panel_click(app, ev);
            return true;
        case SIDE_DATABASE:
            database_panel_click(app, ev);
            return true;
        default:
            break;
        }
        app->win->focus = FOCUS_TREE;
        if (rect_contains(t->rect, x, y)) {
            u32 row = (u32)(((f64)(y - t->rect.y) + t->scroll) / t->row_h);
            // A row waits for the button to come up: it may be on its way to another
            // folder, or to the agent panel.
            // With Cmd or Shift it changes a selection of several instead. A press on a
            // row of such a selection keeps it, to drag all of it.
            if (row < t->rows.len && ev->button == 1 && tree_click_mods(app, row, ev->mods)) {
                // Done.
            } else if (row < t->rows.len && ev->button == 1) {
                if (!tree_row_marked(app, row)) tree_unmark(app);
                t->selected = row;
                t->at_root = false;
                t->anchor = row;
                app->win->tree_press = row + 1;
            } else if (row < t->rows.len) {
                tree_unmark(app);
                tree_activate(app, row, true);
            } else {
                tree_unmark(app);
            }
        }
        return true;
    }
    RectF dock = app->win->dock->rect;
    if (on_dock_edge(app, x, y, slop)) {
        app->win->drag_dock = true;
        return true;
    }
    Pane *divider = rect_contains(dock, x, y) ? NULL : divider_at(app, app->win->root_pane, x, y);
    if (divider) {
        app->win->drag_divider = divider;
        return true;
    }
    Pane *pane = app_pane_at(app, x, y);
    if (!pane) return true;
    if (crumbs_click(app, pane, x, y)) return true;
    if (pane->header.h > 0 && rect_contains(pane->header, x, y)) {
        app_activate(app, pane, pane->active);
        project_find_click(app, x, y);
        return true;
    }
    for (int i = 0; i < TAB_BAR_BUTTONS; i++) {
        if (pane->bar_button[i].w <= 0 || !rect_contains(pane->bar_button[i], x, y)) continue;
        if (pane->tabs.len) app_activate(app, pane, pane->active);
        app_run_action(app, k_tab_bar_actions[i]);
        return true;
    }
    if (pane->new_button.w > 0 && rect_contains(pane->new_button, x, y)) {
        app_run_action(app, "new-terminal");
        return true;
    }
    if (pane->preview_button.w > 0 && rect_contains(pane->preview_button, x, y)) {
        app_activate(app, pane, pane->active);
        app->win->focus = FOCUS_EDITOR;
        // With Alt, beside the text instead.
        app_run_action(app,
                       ev->mods & MOD_ALT ? "markdown-preview-to-the-side" : "markdown-preview");
        return true;
    }
    if (rect_contains(pane->tabbar, x, y)) {
        for (usize i = 0; i < pane->tab_rects.len; i++) {
            RectF tr = pane->tab_rects.items[i];
            if (!rect_contains(tr, x, y)) continue;
            // The right end of a tab is its close button (the left one with "close_position":
            // "left"); so is a middle click. With "close_button": "hidden" only the middle
            // button closes.
            bool on_cross = app->settings.tab_close_position == TAB_CLOSE_LEFT
                                ? x < tr.x + px(app, 22)
                                : x > tr.x + tr.w - px(app, 22);
            bool close =
                ev->button == 2 || (on_cross && app->settings.tab_close_button != TAB_CLOSE_HIDDEN);
            if (close && pane->tabs.items[i]->pinned) {
                // A pinned tab shows a pin where the cross was: it unpins.
                app_activate(app, pane, (u32)i);
                app_run_action(app, "pin-tab");
            } else if (close) {
                app_close_tab(app, pane, (u32)i, false);
            } else {
                app_activate(app, pane, (u32)i);
                // It may be on its way to another place: see tab_drag_move.
                if (ev->button == 1) {
                    memset(&app->win->tab_drag, 0, sizeof app->win->tab_drag);
                    app->win->tab_drag.tab = pane->tabs.items[i];
                    app->win->tab_drag.from = pane;
                    app->win->tab_drag.x0 = x;
                    app->win->tab_drag.y0 = y;
                }
                // A preview clicked twice is kept.
                if (ev->clicks == 2) pane->tabs.items[i]->preview = false;
                // A terminal is renamed with a double click.
                if (ev->clicks == 2 && pane == app->win->dock &&
                    pane->tabs.items[i]->kind == TAB_TERMINAL)
                    app_run_action(app, "terminal-rename");
            }
            app->win->focus = app->win->picker.open ? FOCUS_PICKER : FOCUS_EDITOR;
            return true;
        }
        app_activate(app, pane, pane->active);
        return true;
    }
    return false;
}
