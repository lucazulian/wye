#include "gfx/font.h"

#include "base/array.h"
#include "base/grapheme.h"
#include "base/map.h"
#include "base/utf8.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include <hb-ft.h>
#include <hb.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/stat.h>

#define ATLAS_SIZE 2048
#define MAX_FEATURES 16
#define ATLAS_PAD 1
#define MAX_FONTS 16
#define CACHE_MAX_AGE 240 // frames a shaped line survives without being used

typedef struct Face {
    FT_Face ft;
    hb_font_t *hb;
    bool color;  // provides color glyphs
    bool bitmap; // fixed-size bitmap strikes (e.g. Apple Color Emoji)
    f32 scale;   // strike size -> requested size, 1 for outline fonts
    int strike;  // selected bitmap strike
} Face;

typedef struct CachedLine {
    ShapedLine line;
    char *text;
    usize text_len;
    u32 last_used;
    u32 style;
} CachedLine;

typedef struct Atlas {
    u8 *pixels; // ATLAS_SIZE * ATLAS_SIZE * 4
    int shelf_x, shelf_y, shelf_h;
    int dirty_y0, dirty_y1;
    u32 generation;
    u32 users; // font sets drawing into it
} Atlas;

struct FontSet {
    FT_Library lib;
    Face faces[MAX_FONTS];
    u32 face_count;
    u32 variant[4]; // face index of each style of the primary font, 0 when missing
    FontMetrics metrics;
    f32 line_factor; // 0: the default
    hb_feature_t features[MAX_FEATURES];
    u32 feature_count;
    hb_buffer_t *hb_buf;

    Map lines; // hash of the text -> CachedLine *
    u32 frame;
    u64 shape_hits, shape_misses;

    Map glyph_index; // (font, bin, glyph id) -> index into glyphs
    Array(AtlasGlyph) glyphs;
    Atlas *atlas;
    u32 generation; // of the atlas the cached glyphs are in
};

// --- faces -------------------------------------------------------------------

static void face_set_size(Face *f, f32 size_px) {
    f->scale = 1.0f;
    if (f->bitmap) {
        // Pick the smallest strike that is at least as large as we need.
        int best = 0;
        f32 best_ppem = 0;
        for (int i = 0; i < f->ft->num_fixed_sizes; i++) {
            f32 ppem = (f32)f->ft->available_sizes[i].y_ppem / 64.0f;
            bool better = best_ppem == 0 || (best_ppem < size_px && ppem > best_ppem) ||
                          (ppem >= size_px && ppem < best_ppem);
            if (better) best = i, best_ppem = ppem;
        }
        FT_Select_Size(f->ft, best);
        f->strike = best;
        if (best_ppem > 0) f->scale = size_px / best_ppem;
    } else {
        FT_Set_Char_Size(f->ft, 0, (FT_F26Dot6)lroundf(size_px * 64.0f), 72, 72);
    }
    hb_ft_font_changed(f->hb);
}

static bool face_load(FontSet *fs, Face *f, const char *path, long index, f32 size_px) {
    if (FT_New_Face(fs->lib, path, index, &f->ft) != 0) return false;
    f->color = FT_HAS_COLOR(f->ft);
    f->bitmap = f->ft->num_fixed_sizes > 0 && (f->color || !FT_IS_SCALABLE(f->ft));
    f->hb = hb_ft_font_create_referenced(f->ft);
    hb_ft_font_set_load_flags(f->hb, FT_LOAD_NO_HINTING | (f->color ? FT_LOAD_COLOR : 0));
    face_set_size(f, size_px);
    return true;
}

static void compute_metrics(FontSet *fs, f32 size_px) {
    FT_Face ft = fs->faces[0].ft;
    f32 ascent = (f32)ft->size->metrics.ascender / 64.0f;
    f32 descent = -(f32)ft->size->metrics.descender / 64.0f;
    FontMetrics m;
    m.size = size_px;
    m.line_height = roundf(size_px * (fs->line_factor > 0 ? fs->line_factor : 1.45f));
    if (m.line_height < ceilf(ascent + descent)) m.line_height = ceilf(ascent + descent);
    m.baseline = roundf((m.line_height - (ascent + descent)) * 0.5f + ascent);
    m.space_width = size_px * 0.6f;
    if (FT_Load_Char(ft, ' ', FT_LOAD_NO_HINTING) == 0)
        m.space_width = (f32)ft->glyph->linearHoriAdvance / 65536.0f;
    fs->metrics = m;
}

