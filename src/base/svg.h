// base/svg: draws icons in one color. Not an SVG renderer: it knows the
// shapes (<path>, <rect>, <circle>, <ellipse>, <line>, <polyline>,
// <polygon>) inside <svg> and <g>, their fill, stroke, stroke-width,
// fill-rule, opacity and display, as attributes or in style="...", inherited
// from the groups around them, and the viewBox (or width and height). A color
// only says whether something is drawn: "none" is not, anything else is, and
// the caller tints the coverage. Strokes have round ends and joins. What is in
// <defs>, <clipPath>, <mask>, <title>... is not drawn.
//
// The icons Wye ships are written for this. Icons from elsewhere (icon themes)
// go through svg_check first, which refuses what would not be drawn as written.
#ifndef WYE_SVG_H
#define WYE_SVG_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

// The largest SVG svg_check accepts, in bytes.
#define SVG_MAX_BYTES (32 * 1024)

// Writes size x size bytes of coverage (0 to 255), top row first. The view box
// is scaled to fit and centred. Anything is accepted: what cannot be read is
// left out, and very detailed drawings are cut short.
void svg_render(Str svg, int size, u8 *coverage);

// True when svg_render draws the file as written: at most SVG_MAX_BYTES, an
// <svg> with a usable view box, no images, text, <use>, scripts, styles or
// transforms, path data that reads to the end, not too detailed, and something
// drawn. Otherwise false, with the reason in `error` (allocated in `arena`).
bool svg_check(Str svg, Arena *arena, Str *error);

#endif
