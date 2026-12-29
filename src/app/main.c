// wye: the editor.
//
//   wye [options] [file or folder]
//     --size PT          font size in points (overrides the settings)
//     --wrap             start with soft wrap on
//     --line N           open the file with the cursor on line N
//     --no-session       neither restore nor save the session
//     --demo-peer        simulate a second replica typing in the first file
//     --host SOCKET      share the file with another wye on this machine
//     --join SOCKET      edit the file another wye is sharing
//     --no-lsp           do not start language servers
//     --continuous       redraw every refresh even when nothing changes
//     --no-vsync         do not wait for the display (benchmarking)
//     --bench SECONDS    auto-scroll for SECONDS, print frame statistics, exit
//     --bench-type       with --bench: type in the middle of the file instead of scrolling
//     --bench-lsp        with --bench: keep language servers running
//     --bench-windows N  with --bench: open N more windows first, print what each cost
//     --bench-record     with --bench: record the window while it runs (record.* settings)
//     --bench-containers with --bench: the Containers tab on a generated scene of 200
//                        containers, between the overview and zoom 1
//     --screenshot PATH  draw a frame, save it as a BMP, exit
//     --script FILE      feed input events from a file (see "scripted input" below)
//     --hidden           do not show the window (scripts and screenshots)
//     --test FILE        run an application test: hidden, a header, a controlled clock,
//                        exit status 0 passed, 1 failed, 2 malformed (see "application tests")
#include "app/app.h"

#include "net/control.h"
#include "net/instance.h"

#include "app/icon.h"
#include "base/arena.h"
#include "base/regex.h"
#include "base/utf8.h"
#include "debug/gdb_adapter.h"
#include "platform/os.h"
#include "platform/process.h"

#include <limits.h>
#include <unistd.h>
#include <sys/stat.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_font_candidates[] = {
#if OS_MACOS
    "/System/Library/Fonts/Menlo.ttc",
    "/System/Library/Fonts/Monaco.ttf",
    "/System/Library/Fonts/Apple Color Emoji.ttc",
    "/System/Library/Fonts/Hiragino Sans GB.ttc",
    "/System/Library/Fonts/Apple Symbols.ttf",
    "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
#else
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
    "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
    "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
#endif
};

// The interface's font when the settings name none: the system's. The first that
// exists is taken; with none of them the interface keeps the text's font.
static const char *const k_ui_font_candidates[] = {
#if OS_MACOS
    "/System/Library/Fonts/SFNS.ttf",
    "/System/Library/Fonts/HelveticaNeue.ttc",
#else
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
#endif
};

// The font sets of windows that draw their text alike: the same fonts at the same sizes in
// pixels, so windows on displays of one density share them, with their shaping caches and
// their one glyph atlas. A window on a display of another density has another group.
struct FontGroup {
    char made_from[4096]; // the names of the fonts, and which parts have a set of their own
    char sizes[768];      // their sizes in pixels, line heights and features, as set now
    u32 users;            // windows drawing with it
    FontSet *fonts, *ui_fonts, *area[4];
    // What the settings' font names were found as: the text's font and its fallbacks.
    char text_paths[5][1024];
    u32 text_count;
    // What other parts keep beside the sets (app_font_part), and how each is freed.
    void *parts[FONT_PART_COUNT];
    void (*free_part[FONT_PART_COUNT])(void *block);
};

void *app_font_part(App *app, FontPart part, usize size, void (*free_part)(void *block)) {
    FontGroup *g = app->win->font_group;
    ASSERT(g && part < FONT_PART_COUNT);
    if (!g->parts[part]) {
        g->parts[part] = calloc(1, size);
        ASSERT(g->parts[part]);
        g->free_part[part] = free_part;
    }
    return g->parts[part];
}

u32 app_font_paths(App *app, const char **out, u32 max) {
    const FontGroup *g = app->win->font_group;
    u32 n = 0;
    for (u32 i = 0; g && i < g->text_count && n < max; i++) out[n++] = g->text_paths[i];
    for (usize i = 0; i < ARRAY_LEN(k_font_candidates) && n < max; i++)
        out[n++] = k_font_candidates[i];
    return n;
}

// Finds a font of the settings, saying so when it is not there.
bool app_resolve_font(App *app, const char *name, char *out, usize cap) {
    if (!name[0]) return false;
    char dirs[OS_FONT_DIRS][512];
    u32 count = os_font_dirs(dirs);
    if (font_find(name, dirs, count, out, cap) && os_file_info(out).exists) return true;
    app_set_status(app, "font \"%s\" not found; using the built-in one", name);
    return false;
}

bool app_ui_font_path(App *app, char *out, usize cap) {
    // A family name is looked for through the font folders: once per name, not at every
    // change of size.
    static char last[512] = "\x01", path[1024];
    static bool found;
    const char *name = app->settings.ui_font;
    if (strcmp(name, last) != 0) {
        snprintf(last, sizeof last, "%s", name);
        found = false;
        if (name[0] && strcmp(name, UI_FONT_TEXT) != 0) {
            found = app_resolve_font(app, name, path, sizeof path);
        } else if (!name[0]) {
            for (usize i = 0; i < ARRAY_LEN(k_ui_font_candidates) && !found; i++) {
                found = os_file_info(k_ui_font_candidates[i]).exists;
                if (found) snprintf(path, sizeof path, "%s", k_ui_font_candidates[i]);
            }
        }
    }
    if (found) snprintf(out, cap, "%s", path);
    return found;
}

static void font_group_free(Wye *wye, FontGroup *g) {
    for (usize i = 0; i < wye->font_groups.len; i++)
        if (wye->font_groups.items[i] == g) {
            array_remove(&wye->font_groups, i);
            break;
        }
    // The sets other parts made from these draw into the same atlas, and go first.
    for (u32 i = 0; i < FONT_PART_COUNT; i++) {
        if (!g->parts[i]) continue;
        if (g->free_part[i]) g->free_part[i](g->parts[i]);
        free(g->parts[i]);
    }
    int w, h, y0, y1;
    gfx_atlas_forget(fontset_atlas(g->fonts, &w, &h, &y0, &y1));
    for (u32 i = 0; i < ARRAY_LEN(g->area); i++)
        if (g->area[i] != g->ui_fonts && g->area[i] != g->fonts) fontset_free(g->area[i]);
    if (g->ui_fonts != g->fonts) fontset_free(g->ui_fonts);
    fontset_free(g->fonts);
    free(g);
}

// The window draws with the sets of `g` from now on (NULL: with none); a group no window
// draws with is freed.
static void window_take_fonts(App *app, FontGroup *g) {
    AppWindow *w = app->win;
    FontGroup *old = w->font_group;
    if (old == g) return;
    if (g) g->users++;
    w->font_group = g;
    w->fonts = g ? g->fonts : NULL;
    w->ui_fonts = g ? g->ui_fonts : NULL;
    w->tab_fonts = g ? g->area[0] : NULL;
    w->tree_fonts = g ? g->area[1] : NULL;
    w->status_fonts = g ? g->area[2] : NULL;
    w->term_fonts = g ? g->area[3] : NULL;
    if (old && --old->users == 0) font_group_free(app->wye, old);
}

void app_release_fonts(App *app) {
    window_take_fonts(app, NULL);
}

// Whether a part of the window needs a set of its own.
static bool area_own(const AreaFont *a) {
    return a->font[0] || a->size > 0;
}

// What the sizes of a group are for these settings on a display of this density.
typedef struct FontSizes {
    f32 size, ui_size, area[4], area_line[4];
    const char *area_features[4];
} FontSizes;

static void font_group_resize(FontGroup *g, const Settings *s, const FontSizes *z) {
    if (fontset_metrics(g->fonts).size != z->size) fontset_set_size(g->fonts, z->size);
    fontset_set_line_height(g->fonts, s->line_height);
    fontset_set_features(g->fonts, s->font_features);
    if (g->ui_fonts != g->fonts) {
        if (fontset_metrics(g->ui_fonts).size != z->ui_size)
            fontset_set_size(g->ui_fonts, z->ui_size);
        fontset_set_features(g->ui_fonts, s->ui_font_features);
    }
    for (u32 i = 0; i < ARRAY_LEN(g->area); i++) {
        FontSet *fs = g->area[i];
        if (fs == g->fonts || fs == g->ui_fonts) continue;
        if (fontset_metrics(fs).size != z->area[i]) fontset_set_size(fs, z->area[i]);
        fontset_set_line_height(fs, z->area_line[i]);
        fontset_set_features(fs, z->area_features[i]);
    }
}

static FontGroup *font_group_new(App *app, const char *made_from, bool own_ui, bool ui_found,
                                 const char *ui_path, const FontSizes *z) {
    const Settings *s = &app->settings;
    const AreaFont *areas[] = {&s->tab_font, &s->tree_font, &s->status_font, &s->terminal_font};
    bool term_own = area_own(&s->terminal_font) || s->terminal_line_height > 0;
    FontGroup *g = calloc(1, sizeof *g);
    ASSERT(g);
    snprintf(g->made_from, sizeof g->made_from, "%s", made_from);
    if (app_resolve_font(app, s->font, g->text_paths[0], sizeof g->text_paths[0])) g->text_count++;
    for (u32 i = 0; i < ARRAY_LEN(s->font_fallbacks); i++)
        if (app_resolve_font(app, s->font_fallbacks[i], g->text_paths[g->text_count],
                             sizeof g->text_paths[0]))
            g->text_count++;
    const char *paths[ARRAY_LEN(g->text_paths) + ARRAY_LEN(k_font_candidates)];
    u32 count = 0;
    for (u32 i = 0; i < g->text_count; i++) paths[count++] = g->text_paths[i];
    for (usize i = 0; i < ARRAY_LEN(k_font_candidates); i++) paths[count++] = k_font_candidates[i];
    g->fonts = fontset_new(paths, count, z->size);
    if (!g->fonts) {
        free(g);
        return NULL;
    }
    g->ui_fonts = g->fonts;
    const char *ui_paths[1 + ARRAY_LEN(paths)];
    u32 ui_count = 0;
    if (ui_found) ui_paths[ui_count++] = ui_path;
    for (u32 i = 0; i < count; i++) ui_paths[ui_count++] = paths[i];
    if (own_ui) {
        FontSet *ui = fontset_new_shared(g->fonts, ui_paths, ui_count, z->ui_size);
        if (ui) g->ui_fonts = ui;
    }
    // Tabs, the file tree and the status bar follow the interface's font; terminals
    // the text's. Each named font goes first, before the fonts of what it follows.
    for (u32 i = 0; i < ARRAY_LEN(areas); i++) {
        bool text = areas[i] == &s->terminal_font;
        g->area[i] = text ? g->fonts : g->ui_fonts;
        if (!(text ? term_own : area_own(areas[i]))) continue;
        char own[1024];
        const char *list[1 + ARRAY_LEN(ui_paths)];
        u32 n = 0;
        if (app_resolve_font(app, areas[i]->font, own, sizeof own)) list[n++] = own;
        for (u32 k = 0; k < (text ? count : ui_count); k++)
            list[n++] = text ? paths[k] : ui_paths[k];
        FontSet *fs = fontset_new_shared(g->fonts, list, n, text ? z->size : z->ui_size);
        if (fs) g->area[i] = fs;
    }
    array_push(&app->wye->font_groups, g);
    return g;
}

bool app_update_fonts(App *app) {
    AppWindow *w = app->win;
    const Settings *s = &app->settings;
    const AreaFont *areas[] = {&s->tab_font, &s->tree_font, &s->status_font, &s->terminal_font};
    bool term_own = area_own(&s->terminal_font) || s->terminal_line_height > 0;
    // The interface has a set of its own unless it takes the text's font at the text's size.
    char ui_path[1024];
    bool ui_found = app_ui_font_path(app, ui_path, sizeof ui_path);
    bool own_ui = ui_found || s->ui_font_size > 0 || s->ui_font_features[0];
    char made_from[sizeof((FontGroup *)0)->made_from];
    snprintf(made_from, sizeof made_from, "%s|%s|%s|%s|%s|%s|%d|%s|%s|%s|%s|%d%d%d%d", s->font,
             s->font_fallbacks[0], s->font_fallbacks[1], s->font_fallbacks[2], s->font_fallbacks[3],
             s->ui_font, own_ui, areas[0]->font, areas[1]->font, areas[2]->font, areas[3]->font,
             area_own(areas[0]), area_own(areas[1]), area_own(areas[2]), term_own);
    FontSizes z = {.size = s->font_size * w->scale};
    f32 ui_pt = s->ui_font_size > 0 ? s->ui_font_size : s->font_size;
    z.ui_size = ui_pt * w->scale;
    for (u32 i = 0; i < ARRAY_LEN(areas); i++) {
        bool text = areas[i] == &s->terminal_font;
        z.area[i] = (areas[i]->size > 0 ? areas[i]->size : text ? s->font_size : ui_pt) * w->scale;
        z.area_line[i] = text && s->terminal_line_height > 0 ? s->terminal_line_height
                         : text                              ? s->line_height
                                                             : 0;
        z.area_features[i] = text ? s->font_features : s->ui_font_features;
    }
    char sizes[sizeof((FontGroup *)0)->sizes];
    snprintf(sizes, sizeof sizes, "%.3f|%.3f|%.3f|%.3f|%.3f|%.3f|%.3f|%.3f|%s|%s", (double)z.size,
             (double)z.ui_size, (double)z.area[0], (double)z.area[1], (double)z.area[2],
             (double)z.area[3], (double)s->line_height, (double)z.area_line[3], s->font_features,
             s->ui_font_features);
    FontGroup *g = w->font_group;
    app->dirty = true;
    if (g && !strcmp(g->made_from, made_from) && !strcmp(g->sizes, sizes)) return true;
    // Another window already draws its text this way: with its sets.
    Wye *wye = app->wye;
    for (usize i = 0; i < wye->font_groups.len; i++) {
        FontGroup *other = wye->font_groups.items[i];
        if (!strcmp(other->made_from, made_from) && !strcmp(other->sizes, sizes)) {
            window_take_fonts(app, other);
            return true;
        }
    }
    // The only window of its group changes the sets themselves, which keeps their fonts
    // loaded. One of several leaves the others theirs.
    if (!g || g->users > 1 || strcmp(g->made_from, made_from) != 0) {
        FontGroup *made = font_group_new(app, made_from, own_ui, ui_found, ui_path, &z);
        if (!made) return w->fonts != NULL;
        window_take_fonts(app, made);
        g = made;
    }
    font_group_resize(g, s, &z);
    snprintf(g->sizes, sizeof g->sizes, "%s", sizes);
    return true;
}

static void wake_main(void *user) {
    platform_wake();
}

static void sync_size(App *app) {
    f32 scale;
    window_size(app->win->window, &app->win->fb_w, &app->win->fb_h, &scale);
    if (scale != app->win->scale) {
        for (u32 i = 0; i < SIDE_DOCKS && app->win->scale > 0; i++)
            app->win->docks[i].size *= scale / app->win->scale;
        app->win->scale = scale;
        if (app->win->fonts) app_update_fonts(app);
    }
    app->dirty = true;
}

// --- frame ----------------------------------------------------------------------

static bool update_views(App *app, Pane *p, f64 dt, FontMetrics m) {
    if (p->split) {
        bool a = update_views(app, p->a, dt, m);
        bool b = update_views(app, p->b, dt, m);
        return a || b;
    }
    if (!p->tabs.len) return false;
    if (p->tabs.items[p->active]->kind == TAB_TERMINAL) {
        terminal_layout(app, p->tabs.items[p->active], p->content);
        return false;
    }
    if (p->tabs.items[p->active]->kind == TAB_GRID) // laid out as it is drawn
        return grid_update(p->tabs.items[p->active], dt);
    if (p->tabs.items[p->active]->kind == TAB_CONTAINERS ||
        p->tabs.items[p->active]->kind == TAB_CONTAINER)
        return containers_update(app, p->tabs.items[p->active]);
    if (p->tabs.items[p->active]->kind == TAB_STATS) return false;   // laid out as it is drawn
    if (p->tabs.items[p->active]->kind == TAB_BROWSER) return false; // laid out as it is drawn
    if (p->tabs.items[p->active]->kind == TAB_KUBE ||
        p->tabs.items[p->active]->kind == TAB_KUBE_OBJECT)
        return false; // laid out as it is drawn
    if (p->tabs.items[p->active]->kind == TAB_SETTINGS)
        return settings_view_update(app, p->tabs.items[p->active]);
    if (p->tabs.items[p->active]->kind == TAB_NOTEBOOK) return false; // the same
    if (p->tabs.items[p->active]->kind == TAB_HEX) return false;      // the same
    if (p->tabs.items[p->active]->kind != TAB_TEXT)
        return preview_update(app, p->tabs.items[p->active], dt, p->content);
    Tab *t = p->tabs.items[p->active];
    f64 x = t->view.scroll_x, y = t->view.scroll_y;
    bool moving =
        eview_update(&t->view, dt, m, merge_layout(app, t, compare_layout(app, t, p->content)),
                     app->win->scale, app->now_ns);
    // Scrolled by the keyboard, a search or a jump: the scroll bar shows, as for the wheel.
    if (t->view.scroll_x != x || t->view.scroll_y != y) app_scrollbar_touch(app, t);
    return moving;
}

static void draw_frame(App *app) {
    const FontGroup *g = app->win->font_group;
    fontset_begin_frame(g->fonts);
    if (g->ui_fonts != g->fonts) fontset_begin_frame(g->ui_fonts);
    for (u32 i = 0; i < ARRAY_LEN(g->area); i++)
        if (g->area[i] != g->fonts && g->area[i] != g->ui_fonts) fontset_begin_frame(g->area[i]);
    u32 generation = fontset_atlas_generation(app->win->fonts);
    gfx_begin(app->win->renderer, app->win->fb_w, app->win->fb_h, g_theme.background);
    hints_begin(app);
    a11y_frame_begin(app);
    panels_draw(app);
    hints_draw(app);
    a11y_draw_focus(app);
    keycast_draw(app);
    Tab *tab = app_active_tab(app);
    if (tab && app->win->focus == FOCUS_EDITOR)
        window_set_ime_rect(app->win->window, tab->view.cursor_x, tab->view.cursor_y, 2,
                            fontset_metrics(app->win->fonts).line_height);
    int aw, ah, y0, y1;
    const u8 *atlas = fontset_atlas(app->win->fonts, &aw, &ah, &y0, &y1);
    gfx_atlas_update(app->win->renderer, atlas, aw, ah, y0, y1);
    fontset_atlas_clean(app->win->fonts);
    gfx_end(app->win->renderer);
    a11y_frame_end(app);
    // The atlas filled up and was reset mid-frame: glyphs queued earlier
    // point at stale texels, so draw again, in every window that draws from it.
    if (fontset_atlas_generation(app->win->fonts) != generation)
        for (usize i = 0; i < app->wye->apps.len; i++) app->wye->apps.items[i]->dirty = true;
}

