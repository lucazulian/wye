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
//     --bench-containers with --bench: the Containers tab on a generated scene of 200
//                        containers, between the overview and zoom 1
//     --screenshot PATH  draw a frame, save it as a BMP, exit
//     --script FILE      feed input events from a file (see "scripted input" below)
//     --hidden           do not show the window (scripts and screenshots)
//     --test FILE        run an application test: hidden, a header, a controlled clock,
//                        exit status 0 passed, 1 failed, 2 malformed (see "application tests")
#include "app/app.h"

#include "app/icon.h"
#include "base/arena.h"
#include "base/regex.h"
#include "base/utf8.h"
#include "debug/gdb_adapter.h"
#include "platform/os.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_font_candidates[] = {
#ifdef __APPLE__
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
#ifdef __APPLE__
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

// What the settings' font names were found as: the text's font and its fallbacks.
static char g_text_paths[5][1024];
static u32 g_text_count;

u32 app_font_paths(App *app, const char **out, u32 max) {
    UNUSED(app);
    u32 n = 0;
    for (u32 i = 0; i < g_text_count && n < max; i++) out[n++] = g_text_paths[i];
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

// The sets of the parts of the window that may have a font of their own.
static FontSet **area_sets(App *app, u32 i) {
    FontSet **sets[] = {&app->tab_fonts, &app->tree_fonts, &app->status_fonts, &app->term_fonts};
    return i < ARRAY_LEN(sets) ? sets[i] : NULL;
}

static void free_fonts(App *app) {
    markdown_shutdown(); // its sets draw into the atlas of these
    keycast_shutdown();
    containers_fonts_shutdown();
    stats_fonts_shutdown();
    for (u32 i = 0; area_sets(app, i); i++) {
        FontSet **fs = area_sets(app, i);
        if (*fs != app->ui_fonts && *fs != app->fonts) fontset_free(*fs);
        *fs = NULL;
    }
    if (app->ui_fonts != app->fonts) fontset_free(app->ui_fonts);
    fontset_free(app->fonts);
    app->fonts = app->ui_fonts = NULL;
}

// Whether a part of the window needs a set of its own.
static bool area_own(const AreaFont *a) {
    return a->font[0] || a->size > 0;
}

bool app_update_fonts(App *app) {
    static char key[8192];
    const Settings *s = &app->settings;
    const AreaFont *areas[] = {&s->tab_font, &s->tree_font, &s->status_font, &s->terminal_font};
    bool term_own = area_own(&s->terminal_font) || s->terminal_line_height > 0;
    // The interface has a set of its own unless it takes the text's font at the text's size.
    char ui_path[1024];
    bool ui_found = app_ui_font_path(app, ui_path, sizeof ui_path);
    bool own_ui = ui_found || s->ui_font_size > 0 || s->ui_font_features[0];
    char now[8192];
    snprintf(now, sizeof now, "%s|%s|%s|%s|%s|%s|%d|%s|%s|%s|%s|%d%d%d%d", s->font,
             s->font_fallbacks[0], s->font_fallbacks[1], s->font_fallbacks[2], s->font_fallbacks[3],
             s->ui_font, own_ui, areas[0]->font, areas[1]->font, areas[2]->font, areas[3]->font,
             area_own(areas[0]), area_own(areas[1]), area_own(areas[2]), term_own);
    f32 size = s->font_size * app->scale;
    f32 ui_pt = s->ui_font_size > 0 ? s->ui_font_size : s->font_size;
    f32 ui_size = ui_pt * app->scale;
    if (!app->fonts || strcmp(now, key) != 0) {
        snprintf(key, sizeof key, "%s", now);
        g_text_count = 0;
        if (app_resolve_font(app, s->font, g_text_paths[0], sizeof g_text_paths[0])) g_text_count++;
        for (u32 i = 0; i < ARRAY_LEN(s->font_fallbacks); i++)
            if (app_resolve_font(app, s->font_fallbacks[i], g_text_paths[g_text_count],
                                 sizeof g_text_paths[0]))
                g_text_count++;
        const char *paths[ARRAY_LEN(g_text_paths) + ARRAY_LEN(k_font_candidates)];
        u32 count = app_font_paths(app, paths, ARRAY_LEN(paths));
        FontSet *fonts = fontset_new(paths, count, size);
        if (!fonts) return app->fonts != NULL;
        free_fonts(app);
        app->fonts = app->ui_fonts = fonts;
        const char *ui_paths[1 + ARRAY_LEN(paths)];
        u32 ui_count = 0;
        if (ui_found) ui_paths[ui_count++] = ui_path;
        for (u32 i = 0; i < count; i++) ui_paths[ui_count++] = paths[i];
        if (own_ui) {
            FontSet *ui = fontset_new_shared(fonts, ui_paths, ui_count, ui_size);
            if (ui) app->ui_fonts = ui;
        }
        // Tabs, the file tree and the status bar follow the interface's font; terminals
        // the text's. Each named font goes first, before the fonts of what it follows.
        for (u32 i = 0; i < ARRAY_LEN(areas); i++) {
            bool text = areas[i] == &s->terminal_font;
            FontSet **out = area_sets(app, i);
            *out = text ? app->fonts : app->ui_fonts;
            if (!(text ? term_own : area_own(areas[i]))) continue;
            char own[1024];
            const char *list[1 + ARRAY_LEN(ui_paths)];
            u32 n = 0;
            if (app_resolve_font(app, areas[i]->font, own, sizeof own)) list[n++] = own;
            for (u32 k = 0; k < (text ? count : ui_count); k++)
                list[n++] = text ? paths[k] : ui_paths[k];
            FontSet *fs = fontset_new_shared(fonts, list, n, text ? size : ui_size);
            if (fs) *out = fs;
        }
    }
    if (fontset_metrics(app->fonts).size != size) fontset_set_size(app->fonts, size);
    fontset_set_line_height(app->fonts, s->line_height);
    fontset_set_features(app->fonts, s->font_features);
    if (app->ui_fonts != app->fonts) {
        if (fontset_metrics(app->ui_fonts).size != ui_size)
            fontset_set_size(app->ui_fonts, ui_size);
        fontset_set_features(app->ui_fonts, s->ui_font_features);
    }
    for (u32 i = 0; i < ARRAY_LEN(areas); i++) {
        FontSet *fs = *area_sets(app, i);
        if (fs == app->fonts || fs == app->ui_fonts) continue;
        bool text = areas[i] == &s->terminal_font;
        f32 want = (areas[i]->size > 0 ? areas[i]->size : text ? s->font_size : ui_pt) * app->scale;
        if (fontset_metrics(fs).size != want) fontset_set_size(fs, want);
        fontset_set_line_height(fs, text && s->terminal_line_height > 0 ? s->terminal_line_height
                                    : text                              ? s->line_height
                                                                        : 0);
        fontset_set_features(fs, text ? s->font_features : s->ui_font_features);
    }
    app->dirty = true;
    return true;
}

static void wake_main(void *user) {
    window_wake(user);
}

static void sync_size(App *app) {
    f32 scale;
    window_size(app->window, &app->fb_w, &app->fb_h, &scale);
    if (scale != app->scale) {
        for (u32 i = 0; i < SIDE_DOCKS && app->scale > 0; i++)
            app->docks[i].size *= scale / app->scale;
        app->scale = scale;
        if (app->fonts) app_update_fonts(app);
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
    if (p->tabs.items[p->active]->kind == TAB_STATS) return false;    // laid out as it is drawn
    if (p->tabs.items[p->active]->kind == TAB_NOTEBOOK) return false; // the same
    if (p->tabs.items[p->active]->kind != TAB_TEXT)
        return preview_update(app, p->tabs.items[p->active], dt, p->content);
    Tab *t = p->tabs.items[p->active];
    f64 x = t->view.scroll_x, y = t->view.scroll_y;
    bool moving =
        eview_update(&t->view, dt, m, merge_layout(app, t, compare_layout(app, t, p->content)),
                     app->scale, app->now_ns);
    // Scrolled by the keyboard, a search or a jump: the scroll bar shows, as for the wheel.
    if (t->view.scroll_x != x || t->view.scroll_y != y) app_scrollbar_touch(app, t);
    return moving;
}

static void draw_frame(App *app) {
    fontset_begin_frame(app->fonts);
    if (app->ui_fonts != app->fonts) fontset_begin_frame(app->ui_fonts);
    for (u32 i = 0; area_sets(app, i); i++) {
        FontSet *fs = *area_sets(app, i);
        if (fs != app->fonts && fs != app->ui_fonts) fontset_begin_frame(fs);
    }
    u32 generation = fontset_atlas_generation(app->fonts);
    gfx_begin(app->renderer, app->fb_w, app->fb_h, g_theme.background);
    hints_begin(app);
    panels_draw(app);
    hints_draw(app);
    keycast_draw(app);
    Tab *tab = app_active_tab(app);
    if (tab && app->focus == FOCUS_EDITOR)
        window_set_ime_rect(app->window, tab->view.cursor_x, tab->view.cursor_y, 2,
                            fontset_metrics(app->fonts).line_height);
    int aw, ah, y0, y1;
    const u8 *atlas = fontset_atlas(app->fonts, &aw, &ah, &y0, &y1);
    gfx_atlas_update(app->renderer, atlas, aw, ah, y0, y1);
    fontset_atlas_clean(app->fonts);
    gfx_end(app->renderer);
    // The atlas filled up and was reset mid-frame: glyphs queued earlier
    // point at stale texels, so draw again.
    if (fontset_atlas_generation(app->fonts) != generation) app->dirty = true;
}

// True while the main loop waits for or reads events: the only moments a frame may be drawn
// from outside it, with everything as the last frame left it.
static bool g_between_frames;

// A frame at the window's new size while the person drags its edge, from inside the
// system's resize loop (window_set_live_redraw). Animations stand still (no time passes in
// it); the main loop draws again with them once the drag ends.
static void live_redraw(void *user) {
    App *app = user;
    if (!g_between_frames || !app->fonts) return;
    int width, height;
    window_size(app->window, &width, &height, NULL);
    // SDL also asks on a timer while the pointer rests: nothing to do if nothing changed.
    if (width == app->fb_w && height == app->fb_h && !app->dirty) return;
    sync_size(app);
    app->now_ns = os_now_ns();
    FontMetrics m = fontset_metrics(app->fonts);
    app->dirty = false;
    panels_layout(app);
    update_views(app, app->root_pane, 0, m);
    if (app->dock_visible) update_views(app, app->dock, 0, m);
    tree_update(app, 0);
    draw_frame(app);
    gfx_present_resizing(app->renderer);
    window_swap(app->window);
}

// --- input ----------------------------------------------------------------------

// Fingers on a trackpad never move along one axis only, and text that slides
// sideways while it is read down is a nuisance. A gesture keeps to
// the axis it began on until it clearly turns; from then on it is free.
static void scroll_keep_axis(App *app, f32 *dx, f32 *dy) {
    f32 x = fabsf(*dx), y = fabsf(*dy);
    if (x == 0 && y == 0) return; // the system's "about to scroll"
    u64 now = app->now_ns;
    if (now - app->scroll_ns > 28000000ull) {
        app->scroll_axis = 0;
        app->scroll_begun = false;
        app->scroll_sum_x = app->scroll_sum_y = 0;
    }
    if (!app->scroll_begun) {
        // The first events of a gesture are a pixel or less and say little:
        // the axis is the one most of the distance so far went along, and is
        // settled once the fingers have moved enough to tell.
        app->scroll_sum_x += x;
        app->scroll_sum_y += y;
        app->scroll_axis = app->scroll_sum_x > app->scroll_sum_y ? 2 : 1;
        app->scroll_begun = app->scroll_sum_x + app->scroll_sum_y >= 8 * app->scale;
    } else if (MAX(x, y) >= 6 * app->scale) {
        if (app->scroll_axis == 1 && x >= y * 1.9f) app->scroll_axis = 0;
        if (app->scroll_axis == 2 && y >= x * 1.9f) app->scroll_axis = 0;
    }
    app->scroll_ns = now;
    if (app->scroll_axis == 1) *dx = 0;
    if (app->scroll_axis == 2) *dy = 0;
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
        Picker *p = &app->picker;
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
        if (pane->tabs.items[pane->active]->kind == TAB_NOTEBOOK) {
            notebook_scroll(app, pane->tabs.items[pane->active], ev);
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
        predict_mods(app, ev->mods);
        tab_switcher_mods(app, ev->mods);
        voice_key_up(app, ev->key);
        break;
    case EV_KEY_DOWN:
        telemetry_input(app);
        predict_mods(app, ev->mods);
        if (!ev->repeat) keycast_key_event(app, ev->mods, ev->key);
        if (voice_key_down(app, ev->key, ev->repeat)) break;
        // The action may have closed or replaced the tab: look it up again. A shortcut written
        // with a character that this layout types with Shift (Cmd+/ on an Italian keyboard is
        // Cmd+Shift+7) is found through that character, if the key itself is not bound.
        app->key_down_mods = ev->mods;
        bool pressed = app_key_press(app, ev->mods, ev->key, ev->key_char);
        app->key_down_mods = 0;
        if (pressed && (tab = app_active_tab(app)) != NULL) tab->view.composing[0] = 0;
        voice_key_dispatched(app);
        break;
    case EV_TEXT:
        telemetry_input(app);
        // Shortcuts arrive as key events; text only when no command key is held, and not the
        // text of a key a sequence of keys took (the w of "ctrl-x w").
        if (ev->mods & (MOD_SUPER | MOD_CTRL)) break;
        if (app->chord.eat_text) {
            app->chord.eat_text = false;
            break;
        }
        if (tab) tab->view.composing[0] = 0;
        app_type_text(app, str_from_cstr(ev->text));
        break;
    case EV_TEXT_EDITING:
        if (tab && app->focus == FOCUS_EDITOR)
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
        app->focus = FOCUS_EDITOR;
        Tab *t = pane->tabs.items[pane->active];
        if (t->kind == TAB_TERMINAL) {
            app->drag_tab = t; // following a link leaves the dock, not the tab
            terminal_mouse(app, t, ev);
            break;
        }
        if (t->kind == TAB_GRID) {
            app->drag_tab = t;
            grid_mouse_down(app, t, ev);
            break;
        }
        if (t->kind == TAB_CONTAINERS || t->kind == TAB_CONTAINER) {
            app->drag_tab = t; // an action may close it, and then clears this
            containers_mouse_down(app, t, ev);
            break;
        }
        if (t->kind == TAB_STATS) {
            app->drag_tab = t; // a click may close it, and then clears this
            stats_mouse_down(app, t, ev);
            break;
        }
        if (t->kind == TAB_NOTEBOOK) {
            app->drag_tab = t;
            notebook_mouse_down(app, t, ev);
            break;
        }
        if (t->kind != TAB_TEXT) {
            app->drag_tab = t; // a click may close it, and then clears this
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
#ifdef __APPLE__
        const u32 cmd = MOD_SUPER;
#else
        const u32 cmd = MOD_CTRL;
#endif
        if ((ev->mods & cmd) && rect_contains(pane->content, ev->x, ev->y)) {
            editor_set_cursor(t->ed, eview_hit(&t->view, ev->x, ev->y));
            app_run_action(app, "go-to-definition");
            break;
        }
        eview_mouse_down(&t->view, ev->x, ev->y, ev->clicks, (ev->mods & MOD_SHIFT) != 0,
                         (ev->mods & MOD_ALT) != 0);
        app->drag_tab = t;
        break;
    }
    case EV_MOUSE_MOVE: {
        app->assist.mouse_x = ev->x;
        app->assist.mouse_y = ev->y;
        app->assist.mouse_ns = app->now_ns;
        menus_mouse_move(app, ev->x, ev->y);
        status_bar_mouse_move(app, ev->x, ev->y);
        stats_mouse_move(app, ev->x, ev->y);
        app_scrollbar_hover(app, ev->x, ev->y);
        // The preview button lights up under the pointer.
        Pane *over = app_pane_at(app, ev->x, ev->y);
        if (over && rect_contains(over->tabbar, ev->x, ev->y)) app->dirty = true;
        // The icons of a side dock's header light up under the pointer.
        SideDock *dock_under = app_dock_at(app, ev->x, ev->y);
        if (dock_under && app_dock_header_hover(app, dock_under, ev->x, ev->y)) app->dirty = true;
        if (agent_panel_hover(app, ev->x, ev->y)) app->dirty = true;
        if (conflict_hover(app, ev->x, ev->y)) app->dirty = true;
        if (agent_panel_drag(app, ev->x, ev->y)) app->dirty = true;
        tab_drag_move(app, ev->x, ev->y);
        if (app->tree_press) {
            // A file of the tree on its way to the agent panel.
            SideDock *under = app_dock_at(app, ev->x, ev->y);
            agent_drop_hover(app, under && under->side == SIDE_AGENT);
        }
        if (app->drag_dock) {
            RectF all = app->panes_rect;
            switch (app_panel_dock(app, PANEL_TERMINAL)) {
            case DOCK_TOP:
                app->dock_h = ev->y - all.y;
                break;
            case DOCK_LEFT:
                app->dock_h = ev->x - all.x;
                break;
            case DOCK_RIGHT:
                app->dock_h = all.x + all.w - ev->x;
                break;
            default:
                app->dock_h = all.y + all.h - ev->y;
            }
            app->dirty = true;
        } else if (app->drag_tab && app->drag_tab->kind == TAB_TERMINAL) {
            terminal_mouse(app, app->drag_tab, ev);
            app->dirty = true;
        } else if (app->drag_side) {
            SideDock *d = &app->docks[app->drag_side - 1];
            RectF r = d->rect;
            switch (app->drag_side) {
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
            bool across = app->drag_side == DOCK_TOP || app->drag_side == DOCK_BOTTOM;
            d->size = across ? CLAMP(d->size, 80 * app->scale, (f32)app->fb_h * 0.6f)
                             : CLAMP(d->size, 120 * app->scale, (f32)app->fb_w * 0.6f);
            app->dirty = true;
        } else if (app->drag_divider) {
            Pane *p = app->drag_divider;
            f32 r = p->dir == UI_ROW ? (ev->x - p->rect.x) / MAX(p->rect.w, 1)
                                     : (ev->y - p->rect.y) / MAX(p->rect.h, 1);
            p->ratio = CLAMP(r, 0.1f, 0.9f);
            app->dirty = true;
        } else if (app->drag_tab && app->drag_tab->kind == TAB_GRID) {
            grid_mouse_drag(app, app->drag_tab, ev->x, ev->y);
            app->dirty = true;
        } else if (app->drag_tab && app->drag_tab->kind == TAB_CONTAINERS) {
            containers_mouse_drag(app, app->drag_tab, ev->x, ev->y);
        } else if (app->drag_tab && app->drag_tab->kind == TAB_NOTEBOOK) {
            notebook_mouse_drag(app, app->drag_tab, ev->x, ev->y);
        } else if (app->drag_tab &&
                   (app->drag_tab->panning || app->drag_tab->kind == TAB_MARKDOWN)) {
            preview_mouse_drag(app->drag_tab, ev->x, ev->y);
            app->dirty = true;
        } else if (app->drag_tab && compare_mouse_drag(app, app->drag_tab, ev->x, ev->y)) {
        } else if (app->drag_tab && app->drag_tab->view.drag) {
            eview_mouse_drag(&app->drag_tab->view, ev->x, ev->y);
            app->dirty = true;
        }
        window_set_cursor(app->window, panels_cursor_at(app, ev->x, ev->y));
        break;
    }
    case EV_MOUSE_UP:
        if (app->drag_tab && app->drag_tab->kind == TAB_TERMINAL)
            terminal_mouse(app, app->drag_tab, ev);
        app->drag_dock = false;
        if (app->drag_tab) {
            Tab *released = app->drag_tab;
            eview_mouse_up(&released->view);
            if (released->kind == TAB_TEXT) review_mouse_up(app, released);
            compare_mouse_up(app, released);
            // Last: following a link of a preview may close the tab.
            app->drag_tab = NULL;
            if (released->kind == TAB_GRID)
                grid_mouse_up(app, released);
            else if (released->kind == TAB_CONTAINERS || released->kind == TAB_CONTAINER)
                containers_mouse_up(app, released, ev->x, ev->y);
            else if (released->kind == TAB_STATS)
                stats_mouse_up(app, released, ev->x, ev->y);
            else if (released->kind == TAB_NOTEBOOK)
                notebook_mouse_up(app, released);
            else
                preview_mouse_up(app, released, ev->x, ev->y);
        }
        app->drag_tab = NULL;
        app->drag_divider = NULL;
        app->drag_side = 0;
        tab_drag_drop(app, ev->x, ev->y);
        agent_drop_hover(app, false);
        agent_panel_release(app);
        if (app->tree_press) {
            u32 row = app->tree_press - 1;
            app->tree_press = 0;
            tree_release(app, row, ev->x, ev->y, (ev->mods & MOD_ALT) != 0);
        }
        app->dirty = true;
        window_set_cursor(app->window, panels_cursor_at(app, ev->x, ev->y));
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
            app->focus = FOCUS_EDITOR;
        }
        break;
    case EV_ACTION:
        menus_close(app);
        app_run_action(app, ev->text);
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
//   voice-audio PATH       a WAV file that voice input hears instead of the microphone
//   clipboard-image PATH   the bytes of a picture of the project put on the (private)
//                          clipboard, as if it had been copied
//   wait-voice TEXT        wait until voice input's state, as text, contains TEXT
//   wait-tests TEXT        wait until the last test run's summary (the query "tests")
//                          contains TEXT
//   voice-state PATH       write that text to a file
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
    bool expect_voice;    // in voice input's state
    bool expect_tests;    // in the summary of the last test run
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
#ifdef __APPLE__
        if (n == 3 && !memcmp(p, "cmd", 3)) *mods |= MOD_SUPER;
#else
        if (n == 3 && !memcmp(p, "cmd", 3)) *mods |= MOD_CTRL;
#endif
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
    script_mouse_px(app, kind, x * app->scale, y * app->scale, 1, clicks, mods);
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
    // Whether the project is a repository is known from the first git status: a test that asks
    // git something right away would otherwise race it.
    if (!app->no_project && !app->git.checked) return "a first look at git";
    // A turn of the agent ends by itself (a test talks to the scripted model); one that asks
    // waits for the test to answer.
    if (agent_activity(app) == AGENT_WORKING) return "an agent thread at work";
    if (agent_starting(app)) return "an external agent starting";
    if (agent_changing(app)) return "an external agent changing a setting";
    if (http_client_busy(app)) return "an HTTP request on its way";
    if (inline_assist_busy(app)) return "the inline assistant asking the model";
    if (agent_context_busy(app)) return "a page being fetched for the agent";
    if (git_writing_message(app)) return "a commit message being written";
    if (hosting_busy(app)) return "the hosting service being asked";
    return NULL;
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
        const char *pending = s->settle_frames ? app_pending(app, animating) : "a first frame";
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
        if (s->expect_docker) text = containers_state_text(app, scratch.arena);
        if (s->expect_voice) text = voice_state_text(app, scratch.arena);
        if (s->expect_tests) text = tests_summary(app, scratch.arena);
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
        "line",          "colors",     "picker.item", "picker.sub",   "picker.detail",
        "tree.row",      "tree.size",  "tree.name",   "folded",       "file",
        "exists",        "setting",    "binding",     "theme.color",  "lens",
        "conflict.note", "review.row", "git.blame",   "review.thread"};
    for (usize i = 0; i < ARRAY_LEN(k_with_arg); i++)
        if (str_eq(name, str_from_cstr(k_with_arg[i]))) return true;
    return false;
}

static void script_expect(App *app, Script *s, const char *cmd, Str rest) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str name = first_word(&rest);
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
#ifdef __APPLE__
                : str_eq(word, S("cmd")) ? MOD_SUPER
#else
                : str_eq(word, S("cmd")) ? MOD_CTRL
#endif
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
        x2 = x1 + dx * app->scale, y2 = y1 + dy * app->scale;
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
                .scroll_x = dx * app->scale,
                .scroll_y = dy * app->scale,
                .scroll_precise = true};
    handle_event(app, &ev);
}

