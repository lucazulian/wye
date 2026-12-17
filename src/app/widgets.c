// The interface's controls, drawn one way everywhere: buttons, checkboxes, badges, counts and
// cards. Their spacings and corner radii are the UI_* constants of app.h, in points. A part of
// the window lays its controls out with ui_button_width and draws them with these functions,
// rather than with rectangles and numbers of its own.
#include "app/app.h"

#include <math.h>

f32 ui_text_base(FontSet *fonts, f32 y, f32 h) {
    FontMetrics m = fontset_metrics(fonts);
    return y + roundf((h - m.line_height) * 0.5f) + m.baseline;
}

bool ui_hot(const App *app, RectF box) {
    return rect_contains(box, app->assist.mouse_x, app->assist.mouse_y);
}

// What a V at the right of a button takes: the V and the space before it.
static f32 dropdown_room(const App *app) {
    return px(app, 5) + 2 * px(app, 3);
}

f32 ui_button_width(const App *app, Str label, u32 state) {
    f32 w = ceilf(text_width(app->win->ui_fonts, label));
    if (state & UI_BOLD) w = ceilf(w * 1.06f);
    return w + 2 * px(app, UI_PAD) + (state & UI_DROPDOWN ? dropdown_room(app) : 0);
}

// A V two strokes wide, its point at the middle of the box's height. A glyph such as U+2304
// comes from a fallback font and sits below the text.
static void dropdown_mark(App *app, RectF box, Color color) {
    Renderer *r = app->win->renderer;
    f32 hair = ui_hair(app), d = px(app, 3);
    f32 cx = roundf(box.x + box.w - px(app, UI_PAD) - d), cy = roundf(box.y + box.h * 0.5f);
    for (int i = -4; i <= 4; i++) {
        f32 o = d * (f32)i / 4.0f;
        RectF dot = {roundf(cx + o), roundf(cy + d * 0.5f - fabsf(o)), hair, hair};
        gfx_rect(r, dot, color);
        gfx_rect(r, (RectF){dot.x, dot.y - hair, hair, hair}, color);
    }
}

static void button_draw(App *app, RectF box, Str label, UiIcon icon, bool has_icon,
                        UiButtonKind kind, u32 state, const Color *ink) {
    Renderer *r = app->win->renderer;
    bool off = state & UI_DISABLED, on = state & UI_ON;
    bool hot = !off && (state & UI_HOT || ui_hot(app, box));
    Color none = color_alpha(g_theme.panel, 0);
    Color fill = hot ? g_theme.line_highlight : none, border = g_theme.panel_border;
    Color text = off ? g_theme.dim : g_theme.text;
    f32 line = ui_hair(app);
    switch (kind) {
    case UI_BUTTON_OUTLINE:
        if (on) {
            fill = color_alpha(g_theme.accent, hot ? 0.26f : 0.18f);
            border = color_alpha(g_theme.accent, 0.7f);
        }
        break;
    case UI_BUTTON_FLAT:
        if (on) fill = g_theme.line_highlight;
        if (!on) line = 0;
        if (!on && !hot) text = g_theme.dim;
        break;
    case UI_BUTTON_PRIMARY:
        if (!off) {
            fill = color_alpha(g_theme.accent, hot ? 1.0f : 0.9f);
            text = g_theme.background;
            line = 0;
        }
        break;
    case UI_BUTTON_DANGER:
        if (!off) border = g_theme.bad;
        break;
    }
    if (ink && !off) text = *ink;
    if (fill.a > 0 || line > 0) gfx_rect_styled(r, box, fill, px(app, UI_RADIUS), line, border);
    if (has_icon) {
        f32 size = roundf(MIN(box.w, box.h) * 0.6f);
        ui_icon_draw_px(app, icon, roundf(box.x + (box.w - size) * 0.5f),
                        roundf(box.y + (box.h - size) * 0.5f), size, text);
        return;
    }
    f32 room = box.w - (state & UI_DROPDOWN ? dropdown_room(app) : 0);
    f32 w = text_width(app->win->ui_fonts, label);
    if (state & UI_BOLD) w *= 1.06f;
    f32 x = MAX(roundf(box.x + (room - w) * 0.5f), box.x + px(app, 2));
    f32 base = ui_text_base(app->win->ui_fonts, box.y, box.h);
    f32 clip_r = MAX(box.x + room - px(app, 2), box.x);
    if (state & UI_BOLD)
        draw_text_styled(r, app->win->ui_fonts, label, x, base, text, box.x, clip_r, FONT_BOLD);
    else
        draw_text(r, app->win->ui_fonts, label, x, base, text, box.x, clip_r);
    if (state & UI_DROPDOWN) dropdown_mark(app, box, g_theme.dim);
}

