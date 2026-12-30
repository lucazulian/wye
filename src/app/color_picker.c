// The color picker: a color written in the text (base/css_color.h), or a new one, chosen in a
// popup that hangs under it. The popup is the picker with its field holding the color as text,
// and below it a square of saturation and value, a bar of hues and a bar of opacity. What is
// typed in the field and what the mouse picks are the same value; Enter writes it in the text,
// in the notation it had, as one edit.
#include "app/app.h"

#include <stdio.h>
#include <string.h>

// The parts of the body, held by the mouse.
enum { HELD_NONE, HELD_SQUARE, HELD_HUE, HELD_ALPHA };

#define SQUARE_CELLS_X 64
#define SQUARE_CELLS_Y 48
#define BAR_CELLS 96

// The i-th of n cells of a span, on whole pixels: cells meet without overlapping, so those
// with an opacity do not show where they would.
static void cell(f32 start, f32 length, u32 i, u32 n, f32 *at, f32 *size) {
    *at = floorf(start + length * (f32)i / (f32)n);
    *size = floorf(start + length * (f32)(i + 1) / (f32)n) - *at;
}

static Color color_of(CssColor c) {
    return (Color){c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
}

// The field's text, without blanks around it.
static Str field_text(App *app, Arena *arena) {
    return str_trim(rope_to_str(buf_text(app->win->picker.buf), arena));
}

// Writes the color in the field, as the text the result will be.
static void write_field(App *app) {
    PickerColor *pc = &app->win->picker.color;
    char text[64];
    css_color_write(pc->value, text, sizeof text);
    editor_select_all(app->win->picker.query);
    editor_insert(app->win->picker.query, str_from_cstr(text));
    snprintf(pc->written, sizeof pc->written, "%s", text);
    app->dirty = true;
}

// What was typed in the field, when it is a color, becomes the value the square and the bars
// show; the hue and saturation of a grey stay where they were.
static void read_field(App *app) {
    PickerColor *pc = &app->win->picker.color;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = field_text(app, scratch.arena);
    CssColor c;
    if (!str_eq(text, str_from_cstr(pc->written)) && text.len < sizeof pc->written &&
        css_color_parse(text, &c) == text.len) {
        snprintf(pc->written, sizeof pc->written, "%.*s", STR_ARG(text));
        pc->value = c;
        f32 h, s, v;
        css_color_to_hsv(c, &h, &s, &v);
        if (s > 0 && v > 0) pc->h = h;
        if (v > 0) pc->s = s;
        pc->v = v;
    }
    scratch_end(scratch);
}

static void set_hsv(App *app, f32 h, f32 s, f32 v) {
    PickerColor *pc = &app->win->picker.color;
    pc->h = CLAMP(h, 0.0f, 359.9f);
    pc->s = CLAMP(s, 0.0f, 1.0f);
    pc->v = CLAMP(v, 0.0f, 1.0f);
    pc->value = css_color_from_hsv(pc->value, pc->h, pc->s, pc->v);
    write_field(app);
}

static void set_alpha(App *app, f32 a) {
    PickerColor *pc = &app->win->picker.color;
    pc->value.a = (u8)(CLAMP(a, 0.0f, 1.0f) * 255 + 0.5f);
    write_field(app);
}

// --- choosing ---------------------------------------------------------------------------------

// The document the color goes in, if it is still open.
static bool doc_alive(App *app, const OpenDoc *od) {
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i] == od) return true;
    return false;
}

static void accepted(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    PickerColor pc = app->win->picker.color;
    text = str_trim(text);
    CssColor c;
    if (!text.len || css_color_parse(text, &c) != text.len) {
        app_set_status(app, "not a color: %.*s", (int)MIN(text.len, 80), text.ptr);
        return;
    }
    if (!pc.od || !doc_alive(app, pc.od)) return;
    Tab *t = app_show_doc(app, pc.od);
    if (!t) return;
    const Buffer *buf = t->od->doc->buf;
    u32 start = buf_anchor_offset(buf, pc.start), end = buf_anchor_offset(buf, pc.end);
    editor_select(t->ed, start, MAX(start, end));
    editor_insert(t->ed, text);
    app->win->focus = FOCUS_EDITOR;
}

