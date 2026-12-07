#include "ui/layout.h"

void ui_layout_begin(UiLayout *l, RectF root) {
    array_clear(&l->nodes);
    l->current = UI_NONE;
    l->root = root;
}

u32 ui_open(UiLayout *l, UiStyle style) {
    UiNode n = {.style = style,
                .parent = l->current,
                .first_child = UI_NONE,
                .last_child = UI_NONE,
                .next = UI_NONE};
    array_push(&l->nodes, n);
    u32 id = (u32)l->nodes.len - 1;
    if (l->current != UI_NONE) {
        UiNode *p = &l->nodes.items[l->current];
        if (p->last_child == UI_NONE)
            p->first_child = id;
        else
            l->nodes.items[p->last_child].next = id;
        p->last_child = id;
    }
    l->current = id;
    return id;
}

void ui_close(UiLayout *l) {
    ASSERT(l->current != UI_NONE);
    l->current = l->nodes.items[l->current].parent;
}

u32 ui_leaf(UiLayout *l, UiStyle style) {
    u32 id = ui_open(l, style);
    ui_close(l);
    return id;
}

static f32 main_size(const UiNode *n, UiDir dir) {
    const UiSize *s = dir == UI_ROW ? &n->style.w : &n->style.h;
    if (s->kind == UI_SIZE_PX) return s->value;
    if (s->kind == UI_SIZE_FIT) return dir == UI_ROW ? n->fit_w : n->fit_h;
    return 0; // growing boxes take what is left
}

void ui_layout_end(UiLayout *l) {
    ASSERT(l->current == UI_NONE);
    UiNode *nodes = l->nodes.items;
    usize count = l->nodes.len;

    // Bottom-up: the size each box needs to fit its children. Children are
    // always created after their parent, so a reverse scan visits them first.
    for (usize i = count; i-- > 0;) {
        UiNode *n = &nodes[i];
        f32 along = 0, across = 0;
        u32 kids = 0;
        for (u32 c = n->first_child; c != UI_NONE; c = nodes[c].next, kids++) {
            along += main_size(&nodes[c], n->style.dir);
            f32 cross = main_size(&nodes[c], n->style.dir == UI_ROW ? UI_COLUMN : UI_ROW);
            across = MAX(across, cross);
        }
        if (kids > 1) along += n->style.gap * (f32)(kids - 1);
        along += 2 * n->style.pad;
        across += 2 * n->style.pad;
        n->fit_w = n->style.dir == UI_ROW ? along : across;
        n->fit_h = n->style.dir == UI_ROW ? across : along;
    }

    // Top-down: positions, and the space shared among growing boxes.
    for (usize i = 0; i < count; i++) {
        UiNode *n = &nodes[i];
        if (n->parent == UI_NONE) n->rect = l->root;
        bool row = n->style.dir == UI_ROW;
        f32 inner_main = (row ? n->rect.w : n->rect.h) - 2 * n->style.pad;
        f32 inner_cross = (row ? n->rect.h : n->rect.w) - 2 * n->style.pad;
        inner_main = MAX(inner_main, 0);
        inner_cross = MAX(inner_cross, 0);
        f32 fixed = 0, weight = 0;
        u32 kids = 0;
        for (u32 c = n->first_child; c != UI_NONE; c = nodes[c].next, kids++) {
            const UiSize *s = row ? &nodes[c].style.w : &nodes[c].style.h;
            if (s->kind == UI_SIZE_GROW)
                weight += s->value;
            else
                fixed += main_size(&nodes[c], n->style.dir);
        }
        if (kids > 1) fixed += n->style.gap * (f32)(kids - 1);
        f32 spare = MAX(inner_main - fixed, 0);
        f32 pos = n->style.pad;
        for (u32 c = n->first_child; c != UI_NONE; c = nodes[c].next) {
            UiNode *k = &nodes[c];
            const UiSize *ms = row ? &k->style.w : &k->style.h;
            const UiSize *cs = row ? &k->style.h : &k->style.w;
            f32 m = ms->kind == UI_SIZE_GROW ? (weight > 0 ? spare * ms->value / weight : 0)
                                             : main_size(k, n->style.dir);
            // A box never extends past its parent: what does not fit is cut.
            m = MIN(m, MAX(inner_main + n->style.pad - pos, 0));
            f32 x = cs->kind == UI_SIZE_GROW
                        ? inner_cross
                        : MIN(main_size(k, row ? UI_COLUMN : UI_ROW), inner_cross);
            if (row)
                k->rect = (RectF){n->rect.x + pos, n->rect.y + n->style.pad, m, x};
            else
                k->rect = (RectF){n->rect.x + n->style.pad, n->rect.y + pos, x, m};
            pos += m + n->style.gap;
        }
    }
}

RectF ui_rect(const UiLayout *l, u32 id) {
    return l->nodes.items[id].rect;
}

void ui_layout_free(UiLayout *l) {
    array_free(&l->nodes);
}