// True while the main loop waits for or reads events: the only moments a frame may be drawn
// from outside it, with everything as the last frame left it.
static bool g_between_frames;

// A frame at the window's new size while the person drags its edge, from inside the
// system's resize loop (window_set_live_redraw). Animations stand still (no time passes in
// it); the main loop draws again with them once the drag ends.
static void live_redraw(void *user) {
    AppWindow *w = user;
    App *app = w->app;
    if (!g_between_frames || !w->fonts) return;
    app_set_window(app, w);
    window_make_current(w->window);
    int width, height;
    window_size(app->win->window, &width, &height, NULL);
    // SDL also asks on a timer while the pointer rests: nothing to do if nothing changed.
    if (width == app->win->fb_w && height == app->win->fb_h && !app->dirty) return;
    sync_size(app);
    app->now_ns = os_now_ns();
    FontMetrics m = fontset_metrics(app->win->fonts);
    app->dirty = false;
    panels_layout(app);
    update_views(app, app->win->root_pane, 0, m);
    if (app->win->dock_visible) update_views(app, app->win->dock, 0, m);
    tree_update(app, 0);
    draw_frame(app);
    gfx_present_resizing(app->win->renderer);
    window_swap(app->win->window);
}

// --- input ----------------------------------------------------------------------

// Fingers on a trackpad never move along one axis only, and text that slides
// sideways while it is read down is a nuisance. A gesture keeps to
// the axis it began on until it clearly turns; from then on it is free.
static void scroll_keep_axis(App *app, f32 *dx, f32 *dy) {
    f32 x = fabsf(*dx), y = fabsf(*dy);
    if (x == 0 && y == 0) return; // the system's "about to scroll"
    u64 now = app->now_ns;
    if (now - app->win->scroll_ns > 28000000ull) {
        app->win->scroll_axis = 0;
        app->win->scroll_begun = false;
        app->win->scroll_sum_x = app->win->scroll_sum_y = 0;
    }
    if (!app->win->scroll_begun) {
        // The first events of a gesture are a pixel or less and say little:
        // the axis is the one most of the distance so far went along, and is
        // settled once the fingers have moved enough to tell.
        app->win->scroll_sum_x += x;
        app->win->scroll_sum_y += y;
        app->win->scroll_axis = app->win->scroll_sum_x > app->win->scroll_sum_y ? 2 : 1;
        app->win->scroll_begun =
            app->win->scroll_sum_x + app->win->scroll_sum_y >= 8 * app->win->scale;
    } else if (MAX(x, y) >= 6 * app->win->scale) {
        if (app->win->scroll_axis == 1 && x >= y * 1.9f) app->win->scroll_axis = 0;
        if (app->win->scroll_axis == 2 && y >= x * 1.9f) app->win->scroll_axis = 0;
    }
    app->win->scroll_ns = now;
    if (app->win->scroll_axis == 1) *dx = 0;
    if (app->win->scroll_axis == 2) *dy = 0;
}

static void dispatch_event(App *app, const Event *ev) {
    // The settings may turn the direction of scrolling around, for everything at once.
    Event flipped;
    if (ev->kind == EV_SCROLL &&
        (app->settings.scroll_invert_vertical || app->settings.scroll_invert_horizontal)) {
        flipped = *ev;
        if (app->settings.scroll_invert_vertical) flipped.scroll_y = -flipped.scroll_y;
        if (app->settings.scroll_invert_horizontal) flipped.scroll_x = -flipped.scroll_x;
        ev = &flipped;
    }
    if (about_event(app, ev)) return;
    collab_input(app, ev); // doing something ends following somebody
    Tab *tab = app_active_tab(app);
    switch (ev->kind) {
    case EV_QUIT:
        app_run_action(app, "quit");
        break;
    case EV_RESIZE:
        sync_size(app);
        break;
    case EV_CLOSE:
        app_run_action(app, "close-window");
        break;
    case EV_FOCUS:
    case EV_REDRAW:
        app->dirty = true;
        break;
    case EV_APPEARANCE:
        app_appearance_changed(app);
        break;
    case EV_SCROLL: {
        app->dirty = true;
        telemetry_input(app);
        if (telemetry_scroll(app, ev->x, ev->y, ev->scroll_y)) break;
        if (assist_scroll(app, ev)) break;
        assist_close(app);
        menus_close(app);
        Picker *p = &app->win->picker;
        if (p->open) {
            if (ev->scroll_y != 0) picker_move(app, ev->scroll_y > 0 ? 1 : -1);
            break;
        }
        SideDock *under = app_dock_at(app, ev->x, ev->y);
        if (under) {
            switch (under->side) {
            case SIDE_GIT:
                app->git.scroll += ev->scroll_y;
                break;
            case SIDE_DEBUG:
                debug_panel_scroll(app, ev->scroll_y);
                break;
            case SIDE_COLLAB:
                collab_panel_scroll(app, ev->scroll_y);
                break;
            case SIDE_AGENT:
                agent_panel_scroll(app, ev->scroll_y);
                break;
            case SIDE_EXTENSIONS:
                ext_panel_scroll(app, ev->scroll_y);
                break;
            case SIDE_OUTLINE:
                outline_panel_scroll(app, ev->scroll_y);
                break;
            case SIDE_DATABASE:
                database_panel_scroll(app, ev->scroll_y);
                break;
            default: {
                // Names read down the tree should not slide sideways, as in a table.
                Event e = *ev;
                scroll_keep_axis(app, &e.scroll_x, &e.scroll_y);
                tree_scroll(app, &e);
            }
            }
            // Even at an end, where nothing moves, the wheel shows where the panel is.
            app_scrollbar_touch_at(app, ev->x, ev->y);
            break;
        }
        // The pane under the pointer scrolls, focused or not.
        Pane *pane = app_pane_at(app, ev->x, ev->y);
        if (!pane || !pane->tabs.len) break;
        app_scrollbar_touch(app, pane->tabs.items[pane->active]);
        if (pane->tabs.items[pane->active]->kind == TAB_TERMINAL) {
            terminal_mouse(app, pane->tabs.items[pane->active], ev);
            break;
        }
        if (pane->tabs.items[pane->active]->kind == TAB_GRID) {
            // A wide table read downwards keeps to its axis, as the editor does.
            Event e = *ev;
            if (e.scroll_precise && !(e.mods & MOD_SHIFT))
                scroll_keep_axis(app, &e.scroll_x, &e.scroll_y);
            grid_scroll(app, pane->tabs.items[pane->active], &e);
            break;
        }
        if (pane->tabs.items[pane->active]->kind == TAB_CONTAINERS ||
            pane->tabs.items[pane->active]->kind == TAB_CONTAINER) {
            containers_scroll(app, pane->tabs.items[pane->active], ev);
            break;
        }
        if (pane->tabs.items[pane->active]->kind == TAB_STATS) {
            stats_scroll(app, pane->tabs.items[pane->active], ev);
            break;
        }
        if (pane->tabs.items[pane->active]->kind == TAB_BROWSER) {
            agent_browser_scroll(app, pane->tabs.items[pane->active], ev);
            break;
        }
        if (pane->tabs.items[pane->active]->kind == TAB_KUBE ||
            pane->tabs.items[pane->active]->kind == TAB_KUBE_OBJECT) {
            kube_scroll(app, pane->tabs.items[pane->active], ev);
            break;
        }
        if (pane->tabs.items[pane->active]->kind == TAB_SETTINGS) {
            settings_view_scroll(app, pane->tabs.items[pane->active], ev);
            break;
        }
        if (pane->tabs.items[pane->active]->kind == TAB_NOTEBOOK) {
            notebook_scroll(app, pane->tabs.items[pane->active], ev);
            break;
        }
        if (pane->tabs.items[pane->active]->kind == TAB_HEX) {
            hex_view_scroll(app, pane->tabs.items[pane->active], ev);
            break;
        }
        if (pane->tabs.items[pane->active]->kind != TAB_TEXT) {
            preview_scroll(app, pane->tabs.items[pane->active], ev);
            break;
        }
        if (review_scroll(app, pane->tabs.items[pane->active], ev)) break;
        if (merge_scroll(app, pane->tabs.items[pane->active], ev)) break;
        EditorView *view = &pane->tabs.items[pane->active]->view;
        // A trackpad already delivers smooth motion; a wheel notch is animated.
        if (ev->mods & MOD_SHIFT) {
            eview_scroll_by(view, ev->scroll_y, 0, !ev->scroll_precise);
        } else {
            f32 dx = ev->scroll_x, dy = ev->scroll_y;
            if (ev->scroll_precise) scroll_keep_axis(app, &dx, &dy);
            eview_scroll_by(view, dx, dy, !ev->scroll_precise);
        }
        break;
    }
    case EV_KEY_UP:
        if (agent_browser_key(app, ev, false)) break;
        predict_mods(app, ev->mods);
        tab_switcher_mods(app, ev->mods);
        voice_key_up(app, ev->key);
        break;
    case EV_KEY_DOWN:
        telemetry_input(app);
        // A page the person took over: the key is the page's, and is shown and kept nowhere.
        if (agent_browser_key(app, ev, true)) break;
        predict_mods(app, ev->mods);
        if (!ev->repeat) keycast_key_event(app, ev->mods, ev->key);
        if (voice_key_down(app, ev->key, ev->repeat)) break;
        // The action may have closed or replaced the tab: look it up again. A shortcut written
        // with a character that this layout types with Shift (Cmd+/ on an Italian keyboard is
        // Cmd+Shift+7) is found through that character, if the key itself is not bound.
        // The window is named: the key may bring another one to the front.
        if (a11y_key(app, ev->mods, ev->key)) {
            app->dirty = true;
            break;
        }
        AppWindow *pressed_in = app->win;
        pressed_in->key_down_mods = ev->mods;
        bool pressed = app_key_press(app, ev->mods, ev->key, ev->key_char);
        pressed_in->key_down_mods = 0;
        if (pressed && (tab = app_active_tab(app)) != NULL) tab->view.composing[0] = 0;
        voice_key_dispatched(app);
        break;
    case EV_TEXT:
        telemetry_input(app);
        // Shortcuts arrive as key events; text only when no command key is held, and not the
        // text of a key a sequence of keys took (the w of "ctrl-x w").
        if (ev->mods & (MOD_SUPER | MOD_CTRL)) break;
        if (agent_browser_text(app, ev)) break;
        if (app->win->chord.eat_text) {
            app->win->chord.eat_text = false;
            break;
        }
        if (tab) tab->view.composing[0] = 0;
        macro_note_text(app, str_from_cstr(ev->text));
        app_type_text(app, str_from_cstr(ev->text));
        break;
    case EV_TEXT_EDITING:
        if (tab && app->win->focus == FOCUS_EDITOR)
            snprintf(tab->view.composing, sizeof tab->view.composing, "%s", ev->text);
        app->dirty = true;
        break;
    case EV_MOUSE_DOWN: {
        app->dirty = true;
        telemetry_input(app);
        keycast_mouse_event(app, ev->mods, ev->button);
        if (menus_mouse_down(app, ev)) break;
        if (ev->button == 3) {
            menus_context(app, ev);
            break;
        }
        if (ev->button != 1 && ev->button != 2) break;
        if (assist_mouse_down(app, ev)) break;
        if (panels_mouse_down(app, ev)) break;
        Pane *pane = app_pane_at(app, ev->x, ev->y);
        if (!pane || !pane->tabs.len || ev->button != 1) break;
        app_activate(app, pane, pane->active);
        app->win->focus = FOCUS_EDITOR;
        Tab *t = pane->tabs.items[pane->active];
        if (t->kind == TAB_TERMINAL) {
            app->win->drag_tab = t; // following a link leaves the dock, not the tab
            terminal_mouse(app, t, ev);
            break;
        }
        if (t->kind == TAB_GRID) {
            if (sheet_view_mouse_down(app, t, ev)) break;
            app->win->drag_tab = t;
            grid_mouse_down(app, t, ev);
            break;
        }
        if (t->kind == TAB_CONTAINERS || t->kind == TAB_CONTAINER) {
            app->win->drag_tab = t; // an action may close it, and then clears this
            containers_mouse_down(app, t, ev);
            break;
        }
        if (t->kind == TAB_KUBE || t->kind == TAB_KUBE_OBJECT) {
            app->win->drag_tab = t; // an action may close it, and then clears this
            kube_mouse_down(app, t, ev);
            break;
        }
        if (t->kind == TAB_STATS) {
            app->win->drag_tab = t; // a click may close it, and then clears this
            stats_mouse_down(app, t, ev);
            break;
        }
        if (t->kind == TAB_BROWSER) {
            app->win->drag_tab = t;
            agent_browser_mouse_down(app, t, ev);
            break;
        }
        if (t->kind == TAB_SETTINGS) {
            app->win->drag_tab = t;
            settings_view_mouse_down(app, t, ev);
            break;
        }
        if (t->kind == TAB_NOTEBOOK) {
            app->win->drag_tab = t;
            notebook_mouse_down(app, t, ev);
            break;
        }
        if (t->kind == TAB_HEX) {
            hex_view_mouse_down(app, t, ev);
            break;
        }
        if (t->kind != TAB_TEXT) {
            app->win->drag_tab = t; // a click may close it, and then clears this
            preview_mouse_down(app, t, ev);
            break;
        }
        editor_set_time(t->ed, app->now_ns / 1000000);
        if (review_mouse_down(app, t, ev)) break;
        if (merge_mouse_down(app, t, ev)) break;
        if (compare_mouse_down(app, t, ev)) break;
        if (ev->button == 1 && multi_header_click(app, t, ev->x, ev->y)) break;
        if (git_peek_click(app, t, ev->x, ev->y)) break;
        if (git_blame_click(app, t, ev->x, ev->y)) break;
        if (ev->button == 1 && color_picker_swatch_click(app, t, ev->x, ev->y)) break;
        const u32 cmd = OS_CMD_MOD;
        if ((ev->mods & cmd) && rect_contains(pane->content, ev->x, ev->y)) {
            editor_set_cursor(t->ed, eview_hit(&t->view, ev->x, ev->y));
            app_run_action(app, "go-to-definition");
            break;
        }
        eview_mouse_down(&t->view, ev->x, ev->y, ev->clicks, (ev->mods & MOD_SHIFT) != 0,
                         (ev->mods & MOD_ALT) != 0);
        app->win->drag_tab = t;
        break;
    }
    case EV_MOUSE_MOVE: {
        app->assist.mouse_x = ev->x;
        app->assist.mouse_y = ev->y;
        app->assist.mouse_ns = app->now_ns;
        menus_mouse_move(app, ev->x, ev->y);
        if (color_picker_mouse_drag(app, ev->x, ev->y)) break;
        status_bar_mouse_move(app, ev->x, ev->y);
        stats_mouse_move(app, ev->x, ev->y);
        agent_browser_mouse_move(app, ev->x, ev->y);
        settings_view_mouse_move(app, ev->x, ev->y);
        // The buttons of an update's card light up under the pointer.
        if (app->update_card.open) app->dirty = true;
        app_scrollbar_hover(app, ev->x, ev->y);
        // The preview button lights up under the pointer.
        Pane *over = app_pane_at(app, ev->x, ev->y);
        if (over && rect_contains(over->tabbar, ev->x, ev->y)) app->dirty = true;
        // The icons of a side dock's header light up under the pointer.
        SideDock *dock_under = app_dock_at(app, ev->x, ev->y);
        if (dock_under && app_dock_header_hover(app, dock_under, ev->x, ev->y)) app->dirty = true;
        if (agent_panel_hover(app, ev->x, ev->y)) app->dirty = true;
        if (conflict_hover(app, ev->x, ev->y)) app->dirty = true;
        if (git_peek_hover(app, ev->x, ev->y)) app->dirty = true;
        // The project's name in the title bar, and a picker's buttons, light up under the
        // pointer.
        bool on_project = rect_contains(app->win->title_project, ev->x, ev->y);
        if (on_project != app->win->title_project_hot) app->dirty = true;
        app->win->title_project_hot = on_project;
        if (app->win->picker.open && rect_contains(app->win->picker.rect, ev->x, ev->y))
            app->dirty = true;
        if (agent_panel_drag(app, ev->x, ev->y)) app->dirty = true;
        tab_drag_move(app, ev->x, ev->y);
        if (app->win->tree_press) {
            // A file of the tree on its way to the agent panel.
            SideDock *under = app_dock_at(app, ev->x, ev->y);
            agent_drop_hover(app, under && under->side == SIDE_AGENT);
        }
        if (app->win->drag_dock) {
            RectF all = app->win->panes_rect;
            switch (app_panel_dock(app, PANEL_TERMINAL)) {
            case DOCK_TOP:
                app->win->dock_h = ev->y - all.y;
                break;
            case DOCK_LEFT:
                app->win->dock_h = ev->x - all.x;
                break;
            case DOCK_RIGHT:
                app->win->dock_h = all.x + all.w - ev->x;
                break;
            default:
                app->win->dock_h = all.y + all.h - ev->y;
            }
            app->dirty = true;
        } else if (app->win->drag_tab && app->win->drag_tab->kind == TAB_TERMINAL) {
            terminal_mouse(app, app->win->drag_tab, ev);
            app->dirty = true;
        } else if (app->win->drag_side) {
            SideDock *d = &app->win->docks[app->win->drag_side - 1];
            RectF r = d->rect;
            switch (app->win->drag_side) {
            case DOCK_LEFT:
                d->size = ev->x - r.x;
                break;
            case DOCK_RIGHT:
                d->size = r.x + r.w - ev->x;
                break;
            case DOCK_TOP:
                d->size = ev->y - r.y;
                break;
            default:
                d->size = r.y + r.h - ev->y;
            }
            bool across = app->win->drag_side == DOCK_TOP || app->win->drag_side == DOCK_BOTTOM;
            d->size = across ? CLAMP(d->size, 80 * app->win->scale, (f32)app->win->fb_h * 0.6f)
                             : CLAMP(d->size, 120 * app->win->scale, (f32)app->win->fb_w * 0.6f);
            app->dirty = true;
        } else if (app->win->drag_divider) {
            Pane *p = app->win->drag_divider;
            f32 r = p->dir == UI_ROW ? (ev->x - p->rect.x) / MAX(p->rect.w, 1)
                                     : (ev->y - p->rect.y) / MAX(p->rect.h, 1);
            p->ratio = CLAMP(r, 0.1f, 0.9f);
            app->dirty = true;
        } else if (app->win->drag_tab && app->win->drag_tab->kind == TAB_GRID) {
            grid_mouse_drag(app, app->win->drag_tab, ev->x, ev->y);
            app->dirty = true;
        } else if (app->win->drag_tab && app->win->drag_tab->kind == TAB_CONTAINERS) {
            containers_mouse_drag(app, app->win->drag_tab, ev->x, ev->y);
        } else if (app->win->drag_tab && app->win->drag_tab->kind == TAB_KUBE) {
            kube_mouse_drag(app, app->win->drag_tab, ev->x, ev->y);
        } else if (app->win->drag_tab && app->win->drag_tab->kind == TAB_NOTEBOOK) {
            notebook_mouse_drag(app, app->win->drag_tab, ev->x, ev->y);
        } else if (app->win->drag_tab &&
                   (app->win->drag_tab->panning || app->win->drag_tab->kind == TAB_MARKDOWN)) {
            preview_mouse_drag(app->win->drag_tab, ev->x, ev->y);
            app->dirty = true;
        } else if (app->win->drag_tab &&
                   compare_mouse_drag(app, app->win->drag_tab, ev->x, ev->y)) {
        } else if (app->win->drag_tab && app->win->drag_tab->view.drag) {
            eview_mouse_drag(&app->win->drag_tab->view, ev->x, ev->y);
            app->dirty = true;
        }
        window_set_cursor(app->win->window, panels_cursor_at(app, ev->x, ev->y));
        break;
    }
    case EV_MOUSE_UP:
        color_picker_mouse_up(app);
        if (app->win->drag_tab && app->win->drag_tab->kind == TAB_TERMINAL)
            terminal_mouse(app, app->win->drag_tab, ev);
        app->win->drag_dock = false;
        if (app->win->drag_tab) {
            Tab *released = app->win->drag_tab;
            eview_mouse_up(&released->view);
            if (released->kind == TAB_TEXT) review_mouse_up(app, released);
            compare_mouse_up(app, released);
            // Last: following a link of a preview may close the tab.
            app->win->drag_tab = NULL;
            if (released->kind == TAB_GRID)
                grid_mouse_up(app, released);
            else if (released->kind == TAB_CONTAINERS || released->kind == TAB_CONTAINER)
                containers_mouse_up(app, released, ev->x, ev->y);
            else if (released->kind == TAB_KUBE || released->kind == TAB_KUBE_OBJECT)
                kube_mouse_up(app, released, ev->x, ev->y);
            else if (released->kind == TAB_STATS)
                stats_mouse_up(app, released, ev->x, ev->y);
            else if (released->kind == TAB_BROWSER)
                agent_browser_mouse_up(app, released, ev->x, ev->y);
            else if (released->kind == TAB_SETTINGS)
                settings_view_mouse_up(app, released, ev->x, ev->y);
            else if (released->kind == TAB_NOTEBOOK)
                notebook_mouse_up(app, released);
            else
                preview_mouse_up(app, released, ev->x, ev->y);
        }
        app->win->drag_tab = NULL;
        app->win->drag_divider = NULL;
        app->win->drag_side = 0;
        tab_drag_drop(app, ev->x, ev->y);
        agent_drop_hover(app, false);
        agent_panel_release(app);
        if (app->win->tree_press) {
            u32 row = app->win->tree_press - 1;
            app->win->tree_press = 0;
            tree_release(app, row, ev->x, ev->y, (ev->mods & MOD_ALT) != 0);
        }
        app->dirty = true;
        window_set_cursor(app->win->window, panels_cursor_at(app, ev->x, ev->y));
        break;
    case EV_FILE_DRAG: {
        SideDock *under = app_dock_at(app, ev->x, ev->y);
        agent_drop_hover(app, under && under->side == SIDE_AGENT);
        break;
    }
    case EV_FILE_DRAG_END:
        agent_drop_hover(app, false);
        break;
    case EV_FILE_DROP:
        // A folder becomes the project; a file opens in the current one.
        if (os_file_info(ev->text).is_dir && ext_take_folder(app, ev->text)) break;
        if (app->adding_folder && ev->x < 0) { // the answer of "Add Folder to Project…"
            app->adding_folder = false;
            app_add_folder(app, ev->text);
            break;
        }
        if (app->folder_in_new_window && ev->x < 0) { // of "Open Folder in New Window…"
            app->folder_in_new_window = false;
            if (!wye_open_path(app->wye, ev->text, true, 0))
                app_set_status(app, "cannot open %s in a new window", ev->text);
            break;
        }
        SideDock *onto = app_dock_at(app, ev->x, ev->y);
        ArenaMark drop = scratch_begin(NULL);
        Str into;
        bool on_tree = onto && onto->side == SIDE_FILES &&
                       tree_drop_folder(app, ev->x, ev->y, drop.arena, &into);
        if (on_tree) files_transfer(app, ev->text, str_cstr(drop.arena, into), true);
        scratch_end(drop);
        if (on_tree) break;
        if (onto && onto->side == SIDE_AGENT) {
            // On the agent panel a file is for the agent to read.
            agent_add_file(app, ev->text);
        } else if (os_file_info(ev->text).is_dir) {
            app_request_project(app, ev->text);
        } else {
            app_open_path(app, ev->text);
            app->win->focus = FOCUS_EDITOR;
        }
        break;
    case EV_ACTION:
        menus_close(app);
        macro_note_action(app, ev->text);
        app_run_action(app, ev->text);
        break;
    case EV_A11Y:
        app->dirty = true;
        a11y_request(app, ev);
        break;
    case EV_TIMER:
    case EV_WAKE:
    default:
        break;
    }
}

