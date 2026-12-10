// The keys being pressed, drawn over everything as KeyCastr's default
// visualizer draws them: rounded dark bubbles in a corner, the newest last,
// each fading out a moment after its last key. What is shown, and when, is
// decided by workspace/keycast; this file feeds it and draws.
#include "app/app.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

_Static_assert(KC_SHIFT == MOD_SHIFT && KC_CTRL == MOD_CTRL && KC_ALT == MOD_ALT &&
                   KC_CMD == MOD_SUPER,
               "keycast modifiers follow the window layer's");

// KeyCastr draws with the system's proportional font; the editor's fonts come
// after it for the symbols (⌘ ⇧ ⎋ ...) and emoji. A font of the settings goes
// before them all, and these still give it the symbols it lacks.
static const char *const k_bubble_fonts[] = {
#ifdef __APPLE__
    "/System/Library/Fonts/SFNS.ttf",
    "/System/Library/Fonts/HelveticaNeue.ttc",
    "/System/Library/Fonts/Apple Symbols.ttf",
#else
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
#endif
};

static FontSet *g_font;
static f32 g_font_px;
static char g_font_name[sizeof((KeycastSettings *)0)->font];
static char g_font_path[1024]; // the font of the settings, found; "" for the system's

void keycast_shutdown(void) {
    fontset_free(g_font);
    g_font = NULL;
}

static KeycastSettings settings_of(const App *app) {
    KeycastSettings s = app->settings.keystrokes;
#ifdef __APPLE__
    s.mac = true;
#else
    s.mac = false;
#endif
    return s;
}

// The setting decides whether keys are shown, and the action overrides it
// until the setting changes again.
static bool shown(App *app) {
    u8 now = app->settings.keystrokes.show ? 2 : 1;
    if (app->keycast.seen != now) {
        app->keycast.seen = now;
        app->keycast.on = now == 2;
    }
    return app->keycast.on;
}

Str keycast_state_text(App *app, Arena *arena) {
    const Keycast *k = &app->keycast.state;
    KeycastSettings s = settings_of(app);
    Str out = str_fmt(arena, "keystrokes: %s\n", shown(app) ? "on" : "off");
    for (u32 i = 0; i < k->count; i++)
        out = str_fmt(arena, "%.*sbubble: %s %.2f\n", STR_ARG(out), k->bubbles[i].text,
                      (f64)keycast_alpha(k, &s, i, app->now_ns));
    // The font is loaded by the first frame that has a bubble to draw.
    if (!g_font) return str_fmt(arena, "%.*sfont: none\n", STR_ARG(out));
    out =
        str_fmt(arena, "%.*sfont: %.0f pt, %s", STR_ARG(out),
                (f64)(g_font_px / MAX(app->scale, 1e-3f)), g_font_path[0] ? g_font_path : "system");
    if (g_font_name[0] && !g_font_path[0])
        out = str_fmt(arena, "%.*s; \"%s\" not found", STR_ARG(out), g_font_name);
    return str_fmt(arena, "%.*s\n", STR_ARG(out));
}

void keycast_toggle(App *app) {
    shown(app);
    app->keycast.on = !app->keycast.on;
    keycast_clear(&app->keycast.state);
    app_set_status(app, app->keycast.on ? "showing keystrokes" : "keystrokes hidden");
    app->dirty = true;
}

// The name keymap.json uses for a key.
static bool key_name(u32 key, char *out, usize cap) {
    static const struct {
        u32 key;
        const char *name;
    } names[] = {{KEY_LEFT, "left"},
                 {KEY_RIGHT, "right"},
                 {KEY_UP, "up"},
                 {KEY_DOWN, "down"},
                 {KEY_HOME, "home"},
                 {KEY_END, "end"},
                 {KEY_PAGE_UP, "pageup"},
                 {KEY_PAGE_DOWN, "pagedown"},
                 {KEY_ENTER, "enter"},
                 {KEY_TAB, "tab"},
                 {KEY_BACKSPACE, "backspace"},
                 {KEY_DELETE, "delete"},
                 {KEY_ESCAPE, "escape"},
                 {' ', "space"}};
    for (usize i = 0; i < ARRAY_LEN(names); i++)
        if (names[i].key == key) return snprintf(out, cap, "%s", names[i].name) > 0;
    if (key >= KEY_F1 && key <= KEY_F12) return snprintf(out, cap, "f%u", key - KEY_F1 + 1) > 0;
    if (key > ' ' && key < 127) return snprintf(out, cap, "%c", (char)key) > 0;
    return false;
}

