// base/png: a PNG decoder. Every color type and bit depth, with transparency
// and interlacing; color profiles and gamma are ignored.
#ifndef WYE_PNG_H
#define WYE_PNG_H

#include "base/base.h"
#include "base/str.h"

// Images beyond this are refused rather than exhausting memory.
#define PNG_MAX_PIXELS (200u * 1000 * 1000)
#define PNG_MAX_SIDE 16384

bool png_is(Str data);
// Returns malloc'd RGBA pixels with premultiplied alpha, top row first, or
// NULL when the data is not a complete, valid image.
u8 *png_decode(Str data, int *width, int *height);

#endif