static void open_on(App *app, Tab *t, u32 start, u32 end, CssColor value) {
    picker_open(app, PICK_INPUT, "Color", accepted);
    Picker *p = &app->win->picker;
    PickerColor *pc = &p->color;
    *pc = (PickerColor){.on = true, .value = value, .od = t->od};
    const Buffer *buf = t->od->doc->buf;
    // What is typed before or after the color while the picker is open stays outside it.
    pc->start = buf_anchor_at(buf, start, BIAS_RIGHT);
    pc->end = buf_anchor_at(buf, end, BIAS_LEFT);
    pc->original = value;
    css_color_to_hsv(value, &pc->h, &pc->s, &pc->v);
    write_field(app);
    f32 x, y;
    if (eview_place_on_screen(t, start, &x, &y))
        p->anchor = (RectF){x, y, MAX(1, (f32)(end - start) * t->view.cell_w), t->view.line_h};
}

void act_pick_color(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    Tab *t = app_text_tab(app);
    if (!t || t->od->multi) {
        app_set_status(app, "colors are picked in a file's text");
        return;
    }
    const Rope *text = buf_text(t->od->doc->buf);
    u32 cursor = editor_primary(t->ed).start;
    u32 row = rope_offset_to_point(text, cursor).row;
    u32 line_start = rope_line_start(text, row), line_end = rope_line_end(text, row);
    // The colors around the cursor are on its line, within a short reach.
    u32 from = MAX(line_start, cursor > 256 ? cursor - 256 : 0);
    u32 to = MIN(line_end, cursor + 256);
    ArenaMark scratch = scratch_begin(NULL);
    char *bytes = arena_push(scratch.arena, to - from + 1, 1);
    u32 n = rope_read(text, from, to, bytes);
    CssColor c;
    if (css_color_at((Str){bytes, n}, cursor - from, &c)) {
        open_on(app, t, from + c.start, from + c.start + c.len, c);
    } else {
        // None there: a new one is written at the cursor, in place of the selection.
        CssColor fresh = {.r = 0x33, .g = 0x66, .b = 0xcc, .a = 255, .form = CSS_COLOR_HEX};
        SelRange sel = editor_primary(t->ed);
        open_on(app, t, sel.start, sel.end, fresh);
    }
    scratch_end(scratch);
}

// Where the square of color before the color at `at` is drawn: two cells, then the color's
// first character. False when there is no square there.
static bool swatch_rect(Tab *t, u32 at, RectF *out) {
    f32 x0, y0, x1, y1;
    if (!eview_place_on_screen(t, at, &x0, &y0) || !eview_place_on_screen(t, at + 1, &x1, &y1))
        return false;
    // The color's first character is one cell; anything wider before it is the square.
    if (y1 != y0 || x1 - x0 < 2.5f * t->view.cell_w) return false;
    *out = (RectF){x0, y0, x1 - x0 - t->view.cell_w, t->view.line_h};
    return true;
}

bool color_picker_swatch_click(App *app, Tab *t, f32 x, f32 y) {
    if (!t->view.swatches || t->view.plain || t->od->multi) return false;
    u32 at = eview_hit(&t->view, x, y);
    const Rope *text = buf_text(t->od->doc->buf);
    char head[64];
    u32 n = rope_read(text, at, MIN(at + sizeof head, rope_len(text)), head);
    CssColor c;
    RectF square;
    if (!css_color_parse((Str){head, n}, &c) || !swatch_rect(t, at, &square) ||
        !rect_contains(square, x, y))
        return false;
    open_on(app, t, at, at + c.len, c);
    return true;
}

bool color_picker_swatch_target(App *app, u32 n, f32 *x, f32 *y) {
    Tab *t = app_text_tab(app);
    if (!t || !t->view.swatches || !n) return false;
    RectF square;
    if (t->view.swatch_server) {
        // The colors a language server found.
        usize version;
        if (n > lspx_colors(t->od, &version) ||
            !swatch_rect(t, lspx_color_offset(t->od, n - 1), &square))
            return false;
        *x = square.x + square.w / 2;
        *y = square.y + square.h / 2;
        return true;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(t->od->doc->buf), scratch.arena);
    CssColor found[64];
    u32 count = css_colors_find(text, found, ARRAY_LEN(found));
    scratch_end(scratch);
    if (n > count || !swatch_rect(t, found[n - 1].start, &square)) return false;
    *x = square.x + square.w / 2;
    *y = square.y + square.h / 2;
    return true;
}