static void handle_event(App *app, const Event *ev) {
    // Doing something in the editors ends following the agent: known once it is done.
    bool acts = agent_input(app, ev);
    dispatch_event(app, ev);
    if (acts) agent_acted(app);
}

// --- scripted input -------------------------------------------------------------
// A script is a text file with one command per line. Commands become the same
// Event values the window system produces, so the whole input path runs:
//
//   key cmd-shift-p        a key press (names as in the keymap)
//   text some words        committed text; \n and \t are understood
//   text-file PATH         the same, with the first line of a file (an invitation)
//   click X Y [N] [mods]   a press and release at X,Y (points), N clicks
//   click TARGET [mods]    the same at the centre of a target (see app_target), also
//                          double-click, triple-click, middle-click, rclick and hover
//   drag X1 Y1 X2 Y2       press, move, release; also drag TARGET to TARGET, drag TARGET by DX DY
//   rclick X Y             a press of the right button
//   move X Y               move the pointer
//   menu File > Save       choose an item of the menu bar
//   scroll X Y DY [DX]     scroll by DY points at X,Y; also scroll TARGET by DX DY
//   action NAME            run a named action directly
//   wait MS                let time pass (and frames draw); not in a test
//   advance MS             move the controlled clock of a test forward
//   settle                 draw frames until nothing is pending (after every command of a test)
//   nosettle               the next command of a test does not settle
//   expect QUERY VALUE     stop with status 1 unless the query has that value (app_query);
//                          expect-not, expect-match and expect-no-match (a regular
//                          expression, found or not in the value); a VALUE of <<
//                          takes the lines up to >>
//   expect-visible TARGET, expect-hidden TARGET
//   dump [PATH]            every query and its value, on stdout or to a file
//   disk-write PATH TEXT, disk-append PATH TEXT, disk-delete PATH, disk-mkdir PATH,
//   disk-rename FROM TO, disk-touch PATH
//                          change the project on disk, and tell the editor as its watcher would
//   hold-hot-exit on|off   unsaved texts to keep wait to be written; off writes those waiting,
//                          newest first, and finishes them oldest first
//   restart                shut the workspace down and start it again
//   wait-for TEXT          wait until the active file contains TEXT (20 s at most);
//                          \n is understood; a terminal's screen and scrollback count
//   wait-file PATH         wait until a file exists (120 s at most), while something outside
//                          drives the editor (make smoke-control)
//   wait-debug TEXT        wait until the debugger's state, as text, contains TEXT
//   debug-state PATH       write that text to a file
//   wait-db TEXT           wait until the Database panel, the active grid and the Output
//                          tab, as text, contain TEXT
//   db-state PATH          write that text to a file
//   keycast-state PATH     write the keystrokes overlay's bubbles and font to a file
//   wait-docker TEXT       wait until the Containers tab's state, as text, contains TEXT
//   docker-state PATH      write that text to a file
//   wait-podman TEXT       the same for the Podman tab
//   podman-state PATH      write that text to a file
//   wait-kube TEXT         wait until the Kubernetes tab's state, as text, contains TEXT
//   kube-state PATH        write that text to a file
//   wait-browser TEXT      the same for the agents' browsers and the Browser tab
//   browser-state PATH     write that text to a file
//   voice-audio PATH       a WAV file that stands for the microphone (voice input, recordings);
//                          a relative path is in the project
//   clipboard-image PATH   the bytes of a picture of the project put on the (private)
//                          clipboard, as if it had been copied
//   wait-voice TEXT        wait until voice input's state, as text, contains TEXT
//   wait-tests TEXT        wait until the last test run's summary (the query "tests")
//                          contains TEXT
//   wait-coverage TEXT     wait until the coverage loaded (the queries "coverage.summary" and
//                          "coverage.reports", on two lines) contains TEXT
//   voice-state PATH       write that text to a file
//   wait-record TEXT       wait until screen recording's state, as text, contains TEXT
//   record-state PATH      write that text to a file: its state, and the last file written
//   shot PATH              save a screenshot (BMP) of the next frame
//   dump-syntax PATH       write the active file's language, how many colored
//                          spans its text has, and the theme's background
//   quit                   exit without asking
// Lines starting with # are comments.
//
// The process exits with 0 when the script ran to its `quit` and every expectation held,
// 1 when an expectation failed, 2 when the script is malformed (an unknown command or
// query, a block with no end, a test that ends without `quit`).

// Frames and seconds of real time `settle` allows before it calls the application stuck.
#define SETTLE_FRAMES 3000
#define SETTLE_NS 20000000000ull
// How far one frame of an animation moves the controlled clock while a test settles.
#define TEST_FRAME_NS 16000000ull

typedef struct Script {
    char *text;
    usize pos;
    const char *file;
    u32 line;  // of the command being run
    bool test; // --test: controlled clock, settles after each command
    u64 wait_until_ns;
    u64 expect_until_ns;  // real time, for wait-for
    char expect[128];     // text waited for, until expect_until_ns
    char wait_file[512];  // a file waited for, until expect_until_ns
    bool expect_debug;    // in the debugger's state rather than in the active file
    bool expect_db;       // in the data sources' state
    bool expect_docker;   // in the Containers tab's state
    bool expect_podman;   // in the Podman tab's state
    bool expect_kube;     // in the Kubernetes tab's state
    bool expect_browser;  // in the state of the agents' browsers
    bool expect_voice;    // in voice input's state
    bool expect_record;   // in the state of screen recording
    bool expect_tests;    // in the summary of the last test run
    bool expect_coverage; // in the coverage loaded: its summary and its reports
    bool expect_python;   // in the Python console
    bool expect_notebook; // in the notebook's state: kernel, cells, outputs, input
    bool expect_data;     // in the table of a Python value, in the dock
    char shot[512];       // screenshot to take after the next frame
    bool active;
    bool settling, no_settle;
    u32 settle_frames;
    u64 settle_until_ns; // real time
} Script;

static int g_exit_status;

void app_click_at(App *app, f32 x, f32 y, u32 button) {
    Event e = {.kind = EV_MOUSE_MOVE, .window = app->win->window, .x = x, .y = y};
    dispatch_event(app, &e);
    e.kind = EV_MOUSE_DOWN;
    e.button = button;
    e.clicks = 1;
    dispatch_event(app, &e);
    e.kind = EV_MOUSE_UP;
    dispatch_event(app, &e);
}

static void script_stop(App *app, Script *s, int status) {
    if (!g_exit_status) g_exit_status = status;
    s->active = false;
    app->quit = true;
}

// A malformed script: exit status 2.
static void script_error(App *app, Script *s, const char *fmt, ...) WYE_PRINTF(3, 4);
static void script_error(App *app, Script *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s:%u: ", s->file, s->line);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    script_stop(app, s, 2);
}

// A failed check: exit status 1, with the whole state after it.
static void script_failed(App *app, Script *s, const char *fmt, ...) WYE_PRINTF(3, 4);
static void script_failed(App *app, Script *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s:%u: ", s->file, s->line);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    ArenaMark scratch = scratch_begin(NULL);
    Str dump = app_query_dump(app, scratch.arena);
    fprintf(stderr, "state:\n%.*s", STR_ARG(dump));
    scratch_end(scratch);
    script_stop(app, s, 1);
}

static u32 parse_mods(const char *s) {
    u32 mods = 0;
    if (strstr(s, "shift")) mods |= MOD_SHIFT;
    if (strstr(s, "alt")) mods |= MOD_ALT;
    if (strstr(s, "ctrl")) mods |= MOD_CTRL;
    if (strstr(s, "cmd")) mods |= MOD_SUPER;
    return mods;
}

// The key names of the keymap, for synthetic key events.
static bool script_key(const char *keys, u32 *mods, u32 *key) {
    *mods = 0;
    const char *p = keys;
    for (;;) {
        const char *dash = strchr(p, '-');
        if (!dash || dash[1] == 0 || dash == p) break;
        usize n = (usize)(dash - p);
        if (n == 3 && !memcmp(p, "cmd", 3))
            *mods |= OS_CMD_MOD;
        else if (n == 4 && !memcmp(p, "ctrl", 4))
            *mods |= MOD_CTRL;
        else if (n == 3 && !memcmp(p, "alt", 3))
            *mods |= MOD_ALT;
        else if (n == 5 && !memcmp(p, "shift", 5))
            *mods |= MOD_SHIFT;
        else
            return false;
        p = dash + 1;
    }
    *key = key_from_name(str_from_cstr(p));
    return *key != KEY_UNKNOWN;
}

// A mouse event at a point in pixels.
static void script_mouse_px(App *app, EventKind kind, f32 x, f32 y, u32 button, u32 clicks,
                            u32 mods) {
    Event ev = {.kind = kind, .x = x, .y = y, .button = button, .clicks = clicks, .mods = mods};
    handle_event(app, &ev);
}

static void script_mouse(App *app, EventKind kind, f32 x, f32 y, u32 clicks, u32 mods) {
    script_mouse_px(app, kind, x * app->win->scale, y * app->win->scale, 1, clicks, mods);
}

// The application has nothing left to do: no frame to draw, no animation, no work on the
// thread pool or waiting for the main thread, no scan, no change on disk not yet looked at, no
// turn of the agent under way.
static const char *app_pending(App *app, bool animating) {
    if (app->dirty) return "a frame to draw";
    if (animating) return "an animation";
    if (!pool_idle(app->pool)) return "work on the thread pool";
    if (large_loading(app)) return "a file loading";
    if (app->pfind.running) return "a search of the project";
    if (app->scanning || app->rescan_wanted) return "a scan of the project";
    if (atomic_load(&app->fs_changed) || atomic_load(&app->git_changed)) return "a change on disk";
    if (app->pending_project) return "a project to open";
    if (app->lsp && lsp_starting(app->lsp)) return "a language server starting";
    // Whether the project is a repository is known from the first git status: a test that asks
    // git something right away would otherwise race it.
    if (!app->no_project && !app->git.checked) return "a first look at git";
    // A turn of the agent ends by itself (a test talks to the scripted model); one that asks
    // waits for the test to answer.
    if (agent_activity(app) == AGENT_WORKING) return "an agent thread at work";
    if (agent_starting(app)) return "an external agent starting";
    if (agent_mcp_starting(app)) return "an MCP server starting";
    if (agent_changing(app)) return "an external agent changing a setting";
    if (http_client_busy(app)) return "an HTTP request on its way";
    if (coverage_busy(app)) return "a coverage report being read";
    if (inline_assist_busy(app)) return "the inline assistant asking the model";
    if (agent_context_busy(app)) return "a page being fetched for the agent";
    if (git_writing_message(app)) return "a commit message being written";
    if (hosting_busy(app)) return "the hosting service being asked";
    if (record_finishing(app)) return "a recording being written";
    if (agent_browser_busy(app)) return "an agent's browser at work";
    if (update_busy(app)) return "a check for updates on its way";
    if (containers_busy(app)) return "Docker being asked";
    if (kube_busy(app)) return "the Kubernetes cluster being listed";
    return NULL;
}

// The same of every project that is open: the first thing any of them is still doing.
static const char *wye_pending(Wye *wye, bool *animating) {
    const char *pending = NULL;
    *animating = false;
    for (usize i = 0; i < wye->apps.len; i++) {
        App *app = wye->apps.items[i];
        *animating |= app->animating;
        if (!pending) pending = app_pending(app, app->animating);
    }
    return pending;
}

// Whether the script has to wait before its next command.
static bool script_waits(App *app, Script *s, bool animating) {
    if (s->shot[0]) return true;
    if (s->wait_file[0]) {
        if (!os_file_info(s->wait_file).exists && os_now_ns() < s->expect_until_ns) return true;
        if (!os_file_info(s->wait_file).exists)
            fprintf(stderr, "script: %s never appeared\n", s->wait_file);
        s->wait_file[0] = 0;
    }
    if (s->settling) {
        const char *pending =
            s->settle_frames ? wye_pending(app->wye, &animating) : "a first frame";
        if (pending) {
            if (++s->settle_frames > SETTLE_FRAMES || os_now_ns() > s->settle_until_ns) {
                script_failed(app, s, "the application never became idle: %s", pending);
                return true;
            }
            // Animations run on the controlled clock: a frame of one moves it a frame on.
            if (s->test && animating) app->now_ns += TEST_FRAME_NS;
            return true;
        }
        s->settling = false;
    }
    if (s->expect[0]) {
        ArenaMark scratch = scratch_begin(NULL);
        Tab *t = app_active_tab(app);
        Str text = t ? rope_to_str(buf_text(t->od->doc->buf), scratch.arena) : S("");
        // A terminal's text is its screen, not its (empty) document.
        if (t && t->kind == TAB_TERMINAL) text = terminal_screen_text(t, scratch.arena);
        if (s->expect_debug) text = debug_state_text(app, scratch.arena);
        if (s->expect_db) text = database_state_text(app, scratch.arena);
        if (s->expect_docker) text = containers_state_text(app, CONTAINER_DOCKER, scratch.arena);
        if (s->expect_podman) text = containers_state_text(app, CONTAINER_PODMAN, scratch.arena);
        if (s->expect_kube) text = kube_state_text(app, scratch.arena);
        if (s->expect_browser) text = agent_browser_state(app, scratch.arena);
        if (s->expect_voice) text = voice_state_text(app, scratch.arena);
        if (s->expect_record) text = record_script_text(app, scratch.arena);
        if (s->expect_tests) text = tests_summary(app, scratch.arena);
        if (s->expect_coverage)
            text = str_fmt(scratch.arena, "%.*s\n%.*s",
                           STR_ARG(coverage_query(app, S("coverage.summary"), scratch.arena)),
                           STR_ARG(coverage_query(app, S("coverage.reports"), scratch.arena)));
        if (s->expect_python) text = python_console_text(app, scratch.arena);
        if (s->expect_notebook) text = notebook_state(app, S("all"), scratch.arena);
        if (s->expect_data) text = data_view_text(app, scratch.arena);
        bool found = str_find(text, str_from_cstr(s->expect)) != STR_NPOS;
        scratch_end(scratch);
        if (!found && os_now_ns() < s->expect_until_ns) return true;
        if (!found && s->test) {
            script_failed(app, s, "\"%s\" never appeared", s->expect);
            return true;
        }
        if (!found) fprintf(stderr, "script: \"%s\" never appeared\n", s->expect);
        s->expect[0] = 0;
    }
    return app->now_ns < s->wait_until_ns;
}