static u32 style_of_face(FT_Face ft) {
    return ((ft->style_flags & FT_STYLE_FLAG_BOLD) ? FONT_BOLD : 0) |
           ((ft->style_flags & FT_STYLE_FLAG_ITALIC) ? FONT_ITALIC : 0);
}

static void add_variant(FontSet *fs, const char *path, long index, f32 size_px) {
    if (fs->face_count >= MAX_FONTS) return;
    Face *f = &fs->faces[fs->face_count];
    if (!face_load(fs, f, path, index, size_px)) return;
    u32 style = style_of_face(f->ft);
    // Only a face of the same family, in a style still missing, is kept.
    bool same_family = f->ft->family_name && fs->faces[0].ft->family_name &&
                       !strcmp(f->ft->family_name, fs->faces[0].ft->family_name);
    if (style == FONT_REGULAR || fs->variant[style] || !same_family) {
        hb_font_destroy(f->hb);
        FT_Done_Face(f->ft);
        return;
    }
    fs->variant[style] = fs->face_count++;
}

// Looks for the bold and italic faces of the primary font: in the same
// collection file (Menlo.ttc holds all four) or in sibling files named the
// usual way (DejaVuSansMono-Bold.ttf).
static void load_variants(FontSet *fs, const char *path, f32 size_px) {
    if (strcmp(path, "") == 0 || fs->face_count == 0) return;
    long faces = fs->faces[0].ft->num_faces;
    for (long i = 1; i < faces && i < 16; i++) add_variant(fs, path, i, size_px);
    static const char *const suffixes[] = {"-Bold", "-Italic", "-Oblique", "-BoldItalic",
                                           "-BoldOblique"};
    const char *dot = strrchr(path, '.');
    if (!dot) return;
    // Strip a "-Regular" from the stem, if there is one.
    usize stem = (usize)(dot - path);
    if (stem > 8 && !memcmp(path + stem - 8, "-Regular", 8)) stem -= 8;
    for (usize i = 0; i < ARRAY_LEN(suffixes); i++) {
        char sibling[1024];
        snprintf(sibling, sizeof sibling, "%.*s%s%s", (int)stem, path, suffixes[i], dot);
        add_variant(fs, sibling, 0, size_px);
    }
}

u32 fontset_variants(const FontSet *fs) {
    u32 bits = 0;
    for (u32 i = 1; i < 4; i++)
        if (fs->variant[i]) bits |= 1u << i;
    return bits;
}

// --- caches ------------------------------------------------------------------

static void atlas_reset(FontSet *fs) {
    memset(fs->atlas->pixels, 0, (usize)ATLAS_SIZE * ATLAS_SIZE * 4);
    map_clear(&fs->glyph_index);
    array_clear(&fs->glyphs);
    fs->atlas->shelf_x = fs->atlas->shelf_y = ATLAS_PAD;
    fs->atlas->shelf_h = 0;
    fs->atlas->dirty_y0 = 0;
    fs->atlas->dirty_y1 = ATLAS_SIZE;
    static u32 generations;
    fs->generation = fs->atlas->generation = ++generations;
}

// Another font set sharing the atlas reset it: the cached glyphs are gone.
static void atlas_catch_up(FontSet *fs) {
    if (fs->generation == fs->atlas->generation) return;
    map_clear(&fs->glyph_index);
    array_clear(&fs->glyphs);
    fs->generation = fs->atlas->generation;
}

static void lines_clear(FontSet *fs) {
    usize it = 0;
    u64 key, val;
    while (map_next(&fs->lines, &it, &key, &val)) {
        CachedLine *c = (CachedLine *)(uintptr_t)val;
        free(c->line.glyphs);
        free(c->text);
        free(c);
    }
    map_clear(&fs->lines);
}