void ui_button(App *app, RectF box, Str label, UiButtonKind kind, u32 state) {
    button_draw(app, box, label, 0, false, kind, state, NULL);
}

void ui_button_ink(App *app, RectF box, Str label, Color ink, u32 state) {
    button_draw(app, box, label, 0, false, UI_BUTTON_FLAT, state, &ink);
}

void ui_icon_button(App *app, RectF box, UiIcon icon, UiButtonKind kind, u32 state) {
    button_draw(app, box, S(""), icon, true, kind, state, NULL);
}

void ui_checkbox(App *app, RectF box, bool on, bool partly) {
    Renderer *r = app->win->renderer;
    gfx_rect_styled(r, box, on ? g_theme.accent : color_alpha(g_theme.background, 0),
                    px(app, UI_RADIUS_MARK), ui_hair(app), on ? g_theme.accent : g_theme.dim);
    if (on)
        ui_icon_draw(app, UI_CHECK, box, g_theme.background);
    else if (partly)
        gfx_rect(
            r,
            (RectF){box.x + box.w * 0.25f, box.y + box.h * 0.45f, box.w * 0.5f, MAX(1, px(app, 2))},
            g_theme.accent);
}

f32 ui_badge_width(const App *app, Str label) {
    return ceilf(text_width(app->win->ui_fonts, label)) + 2 * px(app, UI_PAD);
}

void ui_badge(App *app, RectF box, Str label, Color color, bool lit) {
    f32 w = text_width(app->win->ui_fonts, label);
    gfx_rect_styled(app->win->renderer, box, color_alpha(color, lit ? 0.14f : 0), box.h * 0.5f,
                    ui_hair(app), color_alpha(color, lit ? 0.6f : 0.45f));
    draw_text(app->win->renderer, app->win->ui_fonts, label, roundf(box.x + (box.w - w) * 0.5f),
              ui_text_base(app->win->ui_fonts, box.y, box.h), color, box.x, box.x + box.w);
}

void ui_card(App *app, RectF box, Color fill, Color border) {
    gfx_rect_styled(app->win->renderer, box, fill, px(app, UI_RADIUS_CARD), ui_hair(app), border);
}

void ui_disclosure(App *app, f32 x, f32 cy, f32 size, bool open, Color color) {
    Renderer *r = app->win->renderer;
    i32 n = (i32)MAX(size, 3);
    for (i32 i = 0; i < n; i++) {
        if (open) {
            f32 len = (f32)(n - i) * 2 - (f32)i;
            gfx_rect(r, (RectF){x + (f32)i, roundf(cy - size * 0.5f) + (f32)i, len, 1}, color);
        } else {
            f32 h = (f32)(n - i) * 2 - 1;
            gfx_rect(r, (RectF){x + (f32)i, roundf(cy - h * 0.5f), 1, h}, color);
        }
    }
}

f32 ui_file_title(App *app, FontSet *fonts, Str path, f32 x, RectF row, Color color, f32 limit) {
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(fonts);
    f32 base = row.y + roundf((row.h - m.line_height) * 0.5f) + m.baseline;
    if (app->settings.file_icons)
        x += file_icon_draw(app, path, false, false, x, row.y, row.h, g_theme.inlay);
    usize cut = path.len;
    while (cut > 0 && path.ptr[cut - 1] != '/') cut--;
    x = draw_text(r, fonts, str_sub(path, 0, cut), x, base, g_theme.dim, row.x, limit);
    return draw_text(r, fonts, str_sub(path, cut, path.len), x, base, color, row.x, limit);
}

static const char *const k_find_options[3] = {"Aa", "W", ".*"};

f32 ui_find_options_width(const App *app) {
    f32 w = 0;
    for (int i = 0; i < 3; i++)
        w += ui_button_width(app, str_from_cstr(k_find_options[i]), 0) + (i ? px(app, 2) : 0);
    return w;
}

void ui_find_options(App *app, f32 x, f32 y, f32 h, u32 flags, RectF out[3]) {
    static const u32 k_flags[3] = {FIND_CASE, FIND_WORD, FIND_REGEX};
    for (int i = 0; i < 3; i++) {
        Str label = str_from_cstr(k_find_options[i]);
        out[i] = (RectF){x, y, ui_button_width(app, label, 0), h};
        ui_button(app, out[i], label, UI_BUTTON_FLAT, flags & k_flags[i] ? UI_ON : 0);
        x += out[i].w + px(app, 2);
    }
}
