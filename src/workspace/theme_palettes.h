// workspace/theme_palettes: the built-in themes beyond wye-dark and wye-light.
//
// Each is written as a short palette (a background, a surface, a text color, an accent and
// seven hues) and spread over every color of a theme by one mapping, so that all of them color
// the interface in the same way. The palettes follow those of tuicr's themes (Catppuccin,
// Gruvbox, Nord, Tokyo Night...). theme_builtin in config.c is the way in; this file only knows
// the palettes.
#ifndef WYE_THEME_PALETTES_H
#define WYE_THEME_PALETTES_H

#include "base/base.h"
#include "base/str.h"

// Fills colors (THEME_COLOR_COUNT entries, 0xRRGGBBAA) for the palette named name, every color
// but the derived ones. False for a name that is not a palette.
bool theme_palette_colors(Str name, u32 *colors);
// The name of the index-th palette, NULL past the last.
const char *theme_palette_name(u32 index);

#endif