FontSet *fontset_new(const char *const *paths, u32 count, f32 size_px) {
    return fontset_new_shared(NULL, paths, count, size_px);
}

FontSet *fontset_new_shared(FontSet *other, const char *const *paths, u32 count, f32 size_px) {
    FontSet *fs = calloc(1, sizeof *fs);
    ASSERT(fs);
    if (FT_Init_FreeType(&fs->lib) != 0) {
        free(fs);
        return NULL;
    }
    const char *primary = "";
    for (u32 i = 0; i < count && fs->face_count < MAX_FONTS; i++) {
        if (face_load(fs, &fs->faces[fs->face_count], paths[i], 0, size_px)) {
            if (fs->face_count == 0) primary = paths[i];
            fs->face_count++;
        }
    }
    if (fs->face_count == 0) {
        FT_Done_FreeType(fs->lib);
        free(fs);
        return NULL;
    }
    load_variants(fs, primary, size_px);
    fs->hb_buf = hb_buffer_create();
    if (other) {
        fs->atlas = other->atlas;
        fs->generation = fs->atlas->generation;
    } else {
        fs->atlas = calloc(1, sizeof *fs->atlas);
        ASSERT(fs->atlas);
        fs->atlas->pixels = malloc((usize)ATLAS_SIZE * ATLAS_SIZE * 4);
        ASSERT(fs->atlas->pixels);
        atlas_reset(fs);
    }
    fs->atlas->users++;
    compute_metrics(fs, size_px);
    return fs;
}

void fontset_free(FontSet *fs) {
    if (!fs) return;
    lines_clear(fs);
    map_free(&fs->lines);
    map_free(&fs->glyph_index);
    array_free(&fs->glyphs);
    if (--fs->atlas->users == 0) {
        free(fs->atlas->pixels);
        free(fs->atlas);
    }
    hb_buffer_destroy(fs->hb_buf);
    for (u32 i = 0; i < fs->face_count; i++) {
        hb_font_destroy(fs->faces[i].hb);
        FT_Done_Face(fs->faces[i].ft);
    }
    FT_Done_FreeType(fs->lib);
    free(fs);
}

void fontset_set_size(FontSet *fs, f32 size_px) {
    for (u32 i = 0; i < fs->face_count; i++) face_set_size(&fs->faces[i], size_px);
    compute_metrics(fs, size_px);
    lines_clear(fs);
    atlas_reset(fs);
}

void fontset_set_line_height(FontSet *fs, f32 factor) {
    factor = factor > 0 ? CLAMP(factor, 1.0f, 3.0f) : 0;
    if (factor == fs->line_factor) return;
    fs->line_factor = factor;
    compute_metrics(fs, fs->metrics.size);
}

void fontset_set_features(FontSet *fs, const char *features) {
    hb_feature_t next[MAX_FEATURES];
    u32 count = 0;
    for (const char *p = features ? features : ""; *p && count < MAX_FEATURES;) {
        while (*p == ',' || *p == ' ') p++;
        const char *end = p;
        while (*end && *end != ',') end++;
        if (end > p && hb_feature_from_string(p, (int)(end - p), &next[count])) count++;
        p = end;
    }
    if (count == fs->feature_count && !memcmp(next, fs->features, count * sizeof next[0])) return;
    memcpy(fs->features, next, count * sizeof next[0]);
    fs->feature_count = count;
    lines_clear(fs);
}

FontMetrics fontset_metrics(const FontSet *fs) {
    return fs->metrics;
}

u32 fontset_font_count(const FontSet *fs) {
    return fs->face_count;
}

void fontset_begin_frame(FontSet *fs) {
    fs->frame++;
    if (fs->frame % CACHE_MAX_AGE != 0) return;
    // Sweep lines that have not been drawn for a while.
    Array(u64) stale = {0};
    usize it = 0;
    u64 key, val;
    while (map_next(&fs->lines, &it, &key, &val)) {
        CachedLine *c = (CachedLine *)(uintptr_t)val;
        if (fs->frame - c->last_used > CACHE_MAX_AGE) {
            free(c->line.glyphs);
            free(c->text);
            free(c);
            array_push(&stale, key);
        }
    }
    for (usize i = 0; i < stale.len; i++) map_remove(&fs->lines, stale.items[i]);
    array_free(&stale);
}