// --- the popup's body -------------------------------------------------------------------------

f32 color_picker_height(App *app) {
    return px(app, 150) + 2 * (px(app, 14) + px(app, 8)) + px(app, 22) + px(app, 8);
}

// A checkerboard, behind what has an opacity.
static void checks(App *app, RectF box) {
    Renderer *r = app->win->renderer;
    f32 side = MAX(2, roundf(box.h / 2));
    gfx_rect(r, box, (Color){1, 1, 1, 1});
    for (f32 y = 0; y < box.h; y += side)
        for (f32 x = (fmodf(y / side, 2) < 1 ? 0 : side); x < box.w; x += 2 * side)
            gfx_rect(r, (RectF){box.x + x, box.y + y, MIN(side, box.w - x), MIN(side, box.h - y)},
                     (Color){0.8f, 0.8f, 0.8f, 1});
}

void color_picker_draw(App *app, RectF body) {
    Picker *p = &app->win->picker;
    PickerColor *pc = &p->color;
    Renderer *r = app->win->renderer;
    read_field(app);
    pc->body = body;
    f32 gap = px(app, 8), bar_h = px(app, 14);
    pc->square = (RectF){body.x, body.y, body.w, px(app, 150)};
    pc->hue = (RectF){body.x, pc->square.y + pc->square.h + gap, body.w, bar_h};
    pc->alpha = (RectF){body.x, pc->hue.y + bar_h + gap, body.w, bar_h};
    RectF preview = {body.x, pc->alpha.y + bar_h + gap, body.w, px(app, 22)};
    // Saturation from left to right, value from bottom to top, at the chosen hue.
    for (u32 j = 0; j < SQUARE_CELLS_Y; j++)
        for (u32 i = 0; i < SQUARE_CELLS_X; i++) {
            CssColor c = css_color_from_hsv(pc->value, pc->h, (i + 0.5f) / SQUARE_CELLS_X,
                                            1 - (j + 0.5f) / SQUARE_CELLS_Y);
            c.a = 255;
            RectF box;
            cell(pc->square.x, pc->square.w, i, SQUARE_CELLS_X, &box.x, &box.w);
            cell(pc->square.y, pc->square.h, j, SQUARE_CELLS_Y, &box.y, &box.h);
            gfx_rect(r, box, color_of(c));
        }
    f32 ring = px(app, 5);
    f32 sx = pc->square.x + pc->s * pc->square.w, sy = pc->square.y + (1 - pc->v) * pc->square.h;
    gfx_rect_styled(r, (RectF){sx - ring, sy - ring, 2 * ring, 2 * ring}, (Color){0, 0, 0, 0}, ring,
                    MAX(1, px(app, 2)), pc->v > 0.5f ? (Color){0, 0, 0, 1} : (Color){1, 1, 1, 1});
    // Every hue, then the chosen color from clear to opaque.
    checks(app, pc->alpha);
    for (u32 i = 0; i < BAR_CELLS; i++) {
        f32 x, w;
        cell(pc->hue.x, pc->hue.w, i, BAR_CELLS, &x, &w);
        CssColor hue = css_color_from_hsv(pc->value, 360.0f * (i + 0.5f) / BAR_CELLS, 1, 1);
        hue.a = 255;
        gfx_rect(r, (RectF){x, pc->hue.y, w, bar_h}, color_of(hue));
        CssColor faded = pc->value;
        faded.a = (u8)(255 * (i + 0.5f) / BAR_CELLS);
        cell(pc->alpha.x, pc->alpha.w, i, BAR_CELLS, &x, &w);
        gfx_rect(r, (RectF){x, pc->alpha.y, w, bar_h}, color_of(faded));
    }
    f32 knob = px(app, 3);
    Color edge = g_theme.text;
    f32 hx = pc->hue.x + pc->h / 360.0f * pc->hue.w;
    gfx_rect_styled(r, (RectF){hx - knob, pc->hue.y - px(app, 2), 2 * knob, bar_h + px(app, 4)},
                    (Color){1, 1, 1, 1}, px(app, 2), ui_hair(app), edge);
    f32 ax = pc->alpha.x + pc->value.a / 255.0f * pc->alpha.w;
    gfx_rect_styled(r, (RectF){ax - knob, pc->alpha.y - px(app, 2), 2 * knob, bar_h + px(app, 4)},
                    (Color){1, 1, 1, 1}, px(app, 2), ui_hair(app), edge);
    // What it was, and what it will be.
    RectF was = {preview.x, preview.y, roundf(preview.w / 2), preview.h};
    RectF will = {was.x + was.w, preview.y, preview.w - was.w, preview.h};
    checks(app, preview);
    gfx_rect(r, was, color_of(pc->original));
    gfx_rect(r, will, color_of(pc->value));
    gfx_rect_styled(r, preview, (Color){0, 0, 0, 0}, 0, ui_hair(app), g_theme.popup_border);
}

