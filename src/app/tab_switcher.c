// tab_switcher: Ctrl+Tab lists the tabs of the editor panes in the order they were last used,
// with the one used before the current one chosen. While Ctrl stays down, each Tab chooses the
// next one (Shift+Tab the one before); letting Ctrl go opens it. Opened from the palette or a
// menu, it is a list like the others: Enter opens, Escape closes, typing filters.
#include "app.h"

#include <stdio.h>
#include <stdlib.h>

static void switcher_answer(App *app, const PickItem *item, Str text);

static bool showing(const App *app) {
    return app->win->switcher.open && app->win->picker.open &&
           app->win->picker.accept == switcher_answer;
}

static void collect(App *app, Pane *p) {
    if (!p) return;
    if (p->split) {
        collect(app, p->a);
        collect(app, p->b);
        return;
    }
    for (usize i = 0; i < p->tabs.len; i++) array_push(&app->win->switcher.tabs, p->tabs.items[i]);
}

static Pane *pane_of(Pane *p, const Tab *t, u32 *index) {
    if (!p) return NULL;
    if (p->split) {
        Pane *found = pane_of(p->a, t, index);
        return found ? found : pane_of(p->b, t, index);
    }
    for (u32 i = 0; i < p->tabs.len; i++)
        if (p->tabs.items[i] == t) {
            *index = i;
            return p;
        }
    return NULL;
}

// Most recently used first; tabs never made active keep the order of the panes.
static int by_use(const void *a, const void *b) {
    const Tab *x = *(Tab *const *)a, *y = *(Tab *const *)b;
    return x->used == y->used ? 0 : x->used > y->used ? -1 : 1;
}

static void tab_label(App *app, const Tab *t, PickItem *item) {
    ArenaMark scratch = scratch_begin(NULL);
    Str name = S("");
    switch (t->kind) {
    case TAB_CONTAINERS:
        name = S("Containers");
        break;
    case TAB_STATS:
        name = S("Statistics");
        break;
    case TAB_BROWSER:
        name = t->od && t->od->title ? str_from_cstr(t->od->title) : S("Browser");
        break;
    case TAB_KUBE:
        name = S("Kubernetes");
        break;
    case TAB_SETTINGS:
        name = S("Settings");
        break;
    case TAB_NOTEBOOK:
        break; // named by its file
    case TAB_TERMINAL:
        name = S("Terminal");
        break;
    default:
        if (t->od) name = app_display_path(app, t->od, scratch.arena);
        break;
    }
    bool dirty = t->od && app_is_dirty(t->od);
    snprintf(item->label, sizeof item->label, "%.*s", STR_ARG(name));
    snprintf(item->detail, sizeof item->detail, "%s%s", t->pinned ? "pinned " : "",
             dirty ? "unsaved" : "");
    scratch_end(scratch);
}

static void switcher_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    app->win->switcher.open = app->win->switcher.held = false;
    if (item->ref >= app->win->switcher.tabs.len) return;
    Tab *t = app->win->switcher.tabs.items[item->ref];
    u32 index;
    Pane *p = pane_of(app->win->root_pane, t, &index);
    if (!p) return; // closed meanwhile
    app->win->active_pane = p;
    app_activate(app, p, index);
    app->win->focus = FOCUS_EDITOR;
}

void act_tab_switcher(App *app, int backward, int b) {
    UNUSED(b);
    Picker *pk = &app->win->picker;
    if (showing(app)) {
        picker_move(app, backward ? -1 : 1);
        return;
    }
    array_clear(&app->win->switcher.tabs);
    collect(app, app->win->root_pane);
    u32 n = (u32)app->win->switcher.tabs.len;
    if (!n) return;
    qsort(app->win->switcher.tabs.items, n, sizeof(Tab *), by_use);
    array_clear(&pk->all);
    for (u32 i = 0; i < n; i++) {
        PickItem item = {.ref = i};
        tab_label(app, app->win->switcher.tabs.items[i], &item);
        array_push(&pk->all, item);
    }
    picker_open_list(app, "Tabs", switcher_answer);
    // The tab used before this one; backwards, the one used longest ago.
    pk->preselect = n < 2 ? 0 : backward ? n - 1 : 1;
    app->win->switcher.open = true;
    app->win->switcher.held = (app->win->key_down_mods & MOD_CTRL) != 0;
}

void tab_switcher_mods(App *app, u32 mods) {
    if (!app->win->switcher.held) return;
    if (!showing(app)) {
        app->win->switcher.held = app->win->switcher.open = false;
        return;
    }
    if (!(mods & MOD_CTRL)) picker_accept(app);
}

void tab_switcher_note_active(App *app) {
    if (app->win->switcher.open && !showing(app))
        app->win->switcher.open = app->win->switcher.held = false;
    Tab *t = app_active_tab(app);
    if (!t || t == app->win->tab_use_last) return;
    app->win->tab_use_last = t;
    t->used = ++app->tab_use_count;
}