// --- shaping -----------------------------------------------------------------

static bool is_default_ignorable(u32 cp) {
    return cp == 0x200D || cp == 0x200C || (cp >= 0xFE00 && cp <= 0xFE0F) ||
           (cp >= 0xE0100 && cp <= 0xE01EF) || (cp >= 0xE0020 && cp <= 0xE007F);
}

static bool face_covers(const Face *f, Str cluster) {
    const u8 *p = (const u8 *)cluster.ptr;
    for (usize i = 0; i < cluster.len;) {
        u32 cp;
        i += utf8_decode(p + i, cluster.len - i, &cp, NULL);
        if (is_default_ignorable(cp)) continue;
        if (FT_Get_Char_Index(f->ft, cp) == 0) return false;
    }
    return true;
}

// Picks the font for one grapheme cluster: the first that has every code
// point, with color fonts first when the cluster asks for emoji presentation.
static u32 pick_font(const FontSet *fs, Str cluster, u32 style) {
    // A styled variant of the primary font, when it has the characters.
    u32 styled = style < 4 ? fs->variant[style] : 0;
    if (styled && (cluster.len == 1 || face_covers(&fs->faces[styled], cluster))) return styled;
    if (cluster.len == 1) return 0; // ASCII: always the primary font
    bool wants_emoji = str_find(cluster, S("\xEF\xB8\x8F")) != STR_NPOS; // U+FE0F
    if (wants_emoji) {
        for (u32 i = 0; i < fs->face_count; i++)
            if (fs->faces[i].color && face_covers(&fs->faces[i], cluster)) return i;
    }
    for (u32 i = 0; i < fs->face_count; i++) {
        // Variants are only used when asked for.
        if (i != 0 && (i == fs->variant[1] || i == fs->variant[2] || i == fs->variant[3])) continue;
        if (face_covers(&fs->faces[i], cluster)) return i;
    }
    // Nobody has the whole cluster: settle for whoever has its first code point.
    u32 first;
    utf8_decode((const u8 *)cluster.ptr, cluster.len, &first, NULL);
    for (u32 i = 0; i < fs->face_count; i++)
        if (FT_Get_Char_Index(fs->faces[i].ft, first) != 0) return i;
    return 0;
}

typedef Array(ShapedGlyph) GlyphArray;

static void shape_run(FontSet *fs, u32 font, Str text, usize start, usize end, GlyphArray *out,
                      f32 *pen) {
    Face *f = &fs->faces[font];
    hb_buffer_reset(fs->hb_buf);
    hb_buffer_add_utf8(fs->hb_buf, text.ptr, (int)text.len, (unsigned)start, (int)(end - start));
    hb_buffer_guess_segment_properties(fs->hb_buf);
    hb_shape(f->hb, fs->hb_buf, fs->feature_count ? fs->features : NULL, fs->feature_count);
    unsigned count = 0;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(fs->hb_buf, &count);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(fs->hb_buf, &count);
    f32 unit = f->scale / 64.0f;
    for (unsigned i = 0; i < count; i++) {
        ShapedGlyph g;
        g.glyph_id = info[i].codepoint;
        g.font = font;
        g.cluster = info[i].cluster;
        g.x = *pen + (f32)pos[i].x_offset * unit;
        g.y = -(f32)pos[i].y_offset * unit;
        g.advance = (f32)pos[i].x_advance * unit;
        array_push(out, g);
        *pen += g.advance;
    }
}

