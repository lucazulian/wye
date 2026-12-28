// Shortcut hints: while they are on, the key of each button's action is drawn over the button's
// corner, in a badge. The buttons of the status bar are known from the bar; other parts of the
// window tell their buttons with app_hint as they draw them.
#include "app/app.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

void app_hint(App *app, RectF rect, const char *action) {
    // Whatever has a hint runs an action: a screen reader gets it as a button.
    a11y_action_button(app, rect, action);
    if (!app->win->hints.on || !action || rect.w <= 0 || app->win->hints.count >= HINT_SPOTS)
        return;
    HintSpot *s = &app->win->hints.spots[app->win->hints.count++];
    s->rect = rect;
    snprintf(s->action, sizeof s->action, "%s", action);
}

void hints_begin(App *app) {
    app->win->hints.count = 0;
}

void hints_toggle(App *app) {
    app->win->hints.on = !app->win->hints.on;
    app->win->hints.count = 0;
    app->win->hints.shown[0] = 0;
    app_set_status(app, "shortcut hints %s", app->win->hints.on ? "shown" : "hidden");
    app->dirty = true;
}

// Where the badge of `r` goes: just right of it, its middle at the button's; above it for a
// button of the status bar, along the bottom of the window. A badge that would cover one
// drawn before is moved up, out of its way.
static RectF place(App *app, RectF r, f32 w, f32 h, const RectF *drawn, u32 count) {
    bool bottom = r.y >= app->win->status_rect.y && app->win->status_rect.h > 0;
    f32 gap = px(app, 2);
    f32 x = bottom ? r.x + (r.w - w) * 0.5f : r.x + r.w + gap;
    if (x + w > (f32)app->win->fb_w - gap) x = r.x - w - gap;
    x = CLAMP(x, gap, MAX((f32)app->win->fb_w - w - gap, gap));
    f32 y = bottom ? r.y - h - gap : r.y + (r.h - h) * 0.5f;
    RectF box = {roundf(x), roundf(MAX(y, gap)), w, h};
    for (u32 tries = 0; tries < 8; tries++) {
        u32 hit = count;
        for (u32 k = 0; k < count && hit == count; k++)
            if (box.x < drawn[k].x + drawn[k].w && drawn[k].x < box.x + box.w &&
                box.y < drawn[k].y + drawn[k].h && drawn[k].y < box.y + box.h)
                hit = k;
        if (hit == count) break;
        // Up when there is room above, else past the badge in the way.
        if (bottom || box.y - h - gap >= gap)
            box.y = box.y - h - gap;
        else
            box.x = drawn[hit].x + drawn[hit].w + gap;
    }
    return box;
}

static RectF badge(App *app, RectF r, const char *keys, const RectF *drawn, u32 count) {
    FontSet *fonts = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fonts);
    f32 pad = px(app, 4);
    f32 w = ceilf(text_width(fonts, str_from_cstr(keys))) + 2 * pad, h = m.line_height + px(app, 2);
    RectF box = place(app, r, w, h, drawn, count);
    gfx_rect_styled(app->win->renderer, box, g_theme.warn, px(app, UI_RADIUS), 0, g_theme.warn);
    draw_text_styled(app->win->renderer, fonts, str_from_cstr(keys), box.x + pad,
                     box.y + px(app, 1) + m.baseline, g_theme.background, box.x, box.x + w,
                     FONT_BOLD);
    return box;
}

// The status bar's items name what their tooltips show the keys of.
static const char *status_action(const char *action) {
    return !strcmp(action, "toggle-file-tree")   ? "focus-file-tree"
           : !strcmp(action, "toggle-git-panel") ? "git-panel"
                                                 : action;
}

void hints_draw(App *app) {
    if (!app->win->hints.on) return;
    for (u32 i = 0; i < app->win->status_count; i++)
        app_hint(app, app->win->status_items[i].rect,
                 status_action(app->win->status_items[i].action));
    usize o = 0;
    app->win->hints.shown[0] = 0;
    RectF drawn[HINT_SPOTS];
    u32 count = 0;
    for (u32 i = 0; i < app->win->hints.count; i++) {
        const HintSpot *spot = &app->win->hints.spots[i];
        char keys[48];
        menus_keys(app, spot->action, keys, sizeof keys);
        if (!keys[0]) continue;
        // A button told twice in one frame has one badge.
        bool seen = false;
        for (u32 k = 0; k < i && !seen; k++)
            seen = !strcmp(app->win->hints.spots[k].action, spot->action) &&
                   app->win->hints.spots[k].rect.x == spot->rect.x &&
                   app->win->hints.spots[k].rect.y == spot->rect.y;
        if (seen) continue;
        drawn[count] = badge(app, spot->rect, keys, drawn, count);
        count++;
        if (o < sizeof app->win->hints.shown)
            o += (usize)snprintf(app->win->hints.shown + o, sizeof app->win->hints.shown - o,
                                 "%s%s %s", o ? "\n" : "", spot->action, keys);
    }
}