// disk-*: the project changed outside the editor. The editor hears of it as from its watcher.
static void script_disk(App *app, Script *s, const char *cmd, Str rest) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str rel = first_word(&rest);
    char *path = str_cstr(a, str_fmt(a, "%s/%.*s", app->root, STR_ARG(rel)));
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
        ok =
            to.len && rename(path, str_cstr(a, str_fmt(a, "%s/%.*s", app->root, STR_ARG(to)))) == 0;
    } else if (!strcmp(cmd, "disk-touch")) {
        // Written again as it is: a new modification time, the same text.
        Str text;
        ok = os_read_file(a, path, &text) && os_write_file(path, text);
    }
    if (!ok && s->active) script_failed(app, s, "%s %.*s: %s", cmd, STR_ARG(rel), strerror(errno));
    atomic_store(&app->fs_changed, true);
    scratch_end(scratch);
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
        char *cmd = buf;
        while (*cmd == ' ') cmd++;
        if (!*cmd || *cmd == '#') continue;
        char *arg = strchr(cmd, ' ');
        if (arg)
            *arg++ = 0;
        else
            arg = cmd + strlen(cmd);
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
            Event ev = {
                .kind = EV_MOUSE_DOWN, .x = x * app->scale, .y = y * app->scale, .button = 3};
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
                        .x = x * app->scale,
                        .y = y * app->scale,
                        .scroll_x = dx * app->scale,
                        .scroll_y = dy * app->scale,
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
            if (s->test)
                script_error(app, s, "a test does not wait for real time: use advance or settle");
            else
                s->wait_until_ns = app->now_ns + (u64)atoi(arg) * 1000000ull;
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
        } else if (!strcmp(cmd, "window-focus")) {
            // The window gains or loses the keyboard, as switching to another program does.
            if (strcmp(arg, "on") != 0 && strcmp(arg, "off") != 0)
                script_error(app, s, "window-focus: give on or off");
            else
                app->test_window_focus = !strcmp(arg, "on") ? 1 : 2;
        } else if (!strcmp(cmd, "restart")) {
            app_restart_workspace(app);
        } else if (!strcmp(cmd, "wait-file")) {
            if (s->test) {
                script_error(app, s, "a test does not wait for real time: use advance or settle");
            } else {
                snprintf(s->wait_file, sizeof s->wait_file, "%s", arg);
                s->expect_until_ns = os_now_ns() + 120000000000ull;
            }
        } else if (!strcmp(cmd, "wait-for") || !strcmp(cmd, "wait-debug") ||
                   !strcmp(cmd, "wait-db") || !strcmp(cmd, "wait-docker") ||
                   !strcmp(cmd, "wait-voice") || !strcmp(cmd, "wait-tests") ||
                   !strcmp(cmd, "wait-python") || !strcmp(cmd, "wait-notebook") ||
                   !strcmp(cmd, "wait-data")) {
            snprintf(s->expect, sizeof s->expect, "%s", arg);
            s->expect_debug = !strcmp(cmd, "wait-debug");
            s->expect_db = !strcmp(cmd, "wait-db");
            s->expect_docker = !strcmp(cmd, "wait-docker");
            s->expect_voice = !strcmp(cmd, "wait-voice");
            s->expect_tests = !strcmp(cmd, "wait-tests");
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
            os_write_file(arg, containers_state_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "keycast-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, keycast_state_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "voice-audio")) {
            voice_set_script_audio(app, arg);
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
//   signed-out             for the runner: a repository whose "origin" is on the hosting
//                          service, with no token to ask it anything
//   model                  the agent talks to the scripted model whose address the runner
//                          puts in WYE_TEST_MODEL; "@MODEL@" in settings is that address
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
                   str_eq(word, S("github")) || str_eq(word, S("signed-out"))) {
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
    u8 *pixels = malloc((usize)app->fb_w * (usize)app->fb_h * 4);
    ASSERT(pixels);
    gfx_read_pixels(app->renderer, pixels);
    if (!window_save_bmp(path, pixels, app->fb_w, app->fb_h))
        fprintf(stderr, "wye: cannot write %s\n", path);
    free(pixels);
}

// --- benchmark --------------------------------------------------------------------

typedef Array(f32) Samples;

static int cmp_f32(const void *a, const void *b) {
    f32 x = *(const f32 *)a, y = *(const f32 *)b;
    return x < y ? -1 : x > y;
}

static void report_bench(const App *app, Samples *work, Samples *interval, f32 refresh_hz) {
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
    FontStats fs = fontset_stats(app->fonts);
    GfxStats gs = gfx_stats(app->renderer);
    printf("bench: %zu frames, display %.0f Hz, framebuffer %dx%d\n", n, (double)refresh_hz,
           app->fb_w, app->fb_h);
    printf("  frame time  mean %.3f ms  p50 %.3f  p99 %.3f  max %.3f\n", sum / (f64)n,
           (double)work->items[n / 2], (double)work->items[n * 99 / 100],
           (double)work->items[n - 1]);
    printf("  frames over %.0f ms budget: %u\n", (double)FRAME_BUDGET_MS, over_budget);
    if (!app->opt.no_vsync) {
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

static bool parse_args(int argc, char **argv, Options *opt) {
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        bool has_value = i + 1 < argc;
        if (!strcmp(a, "--size") && has_value)
            opt->size_pt = (f32)atof(argv[++i]);
        else if (!strcmp(a, "--bench") && has_value)
            opt->bench_seconds = atof(argv[++i]);
        else if (!strcmp(a, "--screenshot") && has_value)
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
        else if (!strcmp(a, "--line") && has_value)
            opt->start_line = (u32)atoi(argv[++i]);
        else if (!strcmp(a, "--continuous"))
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
        else if (a[0] == '-' && a[1] == '-') {
            fprintf(stderr,
                    "usage: wye [--size PT] [--wrap] [--line N] [--no-session] [--demo-peer]\n"
                    "           [--continuous] [--no-vsync] [--bench SECONDS] [--screenshot PATH]\n"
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

int main(int argc, char **argv) {
    // wye ctl ...: a client of a running Wye's control socket; nothing else starts.
    if (argc >= 2 && !strcmp(argv[1], "ctl")) return control_main(argc - 2, argv + 2);
    // wye gdb-adapter: the debug adapter that drives gdb, on stdin and stdout, for where the
    // editor is installed without wye-gdb beside it.
    if (argc == 2 && !strcmp(argv[1], "gdb-adapter")) return gdb_adapter_run(0, 1);
    // wye --write-icon PATH SIZE: export the logo as a PNG (used to build Wye.app).
    if (argc == 4 && !strcmp(argv[1], "--write-icon")) {
        int size = CLAMP(atoi(argv[3]), 16, 2048);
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
    // Before anything is parsed, so the panel's "Memory by part" counts every syntax tree.
    syntax_count_memory();
    static App app; // large, and zero-initialised
    if (!parse_args(argc, argv, &app.opt)) return 2;
    // Benchmarks and screenshots must not depend on, or disturb, a real session.
    if (app.opt.bench_seconds > 0 || app.opt.screenshot) app.opt.no_session = true;
    if (app.opt.bench_seconds > 0 && !app.opt.bench_lsp) app.opt.no_lsp = true;

    Script script = {.file = app.opt.script, .test = app.opt.test != NULL};
    if (app.opt.script) {
        ArenaMark scratch = scratch_begin(NULL);
        Str text;
        if (os_read_file(scratch.arena, app.opt.script, &text)) {
            script.text = malloc(text.len + 1);
            memcpy(script.text, text.ptr, text.len);
            script.text[text.len] = 0;
            script.active = true;
        } else {
            fprintf(stderr, "wye: cannot read script %s\n", app.opt.script);
        }
        scratch_end(scratch);
        if (script.test && !script.active) return 2;
    }
    TestSetup setup = {.width = 1200, .height = 800};
    if (script.test && !test_header(&script, &app.opt, &setup)) return 2;

    app.window = window_open((WindowOptions){.title = "Wye",
                                             .width = setup.width,
                                             .height = setup.height,
                                             .hidden = app.opt.hidden,
                                             .vsync = !app.opt.no_vsync});
    if (!app.window) return 1;
    if (!app.opt.hidden) {
        enum { ICON = 256 };
        u8 *icon = malloc(ICON * ICON * 4);
        icon_render(icon, ICON);
        window_set_icon(app.window, icon, ICON, ICON);
        free(icon);
    }
    app.renderer = gfx_new(window_surface(app.window));
    if (!app.renderer) return 1;
    app.now_ns = os_now_ns();
    sync_size(&app);
    app.pool = pool_new(0);
    pool_set_wake(app.pool, wake_main, app.window);
    app_init_workspace(&app, app.opt.path);

    if (!app_update_fonts(&app)) {
        fprintf(stderr, "wye: no usable font found; set \"font\" in settings.json\n");
        return 1;
    }

    for (u32 i = 0; i < setup.open_count; i++) {
        char *abs = app_absolute_path(&app, setup.open[i]);
        Tab *opened = app_open_path(&app, abs);
        free(abs);
        if (!opened) {
            fprintf(stderr, "%s: cannot open %s\n", script.file, setup.open[i]);
            return 2;
        }
        app.focus = FOCUS_EDITOR;
    }
    // A test starts once the project is scanned and the first frame drawn.
    if (script.test) settle(&script);
    window_set_live_redraw(app.window, live_redraw, &app);

    f32 refresh_hz = window_refresh_rate(app.window);
    bool bench = app.opt.bench_seconds > 0;
    if (bench && app.opt.bench_containers) containers_bench_start(&app);
    Samples bench_work = {0}, bench_interval = {0};
    f64 bench_dir = 1;
    // Typing benchmark: one character per frame, and how far highlighting lags.
    static const char bench_text[] = "    int value = compute(alpha, beta) + 3; // note\n";
    u32 bench_typed = 0, stale_frames = 0, stale_run = 0, stale_longest = 0;
    u64 bench_start = 0;
    u32 frames = 0;
    u64 last_frame_start = os_now_ns();
    u64 last_frame_clock = app.now_ns; // the controlled clock of a test, at the last frame
    bool animating = false;

    while (!app.quit) {
        // Sleep until something happens, or until the cursor has to blink.
        Event ev;
        bool busy = app.dirty || animating || app.opt.continuous || bench || app.opt.screenshot ||
                    script.active;
        tel_main_busy();
        if (!busy) {
            tel_set_activity("waiting for input");
            tel_main_idle();
            g_between_frames = true;
            u32 idle_ms = app_scrollbar_wait_ms(&app, app.peer.buf ? 100 : 265);
            if (window_wait(
                    app.window, &ev,
                    device_wait_ms(
                        &app,
                        containers_wait_ms(
                            &app,
                            control_wait_ms(
                                &app,
                                agent_wait_ms(
                                    &app, voice_wait_ms(&app, predict_wait_ms(
                                                                  &app, autosave_wait_ms(
                                                                            &app, idle_ms))))))))) {
                g_between_frames = false;
                if (!script.test) app.now_ns = os_now_ns();
                handle_event(&app, &ev);
            } else {
                g_between_frames = false;
                app.dirty = true; // blink
            }
            tel_main_busy();
        }
        tel_set_activity("input");
        // A test's clock moves only when it says so (advance) or an animation runs.
        if (!script.test) app.now_ns = os_now_ns();
        g_between_frames = true;
        while (window_poll(app.window, &ev)) {
            g_between_frames = false;
            handle_event(&app, &ev);
            g_between_frames = true;
        }
        g_between_frames = false;
        pool_run_main(app.pool);
        if (script.active && !script_waits(&app, &script, animating) &&
            !script_step(&app, &script)) {
            script.active = false;
            if (script.test) {
                script.line++;
                script_error(&app, &script, "the test ended without \"quit\"");
            }
        }
        // In the typing benchmark the tick runs after the keystroke, inside the
        // timed frame, as it does after a real key event.
        tel_set_activity("tick");
        if (!(bench && app.opt.bench_type)) app_tick(&app);
        if (!(app.dirty || animating || app.opt.continuous || bench || app.opt.screenshot ||
              script.active)) {
            app.tel.input_ns = 0; // nothing to show for it
            continue;
        }
        tel_set_activity("frame");

        u64 frame_start = os_now_ns();
        f64 dt = (f64)(frame_start - last_frame_start) / 1e9;
        if (script.test) {
            dt = (f64)(app.now_ns - last_frame_clock) / 1e9;
            last_frame_clock = app.now_ns;
        } else {
            app.now_ns = frame_start;
        }
        if (dt > 0.1) dt = 0.1; // after sleeping, do not jump
        FontMetrics m = fontset_metrics(app.fonts);

        app.dirty = false;
        panels_layout(&app);
        Tab *tab = app_active_tab(&app);
        if (bench && tab && app.opt.bench_type && !bench_start &&
            syntax_is_stale(tab->od->syntax)) {
            app_tick(&app); // the file has just been opened: wait for its first tree
        } else if (bench && tab && app.opt.bench_type) {
            if (bench_start == 0) {
                bench_start = frame_start;
                const Rope *rope = buf_text(tab->od->doc->buf);
                editor_set_cursor(tab->ed, rope_line_start(rope, rope_line_count(rope) / 2));
            }
            char c = bench_text[bench_typed++ % (sizeof bench_text - 1)];
            editor_set_time(tab->ed, app.now_ns / 1000000);
            editor_insert(tab->ed, (Str){&c, 1});
            app_tick(&app);
            // Has the place just typed in been parsed as it is now? If not,
            // this frame draws the character with colors one keystroke old.
            bool stale = !syntax_colors_are_current(tab->od->syntax);
            stale_frames += stale;
            stale_run = stale ? stale_run + 1 : 0;
            stale_longest = MAX(stale_longest, stale_run);
        } else if (bench && app.opt.bench_containers) {
            if (bench_start == 0) bench_start = frame_start;
            containers_bench_step(&app, frames);
        } else if (bench && tab) {
            // Sweep through the file at a constant, fast pace, bouncing at the ends.
            if (bench_start == 0) bench_start = frame_start;
            f64 max_scroll = eview_max_scroll(&tab->view);
            f64 y = tab->view.scroll_y + bench_dir * dt * 4000.0 * app.scale;
            if (y >= max_scroll) y = max_scroll, bench_dir = -1;
            if (y <= 0) y = 0, bench_dir = 1;
            tab->view.scroll_y = tab->view.target_y = y;
            tab->view.seen_revision = editor_revision(tab->ed);
        }
        animating = update_views(&app, app.root_pane, dt, m);
        // The dock's views glide too, and need the frames that takes.
        if (app.dock_visible) animating |= update_views(&app, app.dock, dt, m);
        animating |= tree_update(&app, dt);
        u64 draw_from = os_thread_cpu_ns();
        draw_frame(&app);
        app.usage.draw_cpu_ns += os_thread_cpu_ns() - draw_from;
        if (bench) gfx_finish(app.renderer); // include the GPU's share in the measurement
        u64 frame_end = os_now_ns();
        frames++;

        if (script.shot[0] && !animating) {
            save_screenshot(&app, script.shot);
            script.shot[0] = 0;
        }
        if (app.opt.screenshot && !script.active && !animating && frames >= 6) {
            save_screenshot(&app, app.opt.screenshot);
            app.quit = true;
        }
        gfx_present(app.renderer);
        window_swap(app.window);

        f32 work_ms = (f32)((f64)(frame_end - frame_start) / 1e6);
        f32 interval_ms = (f32)((f64)(frame_start - last_frame_start) / 1e6);
        meter_push(&app.meter, work_ms, interval_ms);
        telemetry_frame(&app, work_ms);
        last_frame_start = frame_start;

        if (bench && bench_start) {
            f64 elapsed = (f64)(frame_start - bench_start) / 1e9;
            // The first frames fill the glyph and shaping caches; skip them.
            if (elapsed > 0.5) {
                array_push(&bench_work, work_ms);
                array_push(&bench_interval, interval_ms);
            }
            if (elapsed > app.opt.bench_seconds + 0.5) app.quit = true;
        }
        if (bench && !tab) app.quit = true;
    }

    if (bench) report_bench(&app, &bench_work, &bench_interval, refresh_hz);
    if (bench && app.opt.bench_type)
        printf("  typed %u characters; frames drawn with highlighting one keystroke behind: %u, "
               "longest run %u\n",
               bench_typed, stale_frames, stale_longest);
    array_free(&bench_work);
    array_free(&bench_interval);
    free(script.text);
    app_shutdown_workspace(&app);
    telemetry_shutdown(&app);
    files_shutdown(&app);
    pool_free(app.pool);
    free_fonts(&app);
    gfx_free(app.renderer);
    window_close(app.window);
    return g_exit_status;
}