static void settle(Script *s) {
    s->settling = true;
    s->settle_frames = 0;
    s->settle_until_ns = os_now_ns() + SETTLE_NS;
}

// What a person would see of the syntax, as something a test can compare.
static void script_dump_syntax(App *app, const char *path) {
    Tab *t = app_text_tab(app);
    FILE *f = fopen(path, "w");
    if (!f || !t) {
        fprintf(stderr, "script: cannot dump the syntax to \"%s\"\n", path);
        if (f) fclose(f);
        return;
    }
    const Language *lang = app_doc_language(app, t->od);
    u32 len = buf_len(t->od->doc->buf), spans = 0;
    u8 *styles = calloc(len + 1, 1);
    if (t->od->syntax && styles) {
        syntax_parse_now(t->od->syntax);
        syntax_highlight(t->od->syntax, 0, len, styles);
    }
    for (u32 i = 0; styles && i < len; i++)
        spans += styles[i] != SYN_none && (i == 0 || styles[i] != styles[i - 1]);
    free(styles);
    fprintf(f, "language %.*s\nspans %u\nbackground #%02x%02x%02x\n",
            STR_ARG(lang ? language_name(lang) : S("plain text")), spans,
            (int)lroundf(g_theme.background.r * 255), (int)lroundf(g_theme.background.g * 255),
            (int)lroundf(g_theme.background.b * 255));
    fclose(f);
}

// The next line of the script, without its line break; false at the end.
static bool script_line(Script *s, Str *out) {
    if (!s->text[s->pos]) return false;
    char *line = s->text + s->pos;
    char *end = strchr(line, '\n');
    usize len = end ? (usize)(end - line) : strlen(line);
    s->pos += len + (end ? 1 : 0);
    s->line++;
    if (len && line[len - 1] == '\r') len--;
    *out = (Str){line, len};
    return true;
}

// The lines after a `<<`, up to a line that is `>>`; every line ends with a line break.
static bool script_block(Script *s, Arena *arena, Str *out) {
    u32 first = s->line;
    *out = S("");
    Str line;
    while (script_line(s, &line)) {
        if (str_eq(str_trim(line), S(">>"))) return true;
        *out = str_fmt(arena, "%.*s%.*s\n", STR_ARG(*out), STR_ARG(line));
    }
    s->line = first;
    return false;
}

// A value written on one line: \n, \r, \t and \\ are understood.
static Str unescape(Str v, Arena *arena) {
    char *o = arena_push(arena, v.len + 1, 1);
    usize n = 0;
    for (usize i = 0; i < v.len; i++) {
        if (v.ptr[i] == '\\' && i + 1 < v.len && strchr("nrt\\", v.ptr[i + 1])) {
            char c = v.ptr[++i];
            o[n++] = c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : '\\';
        } else {
            o[n++] = v.ptr[i];
        }
    }
    return (Str){o, n};
}

// A value: the rest of the line, or a block when it is `<<`.
static bool script_value(App *app, Script *s, Str rest, Arena *arena, Str *out) {
    if (str_eq(str_trim(rest), S("<<"))) {
        if (script_block(s, arena, out)) return true;
        script_error(app, s, "a block opened with << has no >>");
        return false;
    }
    *out = unescape(rest, arena);
    return true;
}

// Text shown on one line: line breaks and tabs as \n and \t.
static Str shown(Str v, Arena *arena) {
    Str out = S("\"");
    for (usize i = 0; i < v.len; i++) {
        char c = v.ptr[i];
        Str piece = c == '\n' ? S("\\n") : c == '\t' ? S("\\t") : (Str){&v.ptr[i], 1};
        out = str_concat(arena, out, piece);
    }
    return str_concat(arena, out, S("\""));
}

// Splits off the first word of s.
static Str first_word(Str *s) {
    while (s->len && s->ptr[0] == ' ') *s = str_sub(*s, 1, s->len);
    usize end = 0;
    while (end < s->len && s->ptr[end] != ' ') end++;
    Str w = str_sub(*s, 0, end);
    *s = str_sub(*s, end, s->len);
    if (s->len && s->ptr[0] == ' ') *s = str_sub(*s, 1, s->len);
    return w;
}

// Queries that take one word after their name.
static bool query_takes_arg(Str name) {
    static const char *const k_with_arg[] = {
        "line",       "colors",    "picker.item",   "picker.sub", "picker.detail", "picker.group",
        "tree.row",   "tree.size", "tree.name",     "folded",     "file",          "exists",
        "setting",    "binding",   "theme.color",   "lens",       "conflict.band", "conflict.note",
        "review.row", "git.blame", "review.thread", "file.hex",   "file.sha256",   "file.link"};
    for (usize i = 0; i < ARRAY_LEN(k_with_arg); i++)
        if (str_eq(name, str_from_cstr(k_with_arg[i]))) return true;
    return false;
}

static void script_expect(App *app, Script *s, const char *cmd, Str rest) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str name = first_word(&rest);
    // "window N QUERY": the query as another window answers it.
    Str window = S("");
    if (str_eq(name, S("window"))) {
        Str n = first_word(&rest);
        window = str_fmt(a, "window %.*s ", STR_ARG(n));
        name = first_word(&rest);
    }
    Str query = name;
    if (query_takes_arg(name)) {
        Str arg = first_word(&rest);
        query = str_fmt(a, "%.*s %.*s", STR_ARG(name), STR_ARG(arg));
    } else if (str_eq(name, S("git")) && rest.len && rest.ptr[0] == '"') {
        // git "log -1 --format=%s": the words up to the closing quote.
        usize close = str_find_char(str_sub(rest, 1, rest.len), '"');
        if (close != STR_NPOS) {
            query = str_fmt(a, "git %.*s", (int)close, rest.ptr + 1);
            rest = str_trim(str_sub(rest, close + 2, rest.len));
        }
    }
    query = str_concat(a, window, query);
    Str want, got, error = {0};
    if (!name.len) {
        script_error(app, s, "%s: which query?", cmd);
    } else if (!script_value(app, s, rest, a, &want)) {
        // reported
    } else if (!app_query(app, query, a, &got, &error)) {
        if (str_starts_with(error, S("unknown query")))
            script_error(app, s, "%.*s", STR_ARG(error));
        else
            script_failed(app, s, "%s %.*s: %.*s", cmd, STR_ARG(query), STR_ARG(error));
    } else if (!strcmp(cmd, "expect-match") || !strcmp(cmd, "expect-no-match")) {
        const char *why = NULL;
        Regex *re = regex_compile(want, 0, &why);
        if (!re) {
            script_error(app, s, "%s: bad regular expression: %s", cmd, why ? why : "?");
        } else {
            RegexMatch m[1];
            bool wanted = !strcmp(cmd, "expect-match");
            if (regex_search(re, got, 0, m, 1) != wanted)
                script_failed(app, s, "%s %.*s\n  pattern:  %.*s\n  actual:   %.*s", cmd,
                              STR_ARG(query), STR_ARG(want), STR_ARG(shown(got, a)));
            regex_free(re);
        }
    } else {
        bool equal = str_eq(want, got);
        bool negate = !strcmp(cmd, "expect-not");
        if (equal == negate)
            script_failed(app, s, "%s %.*s\n  expected: %s%.*s\n  actual:   %.*s", cmd,
                          STR_ARG(query), negate ? "anything but " : "", STR_ARG(shown(want, a)),
                          STR_ARG(shown(got, a)));
    }
    scratch_end(scratch);
}

// Takes the modifier words at the end of a mouse command.
static u32 trailing_mods(Str *spec) {
    u32 mods = 0;
    for (;;) {
        Str t = str_trim(*spec);
        usize sp = t.len;
        while (sp > 0 && t.ptr[sp - 1] != ' ') sp--;
        Str word = str_sub(t, sp, t.len);
        u32 m = str_eq(word, S("shift"))  ? MOD_SHIFT
                : str_eq(word, S("alt"))  ? MOD_ALT
                : str_eq(word, S("ctrl")) ? MOD_CTRL
                : str_eq(word, S("cmd"))  ? OS_CMD_MOD
                                          : 0;
        if (!m || sp == 0) {
            *spec = t;
            return mods;
        }
        mods |= m;
        *spec = str_sub(t, 0, sp);
    }
}

// Splits "A word B" at the keyword, outside quotes.
static bool split_at(Str s, const char *word, Str *a, Str *b) {
    usize n = strlen(word);
    bool quoted = false;
    for (usize i = 0; i + n + 2 <= s.len; i++) {
        if (s.ptr[i] == '"') quoted = !quoted;
        if (quoted || s.ptr[i] != ' ' || memcmp(s.ptr + i + 1, word, n) || s.ptr[i + 1 + n] != ' ')
            continue;
        *a = str_sub(s, 0, i);
        *b = str_sub(s, i + n + 2, s.len);
        return true;
    }
    return false;
}

static bool script_target(App *app, Script *s, Str spec, f32 *x, f32 *y) {
    ArenaMark scratch = scratch_begin(NULL);
    Str error;
    bool ok = app_target(app, spec, x, y, scratch.arena, &error);
    if (!ok) script_failed(app, s, "%.*s", STR_ARG(error));
    scratch_end(scratch);
    return ok;
}

static bool starts_with_number(Str s) {
    s = str_trim(s);
    return s.len && (isdigit((u8)s.ptr[0]) || (s.ptr[0] == '-' && s.len > 1));
}

// click, double-click, triple-click, middle-click, rclick and hover on a target.
static void script_click_target(App *app, Script *s, const char *cmd, Str spec) {
    u32 mods = trailing_mods(&spec);
    f32 x, y;
    if (!script_target(app, s, spec, &x, &y)) return;
    if (!strcmp(cmd, "hover")) {
        script_mouse_px(app, EV_MOUSE_MOVE, x, y, 0, 0, mods);
        return;
    }
    u32 button = !strcmp(cmd, "middle-click") ? 2 : !strcmp(cmd, "rclick") ? 3 : 1;
    u32 clicks = !strcmp(cmd, "double-click") ? 2 : !strcmp(cmd, "triple-click") ? 3 : 1;
    script_mouse_px(app, EV_MOUSE_MOVE, x, y, 0, 0, 0);
    // A double click is two clicks, the second counted as such, as the system sends them.
    for (u32 n = 1; n <= clicks; n++) {
        script_mouse_px(app, EV_MOUSE_DOWN, x, y, button, n, mods);
        script_mouse_px(app, EV_MOUSE_UP, x, y, button, n, mods);
    }
}

static void script_drag_target(App *app, Script *s, Str spec) {
    u32 mods = trailing_mods(&spec);
    Str from, to;
    f32 x1, y1, x2, y2;
    if (split_at(spec, "to", &from, &to)) {
        if (!script_target(app, s, from, &x1, &y1) || !script_target(app, s, to, &x2, &y2)) return;
    } else if (split_at(spec, "by", &from, &to)) {
        f32 dx = 0, dy = 0;
        char buf[64];
        snprintf(buf, sizeof buf, "%.*s", STR_ARG(to));
        if (sscanf(buf, "%f %f", &dx, &dy) != 2) {
            script_error(app, s, "drag: write \"drag TARGET by DX DY\"");
            return;
        }
        if (!script_target(app, s, from, &x1, &y1)) return;
        x2 = x1 + dx * app->win->scale, y2 = y1 + dy * app->win->scale;
    } else {
        script_error(app, s, "drag: write \"drag TARGET to TARGET\" or \"drag TARGET by DX DY\"");
        return;
    }
    script_mouse_px(app, EV_MOUSE_MOVE, x1, y1, 0, 0, 0);
    script_mouse_px(app, EV_MOUSE_DOWN, x1, y1, 1, 1, mods);
    for (int i = 1; i <= 4; i++)
        script_mouse_px(app, EV_MOUSE_MOVE, x1 + (x2 - x1) * (f32)i / 4,
                        y1 + (y2 - y1) * (f32)i / 4, 1, 1, mods);
    script_mouse_px(app, EV_MOUSE_UP, x2, y2, 1, 1, mods);
}

static void script_scroll_target(App *app, Script *s, Str spec) {
    Str where, by;
    f32 dx = 0, dy = 0, x, y;
    char buf[64];
    if (!split_at(spec, "by", &where, &by)) {
        script_error(app, s, "scroll: write \"scroll TARGET by DX DY\"");
        return;
    }
    snprintf(buf, sizeof buf, "%.*s", STR_ARG(by));
    if (sscanf(buf, "%f %f", &dx, &dy) != 2) {
        script_error(app, s, "scroll: write \"scroll TARGET by DX DY\"");
        return;
    }
    if (!script_target(app, s, where, &x, &y)) return;
    Event ev = {.kind = EV_SCROLL,
                .x = x,
                .y = y,
                .scroll_x = dx * app->win->scale,
                .scroll_y = dy * app->win->scale,
                .scroll_precise = true};
    handle_event(app, &ev);
}

// disk-*: the project changed outside the editor. The editor hears of it as from its watcher.
static void script_disk(App *app, Script *s, const char *cmd, Str rest) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str rel = first_word(&rest);
    char *path = str_cstr(a, str_fmt(a, "%s/%.*s", app->root, STR_ARG(rel)));
    char *moved_to = NULL;
    bool ok = rel.len > 0;
    if (!ok) {
        script_error(app, s, "%s: which path?", cmd);
    } else if (!strcmp(cmd, "disk-write") || !strcmp(cmd, "disk-append")) {
        Str text, before = S("");
        if (!script_value(app, s, rest, a, &text)) {
            ok = false;
        } else {
            if (cmd[5] == 'a' && !os_read_file(a, path, &before)) before = S("");
            ok = os_write_file(path, str_concat(a, before, text));
        }
    } else if (!strcmp(cmd, "disk-delete")) {
        ok = remove(path) == 0;
    } else if (!strcmp(cmd, "disk-mkdir")) {
        ok = os_make_dir(path);
    } else if (!strcmp(cmd, "disk-rename")) {
        Str to = first_word(&rest);
        moved_to = str_cstr(a, to);
        ok =
            to.len && rename(path, str_cstr(a, str_fmt(a, "%s/%.*s", app->root, STR_ARG(to)))) == 0;
    } else if (!strcmp(cmd, "disk-touch")) {
        // Written again as it is: a new modification time, the same text.
        Str text;
        ok = os_read_file(a, path, &text) && os_write_file(path, text);
    }
    if (!ok && s->active) script_failed(app, s, "%s %.*s: %s", cmd, STR_ARG(rel), strerror(errno));
    // The language servers hear of the paths too, as from the watcher of the project's folder.
    if (ok)
        lspx_paths_changed(app, (const char *const[]){str_cstr(a, rel), moved_to},
                           moved_to ? 2 : 1);
    atomic_store(&app->fs_changed, true);
    scratch_end(scratch);
}

// The absolute path `to` as a path from the folder `from`: up to what the two share, then down.
static Str path_from(Arena *arena, Str from, Str to) {
    usize shared = 0;
    for (usize i = 0; i < from.len && i < to.len && from.ptr[i] == to.ptr[i]; i++)
        if (from.ptr[i] == '/') shared = i + 1;
    Str out = S("");
    for (usize i = shared; i <= from.len; i++)
        if (i == from.len || from.ptr[i] == '/') out = str_concat(arena, out, S("../"));
    return str_concat(arena, out, str_sub(to, shared, to.len));
}

