// base/css_color: the colors written in a stylesheet, found in its text so that an editor can
// show each one beside its value. Understood: "#rgb", "#rgba", "#rrggbb", "#rrggbbaa",
// rgb() and rgba(), hsl() and hsla(), with commas or blanks between the parts, percentages,
// and an opacity after a comma or a slash. Not understood: color names, the other color
// functions (hwb, lab, oklch, color-mix...), variables, and anything computed.
//
// The text is whatever a file holds: nothing here trusts it.
#ifndef WYE_BASE_CSS_COLOR_H
#define WYE_BASE_CSS_COLOR_H

#include "base/str.h"

typedef struct CssColor {
    u32 start, len; // where it is written, in bytes of the text searched
    u8 r, g, b, a;  // a: 255 is opaque
} CssColor;

// The color written at the very start of `text`: how many bytes it takes, with its value in
// *out, or 0 when what is there is not a color.
usize css_color_parse(Str text, CssColor *out);

// The colors in `text`, in its order: at most `cap` are written, and the count is returned.
// One written with # counts only after a colon on its line, which is where a value is: in
// "#fab { color: #fab }" the first is a selector. A color is never part of a longer word.
u32 css_colors_find(Str text, CssColor *out, u32 cap);

#endif