static void shape_text(FontSet *fs, Str text, u32 style, ShapedLine *line) {
    GlyphArray glyphs = {0};
    f32 pen = 0;
    usize run_start = 0, off = 0;
    u32 run_font = 0;
    bool have_run = false;
    while (off < text.len) {
        usize next = grapheme_next(text, off);
        u32 font = pick_font(fs, str_sub(text, off, next), style);
        if (have_run && font != run_font) {
            shape_run(fs, run_font, text, run_start, off, &glyphs, &pen);
            run_start = off;
        }
        run_font = font;
        have_run = true;
        off = next;
    }
    if (have_run) shape_run(fs, run_font, text, run_start, text.len, &glyphs, &pen);
    line->glyphs = glyphs.items;
    line->count = (u32)glyphs.len;
    line->width = pen;
}

const ShapedLine *fontset_shape(FontSet *fs, Str text) {
    return fontset_shape_styled(fs, text, FONT_REGULAR);
}

const ShapedLine *fontset_shape_styled(FontSet *fs, Str text, u32 style) {
    if (style > 3 || !fs->variant[style]) style = FONT_REGULAR;
    u64 key = hash_u64(str_hash(text) + style);
    u64 val;
    CachedLine *c = NULL;
    if (map_get(&fs->lines, key, &val)) {
        c = (CachedLine *)(uintptr_t)val;
        if (c->style == style && c->text_len == text.len &&
            memcmp(c->text, text.ptr, text.len) == 0) {
            c->last_used = fs->frame;
            fs->shape_hits++;
            return &c->line;
        }
        // Hash collision: the newcomer takes the slot.
        free(c->line.glyphs);
        free(c->text);
    } else {
        c = malloc(sizeof *c);
        ASSERT(c);
        map_put(&fs->lines, key, (u64)(uintptr_t)c);
    }
    fs->shape_misses++;
    c->text = malloc(text.len + 1);
    ASSERT(c->text);
    memcpy(c->text, text.ptr, text.len);
    c->text_len = text.len;
    c->last_used = fs->frame;
    c->style = style;
    shape_text(fs, text, style, &c->line);
    return &c->line;
}

// --- rasterisation ---------------------------------------------------------------

// Reserves a w x h region; false when the atlas is full.
static bool atlas_alloc(FontSet *fs, int w, int h, int *x, int *y) {
    if (w + 2 * ATLAS_PAD > ATLAS_SIZE || h + 2 * ATLAS_PAD > ATLAS_SIZE) return false;
    if (fs->atlas->shelf_x + w + ATLAS_PAD > ATLAS_SIZE) {
        fs->atlas->shelf_y += fs->atlas->shelf_h + ATLAS_PAD;
        fs->atlas->shelf_x = ATLAS_PAD;
        fs->atlas->shelf_h = 0;
    }
    if (fs->atlas->shelf_y + h + ATLAS_PAD > ATLAS_SIZE) return false;
    *x = fs->atlas->shelf_x;
    *y = fs->atlas->shelf_y;
    fs->atlas->shelf_x += w + ATLAS_PAD;
    fs->atlas->shelf_h = MAX(fs->atlas->shelf_h, h);
    fs->atlas->dirty_y0 = MIN(fs->atlas->dirty_y0, *y);
    fs->atlas->dirty_y1 = MAX(fs->atlas->dirty_y1, *y + h);
    return true;
}

