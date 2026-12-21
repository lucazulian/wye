// base/css_color: the colors written in a stylesheet, found in its text so that an editor can
// show each one beside its value. Understood: "#rgb", "#rgba", "#rrggbb", "#rrggbbaa",
// rgb() and rgba(), hsl() and hsla(), with commas or blanks between the parts, percentages,
// and an opacity after a comma or a slash. Not understood: color names, the other color
// functions (hwb, lab, oklch, color-mix...), variables, and anything computed.
//
// A color can also be written back in the notation it was found in, and moved through hue,
// saturation and value, for a color picker.
//
// The text is whatever a file holds: nothing here trusts it.
#ifndef WYE_BASE_CSS_COLOR_H
#define WYE_BASE_CSS_COLOR_H

#include "base/str.h"

typedef enum CssColorForm { CSS_COLOR_HEX, CSS_COLOR_RGB, CSS_COLOR_HSL } CssColorForm;

typedef struct CssColor {
    u32 start, len; // where it is written, in bytes of the text searched
    u8 r, g, b, a;  // a: 255 is opaque
    u8 form;        // CssColorForm: how it was written
    bool commas;    // a function's parts were separated by commas, not by blanks alone
} CssColor;

// The color written at the very start of `text`: how many bytes it takes, with its value in
// *out, or 0 when what is there is not a color.
usize css_color_parse(Str text, CssColor *out);

// The colors in `text`, in its order: at most `cap` are written, and the count is returned.
// One written with # counts only after a colon on its line, which is where a value is: in
// "#fab { color: #fab }" the first is a selector. A color is never part of a longer word.
u32 css_colors_find(Str text, CssColor *out, u32 cap);

// The color written around byte `at` of `text`, wherever it is (no colon needed): one that
// holds `at` or ends there. Its start and length in *out; false when there is none.
bool css_color_at(Str text, usize at, CssColor *out);

// The color written in its own notation: hex as #rrggbb, with aa when it is not opaque; rgb()
// and hsl() with commas or blanks as it had, rgba() and hsla() when it is not opaque (with
// commas) or "/ opacity" (with blanks). Returns the length written, cut to cap - 1 bytes and
// ended with a NUL.
usize css_color_write(CssColor c, char *out, usize cap);

// Hue in degrees [0, 360), saturation and value in [0, 1].
void css_color_to_hsv(CssColor c, f32 *h, f32 *s, f32 *v);
// The color of a hue, saturation and value (out of range: clamped), keeping c's opacity and
// notation.
CssColor css_color_from_hsv(CssColor c, f32 h, f32 s, f32 v);

#endif
