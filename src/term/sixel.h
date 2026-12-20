// term/sixel: the decoder of sixel pictures, the data of a DCS q sequence. Pure: bytes in,
// pixels out. The terminal (term.c) lays the result over its cells.
#ifndef WYE_SIXEL_H
#define WYE_SIXEL_H

#include "base/base.h"
#include "base/str.h"

// Pictures beyond this side are cut there.
#define SIXEL_MAX_SIDE 4096u

// Decodes the data after "q" (raster attributes, colors, sixels, repeats, "$" and "-").
// `transparent` is the sequence's second parameter being 1: pixels no sixel sets stay
// transparent; otherwise they take color register 0. Returns malloc'd RGBA with premultiplied
// alpha, top row first, or NULL when the data draws nothing.
u8 *sixel_decode(Str data, bool transparent, u32 *width, u32 *height);

#endif