// Converts a FreeType bitmap to premultiplied RGBA, scaling color bitmaps
// from their strike size down to the requested size with a box filter.
static u8 *bitmap_to_rgba(const FT_Bitmap *bm, f32 scale, int *out_w, int *out_h) {
    int sw = (int)bm->width, sh = (int)bm->rows;
    if (sw == 0 || sh == 0) return NULL;
    if (bm->pixel_mode != FT_PIXEL_MODE_BGRA) scale = 1.0f;
    int dw = MAX(1, (int)lroundf((f32)sw * scale));
    int dh = MAX(1, (int)lroundf((f32)sh * scale));
    u8 *out = malloc((usize)dw * (usize)dh * 4);
    ASSERT(out);
    for (int y = 0; y < dh; y++) {
        for (int x = 0; x < dw; x++) {
            u8 *d = out + ((usize)y * (usize)dw + (usize)x) * 4;
            if (bm->pixel_mode == FT_PIXEL_MODE_GRAY) {
                u8 a = bm->buffer[y * bm->pitch + x];
                d[0] = d[1] = d[2] = d[3] = a;
            } else if (bm->pixel_mode == FT_PIXEL_MODE_MONO) {
                u8 bit = bm->buffer[y * bm->pitch + (x >> 3)] & (0x80 >> (x & 7));
                d[0] = d[1] = d[2] = d[3] = bit ? 255 : 0;
            } else if (bm->pixel_mode == FT_PIXEL_MODE_BGRA) {
                int x0 = x * sw / dw, x1 = MAX(x0 + 1, (x + 1) * sw / dw);
                int y0 = y * sh / dh, y1 = MAX(y0 + 1, (y + 1) * sh / dh);
                u32 sum[4] = {0}, n = 0;
                for (int sy = y0; sy < y1 && sy < sh; sy++) {
                    for (int sx = x0; sx < x1 && sx < sw; sx++) {
                        const u8 *s = bm->buffer + sy * bm->pitch + sx * 4;
                        sum[0] += s[2], sum[1] += s[1], sum[2] += s[0], sum[3] += s[3];
                        n++;
                    }
                }
                for (int k = 0; k < 4; k++) d[k] = (u8)(n ? sum[k] / n : 0);
            } else {
                d[0] = d[1] = d[2] = d[3] = 0;
            }
        }
    }
    *out_w = dw;
    *out_h = dh;
    return out;
}

static u64 glyph_key(u32 font, u32 glyph_id, u32 bin) {
    return ((u64)font << 40) | ((u64)bin << 32) | glyph_id;
}

AtlasGlyph fontset_glyph(FontSet *fs, u32 font, u32 glyph_id, u32 bin) {
    AtlasGlyph g = {0};
    if (font >= fs->face_count) return g;
    atlas_catch_up(fs);
    Face *f = &fs->faces[font];
    if (f->bitmap) bin = 0; // bitmap strikes are not repositioned
    u64 key = glyph_key(font, glyph_id, bin), idx;
    if (map_get(&fs->glyph_index, key, &idx)) return fs->glyphs.items[idx];

    FT_Int32 flags = FT_LOAD_NO_HINTING | (f->color ? FT_LOAD_COLOR : FT_LOAD_NO_BITMAP);
    u8 *pixels = NULL;
    int w = 0, h = 0;
    bool loaded = FT_Load_Glyph(f->ft, glyph_id, flags) == 0;
    f32 scale = f->scale;
    bool other_strike = false;
    if (loaded && f->bitmap && f->ft->glyph->bitmap.width == 0) {
        // Some strikes of Apple Color Emoji only reference another glyph's
        // image, which FreeType does not follow. Borrow the bitmap from the
        // nearest strike that has one.
        f32 best_ppem = 0;
        int best = -1;
        for (int i = 0; i < f->ft->num_fixed_sizes; i++) {
            if (i == f->strike || FT_Select_Size(f->ft, i) != 0) continue;
            if (FT_Load_Glyph(f->ft, glyph_id, flags) != 0 || f->ft->glyph->bitmap.width == 0)
                continue;
            f32 ppem = (f32)f->ft->available_sizes[i].y_ppem / 64.0f;
            bool better = best < 0 || (best_ppem < fs->metrics.size && ppem > best_ppem) ||
                          (ppem >= fs->metrics.size && ppem < best_ppem);
            if (better) best = i, best_ppem = ppem;
        }
        loaded = best >= 0 && FT_Select_Size(f->ft, best) == 0 &&
                 FT_Load_Glyph(f->ft, glyph_id, flags) == 0;
        if (loaded) scale = fs->metrics.size / best_ppem;
        other_strike = true;
    }
    if (loaded) {
        FT_GlyphSlot slot = f->ft->glyph;
        bool ok = true;
        if (slot->format == FT_GLYPH_FORMAT_OUTLINE) {
            // Shift the outline by the subpixel offset before rasterising, so
            // glyphs are sharp wherever the pen lands.
            FT_Outline_Translate(&slot->outline, (FT_Pos)(bin * (64 / FONT_SUBPIXEL_BINS)), 0);
            ok = FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL) == 0;
        } else if (slot->format != FT_GLYPH_FORMAT_BITMAP) {
            ok = FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL) == 0;
        }
        if (ok) {
            pixels = bitmap_to_rgba(&slot->bitmap, scale, &w, &h);
            f32 s = slot->bitmap.pixel_mode == FT_PIXEL_MODE_BGRA ? scale : 1.0f;
            g.left = (i16)lroundf((f32)slot->bitmap_left * s);
            g.top = (i16)lroundf((f32)slot->bitmap_top * s);
            g.color = slot->bitmap.pixel_mode == FT_PIXEL_MODE_BGRA;
        }
    }
    if (other_strike) FT_Select_Size(f->ft, f->strike); // shaping keeps using this one
    if (pixels) {
        int x, y;
        if (!atlas_alloc(fs, w, h, &x, &y)) {
            atlas_reset(fs); // full: start over, the caller redraws
            if (!atlas_alloc(fs, w, h, &x, &y)) w = h = 0;
        }
        for (int row = 0; row < h; row++)
            memcpy(fs->atlas->pixels + ((usize)(y + row) * ATLAS_SIZE + (usize)x) * 4,
                   pixels + (usize)row * (usize)w * 4, (usize)w * 4);
        if (w && h) g.x = (u16)x, g.y = (u16)y, g.w = (u16)w, g.h = (u16)h;
        free(pixels);
    }
    array_push(&fs->glyphs, g);
    map_put(&fs->glyph_index, key, fs->glyphs.len - 1);
    return g;
}

