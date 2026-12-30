// display/minimap: which rows the minimap shows and what a click in it means. The minimap is
// a strip with one thin line for each row of the text; when the text has more rows than the
// strip has lines, the strip shows a window of them that moves with the scrolling, so that
// its first line is the first row at the top of the text and its last line the last row at
// the bottom. Pure arithmetic; the view draws it (app/editor_view.c).
#ifndef WYE_DISPLAY_MINIMAP_H
#define WYE_DISPLAY_MINIMAP_H

#include "base/base.h"

// The first row the strip shows, when the text has `rows` rows, `fit` of them fit in the
// strip, and the view is scrolled `scrolled` of the way down (0 at the top, 1 at the bottom;
// anything else is taken as the nearer of the two).
u32 minimap_first_row(u32 rows, u32 fit, f64 scrolled);

// The row under a point `y` pixels below the top of the strip, whose lines are `line_h`
// pixels high and start at row `first`: the last row for a point below them all, the first
// for one above. 0 for a text without rows.
u32 minimap_row_at(u32 first, u32 rows, f32 y, f32 line_h);

// The row the view should have at its top so that `row` is in the middle of the `visible`
// rows it shows, without going past either end of the text.
u32 minimap_top_for(u32 row, u32 visible, u32 rows);

// How far down the text is scrolled (0 to 1) once the band over the rows on screen, taken when
// it was scrolled `from`, was dragged `dy` pixels (up when negative). `travel` is how many
// pixels the band moves between the top and the bottom of the text; without any, nothing moves.
// Reckoned from where the drag began, so the band stays under the pointer although the strip's
// window of a long text moves meanwhile.
f64 minimap_dragged(f64 from, f32 dy, f32 travel);

#endif
