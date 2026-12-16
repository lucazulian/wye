#include "display/indent_guides.h"

void indent_guide_extents(const u32 *indent, const bool *blank, u32 n, u32 *extent) {
    // Downwards: a blank row takes what the row with text above it has, or "none yet".
    u32 above = UINT32_MAX;
    for (u32 i = 0; i < n; i++) {
        if (!blank[i]) above = indent[i];
        extent[i] = above;
    }
    // Upwards: and no more than the row with text below it.
    u32 below = UINT32_MAX;
    for (u32 i = n; i-- > 0;) {
        if (!blank[i]) {
            below = indent[i];
            continue; // mutate: ignore: going on would take the least of a row and itself
        }
        extent[i] = MIN(extent[i], below);
        if (extent[i] == UINT32_MAX) extent[i] = 0; // nothing but blank rows
    }
}

u32 indent_guide_count(u32 extent, u32 step) {
    if (!step || !extent) return 0;
    return (extent - 1) / step + 1;
}