// Runs the next command. Returns false when the script is finished.
static bool script_step(App *app, Script *s) {
    for (;;) {
        Str whole;
        if (!script_line(s, &whole)) return false;
        char buf[1024];
        snprintf(buf, sizeof buf, "%.*s", (int)MIN(whole.len, sizeof buf - 1), whole.ptr);
        // The scripted model's address, which only the run knows, in a command too (an address
        // typed for the agent to fetch).
        const char *model_url = s->test ? getenv("WYE_TEST_MODEL") : NULL;
        for (char *at; model_url && (at = strstr(buf, "@MODEL@")) != NULL;) {
            char rest[sizeof buf];
            snprintf(rest, sizeof rest, "%s", at + 7);
            snprintf(at, sizeof buf - (usize)(at - buf), "%s%s", model_url, rest);
        }
        // And its port alone, to name it as a site: "localhost:@MODELPORT@".
        const char *model_port = model_url ? strrchr(model_url, ':') : NULL;
        for (char *at; model_port && (at = strstr(buf, "@MODELPORT@")) != NULL;) {
            char rest[sizeof buf];
            snprintf(rest, sizeof rest, "%s", at + 11);
            snprintf(at, sizeof buf - (usize)(at - buf), "%s%s", model_port + 1, rest);
        }
        // The folder of the test's project, which is a copy only the run knows the place of.
        for (char *at; s->test && app->wye->opt.path && (at = strstr(buf, "@PROJECT@")) != NULL;) {
            char rest[sizeof buf];
            snprintf(rest, sizeof rest, "%s", at + 9);
            snprintf(at, sizeof buf - (usize)(at - buf), "%s%s", app->wye->opt.path, rest);
        }
        // The folder of the project's unsaved texts (hot exit), as a path from the project,
        // which is what the disk-* commands take.
        for (char *at; s->test && (at = strstr(buf, "@UNSAVED@")) != NULL;) {
            ArenaMark scratch = scratch_begin(NULL);
            char rest[sizeof buf];
            snprintf(rest, sizeof rest, "%s", at + 9);
            snprintf(at, sizeof buf - (usize)(at - buf), "%.*s%s",
                     STR_ARG(path_from(scratch.arena, str_from_cstr(app->root),
                                       hot_exit_folder(app, scratch.arena))),
                     rest);
            scratch_end(scratch);
        }
        char *cmd = buf;
        while (*cmd == ' ') cmd++;
        if (!*cmd || *cmd == '#') continue;
        char *arg = strchr(cmd, ' ');
        if (arg)
            *arg++ = 0;
        else
            arg = cmd + strlen(cmd);
        // "window N": the commands that follow are for window N, as if the person had brought
        // it to the front; "window N COMMAND" is that and the command.
        if (!strcmp(cmd, "window")) {
            char *end;
            unsigned long n = strtoul(arg, &end, 10);
            App *to;
            AppWindow *w = end != arg ? wye_window_at(app->wye, (u32)n, &to) : NULL;
            if (!w) {
                script_error(app, s, "there is no window \"%s\"", arg);
                return true;
            }
            wye_focus_window(app->wye, to, w);
            app = to;
            while (*end == ' ') end++;
            if (!*end) {
                if (s->test) settle(s);
                return true;
            }
            cmd = end;
            arg = strchr(cmd, ' ');
            if (arg)
                *arg++ = 0;
            else
                arg = cmd + strlen(cmd);
        }
        Str rest = str_from_cstr(arg);
        bool settles = s->test && !s->no_settle;
        s->no_settle = false;

        if (!strcmp(cmd, "key")) {
            // "key cmd-shift-7 /": the second word is the character the key makes with Shift
            // on the keyboard being imitated.
            Event ev = {.kind = EV_KEY_DOWN};
            char *made = strchr(arg, ' ');
            if (made) {
                *made++ = 0;
                if (strlen(made) == 1) ev.key_char = (u8)made[0];
            }
            if (script_key(arg, &ev.mods, &ev.key))
                handle_event(app, &ev);
            else
                script_error(app, s, "bad key \"%s\"", arg);
        } else if (!strcmp(cmd, "release")) {
            // Every modifier let go: a key press leaves them held until this.
            Event ev = {.kind = EV_KEY_UP, .key = KEY_UNKNOWN};
            handle_event(app, &ev);
        } else if (!strcmp(cmd, "text") || !strcmp(cmd, "text-file")) {
            Event ev = {.kind = EV_TEXT};
            char line_of_file[sizeof ev.text] = "";
            if (cmd[4]) {
                FILE *f = fopen(arg, "r");
                if (f && fgets(line_of_file, sizeof line_of_file, f))
                    line_of_file[strcspn(line_of_file, "\n")] = 0;
                else
                    fprintf(stderr, "script: cannot read %s\n", arg);
                if (f) fclose(f);
                arg = line_of_file;
            }
            usize o = 0;
            for (const char *p = arg; *p && o + 1 < sizeof ev.text; p++) {
                if (p[0] == '\\' && p[1] == 'n')
                    ev.text[o++] = '\n', p++;
                else if (p[0] == '\\' && p[1] == 't')
                    ev.text[o++] = '\t', p++;
                else
                    ev.text[o++] = *p;
            }
            // One event per character, as a keyboard would send them.
            Str all = {ev.text, o};
            for (usize i = 0; i < all.len;) {
                usize next = i + 1;
                while (next < all.len && !utf8_is_boundary((u8)all.ptr[next])) next++;
                Event one = {.kind = EV_TEXT};
                memcpy(one.text, all.ptr + i, next - i);
                if (one.text[0] == '\n') {
                    Event enter = {.kind = EV_KEY_DOWN, .key = KEY_ENTER};
                    handle_event(app, &enter);
                } else if (one.text[0] == '\t') {
                    Event tab = {.kind = EV_KEY_DOWN, .key = KEY_TAB};
                    handle_event(app, &tab);
                } else {
                    handle_event(app, &one);
                }
                i = next;
            }
        } else if (!strcmp(cmd, "click") && starts_with_number(rest)) {
            f32 x = 0, y = 0;
            int n = 1;
            char mods[64] = "";
            sscanf(arg, "%f %f %d %63s", &x, &y, &n, mods);
            script_mouse(app, EV_MOUSE_DOWN, x, y, (u32)MAX(n, 1), parse_mods(mods));
            script_mouse(app, EV_MOUSE_UP, x, y, (u32)MAX(n, 1), 0);
        } else if (!strcmp(cmd, "drag") && starts_with_number(rest)) {
            f32 x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            char mods[64] = "";
            sscanf(arg, "%f %f %f %f %63s", &x1, &y1, &x2, &y2, mods);
            script_mouse(app, EV_MOUSE_DOWN, x1, y1, 1, parse_mods(mods));
            for (int i = 1; i <= 4; i++)
                script_mouse(app, EV_MOUSE_MOVE, x1 + (x2 - x1) * (f32)i / 4,
                             y1 + (y2 - y1) * (f32)i / 4, 1, 0);
            script_mouse(app, EV_MOUSE_UP, x2, y2, 1, parse_mods(mods));
        } else if (!strcmp(cmd, "rclick") && starts_with_number(rest)) {
            f32 x = 0, y = 0;
            sscanf(arg, "%f %f", &x, &y);
            Event ev = {.kind = EV_MOUSE_DOWN,
                        .x = x * app->win->scale,
                        .y = y * app->win->scale,
                        .button = 3};
            handle_event(app, &ev);
            ev.kind = EV_MOUSE_UP;
            handle_event(app, &ev);
        } else if (!strcmp(cmd, "move") && starts_with_number(rest)) {
            f32 x = 0, y = 0;
            sscanf(arg, "%f %f", &x, &y);
            script_mouse(app, EV_MOUSE_MOVE, x, y, 0, 0);
        } else if (!strcmp(cmd, "scroll") && starts_with_number(rest)) {
            f32 x = 0, y = 0, dy = 0, dx = 0; // sideways when a fourth number is given
            sscanf(arg, "%f %f %f %f", &x, &y, &dy, &dx);
            Event ev = {.kind = EV_SCROLL,
                        .x = x * app->win->scale,
                        .y = y * app->win->scale,
                        .scroll_x = dx * app->win->scale,
                        .scroll_y = dy * app->win->scale,
                        .scroll_precise = true};
            handle_event(app, &ev);
        } else if (!strcmp(cmd, "click") || !strcmp(cmd, "double-click") ||
                   !strcmp(cmd, "triple-click") || !strcmp(cmd, "middle-click") ||
                   !strcmp(cmd, "rclick") || !strcmp(cmd, "hover")) {
            script_click_target(app, s, cmd, rest);
        } else if (!strcmp(cmd, "drag")) {
            script_drag_target(app, s, rest);
        } else if (!strcmp(cmd, "scroll")) {
            script_scroll_target(app, s, rest);
        } else if (!strcmp(cmd, "menu")) {
            menus_click(app, arg);
        } else if (!strcmp(cmd, "action")) {
            if (!app_action_exists(arg) && !strchr(arg, ':'))
                script_error(app, s, "unknown action \"%s\"", arg);
            else
                app_run_action(app, arg);
        } else if (!strcmp(cmd, "wait")) {
            u32 number;
            if (s->test)
                script_error(app, s, "a test does not wait for real time: use advance or settle");
            else if (!str_to_u32(str_from_cstr(arg), &number))
                script_error(app, s, "wait: give milliseconds");
            else
                s->wait_until_ns = app->now_ns + (u64)number * 1000000ull;
        } else if (!strcmp(cmd, "advance")) {
            char *end;
            long ms = strtol(arg, &end, 10);
            if (!s->test)
                script_error(app, s, "advance: only a test (--test) has a controlled clock");
            else if (end == arg || *end || ms < 0)
                script_error(app, s, "advance: give milliseconds");
            else
                app->now_ns += (u64)ms * 1000000ull;
        } else if (!strcmp(cmd, "settle")) {
            settles = true;
        } else if (!strcmp(cmd, "nosettle")) {
            s->no_settle = true;
            settles = false;
        } else if (!strcmp(cmd, "expect") || !strcmp(cmd, "expect-not") ||
                   !strcmp(cmd, "expect-match") || !strcmp(cmd, "expect-no-match")) {
            script_expect(app, s, cmd, rest);
        } else if (!strcmp(cmd, "expect-visible") || !strcmp(cmd, "expect-hidden")) {
            ArenaMark scratch = scratch_begin(NULL);
            f32 x, y;
            Str error;
            bool seen = app_target(app, rest, &x, &y, scratch.arena, &error);
            if (seen && !strcmp(cmd, "expect-hidden"))
                script_failed(app, s, "%s %s: it is on screen", cmd, arg);
            else if (!seen && !strcmp(cmd, "expect-visible"))
                script_failed(app, s, "%s: %.*s", cmd, STR_ARG(error));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "dump")) {
            ArenaMark scratch = scratch_begin(NULL);
            Str dump = app_query_dump(app, scratch.arena);
            if (*arg)
                os_write_file(arg, dump);
            else
                printf("%.*s", STR_ARG(dump));
            scratch_end(scratch);
        } else if (!strncmp(cmd, "disk-", 5) &&
                   (!strcmp(cmd + 5, "write") || !strcmp(cmd + 5, "append") ||
                    !strcmp(cmd + 5, "delete") || !strcmp(cmd + 5, "mkdir") ||
                    !strcmp(cmd + 5, "rename") || !strcmp(cmd + 5, "touch"))) {
            // A block's lines come from the script itself, past this line.
            script_disk(app, s, cmd, str_from_cstr(arg));
        } else if (!strcmp(cmd, "clipboard-image")) {
            ArenaMark scratch = scratch_begin(NULL);
            Str bytes;
            char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", app->root, arg));
            if (*arg && os_read_file(scratch.arena, path, &bytes))
                clipboard_set_private_image(bytes);
            else
                script_error(app, s, "clipboard-image: cannot read %s", arg);
            scratch_end(scratch);
        } else if (!strcmp(cmd, "hold-loads")) {
            // Files read on the thread pool wait to start, so a test sees them loading.
            if (strcmp(arg, "on") != 0 && strcmp(arg, "off") != 0)
                script_error(app, s, "hold-loads: give on or off");
            else
                app->loads_held = !strcmp(arg, "on");
        } else if (!strcmp(cmd, "hold-hot-exit")) {
            // The unsaved texts to keep wait to be written, so a test decides the order in
            // which the writes under way end.
            if (strcmp(arg, "on") != 0 && strcmp(arg, "off") != 0)
                script_error(app, s, "hold-hot-exit: give on or off");
            else
                hot_exit_hold(app, !strcmp(arg, "on"));
        } else if (!strcmp(cmd, "window-focus")) {
            // The window gains or loses the keyboard, as switching to another program does.
            if (strcmp(arg, "on") != 0 && strcmp(arg, "off") != 0)
                script_error(app, s, "window-focus: give on or off");
            else
                app->win->test_window_focus = !strcmp(arg, "on") ? 1 : 2;
        } else if (!strcmp(cmd, "restart")) {
            app_restart_workspace(app);
        } else if (!strcmp(cmd, "restart-all")) {
            // Every project ends and the windows come back from the session, as after
            // leaving Wye: the projects there were are gone, this one included.
            Wye *wye = app->wye;
            wye_restart(wye);
            app = wye->front;
            if (!app) return false;
        } else if (!strcmp(cmd, "wait-file")) {
            if (s->test) {
                script_error(app, s, "a test does not wait for real time: use advance or settle");
            } else {
                snprintf(s->wait_file, sizeof s->wait_file, "%s", arg);
                s->expect_until_ns = os_now_ns() + 120000000000ull;
            }
        } else if (!strcmp(cmd, "wait-for") || !strcmp(cmd, "wait-debug") ||
                   !strcmp(cmd, "wait-db") || !strcmp(cmd, "wait-docker") ||
                   !strcmp(cmd, "wait-podman") || !strcmp(cmd, "wait-kube") ||
                   !strcmp(cmd, "wait-voice") || !strcmp(cmd, "wait-tests") ||
                   !strcmp(cmd, "wait-python") || !strcmp(cmd, "wait-notebook") ||
                   !strcmp(cmd, "wait-data") || !strcmp(cmd, "wait-record") ||
                   !strcmp(cmd, "wait-coverage") || !strcmp(cmd, "wait-browser")) {
            snprintf(s->expect, sizeof s->expect, "%s", arg);
            s->expect_debug = !strcmp(cmd, "wait-debug");
            s->expect_db = !strcmp(cmd, "wait-db");
            s->expect_docker = !strcmp(cmd, "wait-docker");
            s->expect_podman = !strcmp(cmd, "wait-podman");
            s->expect_kube = !strcmp(cmd, "wait-kube");
            s->expect_browser = !strcmp(cmd, "wait-browser");
            s->expect_voice = !strcmp(cmd, "wait-voice");
            s->expect_record = !strcmp(cmd, "wait-record");
            s->expect_tests = !strcmp(cmd, "wait-tests");
            s->expect_coverage = !strcmp(cmd, "wait-coverage");
            s->expect_python = !strcmp(cmd, "wait-python");
            s->expect_notebook = !strcmp(cmd, "wait-notebook");
            s->expect_data = !strcmp(cmd, "wait-data");
            // "\n" is a line break here too, as in `text`.
            for (char *p = s->expect; (p = strstr(p, "\\n")) != NULL; p++) {
                *p = '\n';
                memmove(p + 1, p + 2, strlen(p + 2) + 1);
            }
            s->expect_until_ns = os_now_ns() + 20000000000ull;
        } else if (!strcmp(cmd, "debug-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, debug_state_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "db-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, database_state_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "docker-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, containers_state_text(app, CONTAINER_DOCKER, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "podman-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, containers_state_text(app, CONTAINER_PODMAN, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "kube-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, kube_state_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "browser-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, agent_browser_state(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "keycast-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, keycast_state_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "voice-audio")) {
            // The microphone's, for voice input and recordings; a relative path is the project's.
            ArenaMark scratch = scratch_begin(NULL);
            voice_set_script_audio(
                app, arg[0] == '/' ? arg
                                   : str_cstr(scratch.arena,
                                              str_fmt(scratch.arena, "%s/%s", app->root, arg)));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "record-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, record_script_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "voice-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, voice_state_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "dump-syntax")) {
            script_dump_syntax(app, arg);
        } else if (!strcmp(cmd, "shot")) {
            snprintf(s->shot, sizeof s->shot, "%s", arg);
        } else if (!strcmp(cmd, "quit")) {
            app->quit = true;
            s->active = false;
            settles = false;
        } else {
            script_error(app, s, "unknown command \"%s\"", cmd);
        }
        if (settles && s->active) settle(s);
        app->dirty = true;
        return true;
    }
}

// --- application tests ------------------------------------------------------------
// `wye --test FILE PROJECT` runs a test: a header that sets the stage, a line `---`, then
// the commands of a script. The header (documentation/testing.md):
//
//   project NAME           the fixture tests/app/fixtures/NAME, copied by the runner
//   tags WORD...           for the runner: slow, visual, macos, needs-emoji-font...
//   exits N                for the runner: the exit status that passes (tests of the harness)
//   settings JSON | <<     written as settings.json of WYE_CONFIG_DIR before starting
//   keymap JSON | <<       likewise keymap.json
//   open PATH              a file of the project opened before the first command
//   window W H             the window's size in points (1200 800 when not given)
//   watcher                the real file watchers run (a test otherwise has none)
//   git                    for the runner: the project is made a git repository
//   github                 for the runner: a scripted hosting service of the test's own, whose
//                          address is in WYE_TEST_GITHUB; "@GITHUB@" in settings is that address
//   gitlab, bitbucket      the same, a scripted GitLab or Bitbucket Cloud
//   signed-out             for the runner: a repository whose "origin" is on the hosting
//                          service, with no token to ask it anything
//   repo FOLDER FIX BRANCH for the runner: the fixture FIX made a repository on BRANCH beside
//                          the project, at "@PROJECT@/../FOLDER"
//   browser NAME           for the runner: WYE_FAKE_BROWSER_SCENARIO names
//                          tests/data/browser/NAME.json, the pages tests/fake_browser plays
//                          ("@BIN@/fake_browser" as "ai": {"browser": {"program": …}})
//   model                  the agent talks to the scripted model whose address the runner
//                          puts in WYE_TEST_MODEL; "@MODEL@" in settings is that address,
//                          "@MODELPORT@" its port
// "@BIN@" in settings is the folder of the scripted stand-ins (fake_acp...), which the runner
// puts in WYE_TEST_BIN.

typedef struct TestSetup {
    int width, height;
    char open[8][512];
    u32 open_count;
} TestSetup;

// Reads the header; false (after saying why) when it is malformed.
static bool test_header(Script *s, Options *opt, TestSetup *setup) {
    setup->width = 1200, setup->height = 800;
    const char *config = getenv("WYE_CONFIG_DIR");
    if (!config || !*config) {
        fprintf(stderr, "%s: a test needs WYE_CONFIG_DIR, a throwaway folder\n", s->file);
        return false;
    }
    os_make_dir(config);
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    bool ok = true, ended = false, model = false, settings = false;
    const char *model_url = getenv("WYE_TEST_MODEL");
    Str line;
    while (ok && !ended && script_line(s, &line)) {
        Str rest = str_trim(line);
        if (!rest.len || rest.ptr[0] == '#') continue;
        Str word = first_word(&rest);
        if (str_eq(word, S("---"))) {
            ended = true;
        } else if (str_eq(word, S("project")) || str_eq(word, S("tags")) ||
                   str_eq(word, S("exits")) || str_eq(word, S("git")) || str_eq(word, S("stash")) ||
                   str_eq(word, S("github")) || str_eq(word, S("gitlab")) ||
                   str_eq(word, S("bitbucket")) || str_eq(word, S("signed-out")) ||
                   str_eq(word, S("repo")) || str_eq(word, S("kube")) ||
                   str_eq(word, S("docker")) || str_eq(word, S("podman")) ||
                   str_eq(word, S("browser")) || str_eq(word, S("lsp"))) {
            // the runner's
        } else if (str_eq(word, S("model"))) {
            if (!model_url || !*model_url) {
                fprintf(stderr,
                        "%s:%u: \"model\" needs WYE_TEST_MODEL, the address of "
                        "tests/fake_model (wye_app_test starts it)\n",
                        s->file, s->line);
                ok = false;
            }
            model = true;
        } else if (str_eq(word, S("settings")) || str_eq(word, S("keymap"))) {
            Str json = rest;
            if (str_eq(str_trim(rest), S("<<")) && !script_block(s, a, &json)) {
                fprintf(stderr, "%s:%u: a block opened with << has no >>\n", s->file, s->line);
                ok = false;
            }
            const char *name = str_eq(word, S("settings")) ? "settings.json" : "keymap.json";
            settings |= str_eq(word, S("settings"));
            // The scripted model's address, which only the run knows.
            for (usize at; model_url && (at = str_find(json, S("@MODEL@"))) != STR_NPOS;)
                json = str_fmt(a, "%.*s%s%.*s", (int)at, json.ptr, model_url,
                               (int)(json.len - at - 7), json.ptr + at + 7);
            const char *model_port = model_url ? strrchr(model_url, ':') : NULL;
            for (usize at; model_port && (at = str_find(json, S("@MODELPORT@"))) != STR_NPOS;)
                json = str_fmt(a, "%.*s%s%.*s", (int)at, json.ptr, model_port + 1,
                               (int)(json.len - at - 11), json.ptr + at + 11);
            const char *github = getenv("WYE_TEST_GITHUB");
            for (usize at; github && (at = str_find(json, S("@GITHUB@"))) != STR_NPOS;)
                json = str_fmt(a, "%.*s%s%.*s", (int)at, json.ptr, github, (int)(json.len - at - 8),
                               json.ptr + at + 8);
            // Where the stand-ins were built, which only the run knows too.
            const char *bin = getenv("WYE_TEST_BIN");
            for (usize at; bin && (at = str_find(json, S("@BIN@"))) != STR_NPOS;)
                json = str_fmt(a, "%.*s%s%.*s", (int)at, json.ptr, bin, (int)(json.len - at - 5),
                               json.ptr + at + 5);
            if (ok && !os_write_file(str_cstr(a, str_fmt(a, "%s/%s", config, name)), json)) {
                fprintf(stderr, "%s:%u: cannot write %s\n", s->file, s->line, name);
                ok = false;
            }
        } else if (str_eq(word, S("open")) && rest.len && setup->open_count < 8) {
            snprintf(setup->open[setup->open_count++], sizeof setup->open[0], "%.*s",
                     STR_ARG(rest));
        } else if (str_eq(word, S("window"))) {
            char buf[64];
            snprintf(buf, sizeof buf, "%.*s", STR_ARG(rest));
            if (sscanf(buf, "%d %d", &setup->width, &setup->height) != 2 || setup->width < 200 ||
                setup->height < 150) {
                fprintf(stderr, "%s:%u: write \"window WIDTH HEIGHT\"\n", s->file, s->line);
                ok = false;
            }
        } else if (str_eq(word, S("watcher"))) {
            opt->watch = true;
        } else {
            fprintf(stderr, "%s:%u: unknown header line \"%.*s\"\n", s->file, s->line,
                    STR_ARG(word));
            ok = false;
        }
    }
    if (ok && !ended) {
        fprintf(stderr, "%s: the header must end with a line \"---\"\n", s->file);
        ok = false;
    }
    if (ok && model) {
        // Not a key: the scripted model checks that one is sent, never what it is.
        setenv("ANTHROPIC_API_KEY", "test-key", 1);
        Str json = str_fmt(a, "{ \"ai\": { \"base_url\": \"%s\" } }\n", model_url);
        if (!settings &&
            !os_write_file(str_cstr(a, str_fmt(a, "%s/settings.json", config)), json)) {
            fprintf(stderr, "%s: cannot write settings.json\n", s->file);
            ok = false;
        }
    }
    scratch_end(scratch);
    return ok;
}

static void save_screenshot(App *app, const char *path) {
    u8 *pixels = malloc((usize)app->win->fb_w * (usize)app->win->fb_h * 4);
    ASSERT(pixels);
    gfx_read_pixels(app->win->renderer, pixels);
    if (!window_save_bmp(path, pixels, app->win->fb_w, app->win->fb_h))
        fprintf(stderr, "wye: cannot write %s\n", path);
    free(pixels);
}

// --- benchmark --------------------------------------------------------------------

typedef Array(f32) Samples;

static int cmp_f32(const void *a, const void *b) {
    f32 x = *(const f32 *)a, y = *(const f32 *)b;
    return x < y ? -1 : x > y;
}

static void report_bench(const Options *opt, FontStats fs, GfxStats gs, int fb_w, int fb_h,
                         Samples *work, Samples *interval, f32 refresh_hz) {
    if (work->len == 0) {
        printf("bench: no frames\n");
        return;
    }
    usize n = work->len;
    f64 sum = 0, isum = 0;
    u32 over_budget = 0;
    for (usize i = 0; i < n; i++) {
        sum += work->items[i];
        isum += interval->items[i];
        over_budget += work->items[i] > FRAME_BUDGET_MS;
    }
    qsort(work->items, n, sizeof(f32), cmp_f32);
    qsort(interval->items, n, sizeof(f32), cmp_f32);
    printf("bench: %zu frames, display %.0f Hz, framebuffer %dx%d\n", n, (double)refresh_hz, fb_w,
           fb_h);
    printf("  frame time  mean %.3f ms  p50 %.3f  p99 %.3f  max %.3f\n", sum / (f64)n,
           (double)work->items[n / 2], (double)work->items[n * 99 / 100],
           (double)work->items[n - 1]);
    printf("  frames over %.0f ms budget: %u\n", (double)FRAME_BUDGET_MS, over_budget);
    if (!opt->no_vsync) {
        // Swap timing jitters by a few ms, so single intervals say little.
        // Compare frames presented with the refreshes that went by instead.
        f64 refreshes = isum / 1000.0 * (f64)refresh_hz;
        printf("  interval    mean %.3f ms (%.1f fps)  p50 %.3f  p99 %.3f  max %.3f\n"
               "  presented %zu frames in %.0f display refreshes (%.1f%%)\n",
               isum / (f64)n, 1000.0 * (f64)n / isum, (double)interval->items[n / 2],
               (double)interval->items[n * 99 / 100], (double)interval->items[n - 1], n, refreshes,
               100.0 * (f64)n / refreshes);
    }
    printf("  last frame: %u draw calls, %u glyphs, %u rects\n", gs.draw_calls, gs.glyphs,
           gs.rects);
    printf("  caches: %u glyphs in atlas, %u shaped lines, %llu hits / %llu misses\n",
           fs.glyphs_cached, fs.lines_cached, (unsigned long long)fs.shape_hits,
           (unsigned long long)fs.shape_misses);
}

// --- main ---------------------------------------------------------------------------

// The number an option was given. Says what is wrong with it when it is not one.
static bool option_number(const char *option, const char *value, u32 *out) {
    if (str_to_u32(str_from_cstr(value), out)) return true;
    fprintf(stderr, "wye: %s takes a whole number, not \"%s\"\n", option, value);
    return false;
}

// The same for a number that may have a decimal point: digits, and one point at most.
static bool option_decimal(const char *option, const char *value, f64 *out) {
    char *end = NULL;
    bool plain = *value && strspn(value, "0123456789.") == strlen(value);
    f64 number = plain ? strtod(value, &end) : 0;
    if (plain && !*end) {
        *out = number;
        return true;
    }
    fprintf(stderr, "wye: %s takes a number, not \"%s\"\n", option, value);
    return false;
}

static bool parse_args(int argc, char **argv, Options *opt) {
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        bool has_value = i + 1 < argc;
        if (!strcmp(a, "--size") && has_value) {
            f64 points;
            if (!option_decimal(a, argv[++i], &points)) return false;
            opt->size_pt = (f32)points;
        } else if (!strcmp(a, "--bench") && has_value) {
            if (!option_decimal(a, argv[++i], &opt->bench_seconds)) return false;
        } else if (!strcmp(a, "--screenshot") && has_value)
            opt->screenshot = argv[++i];
        else if (!strcmp(a, "--script") && has_value)
            opt->script = argv[++i];
        else if (!strcmp(a, "--test") && has_value)
            opt->script = opt->test = argv[++i], opt->hidden = true;
        else if (!strcmp(a, "--host") && has_value)
            opt->host = argv[++i];
        else if (!strcmp(a, "--join") && has_value)
            opt->join = argv[++i];
        else if (!strcmp(a, "--diff") && i + 2 < argc)
            opt->diff_old = argv[++i], opt->diff_new = argv[++i];
        else if (!strcmp(a, "--bench-lsp"))
            opt->bench_lsp = true;
        else if (!strcmp(a, "--no-lsp"))
            opt->no_lsp = true;
        else if (!strcmp(a, "--line") && has_value) {
            if (!option_number(a, argv[++i], &opt->start_line)) return false;
        } else if (!strcmp(a, "--continuous"))
            opt->continuous = true;
        else if (!strcmp(a, "--no-vsync"))
            opt->no_vsync = true;
        else if (!strcmp(a, "--wrap"))
            opt->wrap = true;
        else if (!strcmp(a, "--demo-peer"))
            opt->demo_peer = true;
        else if (!strcmp(a, "--no-session"))
            opt->no_session = true;
        else if (!strcmp(a, "--hidden"))
            opt->hidden = true;
        else if (!strcmp(a, "--bench-type"))
            opt->bench_type = true;
        else if (!strcmp(a, "--bench-containers"))
            opt->bench_containers = true;
        else if (!strcmp(a, "--bench-record"))
            opt->bench_record = true;
        else if (!strcmp(a, "--bench-windows") && has_value) {
            u32 count;
            if (!option_number(a, argv[++i], &count)) return false;
            opt->bench_windows = MIN(count, 32);
        } else if (!strcmp(a, "--new-window"))
            opt->new_window = true;
        else if (!strcmp(a, "--new-process"))
            opt->new_process = true;
        else if (!strcmp(a, "-w") || !strcmp(a, "--wait"))
            opt->wait = true;
        else if (a[0] == '-' && a[1] == '-') {
            fprintf(stderr,
                    "usage: wye [--size PT] [--wrap] [--line N] [--no-session] [--demo-peer]\n"
                    "           [--continuous] [--no-vsync] [--bench SECONDS] [--bench-windows N]\n"
                    "           [--screenshot PATH] [--new-window] [--new-process] [-w | --wait]\n"
                    "           [--script FILE] [--test FILE] [--host SOCKET] [--join SOCKET] "
                    "[--no-lsp]\n"
                    "           [--diff OLD NEW] [file or folder]\n");
            return false;
        } else
            opt->path = a;
    }
    if (opt->size_pt != 0) opt->size_pt = CLAMP(opt->size_pt, 6.0f, 72.0f);
    // The project of a comparison is that of its new file, unless a folder is given.
    if (opt->diff_new && !opt->path) opt->path = opt->diff_new;
    return true;
}