AtlasGlyph fontset_add_image(FontSet *fs, const u8 *rgba, int w, int h) {
    int x = 0, y = 0;
    if (!atlas_alloc(fs, w, h, &x, &y)) {
        atlas_reset(fs);
        if (!atlas_alloc(fs, w, h, &x, &y)) return (AtlasGlyph){0};
    }
    for (int row = 0; row < h; row++)
        memcpy(fs->atlas->pixels + ((usize)(y + row) * ATLAS_SIZE + (usize)x) * 4,
               rgba + (usize)row * (usize)w * 4, (usize)w * 4);
    return (AtlasGlyph){.x = (u16)x, .y = (u16)y, .w = (u16)w, .h = (u16)h, .color = true};
}

const u8 *fontset_atlas(const FontSet *fs, int *width, int *height, int *y0, int *y1) {
    *width = *height = ATLAS_SIZE;
    *y0 = fs->atlas->dirty_y0;
    *y1 = fs->atlas->dirty_y1;
    return fs->atlas->pixels;
}

void fontset_atlas_clean(FontSet *fs) {
    fs->atlas->dirty_y0 = ATLAS_SIZE;
    fs->atlas->dirty_y1 = 0;
}

u32 fontset_atlas_generation(const FontSet *fs) {
    return fs->atlas->generation;
}

FontStats fontset_stats(const FontSet *fs) {
    return (FontStats){(u32)fs->glyphs.len, (u32)fs->lines.len, fs->shape_hits, fs->shape_misses};
}

// --- finding a font by name ----------------------------------------------------

// Lower case, letters and digits only: "JetBrains Mono" and "JetBrainsMono-Regular" meet.
static void squash(const char *in, usize len, char *out, usize cap) {
    usize n = 0;
    for (usize i = 0; i < len && in[i] && n + 1 < cap; i++) {
        char c = in[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[n++] = c;
    }
    out[n] = 0;
}

static bool is_font_file(const char *name) {
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".ttf") || !strcasecmp(dot, ".otf") ||
                   !strcasecmp(dot, ".ttc") || !strcasecmp(dot, ".otc"));
}

typedef struct FontSearch {
    char want[128];
    char best[1024];
    int best_rank; // lower is better; 0 when nothing yet
    FT_Library lib;
    bool by_family; // second pass: open the files and read their family
    u32 visited;
} FontSearch;

