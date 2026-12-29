// The icon Wye keeps in the system's menu bar (macOS) and the menu a click on it opens: the
// threads that are not idle, the windows, what opens another, Quit. Every item is a named
// action, so the menu does nothing the palette cannot. documentation/menu-bar-icon.md.
#include "app/agent.h"
#include "app/app.h"
#include "app/icon.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TRAY_ICON = 36 }; // pixels: 18 points, two pixels to a point

static void add_item(Wye *wye, const char *title, const char *action) {
    MenuItem it = {.level = 1, .title = title, .action = action};
    array_push(&wye->tray.items, it);
}

// A line under what the menu already has; none at its top, or under another.
static void add_line(Wye *wye) {
    if (!wye->tray.items.len || array_last(&wye->tray.items).separator) return;
    MenuItem line = {.level = 1, .separator = true, .title = "-"};
    array_push(&wye->tray.items, line);
}

static const char *state_title(int state) {
    static const char *const k_titles[THREAD_STATE_COUNT] = {
        [THREAD_WORKING] = "Working",
        [THREAD_DONE] = "Done",
        [THREAD_FAILED] = "Failed",
        [THREAD_ASKING] = "Asking",
    };
    return k_titles[state];
}

// The threads of every project that are in `state`, each with its project's name.
static void add_threads(Wye *wye, int state) {
    Arena *arena = wye->tray.arena;
    for (usize i = 0; i < wye->apps.len; i++) {
        App *app = wye->apps.items[i];
        Agent *a = app->agent;
        for (u32 k = 0; a && k < a->slots.len; k++) {
            Str id = str_from_cstr(agent_meta_at(a, k)->id);
            if (agent_thread_state(app, id) != state) continue;
            Slot s = agent_slot_at(a, k);
            char title[96];
            agent_slot_title(&s, title, sizeof title);
            Str project = app_window_name(app, app->win, arena);
            add_item(wye,
                     str_cstr(arena, str_fmt(arena, "%s: %s (%.*s)", state_title(state), title,
                                             STR_ARG(project))),
                     str_cstr(arena, str_fmt(arena, "agent-show-thread:%.*s", STR_ARG(id))));
        }
    }
}

u32 tray_menu(void *user, const MenuItem **items) {
    Wye *wye = user;
    if (!wye->tray.arena) wye->tray.arena = arena_new(0);
    Arena *arena = wye->tray.arena;
    arena_clear(arena);
    array_clear(&wye->tray.items);

    // The states are in the order of what most needs the person: a thread that asks first.
    for (int state = THREAD_STATE_COUNT - 1; state > THREAD_IDLE; state--) add_threads(wye, state);
    add_line(wye);
    App *app;
    AppWindow *w;
    for (u32 n = 1; (w = wye_window_at(wye, n, &app)) != NULL; n++) {
        bool front = app == wye->front && w == app->win;
        Str name = app_window_name(app, w, arena);
        add_item(wye, str_cstr(arena, str_fmt(arena, "%s%.*s", front ? "✓ " : "", STR_ARG(name))),
                 str_cstr(arena, str_fmt(arena, "focus-window:%u", n)));
    }
    add_line(wye);
    add_item(wye, "New Window", "new-window");
    add_item(wye, "Open Folder…", "open-folder");
    add_item(wye, "Open Recent…", "open-recent");
    add_line(wye);
    add_item(wye, "Quit Wye", "quit");
    *items = wye->tray.items.items;
    return (u32)wye->tray.items.len;
}

bool tray_choose(App *app, const char *title) {
    const MenuItem *items;
    u32 count = tray_menu(app->wye, &items);
    for (u32 i = 0; i < count; i++) {
        if (items[i].separator || strcmp(items[i].title, title) != 0) continue;
        // The action is run from a copy: what it does may ask for the menu again.
        char action[512];
        snprintf(action, sizeof action, "%s", items[i].action);
        app_run_action(app, action);
        return true;
    }
    return false;
}

u32 tray_count(Wye *wye) {
    u32 count = 0;
    for (usize i = 0; i < wye->apps.len; i++) {
        App *app = wye->apps.items[i];
        Agent *a = app->agent;
        for (u32 k = 0; a && k < a->slots.len; k++) {
            int state = agent_thread_state(app, str_from_cstr(agent_meta_at(a, k)->id));
            count += thread_state_wants_person((ThreadState)state);
        }
    }
    return count;
}

static void show(Wye *wye) {
    u8 *icon = malloc(TRAY_ICON * TRAY_ICON * 4);
    ASSERT(icon);
    icon_render_template(icon, TRAY_ICON);
    platform_tray_show(icon, TRAY_ICON, tray_menu, wye);
    free(icon);
}

bool tray_shot(Wye *wye, const char *path) {
    // A hidden run shows no icon: one is there for as long as its picture takes.
    if (!wye->tray.shown) show(wye);
    platform_tray_set_count(tray_count(wye));
    int width = 0, height = 0;
    u8 *pixels = platform_tray_picture(&width, &height);
    if (wye->tray.shown)
        platform_tray_set_count(wye->tray.count);
    else
        platform_tray_hide();
    bool saved = pixels && window_save_bmp(path, pixels, width, height);
    free(pixels);
    return saved;
}

void tray_tick(Wye *wye) {
    // A hidden run is a script's: it puts nothing on the person's screen.
    if (wye->opt.hidden) return;
    // The setting is the window in front's; with no window open the icon stays as it was.
    bool wanted = wye->front ? wye->front->settings.windows.menu_bar_icon : wye->tray.shown;
    if (wanted && !wye->tray.shown) {
        show(wye);
        wye->tray.count = 0;
    }
    if (!wanted && wye->tray.shown) platform_tray_hide();
    wye->tray.shown = wanted;
    if (!wanted) return;
    u32 count = tray_count(wye);
    if (count != wye->tray.count) platform_tray_set_count(count);
    wye->tray.count = count;
}

void tray_shutdown(Wye *wye) {
    if (wye->tray.shown) platform_tray_hide();
    if (wye->tray.arena) arena_free(wye->tray.arena);
    array_free(&wye->tray.items);
    wye->tray.shown = false;
    wye->tray.arena = NULL;
}