void keycast_key_event(App *app, u32 mods, u32 key) {
    if (!shown(app)) return;
    char name[16];
    if (!key_name(key, name, sizeof name)) return;
    KeycastSettings s = settings_of(app);
    if (keycast_key(&app->keycast.state, &s, app->now_ns, mods, str_from_cstr(name)))
        app->dirty = true;
}

void keycast_mouse_event(App *app, u32 mods, u32 button) {
    if (!shown(app)) return;
    KeycastSettings s = settings_of(app);
    if (keycast_click(&app->keycast.state, &s, app->now_ns, mods, button)) app->dirty = true;
}

void keycast_tick_app(App *app) {
    if (!app->keycast.state.count) return;
    KeycastSettings s = settings_of(app);
    // Redraw while anything is on screen: the bubbles fade by themselves.
    keycast_tick(&app->keycast.state, &s, app->now_ns);
    app->dirty = true;
}

static Color color_of(u32 rgba) {
    return (Color){(f32)(rgba >> 24) / 255.0f, (f32)((rgba >> 16) & 0xff) / 255.0f,
                   (f32)((rgba >> 8) & 0xff) / 255.0f, (f32)(rgba & 0xff) / 255.0f};
}

void keycast_draw(App *app) {
    const Keycast *k = &app->keycast.state;
    if (!k->count || !shown(app)) return;
    KeycastSettings s = settings_of(app);
    f32 scale = app->scale;
    f32 size = roundf(s.font_size * scale);
    if (!g_font || g_font_px != size || strcmp(g_font_name, s.font) != 0) {
        keycast_shutdown();
        snprintf(g_font_name, sizeof g_font_name, "%s", s.font);
        char own[1024];
        const char *paths[1 + ARRAY_LEN(k_bubble_fonts) + 24];
        u32 n = 0;
        g_font_path[0] = 0;
        if (app_resolve_font(app, s.font, own, sizeof own)) {
            paths[n++] = own;
            snprintf(g_font_path, sizeof g_font_path, "%s", own);
        }
        for (usize i = 0; i < ARRAY_LEN(k_bubble_fonts); i++) paths[n++] = k_bubble_fonts[i];
        n += app_font_paths(app, paths + n, (u32)(ARRAY_LEN(paths) - n));
        g_font = fontset_new_shared(app->fonts, paths, n, size);
        g_font_px = size;
        if (!g_font) return;
    }
    fontset_begin_frame(g_font);
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(g_font);
    // KeyCastr's measures: 6 points around the text, corners of 16, 10 between bubbles.
    f32 pad = roundf(6 * scale), gap = roundf(10 * scale), radius = 16 * scale;
    f32 h = m.line_height + 2 * pad;
    f32 mx = roundf(s.margin_x * scale), my = roundf(s.margin_y * scale);
    f32 W = (f32)app->fb_w, H = (f32)app->fb_h;
    f32 max_w = MAX(W - 2 * mx, h);
    bool top = s.position >= KEYCAST_TOP_LEFT;
    u32 column = s.position % 3; // left, center, right
    gfx_set_radius_scale(r, 1);  // the same corners whatever the theme's radius
    for (u32 j = 0; j < k->count; j++) {
        // From the window's edge inwards: the newest is nearest at the bottom,
        // and the stack reads downwards at the top.
        u32 i = top ? j : k->count - 1 - j;
        f32 alpha = keycast_alpha(k, &s, i, app->now_ns);
        if (alpha <= 0) continue;
        Str text = str_from_cstr(k->bubbles[i].text);
        f32 w = MIN(text_width(g_font, text) + 2 * pad, max_w);
        f32 x = column == 0 ? mx : column == 1 ? roundf((W - w) * 0.5f) : W - mx - w;
        f32 y = top ? my + (f32)j * (h + gap) : H - my - h - (f32)j * (h + gap);
        Color bg = color_of(s.background), fg = color_of(s.text);
        gfx_rect_styled(r, (RectF){x, y, w, h}, color_alpha(bg, alpha), MIN(radius, h * 0.5f), 0,
                        bg);
        draw_text(r, g_font, text, x + pad, y + pad + m.baseline, color_alpha(fg, alpha), x,
                  x + w - pad);
    }
    gfx_set_radius_scale(r, app->settings.ui_radius / 4.0f);
}
