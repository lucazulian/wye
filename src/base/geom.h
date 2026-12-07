// base/geom: the rectangle type shared by layout and drawing.
#ifndef WYE_GEOM_H
#define WYE_GEOM_H

#include "base/base.h"

typedef struct RectF {
    f32 x, y, w, h;
} RectF;

static inline bool rect_contains(RectF r, f32 x, f32 y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

#endif
