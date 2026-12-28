// What a screen reader asks, from another process and against a tree it saw earlier: the
// bytes make two trees (with texts of arbitrary UTF-8 cut from the input) and then requests
// and text questions with any ids, ranges, points and values. Every one is answered or
// refused, never asserted on; answers stay inside the text; the events of the comparison of
// the two trees turn the first into the second.
#include "a11y/a11y.h"
#include "base/utf8.h"

#include <string.h>

typedef struct Reader {
    const u8 *data;
    usize size, at;
} Reader;

static u32 take(Reader *r, u32 bytes) {
    u32 v = 0;
    for (u32 i = 0; i < bytes; i++) v = v << 8 | (r->at < r->size ? r->data[r->at++] : 0);
    return v;
}

static Str take_str(Reader *r, u32 max) {
    // Taken first: MIN reads its arguments twice, and a second byte taken there would give a
    // length the input does not have.
    u32 wanted = take(r, 1) % (max + 1);
    u32 n = MIN(wanted, (u32)(r->size - MIN(r->at, r->size)));
    Str s = {(const char *)r->data + r->at, n};
    r->at += n;
    return s;
}

static f32 take_f32(Reader *r) {
    return (f32)(i32)(take(r, 2) - 0x8000) / 4.0f;
}

static void build(A11yTree *t, Reader *r, Arena *scratch) {
    a11y_tree_clear(t);
    u32 count = take(r, 1) % 40;
    for (u32 i = 0; i < count; i++) {
        u32 op = take(r, 1);
        if (op % 7 == 0) {
            a11y_pop(t);
            continue;
        }
        // Small ids, so that two trees share some and requests find some.
        u64 id = take(r, 1) % 24;
        A11yRect rect = {take_f32(r), take_f32(r), take_f32(r), take_f32(r)};
        A11yNode *n =
            a11y_add(t, id, (A11yRole)(take(r, 1) % A11Y_ROLE_COUNT), take_str(r, 12), rect);
        n->state = (u16)take(r, 2);
        n->actions = (u16)take(r, 1);
        n->index = take(r, 1);
        n->count = take(r, 1);
        u64 nid = n->id;
        if (op % 5 == 0) {
            Str text = utf8_sanitize(scratch, take_str(r, 200));
            Rope rope = rope_from_str(text);
            A11yText *x = a11y_set_text(t, n, &rope);
            rope_free(&rope);
            x->anchor = take(r, 2);
            x->head = take(r, 2);
            x->cell_w = take_f32(r);
            x->line_h = take_f32(r);
            x->tab_width = take(r, 1);
            u32 spots = take(r, 1) % 6;
            x->spots = arena_push(t->arena, (spots + 1) * sizeof *x->spots, 8);
            x->spot_count = spots;
            for (u32 s = 0; s < spots; s++)
                x->spots[s] = (A11yLineSpot){s * (take(r, 1) % 3 + 1), take_f32(r), take_f32(r)};
        }
        if (op % 3 == 0) a11y_push(t, nid);
    }
    if (t->nodes.len) t->focus = t->nodes.items[take(r, 1) % t->nodes.len].id;
}

static void ask_text(const A11yText *x, Reader *r, Arena *a) {
    A11yUnits units = take(r, 1) & 1 ? A11Y_UTF16 : A11Y_CHARS;
    u32 len = a11y_text_length(x, units);
    u32 bytes = rope_len(&x->rope);
    u32 i = take(r, 4), n = take(r, 4);
    ASSERT(a11y_text_to_bytes(x, units, i) <= bytes);
    ASSERT(a11y_text_to_units(x, units, i) <= len);
    Str range = a11y_text_range(x, units, i, n, a);
    ASSERT(range.len <= bytes && utf8_valid(range));
    ASSERT(a11y_text_value(x, a).len <= bytes);
    u32 line = a11y_text_line_of(x, units, i);
    ASSERT(line < a11y_text_line_count(x));
    u32 start, count;
    a11y_text_line_range(x, units, take(r, 4), &start, &count);
    ASSERT(start + count <= len);
    a11y_text_selection(x, units, &start, &count);
    ASSERT(start + count <= len);
    a11y_text_range_rect(x, units, i, n);
    ASSERT(a11y_text_index_at(x, units, take_f32(r), take_f32(r)) <= len);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Reader r = {data, size, 0};
    Arena *a = arena_new(0);
    A11yTree *old = a11y_tree_new(), *now = a11y_tree_new();
    build(old, &r, a);
    build(now, &r, a);
    for (u32 q = take(&r, 1) % 16; q > 0; q--) {
        A11yRequest req = {
            .kind = (u8)take(&r, 1),
            .id = take(&r, 1) % 30,
            .start = take(&r, 4),
            .len = take(&r, 4),
            .value = take_str(&r, 16),
        };
        if (req.kind % 2) req.kind %= A11Y_REQ_COUNT;
        if (now->nodes.len && take(&r, 1) & 1)
            req.id = now->nodes.items[take(&r, 1) % now->nodes.len].id;
        A11yResolved out;
        const char *why = NULL;
        if (a11y_request_resolve(now, take(&r, 1) & 1 ? A11Y_UTF16 : A11Y_CHARS, &req, &out,
                                 &why)) {
            ASSERT(out.node && out.node->id == req.id);
            if (out.text) ASSERT(out.start <= out.end && out.end <= rope_len(&out.text->rope));
        } else {
            ASSERT(why);
        }
    }
    for (usize i = 0; i < now->texts.len; i++) ask_text(&now->texts.items[i], &r, a);
    a11y_hit(now, take_f32(&r), take_f32(&r));
    u64 ids[8];
    ASSERT(a11y_unlabeled(now, ids, 8) <= 8);
    A11yEvents ev = {0};
    a11y_diff(old, now, &ev);
    a11y_apply(old, ev.items, (u32)ev.len);
    ASSERT(a11y_tree_equal(old, now));
    array_free(&ev);
    a11y_tree_free(old);
    a11y_tree_free(now);
    arena_free(a);
    return 0;
}
