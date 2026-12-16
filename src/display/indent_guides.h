// display/indent_guides: where the thin lines that show the levels of indentation go. Pure
// arithmetic on the rows a view shows; the view measures the rows and draws the lines.
#ifndef WYE_DISPLAY_INDENT_GUIDES_H
#define WYE_DISPLAY_INDENT_GUIDES_H

#include "base/base.h"

// For n rows in the order they are shown, indent[i] is the columns of blanks a row starts
// with and blank[i] says it holds nothing else. extent[i] becomes how far the guides of the
// row reach, in columns: a row with text has them up to its own indentation; a blank row
// continues those of its neighbours, as far as the less indented of the nearest rows with
// text above and below it (of the one there is, at the top or the bottom of what is shown).
void indent_guide_extents(const u32 *indent, const bool *blank, u32 n, u32 *extent);

// How many guides a row has: one at column 0 and one every `step` columns, before `extent`.
// None for a row that is not indented, or a step of 0.
u32 indent_guide_count(u32 extent, u32 step);

#endif
