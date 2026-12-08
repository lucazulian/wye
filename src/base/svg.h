// base/svg: draws the icons Wye ships. Not an SVG renderer: it knows <path>
// elements in a square view box, all filled, or all stroked with round ends
// when the file says fill="none".
#ifndef WYE_SVG_H
#define WYE_SVG_H

#include "base/base.h"
#include "base/str.h"

// Writes size x size bytes of coverage (0 to 255), top row first.
void svg_render(Str svg, int size, u8 *coverage);

#endif
