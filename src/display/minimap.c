#include "display/minimap.h"

u32 minimap_first_row(u32 rows, u32 fit, f64 scrolled) {
    if (rows <= fit) return 0; // mutate: ignore: as many rows as fit start at 0 either way
    // Also what is not a number. mutate: ignore: at 0 and at 1 both ways give the same.
    f64 at = scrolled > 0 ? (scrolled < 1 ? scrolled : 1) : 0; // mutate: ignore
    return (u32)((f64)(rows - fit) * at + 0.5);
}

u32 minimap_row_at(u32 first, u32 rows, f32 y, f32 line_h) {
    if (!rows) return 0;
    if (first >= rows) first = rows - 1;
    if (!(y > 0) || !(line_h > 0)) return first; // mutate: ignore: y = 0 gives first too
    f64 down = (f64)y / (f64)line_h;
    if (down >= (f64)(rows - first)) return rows - 1;
    return first + (u32)down;
}

u32 minimap_top_for(u32 row, u32 visible, u32 rows) {
    u32 last_top = rows > visible ? rows - visible : 0;  // mutate: ignore: equal gives 0 too
    u32 top = row > visible / 2 ? row - visible / 2 : 0; // mutate: ignore: equal gives 0
    return MIN(top, last_top);
}

f64 minimap_dragged(f64 from, f32 dy, f32 travel) {
    f64 to = travel > 0 ? from + (f64)dy / (f64)travel : from;
    return CLAMP(to, 0.0, 1.0);
}
