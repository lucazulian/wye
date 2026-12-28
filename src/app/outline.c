// The symbols of a file, from its syntax tree's outline query: kept per document, listed by
// the Outline panel, and shown as breadcrumbs under the tab bar. The text view keeps the
// headers of the scopes around its top line at the top (sticky lines, editor_view.c).
#include "app/app.h"

#include "base/fuzzy.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define CRUMB_SYMBOLS 8

static f32 row_height(const App *app) {
    return fontset_metrics(app->win->ui_fonts).line_height + px(app, g_look.row_padding);
}

const Outline *outline_of(OpenDoc *od) {
    if (!od || !od->syntax || od->multi) return NULL;
    u64 gen = syntax_generation(od->syntax);
    if (!od->outline_arena || od->outline_gen != gen) {
        array_clear(&od->outline);
        if (od->outline_arena) arena_free(od->outline_arena);
        od->outline_arena = arena_new(0);
        syntax_outline(od->syntax, od->outline_arena, &od->outline);
        od->outline_gen = gen;
    }
    return &od->outline;
}

const CodeCells *cells_of(OpenDoc *od) {
    if (!od || !od->syntax || od->multi) return NULL;
    u64 gen = syntax_generation(od->syntax);
    if (!od->cells_arena || od->cells_gen != gen) {
        array_clear(&od->cells);
        if (od->cells_arena) arena_free(od->cells_arena);
        od->cells_arena = arena_new(0);
        syntax_cells(od->syntax, od->cells_arena, &od->cells);
        od->cells_gen = gen;
    }
    return &od->cells;
}

void outline_doc_free(OpenDoc *od) {
    array_free(&od->outline);
    if (od->outline_arena) arena_free(od->outline_arena);
    od->outline_arena = NULL;
    array_free(&od->cells);
    if (od->cells_arena) arena_free(od->cells_arena);
    od->cells_arena = NULL;
}

// The innermost item around an offset, or -1.
static i64 innermost(const Outline *o, u32 offset) {
    u32 path[32];
    u32 n = o ? outline_enclosing(o->items, o->len, offset, path, ARRAY_LEN(path)) : 0;
    return n ? (i64)path[n - 1] : -1;
}

// Puts the cursor of the file's tab at an item, and the view on it.
static void jump(App *app, Tab *tab, const OutlineItem *it) {
    editor_set_cursor(tab->ed, it->offset);
    tab->view.seen_revision = 0;
    app->dirty = true;
}

// --- the panel -------------------------------------------------------------------------

static Tab *panel_tab(App *app) {
    Tab *t = app_text_tab(app);
    return t && !t->od->multi ? t : NULL;
}

// The rows of the panel: every item, or those that match the filter.
static const Outline *panel_rows(App *app, Tab *tab) {
    struct OutlinePanel *p = &app->win->outline_panel;
    array_clear(&p->rows);
    const Outline *o = tab ? outline_of(tab->od) : NULL;
    if (!o) return NULL;
    Str filter = str_from_cstr(p->filter);
    for (usize i = 0; i < o->len; i++) {
        i32 score;
        if (!filter.len || fuzzy_match(filter, o->items[i].name, &score, NULL))
            array_push(&p->rows, (u32)i);
    }
    if (p->selected >= p->rows.len) p->selected = p->rows.len ? (u32)p->rows.len - 1 : 0;
    return o;
}