static RectF grow(RectF r, f32 m) {
    return (RectF){r.x - m, r.y - m, r.w + 2 * m, r.h + 2 * m};
}

static void pointer_at(App *app, f32 x, f32 y) {
    PickerColor *pc = &app->win->picker.color;
    switch (pc->held) {
    case HELD_SQUARE:
        set_hsv(app, pc->h, (x - pc->square.x) / MAX(pc->square.w, 1),
                1 - (y - pc->square.y) / MAX(pc->square.h, 1));
        break;
    case HELD_HUE:
        set_hsv(app, (x - pc->hue.x) / MAX(pc->hue.w, 1) * 360.0f, pc->s, pc->v);
        break;
    case HELD_ALPHA:
        set_alpha(app, (x - pc->alpha.x) / MAX(pc->alpha.w, 1));
        break;
    }
}

bool color_picker_mouse_down(App *app, f32 x, f32 y) {
    Picker *p = &app->win->picker;
    PickerColor *pc = &p->color;
    // The edges count: a click there is the end of the range.
    f32 m = px(app, 3);
    if (!p->open || !pc->on || !rect_contains(grow(pc->body, m), x, y)) return false;
    read_field(app);
    pc->held = rect_contains(grow(pc->square, m), x, y)  ? HELD_SQUARE
               : rect_contains(grow(pc->hue, m), x, y)   ? HELD_HUE
               : rect_contains(grow(pc->alpha, m), x, y) ? HELD_ALPHA
                                                         : HELD_NONE;
    pointer_at(app, x, y);
    return true;
}

bool color_picker_mouse_drag(App *app, f32 x, f32 y) {
    Picker *p = &app->win->picker;
    if (!p->open || !p->color.on || !p->color.held) return false;
    pointer_at(app, x, y);
    return true;
}

void color_picker_mouse_up(App *app) {
    app->win->picker.color.held = HELD_NONE;
}

bool color_picker_target(App *app, Str kind, Str arg, f32 *x, f32 *y) {
    Picker *p = &app->win->picker;
    PickerColor *pc = &p->color;
    if (!p->open || !pc->on) return false;
    // color-square S,V and color-hue H in percent and degrees; color-alpha A in percent.
    ArenaMark scratch = scratch_begin(NULL);
    const char *text = str_cstr(scratch.arena, arg);
    f32 a = 0, b = 0;
    int got = sscanf(text, "%f,%f", &a, &b);
    scratch_end(scratch);
    if (str_eq(kind, S("color-square")) && got == 2) {
        *x = pc->square.x + a / 100 * pc->square.w;
        *y = pc->square.y + (1 - b / 100) * pc->square.h;
        return true;
    }
    RectF bar = str_eq(kind, S("color-hue")) ? pc->hue : pc->alpha;
    if ((!str_eq(kind, S("color-hue")) && !str_eq(kind, S("color-alpha"))) || got < 1) return false;
    *x = bar.x + a / (str_eq(kind, S("color-hue")) ? 360 : 100) * bar.w;
    *y = bar.y + bar.h / 2;
    return true;
}

Str color_picker_text(App *app, Arena *arena) {
    Picker *p = &app->win->picker;
    PickerColor *pc = &p->color;
    if (!p->open || !pc->on) return S("closed");
    read_field(app);
    return str_fmt(arena, "%.*s h %.0f s %.0f v %.0f", STR_ARG(field_text(app, arena)), pc->h,
                   pc->s * 100, pc->v * 100);
}
