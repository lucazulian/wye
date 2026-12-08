// gfx/font: fonts, shaping and the glyph atlas.
//
// A FontSet is a primary font plus fallbacks at one pixel size. It turns a
// line of text into positioned glyphs (HarfBuzz, cached per line) and
// rasterises glyphs on demand (FreeType) into an RGBA atlas image that the
// renderer uploads. This file knows nothing about OpenGL.
#ifndef WYE_FONT_H
#define WYE_FONT_H

#include "base/base.h"
#include "base/str.h"

#define FONT_SUBPIXEL_BINS 4

// Variants of the primary font. Text asked for in a variant the font does not
// have is drawn in the regular face.
enum { FONT_REGULAR = 0, FONT_BOLD = 1, FONT_ITALIC = 2, FONT_BOLD_ITALIC = 3 };

typedef struct FontMetrics {
    f32 size;        // pixels per em
    f32 line_height; // distance between baselines, whole pixels
    f32 baseline;    // from the top of the line box to the baseline, whole pixels
    f32 space_width; // advance of ' ' in the primary font
} FontMetrics;

typedef struct ShapedGlyph {
    u32 glyph_id;
    u32 font;    // index into the set
    u32 cluster; // byte offset in the line of the text this glyph came from
    f32 x, y;    // pen position relative to the line origin on the baseline
    f32 advance;
} ShapedGlyph;

typedef struct ShapedLine {
    ShapedGlyph *glyphs;
    u32 count;
    f32 width;
} ShapedLine;

// Where a rasterised glyph lives in the atlas.
typedef struct AtlasGlyph {
    u16 x, y, w, h; // texels; w == 0 for glyphs with no pixels (spaces)
    i16 left, top;  // offset from the pen to the top-left of the bitmap (top is upwards)
    bool color;     // has its own colors (emoji)
} AtlasGlyph;

typedef struct FontSet FontSet;

// Paths in priority order; files that cannot be loaded are skipped. Returns
// NULL when none could be.
FontSet *fontset_new(const char *const *paths, u32 count, f32 size_px);
// The same, drawing into the atlas of another set, so that text in several
// fonts and sizes can be mixed on screen.
FontSet *fontset_new_shared(FontSet *other, const char *const *paths, u32 count, f32 size_px);
void fontset_free(FontSet *fs);
// Changes the size and drops every cache.
void fontset_set_size(FontSet *fs, f32 size_px);
// Distance between baselines as a multiple of the size (0: the default, 1.45);
// takes effect at once.
void fontset_set_line_height(FontSet *fs, f32 factor);
// OpenType features for shaping, HarfBuzz's syntax separated by commas:
// "calt=0,liga=0" turns ligatures off, "ss01" turns a stylistic set on.
// Unknown names are skipped. "" restores the font's defaults.
void fontset_set_features(FontSet *fs, const char *features);

// Finds an installed font by family name ("JetBrains Mono"), in its regular
// style when there is one, among the usual font folders of the system and the
// person's. A name with a '/' is a path and is returned as it is. False when
// nothing matches.
bool font_find(const char *name, char *out, usize cap);
FontMetrics fontset_metrics(const FontSet *fs);
u32 fontset_font_count(const FontSet *fs);

// Call once per frame: ages the shaping cache.
void fontset_begin_frame(FontSet *fs);
// Shapes one line (no newlines; must be valid UTF-8). The result is cached
// and stays valid until the next fontset_begin_frame or fontset_set_size.
const ShapedLine *fontset_shape(FontSet *fs, Str text);
// The same in a variant of the primary font (FONT_BOLD, ...).
const ShapedLine *fontset_shape_styled(FontSet *fs, Str text, u32 style);
// Which of the three variants were found beside the primary font: bit n is
// set for style n.
u32 fontset_variants(const FontSet *fs);
// Rasterises (or finds) a glyph at a horizontal subpixel offset of
// bin / FONT_SUBPIXEL_BINS pixels.
AtlasGlyph fontset_glyph(FontSet *fs, u32 font, u32 glyph_id, u32 bin);

// Puts an image (RGBA, premultiplied alpha) in the atlas, to be drawn like a
// glyph. It is gone when the generation changes.
AtlasGlyph fontset_add_image(FontSet *fs, const u8 *rgba, int w, int h);

// The atlas image: RGBA, premultiplied alpha. *y0..*y1 are the rows changed
// since the last fontset_atlas_clean. The generation changes when the atlas
// was reset because it filled up: glyphs fetched before that are stale.
const u8 *fontset_atlas(const FontSet *fs, int *width, int *height, int *y0, int *y1);
void fontset_atlas_clean(FontSet *fs);
u32 fontset_atlas_generation(const FontSet *fs);

typedef struct FontStats {
    u32 glyphs_cached;
    u32 lines_cached;
    u64 shape_hits, shape_misses;
} FontStats;
FontStats fontset_stats(const FontSet *fs);

#endif
