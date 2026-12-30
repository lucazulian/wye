// The About panel: the logo, the version and the commit it was built from, and how much the
// files Wye keeps for itself take, beside the button that cleans them up.
#include "app/app.h"

#include "app/icon.h"
#include "base/arena.h"
#include "version.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Its text is proportional and in several sizes, which the editor's font set
// is not: each piece is drawn once with a font of its own, then kept in the
// atlas as an image.
enum {
    IMG_ICON,
    IMG_TITLE,
    IMG_COMMIT_LABEL,
    IMG_COMMIT,
    IMG_VERSION_LABEL,
    IMG_VERSION,
    IMG_FILES_LABEL,
    IMG_FILES,
    IMG_OK,
    IMG_COPY,
    IMG_CLEAN_UP,
    IMG_COUNT
};

static const char *const k_fonts[] = {
#if OS_MACOS
    "/System/Library/Fonts/SFNS.ttf",
    "/System/Library/Fonts/Helvetica.ttc",
#else
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
#endif
};

// The pictures of the panel, in the atlas of the window's fonts.
typedef struct AboutImages {
    AtlasGlyph images[IMG_COUNT];
    char files[64]; // what IMG_FILES says
    u32 generation; // of the atlas the images are in
    f32 scale;
} AboutImages;

static AboutImages *about_images(App *app) {
    return app_font_part(app, FONT_PART_ABOUT, sizeof(AboutImages), NULL);
}

void about_version(char *out, usize cap) {
    snprintf(out, cap, "%s+%s.%s.%.12s%s", WYE_VERSION, WYE_CHANNEL, WYE_COMMIT_NUMBER, WYE_COMMIT,
             WYE_MODIFIED ? ".modified" : "");
}

static AtlasGlyph text_image(App *app, const char *text, f32 size) {
    FontSet *fs = fontset_new(k_fonts, ARRAY_LEN(k_fonts), px(app, size));
    AtlasGlyph none = {0};
    if (!fs) return none;
    FontMetrics m = fontset_metrics(fs);
    const ShapedLine *line = fontset_shape(fs, str_from_cstr(text));
    int w = (int)ceilf(line->width) + 2, h = (int)m.line_height;
    u8 *rgba = calloc((usize)w * (usize)h, 4);
    ASSERT(rgba);
    for (u32 i = 0; i < line->count; i++) {
        const ShapedGlyph *g = &line->glyphs[i];
        f32 whole = floorf(g->x);
        u32 bin = (u32)((g->x - whole) * FONT_SUBPIXEL_BINS);
        AtlasGlyph ag = fontset_glyph(fs, g->font, g->glyph_id, MIN(bin, FONT_SUBPIXEL_BINS - 1));
        int aw, ah, y0, y1;
        const u8 *atlas = fontset_atlas(fs, &aw, &ah, &y0, &y1);
        for (int y = 0; y < ag.h; y++) {
            for (int x = 0; x < ag.w; x++) {
                int dx = (int)whole + ag.left + x + 1, dy = (int)m.baseline - ag.top + y;
                if (dx < 0 || dx >= w || dy < 0 || dy >= h) continue;
                const u8 *src = atlas + ((usize)(ag.y + y) * (usize)aw + (usize)(ag.x + x)) * 4;
                u8 *dst = rgba + ((usize)dy * (usize)w + (usize)dx) * 4;
                for (int c = 0; c < 4; c++) dst[c] = MAX(dst[c], src[c]); // neighbours may touch
            }
        }
    }
    AtlasGlyph image = fontset_add_image(app->win->fonts, rgba, w, h);
    free(rgba);
    fontset_free(fs);
    return image;
}