void outline_panel_draw(App *app, RectF area) {
    struct OutlinePanel *p = &app->win->outline_panel;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    f32 pad = px(app, UI_PANEL_PAD), rh = row_height(app);
    bool focused = app->win->focus == FOCUS_OUTLINE;
    Tab *tab = panel_tab(app);
    const Outline *o = panel_rows(app, tab);
    // The filter, typed while the panel has the keyboard.
    RectF field = {area.x, area.y, area.w, rh};
    f32 baseline = field.y + roundf((rh - m.line_height) * 0.5f) + m.baseline;
    if (p->filter[0])
        draw_text(r, app->win->ui_fonts, str_from_cstr(p->filter), area.x + pad, baseline,
                  g_theme.text, area.x, area.x + area.w);
    else
        draw_text(r, app->win->ui_fonts, focused ? S("Type to filter") : S("Symbols"), area.x + pad,
                  baseline, g_theme.dim, area.x, area.x + area.w);
    gfx_rect(r, (RectF){area.x, field.y + rh - 1, area.w, ui_hair(app)}, g_theme.panel_border);
    RectF list = {area.x, area.y + rh, area.w, MAX(area.h - rh, 0)};
    p->list = list;
    p->row_h = rh;
    if (!o || !p->rows.len) {
        const char *why = !tab            ? "No file."
                          : !o || !o->len ? "No symbols in this file."
                                          : "No symbol matches.";
        draw_text(r, app->win->ui_fonts, str_from_cstr(why), list.x + pad,
                  list.y + px(app, 4) + m.baseline, g_theme.dim, list.x, list.x + list.w);
        return;
    }
    // The item around the cursor is marked; the selection follows it when the cursor moves.
    u32 head = sel_head(editor_primary(tab->ed));
    i64 current = innermost(o, head);
    if (p->doc != tab->od || head != p->cursor_seen) {
        p->doc = tab->od;
        p->cursor_seen = head;
        for (u32 i = 0; current >= 0 && i < p->rows.len; i++) {
            if (p->rows.items[i] != (u32)current) continue;
            p->selected = i;
            f64 top = (f64)i * rh;
            if (top < p->scroll) p->scroll = top;
            if (top + rh > p->scroll + list.h) p->scroll = top + rh - list.h;
        }
    }
    if (focused) {
        f64 top = (f64)p->selected * rh;
        if (top < p->scroll) p->scroll = top;
        if (top + rh > p->scroll + list.h) p->scroll = top + rh - list.h;
    }
    p->scroll = CLAMP(p->scroll, 0, MAX((f64)p->rows.len * rh - list.h, 0));
    gfx_clip(r, &list);
    bool indent = !p->filter[0];
    a11y_group(app, S("symbols"), A11Y_TREE, S("Symbols"), list);
    for (u32 i = (u32)(p->scroll / rh); i < p->rows.len; i++) {
        f32 y = list.y + (f32)((f64)i * rh - p->scroll);
        if (y > list.y + list.h) break;
        const OutlineItem *it = &o->items[p->rows.items[i]];
        RectF row = {list.x, y, list.w, rh};
        A11yNode *node = a11y_node(app, S(""), A11Y_TREE_ITEM, it->name, row);
        if (node) {
            node->actions = A11Y_PRESS;
            node->level = it->depth + 1;
            node->index = i + 1;
            node->count = (u32)p->rows.len;
            if (i == p->selected)
                node->state |= focused ? A11Y_SELECTED | A11Y_FOCUSED : A11Y_SELECTED;
        }
        if (i == p->selected)
            gfx_rect(r, row, focused ? g_theme.selection : g_theme.line_highlight);
        if ((i64)p->rows.items[i] == current)
            gfx_rect(r, (RectF){list.x, y, MAX(2, px(app, 2)), rh}, g_theme.accent);
        f32 x = list.x + pad + (indent ? (f32)MIN(it->depth, 12) * px(app, 12) : 0);
        f32 base = y + roundf((rh - m.line_height) * 0.5f) + m.baseline;
        x = draw_text(r, app->win->ui_fonts, it->name, x, base, g_theme.text, list.x,
                      list.x + list.w);
        char line[16];
        int n = snprintf(line, sizeof line, "%u", it->row + 1);
        f32 w = text_width(app->win->ui_fonts, (Str){line, (usize)n});
        if (x + px(app, 8) + w < list.x + list.w - pad)
            draw_text(r, app->win->ui_fonts, (Str){line, (usize)n}, list.x + list.w - pad - w, base,
                      g_theme.dim, list.x, list.x + list.w);
    }
    a11y_group_end(app);
    scrollbar_draw(app, p, list, p->scroll, MAX((f64)p->rows.len * rh - list.h, 0), 0, 0);
    gfx_clip(r, NULL);
}

void outline_panel_click(App *app, const Event *ev) {
    struct OutlinePanel *p = &app->win->outline_panel;
    app->win->focus = FOCUS_OUTLINE;
    app->dirty = true;
    if (!rect_contains(p->list, ev->x, ev->y) || p->row_h <= 0) return;
    Tab *tab = panel_tab(app);
    const Outline *o = panel_rows(app, tab);
    u32 i = (u32)(((f64)(ev->y - p->list.y) + p->scroll) / p->row_h);
    if (!o || i >= p->rows.len) return;
    p->selected = i;
    jump(app, tab, &o->items[p->rows.items[i]]);
    // A double click goes on to the text.
    if (ev->clicks >= 2) app->win->focus = FOCUS_EDITOR;
}

void outline_panel_scroll(App *app, f64 dy) {
    struct OutlinePanel *p = &app->win->outline_panel;
    p->scroll = MAX(p->scroll + dy, 0); // clamped when drawn
    app->dirty = true;
}

void outline_type(App *app, Str text) {
    struct OutlinePanel *p = &app->win->outline_panel;
    usize len = strlen(p->filter);
    for (usize i = 0; i < text.len && len + 1 < sizeof p->filter; i++)
        if ((u8)text.ptr[i] >= ' ') p->filter[len++] = text.ptr[i];
    p->filter[len] = 0;
    p->selected = 0;
    p->scroll = 0;
    app->dirty = true;
}

