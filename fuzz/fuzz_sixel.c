// Sixel decoder on arbitrary bytes: within its bounds, with every pixel's alpha the largest
// of its channels (premultiplied), opaque wherever the picture is not transparent.
#include "term/sixel.h"

#include <stdlib.h>

int LLVMFuzzerTestOneInput(const u8 *data, usize size);

int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size == 0) return 0;
    bool transparent = data[0] & 1;
    Str in = {(const char *)data + 1, size - 1};
    u32 w = 0, h = 0;
    u8 *rgba = sixel_decode(in, transparent, &w, &h);
    if (!rgba) return 0;
    ASSERT(w >= 1 && h >= 1 && w <= SIXEL_MAX_SIDE && h <= SIXEL_MAX_SIDE);
    for (usize i = 0; i < (usize)w * h; i++) {
        const u8 *p = rgba + i * 4;
        ASSERT(p[0] <= p[3] && p[1] <= p[3] && p[2] <= p[3]);
        if (!transparent) ASSERT(p[3] == 255);
    }
    free(rgba);
    return 0;
}