// How well a file's stem matches: 1 exact, 2 "-Regular", 3 another style of the family.
static int stem_rank(const char *want, const char *stem) {
    usize n = strlen(want);
    if (strncmp(stem, want, n) != 0) return 0;
    const char *rest = stem + n;
    if (!*rest) return 1;
    if (!strcmp(rest, "regular") || !strcmp(rest, "book") || !strcmp(rest, "normal")) return 2;
    if (!strcmp(rest, "medium") || !strcmp(rest, "nerdfont") || !strcmp(rest, "nerdfontregular") ||
        !strcmp(rest, "nerdfontmonoregular") || !strcmp(rest, "nfmregular"))
        return 3;
    // A longer family that only starts the same ("Mono" in "JetBrainsMonoNL"):
    // styles are words like bold or italic; anything else is a weaker match.
    if (strstr(rest, "bold") || strstr(rest, "italic") || strstr(rest, "light") ||
        strstr(rest, "thin") || strstr(rest, "black") || strstr(rest, "oblique") ||
        strstr(rest, "semi") || strstr(rest, "extra"))
        return 0;
    return 5;
}

static void consider(FontSearch *s, const char *path, int rank) {
    if (rank && (!s->best_rank || rank < s->best_rank)) {
        s->best_rank = rank;
        snprintf(s->best, sizeof s->best, "%s", path);
    }
}

static void search_dir(FontSearch *s, const char *dir, int depth) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && s->visited < 20000 && s->best_rank != 1) {
        if (e->d_name[0] == '.') continue;
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st) != 0) continue;
        s->visited++;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 4) search_dir(s, path, depth + 1);
            continue;
        }
        if (!is_font_file(e->d_name)) continue;
        if (!s->by_family) {
            char stem[256];
            const char *dot = strrchr(e->d_name, '.');
            squash(e->d_name, (usize)(dot - e->d_name), stem, sizeof stem);
            consider(s, path, stem_rank(s->want, stem));
            continue;
        }
        FT_Face face;
        if (FT_New_Face(s->lib, path, 0, &face) != 0) continue;
        char family[256];
        squash(face->family_name ? face->family_name : "", 255, family, sizeof family);
        bool regular = !(face->style_flags & (FT_STYLE_FLAG_BOLD | FT_STYLE_FLAG_ITALIC));
        if (!strcmp(family, s->want)) consider(s, path, regular ? 2 : 4);
        FT_Done_Face(face);
    }
    closedir(d);
}

bool font_find(const char *name, char *out, usize cap) {
    if (!name || !*name) return false;
    if (strchr(name, '/')) {
        snprintf(out, cap, "%s", name);
        return true;
    }
    FontSearch *s = calloc(1, sizeof *s);
    ASSERT(s);
    squash(name, strlen(name), s->want, sizeof s->want);
    if (!s->want[0]) {
        free(s);
        return false;
    }
    const char *home = getenv("HOME");
    char dirs[8][512];
    u32 n = 0;
#ifdef __APPLE__
    if (home) snprintf(dirs[n++], sizeof dirs[0], "%s/Library/Fonts", home);
    snprintf(dirs[n++], sizeof dirs[0], "/Library/Fonts");
    snprintf(dirs[n++], sizeof dirs[0], "/System/Library/Fonts");
#else
    if (home) snprintf(dirs[n++], sizeof dirs[0], "%s/.local/share/fonts", home);
    if (home) snprintf(dirs[n++], sizeof dirs[0], "%s/.fonts", home);
    snprintf(dirs[n++], sizeof dirs[0], "/usr/local/share/fonts");
    snprintf(dirs[n++], sizeof dirs[0], "/usr/share/fonts");
#endif
    // By file name first, which is quick; then by the family the files declare.
    for (u32 i = 0; i < n && s->best_rank != 1; i++) search_dir(s, dirs[i], 0);
    if (!s->best_rank || s->best_rank > 3) {
        if (FT_Init_FreeType(&s->lib) == 0) {
            int before = s->best_rank;
            s->by_family = true;
            s->visited = 0;
            for (u32 i = 0; i < n && s->best_rank != 2; i++) search_dir(s, dirs[i], 0);
            FT_Done_FreeType(s->lib);
            UNUSED(before);
        }
    }
    bool found = s->best_rank != 0;
    if (found) snprintf(out, cap, "%s", s->best);
    free(s);
    return found;
}
