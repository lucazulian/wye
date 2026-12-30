// Zen mode: the text alone. The docks and the terminals are put away and
// come back as they were; the tab bar, the status bar and the gutter's numbers go, as the
// "zen_mode" settings say; the text stands in a column in the middle of the window;
// the window may go full screen. The status bar comes back over the text while
// the pointer is at the bottom of the window, so its button can end it.
#include "app/app.h"

#include <math.h>

bool zen_tab_bar_shown(const App *app) {
    return app->settings.show_tab_bar && !(app->win->zen.on && app->settings.zen.hide_tab_bar);
}

bool zen_status_bar_shown(const App *app) {
    return app->settings.show_status_bar &&
           !(app->win->zen.on && app->settings.zen.hide_status_bar);
}

void zen_apply_look(App *app) {
    const Settings *s = &app->settings;
    bool hide = app->win->zen.on && s->zen.hide_line_numbers;
    g_look.line_numbers = s->line_numbers && !hide;
    g_look.git_gutter = s->git_gutter && !hide;
    g_look.blame_gutter = app->git.blame_gutter && !hide;
    g_look.gutter_folds = s->gutter_folds && !hide;
    g_look.gutter_runnables = s->gutter_runnables && !hide;
    g_look.minimap = s->minimap_show == MINIMAP_ALWAYS && !app->win->zen.on;
}

RectF zen_text_rect(App *app, const Pane *p, RectF content) {
    if (!app->win->zen.on || !app->settings.zen.center_layout || p == app->win->dock)
        return content;
    const Tab *t = p->tabs.len ? p->tabs.items[MIN(p->active, (u32)p->tabs.len - 1)] : NULL;
    if (!t || t->kind != TAB_TEXT) return content;
    // The columns, and the gutter and the scroll bar beside them, as the view last had them.
    f32 bar = g_look.scrollbar_width > 0 ? g_look.scrollbar_width : 12;
    f32 w = ceilf((f32)app->settings.zen.max_width * digit_width(app->win->fonts) +
                  t->view.gutter_w + px(app, bar + 8));
    if (w >= content.w) return content;
    content.x += roundf((content.w - w) * 0.5f);
    content.w = w;
    return content;
}

static void enter(App *app) {
    app->win->zen.terminal = app->win->dock_visible;
    for (u32 i = 0; i < SIDE_DOCKS; i++) {
        SideDock *d = &app->win->docks[i];
        app->win->zen.docks[i] = d->visible;
        if (d->visible) app_hide_side(app, d->side);
    }
    if (app->win->active_pane == app->win->dock) app_leave_dock(app);
    app->win->dock_visible = false;
    // A hidden window never takes the screen.
    app->win->zen.made_full_screen = false;
    if (app->settings.zen.full_screen && app->win->window && !app->opt.hidden &&
        !window_fullscreen(app->win->window)) {
        window_set_fullscreen(app->win->window, true);
        app->win->zen.made_full_screen = true;
    }
    app->win->zen.on = true;
    app->win->zen.reveal = false;
}

void zen_leave(App *app) {
    if (!app->win->zen.on) return;
    app->win->zen.on = false;
    app->win->zen.reveal = false;
    for (u32 i = 0; i < SIDE_DOCKS; i++) app->win->docks[i].visible = app->win->zen.docks[i];
    if (app->win->zen.terminal && app->win->dock->tabs.len) app->win->dock_visible = true;
    if (app->win->zen.made_full_screen && app->win->window)
        window_set_fullscreen(app->win->window, false);
    app->win->zen.made_full_screen = false;
    zen_apply_look(app);
    app->dirty = true;
}

void act_zen(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    if (app->win->zen.on) {
        zen_leave(app);
        return;
    }
    enter(app);
    zen_apply_look(app);
    app->dirty = true;
}

void zen_mouse_move(App *app, f32 x, f32 y) {
    UNUSED(x);
    bool hidden =
        app->win->zen.on && app->settings.zen.hide_status_bar && app->settings.show_status_bar;
    // It comes at the very edge, and stays while the pointer is on it.
    f32 edge = (f32)app->win->fb_h - (app->win->zen.reveal ? status_bar_height(app) : px(app, 4));
    bool reveal = hidden && y >= edge && y <= (f32)app->win->fb_h;
    if (reveal != app->win->zen.reveal) app->dirty = true;
    app->win->zen.reveal = reveal;
}
