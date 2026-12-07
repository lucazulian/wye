// ui/layout: flexbox-style layout, rebuilt every frame.
//
// The caller describes a tree of boxes: each one is a row or a column, with a
// size per axis that is fixed, fitted to its children, or a share of the
// space left over. ui_layout_end computes every rectangle; the caller then
// draws and hit-tests with them. There is no retained widget tree: the UI is
// immediate-mode and this is the only part that needs two passes.
#ifndef WYE_LAYOUT_H
#define WYE_LAYOUT_H

#include "base/array.h"
#include "base/base.h"
#include "base/geom.h"

typedef enum UiDir { UI_ROW, UI_COLUMN } UiDir;
typedef enum UiSizeKind { UI_SIZE_FIT, UI_SIZE_PX, UI_SIZE_GROW } UiSizeKind;

typedef struct UiSize {
    UiSizeKind kind;
    f32 value; // pixels, or the weight of a growing box
} UiSize;

#define UI_FIT ((UiSize){UI_SIZE_FIT, 0})
#define UI_PX(v) ((UiSize){UI_SIZE_PX, (f32)(v)})
#define UI_GROW(weight) ((UiSize){UI_SIZE_GROW, (f32)(weight)})

typedef struct UiStyle {
    UiDir dir; // how children are placed
    UiSize w, h;
    f32 pad; // inside, on all four sides
    f32 gap; // between children
} UiStyle;

typedef struct UiNode {
    UiStyle style;
    u32 parent, first_child, last_child, next;
    f32 fit_w, fit_h;
    RectF rect;
} UiNode;

typedef struct UiLayout {
    Array(UiNode) nodes;
    u32 current; // box being filled
    RectF root;
} UiLayout;

#define UI_NONE UINT32_MAX

void ui_layout_begin(UiLayout *l, RectF root);
// Opens a box inside the current one; children are added until ui_close.
u32 ui_open(UiLayout *l, UiStyle style);
void ui_close(UiLayout *l);
// A box with no children.
u32 ui_leaf(UiLayout *l, UiStyle style);
void ui_layout_end(UiLayout *l);
RectF ui_rect(const UiLayout *l, u32 id);
void ui_layout_free(UiLayout *l);

#endif