void act_outline(App *app, int what, int b) {
    UNUSED(b);
    struct OutlinePanel *p = &app->win->outline_panel;
    Tab *tab = panel_tab(app);
    const Outline *o = panel_rows(app, tab);
    app->dirty = true;
    switch (what) {
    case OUTLINE_PANEL:
        app_toggle_side(app, SIDE_OUTLINE, FOCUS_OUTLINE);
        break;
    case OUTLINE_NEXT:
        if (p->selected + 1 < p->rows.len) p->selected++;
        if (o && p->rows.len) jump(app, tab, &o->items[p->rows.items[p->selected]]);
        break;
    case OUTLINE_PREVIOUS:
        if (p->selected > 0) p->selected--;
        if (o && p->rows.len) jump(app, tab, &o->items[p->rows.items[p->selected]]);
        break;
    case OUTLINE_OPEN:
        if (o && p->rows.len) jump(app, tab, &o->items[p->rows.items[p->selected]]);
        app->win->focus = FOCUS_EDITOR;
        break;
    case OUTLINE_ERASE: {
        usize len = strlen(p->filter);
        // A whole UTF-8 character at a time.
        while (len > 0 && ((u8)p->filter[--len] & 0xC0) == 0x80) {
        }
        p->filter[len] = 0;
        break;
    }
    case OUTLINE_ESCAPE:
        if (p->filter[0])
            p->filter[0] = 0;
        else
            app->win->focus = FOCUS_EDITOR;
        break;
    default:
        break;
    }
}

// --- breadcrumbs ---------------------------------------------------------------------

f32 crumbs_height(const App *app) {
    return row_height(app);
}

static f32 crumb(App *app, Pane *p, Str text, f32 x, f32 baseline, Color color, i64 offset) {
    f32 w = text_width(app->win->fonts, text);
    RectF r = {x, p->crumbs.y, w, p->crumbs.h};
    array_push(&p->crumb_items, ((Crumb){r, offset}));
    return draw_text(app->win->renderer, app->win->fonts, text, x, baseline, color, p->crumbs.x,
                     p->crumbs.x + p->crumbs.w);
}

void crumbs_draw(App *app, Pane *p) {
    array_clear(&p->crumb_items);
    if (p->crumbs.h <= 0 || !p->tabs.len) return;
    Tab *tab = p->tabs.items[MIN(p->active, (u32)p->tabs.len - 1)];
    Renderer *r = app->win->renderer;
    // In the text's font: a path and the names of symbols read as code.
    FontMetrics m = fontset_metrics(app->win->fonts);
    gfx_rect(r, p->crumbs, g_theme.background);
    gfx_rect(r, (RectF){p->crumbs.x, p->crumbs.y + p->crumbs.h - 1, p->crumbs.w, ui_hair(app)},
             g_theme.gutter_line);
    f32 baseline = p->crumbs.y + roundf((p->crumbs.h - m.line_height) * 0.5f) + m.baseline;
    f32 x = p->crumbs.x + px(app, 10), gap = px(app, 6);
    Str sep = S("\xe2\x80\xba"); // ›
    ArenaMark scratch = scratch_begin(NULL);
    // The file, by the path the person knows it by.
    x = crumb(app, p, app_display_path(app, tab->od, scratch.arena), x, baseline, g_theme.dim, -1);
    const Outline *o = outline_of(tab->od);
    u32 path[CRUMB_SYMBOLS];
    u32 n = o ? outline_enclosing(o->items, o->len, sel_head(editor_primary(tab->ed)), path,
                                  CRUMB_SYMBOLS)
              : 0;
    for (u32 i = 0; i < n; i++) {
        x = draw_text(r, app->win->fonts, sep, x + gap, baseline, g_theme.dim, p->crumbs.x,
                      p->crumbs.x + p->crumbs.w);
        const OutlineItem *it = &o->items[path[i]];
        x = crumb(app, p, it->name, x + gap, baseline, i + 1 == n ? g_theme.text : g_theme.dim,
                  it->offset);
    }
    scratch_end(scratch);
}

bool crumbs_click(App *app, Pane *p, f32 x, f32 y) {
    if (p->crumbs.h <= 0 || !rect_contains(p->crumbs, x, y)) return false;
    for (usize i = 0; i < p->crumb_items.len; i++) {
        const Crumb *c = &p->crumb_items.items[i];
        if (x < c->rect.x || x > c->rect.x + c->rect.w) continue;
        app_activate(app, p, p->active);
        if (c->offset < 0) {
            app_run_action(app, "reveal-in-file-tree");
            return true;
        }
        Tab *tab = p->tabs.items[p->active];
        editor_set_cursor(tab->ed, (u32)c->offset);
        tab->view.seen_revision = 0;
        app->win->focus = FOCUS_EDITOR;
        app->dirty = true;
        return true;
    }
    return true;
}