// --- windows and projects ----------------------------------------------------------

// The only one: main() fills it, and everything else reaches it through App.wye.
static Wye g_wye;

static AppWindow *window_of(Wye *wye, Window *native, App **app_out) {
    for (usize i = 0; i < wye->apps.len; i++) {
        App *app = wye->apps.items[i];
        for (usize k = 0; k < app->windows.len; k++)
            if (app->windows.items[k]->window == native) {
                *app_out = app;
                return app->windows.items[k];
            }
    }
    return NULL;
}

// Lays the window out and queues its frame, without showing it.
static bool layout_and_draw(App *app, f64 dt) {
    AppWindow *w = app->win;
    window_make_current(w->window);
    FontMetrics m = fontset_metrics(w->fonts);
    panels_layout(app);
    bool animating = update_views(app, w->root_pane, dt, m);
    // The dock's views glide too, and need the frames that takes.
    if (w->dock_visible) animating |= update_views(app, w->dock, dt, m);
    animating |= tree_update(app, dt);
    u64 draw_from = os_thread_cpu_ns();
    draw_frame(app);
    record_frame(app); // a recording of this window takes the frame before it is shown
    app->usage.draw_cpu_ns += os_thread_cpu_ns() - draw_from;
    app->laid_out = w;
    return animating;
}

// One frame of App.win, drawn and shown, with the GPU's share waited for.
static void bench_frame(App *app) {
    layout_and_draw(app, 0);
    gfx_finish(app->win->renderer);
    gfx_present(app->win->renderer);
    window_swap(app->win->window);
}

// What a window costs beside what the process cost: the first window stands for a second
// Wye, which would pay for all of it again, and each further one is a window on the same
// project. Times end at a first frame shown.
static void bench_windows(App *app, u32 count, u64 process_start_ns) {
    AppWindow *first = app->win;
    bench_frame(app);
    OsUsage base = {0};
    os_process_usage(&base);
    printf("windows: first window %.1f ms after the start, %.1f MB\n",
           (f64)(os_now_ns() - process_start_ns) / 1e6, (f64)base.memory / (f64)MB(1));
    f64 total_ms = 0;
    u32 opened = 0;
    for (u32 i = 0; i < count; i++) {
        u64 from = os_now_ns();
        if (!wye_open_beside(app)) break;
        bench_frame(app);
        total_ms += (f64)(os_now_ns() - from) / 1e6;
        opened++;
    }
    OsUsage after = base;
    os_process_usage(&after);
    if (opened)
        printf("  %u more on the same project: %.1f ms and %.1f MB each\n", opened,
               total_ms / opened,
               ((f64)after.memory - (f64)base.memory) / (f64)MB(1) / (f64)opened);
    wye_focus_window(app->wye, app, first);
}

void app_set_window(App *app, AppWindow *w) {
    if (app->win == w && (app->laid_out == w || !app->laid_out)) return;
    app->win = w;
    // The project's panels keep the geometry of the window drawn last; this one's is needed
    // before anything is done in it.
    if (w->fonts && w->root_pane && app->laid_out && app->laid_out != w) layout_and_draw(app, 0);
    app->dirty = true;
}

AppWindow *app_open_window(App *app, int width, int height, int x, int y) {
    Window *native = window_open((WindowOptions){.title = "Wye",
                                                 .width = width,
                                                 .height = height,
                                                 .x = x,
                                                 .y = y,
                                                 .hidden = app->opt.hidden,
                                                 .vsync = !app->opt.no_vsync});
    if (!native) return NULL;
    if (!app->opt.hidden) {
        enum { ICON = 256 };
        u8 *icon = malloc(ICON * ICON * 4);
        icon_render(icon, ICON);
        window_set_icon(native, icon, ICON, ICON);
        free(icon);
    }
    Renderer *renderer = gfx_new(window_surface(native));
    if (!renderer) {
        window_close(native);
        return NULL;
    }
    AppWindow *w = calloc(1, sizeof *w);
    ASSERT(w);
    w->app = app;
    w->window = native;
    w->renderer = renderer;
    // Beside the project's other windows; the first is given its folder once that is known
    // (wye_app_rooted).
    WindowSet *set = app->wye->set;
    w->id = app->windows.len ? winset_open_beside(set, app->windows.items[0]->id)
                             : winset_open(set, S(""));
    array_push(&app->windows, w);
    bool first = app->windows.len == 1;
    app->win = w;
    sync_size(app);
    window_set_live_redraw(native, live_redraw, w);
    // The first window of a project is filled by app_init_workspace, which also knows the
    // settings the fonts come from.
    if (!first) {
        app_window_init(app);
        app_update_fonts(app);
    }
    return w;
}

static void window_destroy(App *app, AppWindow *w) {
    app->win = w;
    a11y_window_free(w);
    app->wye->menus_stale = true;
    winset_close(app->wye->set, w->id);
    app_release_fonts(app);
    window_set_live_redraw(w->window, NULL, NULL);
    window_make_current(w->window);
    gfx_free(w->renderer);
    window_close(w->window);
    free(w);
}

void app_close_window(App *app, AppWindow *w) {
    ASSERT(app->windows.len > 1);
    AppWindow *was = app->win;
    app->win = w;
    record_window_closing(app, w); // a recording of it stops, and is written
    mic_window_closing(app, w->window);
    zen_leave(app);
    menus_close(app);
    assist_close(app);
    app_window_free_tabs(app);
    app_window_free(app);
    for (usize i = 0; i < app->windows.len; i++)
        if (app->windows.items[i] == w) {
            array_remove(&app->windows, i);
            break;
        }
    window_destroy(app, w);
    app->laid_out = NULL;
    app->win = was != w ? was : app->windows.items[app->windows.len - 1];
    app->dirty = true;
}

static AppWindow *window_by_id(Wye *wye, u32 id, App **app_out) {
    for (usize i = 0; id && i < wye->apps.len; i++) {
        App *app = wye->apps.items[i];
        for (usize k = 0; k < app->windows.len; k++)
            if (app->windows.items[k]->id == id) {
                *app_out = app;
                return app->windows.items[k];
            }
    }
    return NULL;
}

AppWindow *wye_window_at(Wye *wye, u32 n, App **app) {
    return n ? window_by_id(wye, winset_at(wye->set, n - 1), app) : NULL;
}

AppWindow *wye_window_after(Wye *wye, AppWindow *w, App **app) {
    return window_by_id(wye, winset_cycle(wye->set, w->id, 1), app);
}

void wye_app_rooted(App *app) {
    WindowSet *set = app->wye->set;
    u32 first = app->windows.items[0]->id;
    winset_move(set, first, app->no_project ? S("") : str_from_cstr(app->root));
    for (usize i = 1; i < app->windows.len; i++) winset_join(set, app->windows.items[i]->id, first);
    winset_set_project_user(set, winset_project(set, first), app);
}

void wye_focus_window(Wye *wye, App *app, AppWindow *w) {
    app_set_window(app, w);
    winset_use(wye->set, w->id);
    wye->front = app;
    wye->menus_stale = true;
    window_raise(w->window);
    app->dirty = true;
}

App *wye_open_app(Wye *wye, const char *path, bool empty, int width, int height) {
    App *app = calloc(1, sizeof *app);
    ASSERT(app);
    app->wye = wye;
    app->start_empty = empty;
    app->opt = wye->opt;
    if (wye->apps.len) {
        // What the command line asked for belonged to the first project.
        Options *o = &app->opt;
        o->path = o->screenshot = o->script = o->host = o->join = NULL;
        o->diff_old = o->diff_new = NULL;
        o->bench_seconds = 0;
        o->start_line = 0;
        o->demo_peer = o->continuous = o->bench_type = o->bench_lsp = o->bench_containers = false;
        o->bench_record = false;
    }
    app->pool = wye->pool;
    app->now_ns = wye->front ? wye->front->now_ns : os_now_ns();
    if (!app_open_window(app, width, height, 0, 0)) {
        array_free(&app->windows);
        free(app);
        return NULL;
    }
    array_push(&wye->apps, app);
    app_init_workspace(app, path);
    wye_app_rooted(app);
    if (!app_update_fonts(app)) {
        fprintf(stderr, "wye: no usable font found; set \"font\" in settings.json\n");
        wye_close_app(wye, app);
        return NULL;
    }
    wye->front = app;
    return app;
}

static void new_window_size(Wye *wye, int *width, int *height);

void app_drop_other_windows(App *app) {
    AppWindow *keep = app->win;
    for (usize i = app->windows.len; i-- > 0;) {
        AppWindow *w = app->windows.items[i];
        if (w == keep) continue;
        array_remove(&app->windows, i);
        window_destroy(app, w);
    }
    app->win = keep;
    app->laid_out = NULL;
}