static void build_images(App *app, const char *files) {
    AboutImages *ai = about_images(app);
    char title[64], version[160];
    snprintf(title, sizeof title, "Wye %s", WYE_VERSION);
    about_version(version, sizeof version);
    int size = (int)px(app, 56);
    u8 *icon = malloc((usize)size * (usize)size * 4);
    ASSERT(icon);
    icon_render(icon, size);
    for (int i = 0; i < size * size; i++) // the atlas is premultiplied
        for (int c = 0; c < 3; c++) icon[i * 4 + c] = (u8)(icon[i * 4 + c] * icon[i * 4 + 3] / 255);
    ai->images[IMG_ICON] = fontset_add_image(app->win->fonts, icon, size, size);
    free(icon);
    ai->images[IMG_TITLE] = text_image(app, title, 20);
    ai->images[IMG_COMMIT_LABEL] = text_image(app, "Commit", 11);
    ai->images[IMG_COMMIT] = text_image(app, WYE_COMMIT, 12);
    ai->images[IMG_VERSION_LABEL] = text_image(app, "Version", 11);
    ai->images[IMG_VERSION] = text_image(app, version, 12);
    ai->images[IMG_FILES_LABEL] = text_image(app, "Files that can be cleaned up", 11);
    ai->images[IMG_FILES] = text_image(app, files, 12);
    snprintf(ai->files, sizeof ai->files, "%s", files);
    ai->images[IMG_OK] = text_image(app, "OK", 13);
    ai->images[IMG_COPY] = text_image(app, "Copy", 13);
    ai->images[IMG_CLEAN_UP] = text_image(app, "Clean Up\xe2\x80\xa6", 13);
    ai->generation = fontset_atlas_generation(app->win->fonts);
    ai->scale = app->win->scale;
}

static void draw_image(App *app, int image, f32 center, f32 y, Color tint) {
    AboutImages *ai = about_images(app);
    AtlasGlyph g = ai->images[image];
    if (g.w)
        gfx_glyph(app->win->renderer, roundf(center - g.w * 0.5f), roundf(y), g.w, g.h, g.x, g.y,
                  tint, image == IMG_ICON);
}

static void draw_button(App *app, AboutButton button, int image, RectF b) {
    bool focused = app->win->about_button == (int)button;
    app->win->about_buttons[button] = b;
    gfx_rect_styled(app->win->renderer, b, g_theme.bracket, px(app, UI_RADIUS), ui_hair(app),
                    focused ? g_theme.accent : g_theme.panel_border);
    draw_image(app, image, b.x + b.w * 0.5f,
               b.y + (b.h - about_images(app)->images[image].h) * 0.5f,
               focused ? g_theme.accent : g_theme.text);
}

void about_draw(App *app) {
    AboutImages *ai = about_images(app);
    if (!app->win->about_open) return;
    char files[64];
    bool over = cleanup_usage_text(app, files, sizeof files);
    if (ai->scale != app->win->scale || strcmp(ai->files, files) != 0 ||
        ai->generation != fontset_atlas_generation(app->win->fonts) || !ai->images[IMG_ICON].w)
        build_images(app, files);
    Renderer *r = app->win->renderer;
    f32 pad = px(app, 16);
    f32 w = MAX(px(app, 440), ai->images[IMG_COMMIT].w + 3 * pad), h = px(app, 364);
    w = MIN(w, (f32)app->win->fb_w - pad);
    RectF box = {roundf(((f32)app->win->fb_w - w) * 0.5f),
                 roundf(MAX((f32)app->win->fb_h - h, 0) * 0.4f), w, h};
    gfx_rect(r, (RectF){0, 0, (f32)app->win->fb_w, (f32)app->win->fb_h}, (Color){0, 0, 0, 0.35f});
    Color fill = g_theme.panel;
    fill.a = 1;
    gfx_rect_styled(r, box, fill, px(app, UI_RADIUS_CARD), ui_hair(app), g_theme.panel_border);
    f32 center = box.x + w * 0.5f, y = box.y + px(app, 24);
    static const struct {
        int image;
        f32 advance;
    } rows[] = {{IMG_ICON, 68},   {IMG_TITLE, 36},         {IMG_COMMIT_LABEL, 20},
                {IMG_COMMIT, 28}, {IMG_VERSION_LABEL, 20}, {IMG_VERSION, 0}};
    gfx_clip(r, &box);
    for (usize i = 0; i < ARRAY_LEN(rows); i++) {
        bool label = rows[i].image == IMG_COMMIT_LABEL || rows[i].image == IMG_VERSION_LABEL;
        draw_image(app, rows[i].image, center, y, label ? g_theme.inlay : g_theme.text);
        y += px(app, rows[i].advance);
    }
    gfx_clip(r, NULL);
    f32 gap = px(app, 8), bw = (w - 2 * pad - gap) * 0.5f, bh = px(app, 30);
    f32 bottom = box.y + h - pad - bh, left = box.x + pad;
    draw_button(app, ABOUT_OK, IMG_OK, (RectF){left, bottom, bw, bh});
    draw_button(app, ABOUT_COPY, IMG_COPY, (RectF){left + bw + gap, bottom, bw, bh});
    // Above them, the size of the files at the left and the button that removes them beside it.
    f32 cw = (f32)ai->images[IMG_CLEAN_UP].w + 2 * pad, row = bottom - 2 * pad - bh;
    gfx_rect(r, (RectF){box.x, bottom - pad, w, ui_hair(app)}, g_theme.panel_border);
    gfx_rect(r, (RectF){box.x, row - pad, w, ui_hair(app)}, g_theme.panel_border);
    const AtlasGlyph *label = &ai->images[IMG_FILES_LABEL], *size = &ai->images[IMG_FILES];
    f32 top = row + (bh - (f32)label->h - (f32)size->h) * 0.5f;
    draw_image(app, IMG_FILES_LABEL, left + label->w * 0.5f, top, g_theme.inlay);
    draw_image(app, IMG_FILES, left + size->w * 0.5f, top + label->h,
               over ? g_theme.warn : g_theme.text);
    draw_button(app, ABOUT_CLEAN_UP, IMG_CLEAN_UP, (RectF){box.x + w - pad - cw, row, cw, bh});
    // Adding the images may have reset a full atlas: draw everything again.
    if (ai->generation != fontset_atlas_generation(app->win->fonts)) app->dirty = true;
}

static void press(App *app, int button) {
    if (button == ABOUT_COPY) {
        char version[160], text[320];
        about_version(version, sizeof version);
        snprintf(text, sizeof text, "Wye %s\nCommit: %s\nVersion: %s\n", WYE_VERSION, WYE_COMMIT,
                 version);
        clipboard_set(str_from_cstr(text));
        app_set_status(app, "version copied");
    }
    app->win->about_open = false;
    app->dirty = true;
    if (button == ABOUT_CLEAN_UP) act_clean_up_files(app, 0, 0);
}

void act_about(App *app, int a, int b) {
    UNUSED(a), UNUSED(b);
    picker_close(app);
    assist_close(app);
    app->win->about_open = true;
    app->win->about_button = ABOUT_OK;
    cleanup_measure(app);
}

bool about_event(App *app, const Event *ev) {
    if (!app->win->about_open) return false;
    bool back = ev->key == KEY_LEFT || (ev->key == KEY_TAB && (ev->mods & MOD_SHIFT));
    switch (ev->kind) {
    case EV_KEY_DOWN:
        if (ev->key == KEY_ESCAPE)
            press(app, ABOUT_OK);
        else if (ev->key == KEY_ENTER || ev->key == ' ')
            press(app, app->win->about_button);
        else if (ev->key == 'c' && (ev->mods & (MOD_SUPER | MOD_CTRL)))
            press(app, ABOUT_COPY);
        else if (ev->key == KEY_TAB || ev->key == KEY_LEFT || ev->key == KEY_RIGHT)
            app->win->about_button =
                (app->win->about_button + (back ? ABOUT_BUTTONS - 1 : 1)) % ABOUT_BUTTONS;
        else if (ev->mods & (MOD_SUPER | MOD_CTRL))
            return false; // Cmd+Q still quits
        app->dirty = true;
        return true;
    case EV_MOUSE_DOWN:
        for (int i = 0; i < ABOUT_BUTTONS; i++)
            if (rect_contains(app->win->about_buttons[i], ev->x, ev->y)) press(app, i);
        return true;
    case EV_TEXT:
    case EV_TEXT_EDITING:
    case EV_SCROLL:
        return true;
    default:
        return false;
    }
}