static Str windows_file(Arena *arena) {
    return str_fmt(arena, "%.*s/sessions/windows.json", STR_ARG(config_dir(arena)));
}

void wye_save_windows(Wye *wye) {
    if (wye->opt.no_session || wye->closing_all) return;
    ArenaMark scratch = scratch_begin(NULL);
    SessionWindow list[WINDOWS_SESSION_MAX];
    u32 count = 0;
    u32 front = winset_front(wye->set);
    App *app;
    AppWindow *w;
    for (u32 n = 1; count < WINDOWS_SESSION_MAX && (w = wye_window_at(wye, n, &app)) != NULL; n++) {
        SessionWindow *s = &list[count++];
        *s = (SessionWindow){.front = w->id == front, .has_place = true};
        s->root = app->no_project ? S("") : str_dup(scratch.arena, str_from_cstr(app->root));
        window_frame(w->window, &s->x, &s->y, &s->w, &s->h, &s->display);
    }
    Str text = windows_session_encode(scratch.arena, list, count);
    Str dir = config_dir(scratch.arena);
    mkdir(str_cstr(scratch.arena, dir), 0755);
    mkdir(str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/sessions", STR_ARG(dir))), 0755);
    os_write_file(str_cstr(scratch.arena, windows_file(scratch.arena)), text);
    scratch_end(scratch);
}

bool wye_restore_windows(Wye *wye) {
    if (wye->opt.no_session) return false;
    ArenaMark scratch = scratch_begin(NULL);
    // The settings say which windows come back, and no project is open yet to ask.
    Settings *settings = arena_alloc(scratch.arena, Settings);
    settings_default(settings);
    Str json, error = {0};
    char *file = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/settings.json",
                                                 STR_ARG(config_dir(scratch.arena))));
    if (os_read_file(scratch.arena, file, &json))
        settings_load(settings, json, scratch.arena, &error);
    SessionWindow *list = NULL;
    u32 count = 0;
    if (settings->restore_session &&
        os_read_file(scratch.arena, str_cstr(scratch.arena, windows_file(scratch.arena)), &json))
        windows_session_decode(scratch.arena, json, &list, &count);
    count = windows_session_restore(list, count, settings->windows.restore);
    App *front = NULL;
    for (u32 i = 0; i < count; i++) {
        const SessionWindow *s = &list[i];
        char *root = s->root.len ? str_cstr(scratch.arena, s->root) : NULL;
        if (root && !os_file_info(root).is_dir) continue; // the folder is gone
        // A project brings back its own windows (its session lists them): the first of them
        // named here opens it, the others are there already.
        App *app =
            root ? winset_project_user(wye->set, winset_find_project(wye->set, s->root)) : NULL;
        if (!app) {
            bool placed = !wye->opt.hidden && s->has_place && s->w > 0 &&
                          window_frame_on_screen(s->x, s->y, s->w, s->h);
            int width = !s->w ? 1200 : s->w, height = !s->h ? 800 : s->h;
            app = wye_open_app(wye, root, !root, width, height);
            if (app && placed) window_place(app->win->window, s->x, s->y, s->w, s->h);
        }
        if (app && (s->front || !front)) front = app;
    }
    if (front) wye_focus_window(wye, front, front->win);
    scratch_end(scratch);
    return wye->apps.len > 0;
}

void wye_restart(Wye *wye) {
    int width, height;
    new_window_size(wye, &width, &height);
    u64 now = wye->front ? wye->front->now_ns : 0; // a test's clock goes on from where it was
    for (usize i = 0; i < wye->apps.len; i++) app_save_session(wye->apps.items[i]);
    wye->closing_all = true;
    while (wye->apps.len) wye_close_app(wye, array_last(&wye->apps));
    wye->closing_all = false;
    update_forget(wye);
    if (!wye_restore_windows(wye)) wye_open_app(wye, wye->opt.path, false, width, height);
    for (usize i = 0; now && i < wye->apps.len; i++) wye->apps.items[i]->now_ns = now;
}

AppWindow *wye_open_beside(App *app) {
    int x, y, width, height;
    window_frame(app->win->window, &x, &y, &width, &height, NULL);
    AppWindow *w = app_open_window(app, width, height, 0, 0);
    if (!w) return NULL;
    wye_focus_window(app->wye, app, w);
    return w;
}

// The size a new window takes: that of the one in front.
static void new_window_size(Wye *wye, int *width, int *height) {
    *width = 1200, *height = 800;
    int x, y;
    if (wye->front) window_frame(wye->front->win->window, &x, &y, width, height, NULL);
}

App *wye_open_path(Wye *wye, const char *path, bool new_window, u32 line) {
    char resolved[PATH_MAX];
    // A file that is not there yet is one to make: its name is kept as written.
    if (!realpath(path, resolved)) snprintf(resolved, sizeof resolved, "%s", path);
    bool is_dir = os_file_info(resolved).is_dir;
    ArenaMark scratch = scratch_begin(NULL);
    Str where = str_from_cstr(resolved);
    Route r = winset_route(wye->set, scratch.arena, where, is_dir, new_window);
    // "open_in": "new" keeps what is open where it is and gives the rest a window each.
    bool always_new = wye->front && wye->front->settings.windows.open_in == WINDOWS_OPEN_NEW;
    if (always_new && !new_window && r.kind != ROUTE_RAISE &&
        !(r.kind == ROUTE_FILE && r.root.len && windows_path_inside(r.root, r.file)))
        r = winset_route(wye->set, scratch.arena, where, is_dir, true);
    const char *file = r.file.len ? str_cstr(scratch.arena, r.file) : NULL;
    App *app = NULL;
    AppWindow *w = r.window ? window_by_id(wye, r.window, &app) : NULL;
    int width, height;
    new_window_size(wye, &width, &height);
    if (w && r.kind == ROUTE_FOLDER && app->windows.len == 1) {
        wye_focus_window(wye, app, w);
        app_request_project(app, str_cstr(scratch.arena, r.root));
    } else if (w && r.kind != ROUTE_FOLDER) {
        wye_focus_window(wye, app, w);
        if (file) app_open_path_at(app, file, line, 0);
    } else {
        // A new window: on the project that holds the file when one is open, else a project
        // of its own, found from the path as at the start.
        u32 project = r.root.len ? winset_find_project(wye->set, r.root) : 0;
        app = project ? winset_project_user(wye->set, project) : NULL;
        if (app) {
            if (!wye_open_beside(app)) app = NULL;
        } else {
            app = wye_open_app(wye, resolved, false, width, height);
            file = NULL; // opened with its project
            if (app && line > 1 && !is_dir) app_open_path_at(app, resolved, line, 0);
        }
        if (app && file) app_open_path_at(app, file, line, 0);
    }
    if (app) app->dirty = true;
    scratch_end(scratch);
    return app;
}

void wye_close_app(Wye *wye, App *app) {
    app_shutdown_workspace(app);
    telemetry_shutdown(app);
    files_shutdown(app);
    // A job started for this project may still be running, or its answer waiting for this
    // thread: both name the project, so they are let through before it is freed. What they
    // find is a project shut down, as after a switch to another folder.
    for (int i = 0; i < 8 && !pool_idle(wye->pool); i++) {
        pool_wait_idle(wye->pool);
        pool_run_main(wye->pool);
    }
    for (usize i = 0; i < app->windows.len; i++) window_destroy(app, app->windows.items[i]);
    array_free(&app->windows);
    for (usize i = 0; i < wye->apps.len; i++)
        if (wye->apps.items[i] == app) {
            array_remove(&wye->apps, i);
            break;
        }
    if (wye->front == app) wye->front = wye->apps.len ? array_last(&wye->apps) : NULL;
    if (wye->menus_for == app) wye->menus_for = NULL;
    free(app);
}

// The windows and projects asked to close during this turn of the loop are closed here,
// once nothing of them is on the stack.
static void close_wanted(Wye *wye) {
    for (usize i = 0; i < wye->apps.len;) {
        App *app = wye->apps.items[i];
        for (usize k = 0; k < app->windows.len && !app->closing;) {
            AppWindow *w = app->windows.items[k];
            if (!w->closing) {
                k++;
            } else if (app->windows.len == 1) {
                app->closing = true;
            } else {
                app_close_window(app, w);
            }
        }
        if (!app->closing) {
            i++;
            continue;
        }
        // Whether the process goes with its last window is the last project's to say.
        u8 quits = app->settings.windows.quit_when_last_window_closes;
        bool hidden = app->opt.hidden;
        bool ends = wye->apps.len == 1 &&
                    (hidden || quits == WINDOWS_QUIT_YES ||
                     (quits == WINDOWS_QUIT_AUTO && !platform_stays_without_windows()));
        // The process ends with its last window: that window is what the next start brings
        // back. One closed while others stay, or while Wye stays without any, is gone.
        if (ends) wye_save_windows(wye), wye->closing_all = true;
        wye_close_app(wye, app);
        if (ends) wye->quit = true;
        if (!ends) wye_save_windows(wye);
    }
}

// What the menu bar can still do when no window is open (macOS, where the application
// stays in the Dock): a window, a folder, or the end.
static void windowless_action(Wye *wye, const char *action) {
    if (!strcmp(action, "quit")) {
        wye->quit = true;
        return;
    }
    const char *project = !strncmp(action, "open-project:", 13) ? action + 13 : NULL;
    bool known = project || !strcmp(action, "new-window") || !strcmp(action, "open-folder") ||
                 !strcmp(action, "open-file") || !strcmp(action, "open-recent");
    if (!known) return;
    App *app = wye_open_app(wye, project, !project, 1200, 800);
    // The dialogs and the list of recent folders are a window's: the new one's.
    if (app && !project && strcmp(action, "new-window") != 0) app_run_action(app, action);
}

// An event goes to the window it is for; one for no window to the project in front.
static AppWindow *ev_window_of(App *app, Window *native) {
    for (usize i = 0; i < app->windows.len; i++)
        if (app->windows.items[i]->window == native) return app->windows.items[i];
    return NULL;
}

static void route_event(Wye *wye, const Event *ev, bool test) {
    if (!wye->apps.len) {
        if (ev->kind == EV_QUIT) wye->quit = true;
        if (ev->kind == EV_ACTION) windowless_action(wye, ev->text);
        if (ev->kind == EV_FILE_DROP && !ev->window) wye_open_path(wye, ev->text, false, 0);
        return;
    }
    if (ev->kind == EV_APPEARANCE) {
        for (usize i = 0; i < wye->apps.len; i++) handle_event(wye->apps.items[i], ev);
        return;
    }
    App *app = wye->front;
    // The window the project was handling, which it goes back to after an event that is
    // another window's own business (resized, uncovered, the pointer over it).
    AppWindow *back = NULL;
    if (ev->window) {
        AppWindow *w = window_of(wye, ev->window, &app);
        if (!w) return; // closed since the event was queued
        // A hidden window is a script's: which one has the keys is what the script says, not
        // what the system reports of windows nobody sees.
        if (ev->kind == EV_FOCUS && wye->opt.hidden) return;
        bool takes = ev->kind == EV_FOCUS || ev->kind == EV_KEY_DOWN || ev->kind == EV_MOUSE_DOWN;
        if (!takes && app->win != w) back = app->win;
        app_set_window(app, w);
        // The keys, and what the menu bar does, follow the window that has the keyboard.
        if (takes) {
            if (winset_front(wye->set) != w->id) wye->menus_stale = true;
            wye->front = app;
            winset_use(wye->set, w->id);
        }
    }
    if (!app) return;
    if (!test) app->now_ns = os_now_ns();
    // Something opened from outside (the Finder, `open -a Wye`) belongs to no window yet: it
    // goes where the windows there are say.
    if (ev->kind == EV_FILE_DROP && !ev->window) {
        wye_open_path(wye, ev->text, false, 0);
        return;
    }
    // A click with a modifier held is told to what it chooses (Cmd+click in a list), as a key
    // press is.
    AppWindow *clicked = ev->kind == EV_MOUSE_DOWN || ev->kind == EV_MOUSE_UP ? app->win : NULL;
    if (clicked) clicked->key_down_mods = ev->mods;
    handle_event(app, ev);
    if (clicked) clicked->key_down_mods = 0;
    // Windows are closed at the end of the turn, so `back` is still one of the project's.
    if (back && app->win == ev_window_of(app, ev->window)) app_set_window(app, back);
}

// How long the loop may sleep when nothing is asked of it: until the first thing any
// project is waiting for.
static int idle_wait_ms(Wye *wye) {
    u32 ms = 265;
    for (usize i = 0; i < wye->apps.len; i++) {
        App *app = wye->apps.items[i];
        u32 idle_ms = app_scrollbar_wait_ms(app, app->peer.buf ? 100 : 265);
        idle_ms = autosave_wait_ms(app, idle_ms);
        idle_ms = predict_wait_ms(app, idle_ms);
        idle_ms = record_wait_ms(app, idle_ms);
        idle_ms = voice_wait_ms(app, idle_ms);
        idle_ms = agent_wait_ms(app, idle_ms);
        idle_ms = control_wait_ms(app, idle_ms);
        idle_ms = containers_wait_ms(app, idle_ms);
        idle_ms = kube_wait_ms(app, idle_ms);
        idle_ms = device_wait_ms(app, idle_ms);
        idle_ms = modal_editing_wait_ms(app, idle_ms);
        ms = MIN(ms, idle_ms);
    }
    return (int)ms;
}

// --- one instance ---------------------------------------------------------------------------

// The settings before any project is open: what "windows" says of the process.
static WindowsSettings windows_settings(Arena *arena) {
    Settings *settings = arena_alloc(arena, Settings);
    settings_default(settings);
    Str json, error = {0};
    char *file = str_cstr(arena, str_fmt(arena, "%.*s/settings.json", STR_ARG(config_dir(arena))));
    if (os_read_file(arena, file, &json)) settings_load(settings, json, arena, &error);
    return settings->windows;
}

// A run that is somebody's own: scripted, measured, or one side of a shared buffer. It is not
// handed to the Wye that is running.
static bool run_is_its_own(const Options *opt) {
    return opt->new_process || opt->script || opt->screenshot || opt->bench_seconds > 0 ||
           opt->host || opt->join || opt->diff_old || opt->demo_peer;
}

// What the command line asks the Wye that is running for: its "open", and its "wait".
static InstanceRequest instance_request(const Options *opt, const char *cwd, Str *one) {
    InstanceRequest request = {
        .cwd = str_from_cstr(cwd), .new_window = opt->new_window, .line = opt->start_line};
    // `wye` alone in a folder opens that folder; from the Dock or a launcher, where the
    // working folder is "/", it asks for nothing but the window in front.
    *one = opt->path ? str_from_cstr(opt->path) : S(".");
    if (opt->path || strcmp(cwd, "/") != 0) request.paths = one, request.path_count = 1;
    return request;
}

// Hands what the command line asked for to the Wye that is running with this configuration.
// Returns the exit status once it took it (with -w, once what it opened is closed), and -1
// when no Wye answered: this process has to be the one.
static int instance_hand_over(const Options *opt) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    int status = -1;
    Str path = instance_socket_path(a, config_dir(a), false);
    char cwd[PATH_MAX];
    if (path.len && os_file_info(str_cstr(a, path)).exists && getcwd(cwd, sizeof cwd)) {
        Str one;
        InstanceRequest request = instance_request(opt, cwd, &one);
        Str params = instance_encode(a, &request);
        Str result, error = S("");
        int code = 0;
        if (control_call(str_cstr(a, path), S("open"), params, 5000, a, &result, &error, &code))
            status = 0;
        else if (code != -1) // an answer that is an error is still an answer
            status = 1;
        // The wait has no end but the files closed, or the Wye that holds them gone.
        if (!status && opt->wait && request.path_count &&
            !control_call(str_cstr(a, path), S("wait"), params, 0, a, &result, &error, &code)) {
            if (code == -1) error = S("Wye ended before the file was closed");
            status = 1;
        }
        if (status == 1) fprintf(stderr, "wye: %.*s\n", STR_ARG(error));
    }
    scratch_end(scratch);
    return status;
}

// `wye -w` with no Wye running: one is started, on its own as if from the Dock, with the same
// arguments but -w, and this command waits on it as on any other.
static int instance_start_and_wait(int argc, char **argv, const Options *opt) {
    ArenaMark scratch = scratch_begin(NULL);
    char *self = process_self(scratch.arena);
    char **args = arena_alloc_n(scratch.arena, char *, (usize)argc + 1);
    int n = 0;
    args[n++] = self;
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "-w") && strcmp(argv[i], "--wait")) args[n++] = argv[i];
    args[n] = NULL;
    int status = -1;
    if (!self || !process_spawn_detached(args, NULL)) {
        fprintf(stderr, "wye: cannot start Wye: %s\n", strerror(errno));
        status = 1;
    }
    // Until its instance socket answers: the path is handed to it again, which shows what it
    // opened already.
    for (int tries = 0; status < 0 && tries < 300; tries++) {
        os_sleep_ms(100);
        status = instance_hand_over(opt);
    }
    if (status < 0) {
        fprintf(stderr, "wye: the Wye started did not answer\n");
        status = 1;
    }
    scratch_end(scratch);
    return status;
}

static void instance_listen(Wye *wye) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str path = instance_socket_path(a, config_dir(a), true);
    Str error = S("");
    // A socket nobody answers at is one a Wye that crashed left: control_listen takes it over.
    if (path.len) wye->instance = control_listen(str_cstr(a, path), wake_main, NULL, &error, a);
    scratch_end(scratch);
}

// A path as wye_open_path resolves it: a file not there yet keeps its name as written.
static char *resolved_path(const char *path) {
    char resolved[PATH_MAX];
    char *out = strdup(realpath(path, resolved) ? resolved : path);
    ASSERT(out);
    return out;
}

// Whether a window shows the path: a file in a tab, a folder as its project.
static bool path_is_open(Wye *wye, const char *path) {
    for (usize i = 0; i < wye->apps.len; i++) {
        App *app = wye->apps.items[i];
        if (app->root && app->windows.len && !strcmp(app->root, path)) return true;
        OpenDoc *od = app_find_doc(app, path);
        if (od && od->views) return true;
    }
    return false;
}

static void waiter_free(InstanceWaiter *w) {
    for (u32 i = 0; i < w->path_count; i++) free(w->paths[i]);
    free(w->paths);
    free(w->id);
}

// Answers the waits whose paths are all closed, and forgets those whose command is gone.
// `all` answers every one: this Wye is leaving.
static void instance_answer_waits(Wye *wye, bool all) {
    for (usize i = wye->waiters.len; i-- > 0;) {
        InstanceWaiter *w = &wye->waiters.items[i];
        bool alive = control_client_alive(wye->instance, w->client);
        bool open = false;
        for (u32 k = 0; k < w->path_count && !open; k++) {
            // A file that was not there when it was opened keeps its name as written; once
            // saved, a link in it (/tmp on macOS) resolves, and a tab opened since has that.
            char *now = resolved_path(w->paths[k]);
            open = path_is_open(wye, w->paths[k]) || path_is_open(wye, now);
            free(now);
        }
        if (alive && open && !all) continue;
        if (alive) control_reply(wye->instance, w->client, str_from_cstr(w->id), S("{}"));
        waiter_free(w);
        array_remove(&wye->waiters, i);
    }
}

// Each waiting command holds one of the instance socket's CONTROL_CLIENTS_MAX connections:
// half are left for the commands that only hand a path over.
#define INSTANCE_WAITERS_MAX (CONTROL_CLIENTS_MAX / 2)

static void instance_wait(Wye *wye, const ControlRequest *r, const InstanceRequest *request) {
    if (wye->waiters.len >= INSTANCE_WAITERS_MAX) {
        control_fail(wye->instance, r->client, r->id, CONTROL_FAILED,
                     S("too many commands are waiting already"));
        return;
    }
    InstanceWaiter w = {.client = r->client, .id = strndup(r->id.ptr, r->id.len)};
    w.paths = calloc(request->path_count ? request->path_count : 1, sizeof *w.paths);
    ASSERT(w.id && w.paths);
    ArenaMark scratch = scratch_begin(NULL);
    for (u32 k = 0; k < request->path_count; k++)
        w.paths[w.path_count++] = resolved_path(str_cstr(scratch.arena, request->paths[k]));
    scratch_end(scratch);
    array_push(&wye->waiters, w);
}

static void instance_open(Wye *wye, const ControlRequest *r, const InstanceRequest *request) {
    ArenaMark scratch = scratch_begin(NULL);
    App *shown = NULL;
    for (u32 k = 0; k < request->path_count; k++) {
        // The line is the first file's; each further path gets no window of its own
        // unless asked: a folder and a file in it end in one window.
        App *app = wye_open_path(wye, str_cstr(scratch.arena, request->paths[k]),
                                 request->new_window, k == 0 ? request->line : 0);
        if (app) shown = app;
    }
    scratch_end(scratch);
    if (!request->path_count && (request->new_window || !wye->apps.len)) {
        int width, height;
        new_window_size(wye, &width, &height);
        shown = wye_open_app(wye, NULL, true, width, height);
    } else if (!request->path_count && wye->front) {
        shown = wye->front;
        wye_focus_window(wye, shown, shown->win);
    }
    if (shown)
        control_reply(wye->instance, r->client, r->id, S("{}"));
    else
        control_fail(wye->instance, r->client, r->id, CONTROL_FAILED, S("cannot open that"));
}

// What other `wye` commands asked for since the last turn: "open" a path, and "wait" until
// the paths are closed (`wye -w`).
static void instance_tick(Wye *wye) {
    if (!wye->instance) return;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    ControlRequest *requests = NULL;
    u32 count = control_poll(wye->instance, a, &requests);
    for (u32 i = 0; i < count; i++) {
        const ControlRequest *r = &requests[i];
        InstanceRequest request;
        Str error = S("");
        bool open = str_eq(r->method, S("open"));
        if (!open && !str_eq(r->method, S("wait"))) {
            control_fail(wye->instance, r->client, r->id, CONTROL_NO_METHOD, S("no such method"));
            continue;
        }
        if (!instance_from_json(a, r->params, &request, &error)) {
            control_fail(wye->instance, r->client, r->id, CONTROL_INVALID_PARAMS, error);
            continue;
        }
        if (open)
            instance_open(wye, r, &request);
        else
            instance_wait(wye, r, &request);
    }
    usize waiting = wye->waiters.len;
    instance_answer_waits(wye, false);
    // Written now: the client waits for its answer and leaves.
    if (count || waiting != wye->waiters.len) control_poll(wye->instance, a, &requests);
    scratch_end(scratch);
}

int main(int argc, char **argv) {
    // wye ctl ...: a client of a running Wye's control socket; nothing else starts.
    if (argc >= 2 && !strcmp(argv[1], "ctl")) return control_main(argc - 2, argv + 2);
    // wye gdb-adapter: the debug adapter that drives gdb, on stdin and stdout, for where the
    // editor is installed without wye-gdb beside it.
    if (argc == 2 && !strcmp(argv[1], "gdb-adapter")) return gdb_adapter_run(0, 1);
    // wye --write-icon PATH SIZE: export the logo as a PNG (used to build Wye.app).
    if (argc == 4 && !strcmp(argv[1], "--write-icon")) {
        u32 asked;
        if (!option_number(argv[1], argv[3], &asked)) return 2;
        int size = (int)CLAMP(asked, 16, 2048);
        u8 *pixels = malloc((usize)size * (usize)size * 4);
        icon_render(pixels, size);
        bool ok = icon_write_png(argv[2], pixels, size, size);
        free(pixels);
        return ok ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        char version[160];
        about_version(version, sizeof version);
        printf("wye %s\n", version);
        return 0;
    }
    u64 process_start_ns = os_now_ns();
    // Before anything is parsed, so the panel's "Memory by part" counts every syntax tree.
    syntax_count_memory();
    Wye *wye = &g_wye;
    Options *opt = &wye->opt;
    if (!parse_args(argc, argv, opt)) return 2;
    // Benchmarks and screenshots must not depend on, or disturb, a real session.
    if (opt->bench_seconds > 0 || opt->screenshot) opt->no_session = true;
    if (opt->bench_seconds > 0 && !opt->bench_lsp) opt->no_lsp = true;

    // One Wye holds every window: a second one hands its path over and leaves.
    {
        ArenaMark scratch = scratch_begin(NULL);
        bool single = windows_settings(scratch.arena).single_instance;
        scratch_end(scratch);
        if (single && !run_is_its_own(opt)) {
            int status = instance_hand_over(opt);
            if (status < 0 && opt->wait) status = instance_start_and_wait(argc, argv, opt);
            if (status >= 0) return status;
        }
        wye->single_instance = single && !opt->new_process && !opt->test;
    }

    Script script = {.file = opt->script, .test = opt->test != NULL};
    if (opt->script) {
        ArenaMark scratch = scratch_begin(NULL);
        Str text;
        if (os_read_file(scratch.arena, opt->script, &text)) {
            script.text = malloc(text.len + 1);
            memcpy(script.text, text.ptr, text.len);
            script.text[text.len] = 0;
            script.active = true;
        } else {
            fprintf(stderr, "wye: cannot read script %s\n", opt->script);
        }
        scratch_end(scratch);
        if (script.test && !script.active) return 2;
    }
    TestSetup setup = {.width = 1200, .height = 800};
    if (script.test && !test_header(&script, opt, &setup)) return 2;

    wye->pool = pool_new(0);
    wye->set = winset_new();
    pool_set_wake(wye->pool, wake_main, NULL);
    if (wye->single_instance) instance_listen(wye);
    // Started with nothing to open from the Dock, the Finder or a launcher (the working
    // folder is "/"), Wye brings back the windows of the last run. `wye` typed in a folder
    // opens that folder.
    App *first = NULL;
    char started_in[PATH_MAX];
    if (!opt->path && !run_is_its_own(opt) && getcwd(started_in, sizeof started_in) &&
        !strcmp(started_in, "/") && wye_restore_windows(wye))
        first = wye->front;
    if (!first) first = wye_open_app(wye, opt->path, false, setup.width, setup.height);
    if (!first) return 1;

    for (u32 i = 0; i < setup.open_count; i++) {
        char *abs = app_absolute_path(first, setup.open[i]);
        Tab *opened = app_open_path(first, abs);
        free(abs);
        if (!opened) {
            fprintf(stderr, "%s: cannot open %s\n", script.file, setup.open[i]);
            return 2;
        }
        first->win->focus = FOCUS_EDITOR;
    }
    // A test starts once the project is scanned and the first frame drawn.
    if (script.test) settle(&script);

    f32 refresh_hz = window_refresh_rate(first->win->window);
    bool bench = opt->bench_seconds > 0;
    if (bench && opt->bench_containers) containers_bench_start(first);
    if (bench && opt->bench_windows) bench_windows(first, opt->bench_windows, process_start_ns);
    Samples bench_work = {0}, bench_interval = {0};
    f64 bench_dir = 1;
    // Typing benchmark: one character per frame, and how far highlighting lags.
    static const char bench_text[] = "    int value = compute(alpha, beta) + 3; // note\n";
    u32 bench_typed = 0, stale_frames = 0, stale_run = 0, stale_longest = 0;
    u64 bench_start = 0;
    u32 frames = 0;
    u64 last_frame_start = os_now_ns();
    first->frame_clock_ns = first->now_ns;
    // What a benchmark or a screenshot reports of, kept for after the loop.
    FontStats bench_fonts = {0};
    GfxStats bench_gfx = {0};
    int bench_fb_w = 0, bench_fb_h = 0;

    while (!wye->quit) {
        // Sleep until something happens, or until the cursor has to blink.
        Event ev;
        bool wanted = opt->continuous || bench || opt->screenshot || script.active;
        bool busy = wanted;
        for (usize i = 0; i < wye->apps.len; i++)
            busy |= wye->apps.items[i]->dirty || wye->apps.items[i]->animating;
        tel_main_busy();
        if (!busy) {
            tel_set_activity("waiting for input");
            tel_main_idle();
            g_between_frames = true;
            if (platform_wait(&ev, wye->apps.len ? idle_wait_ms(wye) : -1)) {
                g_between_frames = false;
                route_event(wye, &ev, script.test);
            } else {
                g_between_frames = false;
                // The cursor blinks in the window that has the keys.
                if (wye->front) wye->front->dirty = true;
            }
            tel_main_busy();
        }
        tel_set_activity("input");
        // A test's clock moves only when it says so (advance) or an animation runs.
        for (usize i = 0; i < wye->apps.len && !script.test; i++)
            wye->apps.items[i]->now_ns = os_now_ns();
        g_between_frames = true;
        while (platform_poll(&ev)) {
            g_between_frames = false;
            route_event(wye, &ev, script.test);
            g_between_frames = true;
        }
        g_between_frames = false;
        pool_run_main(wye->pool);
        App *front = wye->front;
        if (script.active && front && !script_waits(front, &script, front->animating) &&
            !script_step(front, &script)) {
            script.active = false;
            if (script.test) {
                script.line++;
                script_error(front, &script, "the test ended without \"quit\"");
            }
        }
        // A script may have opened or closed a window, or a project.
        front = wye->front;
        // The projects of a test share its clock.
        for (usize i = 0; i < wye->apps.len && script.test && front; i++)
            wye->apps.items[i]->now_ns = front->now_ns;
        // In the typing benchmark the tick runs after the keystroke, inside the
        // timed frame, as it does after a real key event.
        tel_set_activity("tick");
        for (usize i = 0; i < wye->apps.len; i++) {
            App *app = wye->apps.items[i];
            if (!(bench && opt->bench_type)) app_tick(app);
            if (app->quit) wye->quit = true;
        }
        instance_tick(wye);
        close_wanted(wye);
        // The menu bar follows the window in front: its recent folders, its keys, the list
        // of windows.
        if (wye->front && (wye->menus_for != wye->front || wye->menus_stale)) {
            files_recent_reload(wye->front);
            menus_build(wye->front);
        }
        front = wye->front;
        u64 frame_start = os_now_ns();
        f64 real_dt = (f64)(frame_start - last_frame_start) / 1e9;
        bool drew = false;
        for (usize i = 0; i < wye->apps.len; i++) {
            App *app = wye->apps.items[i];
            bool leads = app == front; // the one a benchmark, a screenshot or a script is on
            if (!(app->dirty || app->animating || (leads && wanted))) {
                if (leads) app->tel.input_ns = 0; // nothing to show for it
                continue;
            }
            tel_set_activity("frame");
            f64 dt = real_dt;
            if (script.test) {
                dt = (f64)(app->now_ns - app->frame_clock_ns) / 1e9;
                app->frame_clock_ns = app->now_ns;
            } else {
                app->now_ns = frame_start;
            }
            if (dt > 0.1) dt = 0.1; // after sleeping, do not jump
            app->dirty = false;

            Tab *tab = app_active_tab(app);
            bool benched = bench && leads;
            if (benched && tab && opt->bench_type && !bench_start &&
                syntax_is_stale(tab->od->syntax)) {
                app_tick(app); // the file has just been opened: wait for its first tree
            } else if (benched && tab && opt->bench_type) {
                if (bench_start == 0) {
                    bench_start = frame_start;
                    if (opt->bench_record) act_record(app, RECORD_WINDOW, 0);
                    const Rope *rope = buf_text(tab->od->doc->buf);
                    editor_set_cursor(tab->ed, rope_line_start(rope, rope_line_count(rope) / 2));
                }
                char c = bench_text[bench_typed++ % (sizeof bench_text - 1)];
                editor_set_time(tab->ed, app->now_ns / 1000000);
                editor_insert(tab->ed, (Str){&c, 1});
                app_tick(app);
                // Has the place just typed in been parsed as it is now? If not,
                // this frame draws the character with colors one keystroke old.
                bool stale = !syntax_colors_are_current(tab->od->syntax);
                stale_frames += stale;
                stale_run = stale ? stale_run + 1 : 0;
                stale_longest = MAX(stale_longest, stale_run);
            } else if (benched && opt->bench_containers) {
                if (bench_start == 0) bench_start = frame_start;
                panels_layout(app);
                containers_bench_step(app, frames);
            } else if (benched && tab) {
                // Sweep through the file at a constant, fast pace, bouncing at the ends.
                if (bench_start == 0) {
                    bench_start = frame_start;
                    if (opt->bench_record) act_record(app, RECORD_WINDOW, 0);
                }
                panels_layout(app);
                f64 max_scroll = eview_max_scroll(&tab->view);
                f64 y = tab->view.scroll_y + bench_dir * dt * 4000.0 * app->win->scale;
                if (y >= max_scroll) y = max_scroll, bench_dir = -1;
                if (y <= 0) y = 0, bench_dir = 1;
                tab->view.scroll_y = tab->view.target_y = y;
                tab->view.seen_revision = editor_revision(tab->ed);
            }
            // Every window of the project, the one in use last: what the project keeps of where
            // its panels were drawn is then that window's, the one the next event is likely for.
            AppWindow *current = app->win;
            app->animating = false;
            // Showing a frame waits for the display: that wait is not the frame's work.
            u64 shown_ns = 0;
            for (usize k = 0; k <= app->windows.len; k++) {
                AppWindow *w = k < app->windows.len ? app->windows.items[k] : current;
                if ((w == current) != (k == app->windows.len)) continue;
                if (!w->fonts) continue;
                // A window nobody sees is not drawn, but the one in use is still laid out.
                bool seen = window_is_drawn(w->window);
                if (!seen && w != current) continue;
                app->win = w;
                app->animating |= layout_and_draw(app, dt) && seen;
                if (!seen) continue;
                if (benched && w == current) gfx_finish(w->renderer); // the GPU's share too
                if (leads && w == current) {
                    if (script.shot[0] && !app->animating) {
                        save_screenshot(app, script.shot);
                        script.shot[0] = 0;
                    }
                    if (opt->screenshot && !script.active && !app->animating && frames >= 5) {
                        save_screenshot(app, opt->screenshot);
                        wye->quit = true;
                    }
                }
                u64 shown_from = os_now_ns();
                gfx_present(w->renderer);
                window_swap(w->window);
                shown_ns += os_now_ns() - shown_from;
            }
            app->win = current;
            drew = true;
            if (!leads) continue;
            u64 frame_end = os_now_ns() - shown_ns;
            frames++;
            f32 work_ms = (f32)((f64)(frame_end - frame_start) / 1e6);
            f32 interval_ms = (f32)((f64)(frame_start - last_frame_start) / 1e6);
            meter_push(&app->meter, work_ms, interval_ms);
            telemetry_frame(app, work_ms);
            if (bench && bench_start) {
                f64 elapsed = (f64)(frame_start - bench_start) / 1e9;
                // The first frames fill the glyph and shaping caches; skip them.
                if (elapsed > 0.5) {
                    array_push(&bench_work, work_ms);
                    array_push(&bench_interval, interval_ms);
                }
                if (elapsed > opt->bench_seconds + 0.5) wye->quit = true;
            }
            if (bench && !tab) wye->quit = true;
            if (bench) {
                bench_fonts = fontset_stats(app->win->fonts);
                bench_gfx = gfx_stats(app->win->renderer);
                bench_fb_w = app->win->fb_w, bench_fb_h = app->win->fb_h;
            }
        }
        if (drew) last_frame_start = frame_start;
    }

    if (bench)
        report_bench(opt, bench_fonts, bench_gfx, bench_fb_w, bench_fb_h, &bench_work,
                     &bench_interval, refresh_hz);
    if (bench && opt->bench_record && first) {
        ArenaMark scratch = scratch_begin(NULL);
        Str state = record_state_text(first, scratch.arena);
        printf("  while %.*s\n", STR_ARG(state));
        scratch_end(scratch);
    }
    if (bench && opt->bench_type)
        printf("  typed %u characters; frames drawn with highlighting one keystroke behind: %u, "
               "longest run %u\n",
               bench_typed, stale_frames, stale_longest);
    array_free(&bench_work);
    array_free(&bench_interval);
    // A test that Wye left before its last command checked less than it says: the commands
    // after the one that quit never ran.
    Str left;
    while (script.test && script.active && script_line(&script, &left)) {
        left = str_trim(left);
        if (!left.len || left.ptr[0] == '#') continue;
        fprintf(stderr, "%s:%u: Wye quit before this command\n", script.file, script.line);
        if (!g_exit_status) g_exit_status = 1;
        break;
    }
    free(script.text);
    // The list of windows is kept as it was before they are closed one by one.
    wye_save_windows(wye);
    wye->closing_all = true;
    while (wye->apps.len) wye_close_app(wye, array_last(&wye->apps));
    array_free(&wye->apps);
    macro_clear(&wye->macro.recorded);
    pool_free(wye->pool);
    array_free(&wye->font_groups);
    if (wye->instance) {
        // Every `wye -w` ends with this Wye, as when its files are closed.
        instance_answer_waits(wye, true);
        ArenaMark scratch = scratch_begin(NULL);
        ControlRequest *requests = NULL;
        control_poll(wye->instance, scratch.arena, &requests);
        scratch_end(scratch);
        control_close(wye->instance);
    }
    array_free(&wye->waiters);
    update_forget(wye);
    winset_free(wye->set);
    platform_shutdown();
    return g_exit_status;
}
