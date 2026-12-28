#include "a11y/a11y.h"

#include "base/grapheme.h"
#include "base/utf8.h"

#include <math.h>
#include <string.h>

const char *const k_a11y_roles[A11Y_ROLE_COUNT] = {
    "group",     "window", "button",    "checkbox", "text field", "text area", "list",
    "list item", "tree",   "tree item", "tab",      "tab list",   "table",     "row",
    "cell",      "menu",   "menu item", "dialog",   "text",       "image",
};

A11yTree *a11y_tree_new(void) {
    A11yTree *t = calloc(1, sizeof *t);
    ASSERT(t);
    t->arena = arena_new(64 * 1024);
    return t;
}

static void free_texts(A11yTree *t) {
    // A rope not released is a leak, which no check of a test's sees.
    for (usize i = 0; i < t->texts.len; i++) // mutate: ignore: a leak
        rope_free(&t->texts.items[i].rope);
    array_clear(&t->texts);
}

void a11y_tree_clear(A11yTree *t) {
    free_texts(t);
    array_clear(&t->nodes);
    map_clear(&t->index);
    arena_clear(t->arena);
    t->focus = 0;
    t->roots = 0;
    t->depth = 0;
    t->overflow = 0;
}

void a11y_tree_free(A11yTree *t) {
    if (!t) return;
    free_texts(t);
    array_free(&t->texts);
    array_free(&t->nodes);
    map_free(&t->index);  // mutate: ignore: a leak
    arena_free(t->arena); // mutate: ignore: a leak
    free(t);
}

u64 a11y_id(u64 scope, Str key) {
    // Any mixing of the two gives ids as good; no key known hashes to exactly 0.
    u64 h = hash_u64(scope ^ str_hash(key) ^ 0x6a09e667f3bcc909ull); // mutate: ignore
    return h ? h : 1;                                                // mutate: ignore
}

u64 a11y_id_n(u64 scope, u64 n) {
    u64 h = hash_u64(hash_u64(scope + 0x9e3779b97f4a7c15ull) ^ n); // mutate: ignore: as above
    return h ? h : 1;                                              // mutate: ignore
}

Str a11y_str(A11yTree *t, Str s) {
    return s.len ? str_dup(t->arena, s) : S("");
}

u64 a11y_scope(const A11yTree *t) {
    return t->depth ? t->stack[t->depth - 1] : 0;
}

A11yNode *a11y_add(A11yTree *t, u64 id, A11yRole role, Str label, A11yRect rect) {
    if (!id) id = 1;
    u64 unique = id;
    for (u64 n = 1; map_get(&t->index, unique, NULL); n++) unique = a11y_id_n(id, n);
    u32 order = t->depth ? t->children[t->depth - 1]++ : t->roots++;
    A11yNode n = {
        .id = unique,
        .parent = a11y_scope(t),
        .order = order,
        .role = (u8)role,
        .rect = rect,
        .label = a11y_str(t, label),
        .text = -1,
    };
    map_put(&t->index, unique, t->nodes.len);
    array_push(&t->nodes, n);
    return &array_last(&t->nodes);
}

void a11y_push(A11yTree *t, u64 id) {
    if (t->depth >= ARRAY_LEN(t->stack)) {
        t->overflow++;
        return;
    }
    t->stack[t->depth] = id;
    t->children[t->depth] = 0;
    t->depth++;
}

void a11y_pop(A11yTree *t) {
    if (t->overflow) {
        t->overflow--;
        return;
    }
    if (t->depth) t->depth--;
}

A11yText *a11y_set_text(A11yTree *t, A11yNode *node, const Rope *rope) {
    A11yText x = {.rope = rope_clone(rope), .cursors = 1, .line_h = 1, .cell_w = 1, .tab_width = 4};
    node->text = (i32)t->texts.len;
    array_push(&t->texts, x);
    return &array_last(&t->texts);
}

const A11yNode *a11y_find(const A11yTree *t, u64 id) {
    u64 i;
    if (!id || !map_get(&t->index, id, &i) || i >= t->nodes.len) return NULL;
    return &t->nodes.items[i];
}

static bool rect_has(A11yRect r, f32 x, f32 y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

const A11yNode *a11y_hit(const A11yTree *t, f32 x, f32 y) {
    // Children come after their parents, and later siblings are drawn over earlier ones:
    // the last node that holds the point is the deepest one on top.
    for (usize i = t->nodes.len; i-- > 0;)
        if (rect_has(t->nodes.items[i].rect, x, y)) return &t->nodes.items[i];
    return NULL;
}

bool a11y_is_below(const A11yTree *t, u64 id, u64 ancestor) {
    for (u32 guard = 0; id && guard < 256; guard++) {
        if (id == ancestor) return true;
        const A11yNode *n = a11y_find(t, id);
        if (!n) return false;
        id = n->parent;
    }
    return ancestor == 0;
}

bool a11y_actionable(const A11yNode *n) {
    return (n->actions & (A11Y_PRESS | A11Y_FOCUS)) && !(n->state & A11Y_DISABLED);
}

u32 a11y_unlabeled(const A11yTree *t, u64 *out, u32 cap) {
    u32 count = 0;
    for (usize i = 0; i < t->nodes.len; i++) {
        const A11yNode *n = &t->nodes.items[i];
        if (!a11y_actionable(n) || n->label.len || n->text >= 0) continue;
        if (count < cap) out[count] = n->id;
        count++;
    }
    return MIN(count, cap);
}

// --- comparing ----------------------------------------------------------------------------

static bool rect_eq(A11yRect a, A11yRect b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

static const A11yText *text_of(const A11yTree *t, const A11yNode *n) {
    return n->text >= 0 && (usize)n->text < t->texts.len ? &t->texts.items[n->text] : NULL;
}

// Two ropes share their root when one is a clone of the other: the usual case for a text
// that did not change, found without reading it.
static bool rope_same(const Rope *a, const Rope *b) {
    if (a->tree.root == b->tree.root) return true;
    if (rope_len(a) != rope_len(b)) return false;
    // Different roots of the same length: compare, as long as it is cheap.
    return rope_len(a) <= 4096 && rope_eq(a, b);
}

static bool spots_eq(const A11yText *a, const A11yText *b) {
    if (a->spot_count != b->spot_count) return false;
    return a->spot_count == 0 || !memcmp(a->spots, b->spots, a->spot_count * sizeof *a->spots);
}

static u32 node_changes(const A11yTree *ta, const A11yNode *a, const A11yTree *tb,
                        const A11yNode *b) {
    u32 ch = 0;
    if (!str_eq(a->label, b->label)) ch |= A11Y_CH_LABEL;
    if (!str_eq(a->value, b->value)) ch |= A11Y_CH_VALUE;
    if (a->state != b->state) ch |= A11Y_CH_STATE;
    if (!rect_eq(a->rect, b->rect)) ch |= A11Y_CH_RECT;
    if (a->parent != b->parent || a->order != b->order) ch |= A11Y_CH_PLACE;
    if (a->role != b->role || a->actions != b->actions || a->level != b->level ||
        a->index != b->index || a->count != b->count || a->row != b->row ||
        a->column != b->column || !str_eq(a->description, b->description) ||
        !str_eq(a->shortcut, b->shortcut) || !str_eq(a->action, b->action) ||
        (a->text >= 0) != (b->text >= 0))
        ch |= A11Y_CH_OTHER;
    const A11yText *xa = text_of(ta, a), *xb = text_of(tb, b);
    if (xa && xb) {
        if (!rope_same(&xa->rope, &xb->rope) || xa->edits != xb->edits) ch |= A11Y_CH_TEXT;
        if (xa->anchor != xb->anchor || xa->head != xb->head) ch |= A11Y_CH_SELECTION;
        if (xa->cursors != xb->cursors || xa->line_h != xb->line_h || xa->cell_w != xb->cell_w ||
            xa->tab_width != xb->tab_width || xa->edit_at != xb->edit_at ||
            xa->edit_removed != xb->edit_removed || xa->edit_inserted != xb->edit_inserted ||
            !spots_eq(xa, xb))
            ch |= A11Y_CH_OTHER;
    }
    return ch;
}

void a11y_diff(const A11yTree *old, const A11yTree *now, A11yEvents *out) {
    for (usize i = 0; i < old->nodes.len; i++) {
        const A11yNode *n = &old->nodes.items[i];
        if (!a11y_find(now, n->id))
            array_push(out, ((A11yEvent){.kind = A11Y_EV_REMOVED, .id = n->id}));
    }
    for (usize i = 0; i < now->nodes.len; i++) {
        const A11yNode *n = &now->nodes.items[i];
        const A11yNode *was = a11y_find(old, n->id);
        A11yEvent ev = {.id = n->id, .node = n, .text = text_of(now, n)};
        if (!was) {
            ev.kind = A11Y_EV_ADDED;
        } else {
            ev.kind = A11Y_EV_CHANGED;
            ev.changes = node_changes(old, was, now, n);
            if (!ev.changes) continue;
        }
        array_push(out, ev);
    }
    if (old->focus != now->focus)
        array_push(out, ((A11yEvent){.kind = A11Y_EV_FOCUS, .id = now->focus}));
}

// Copies a node and its text into t, whose arena then holds its strings.
static void put_node(A11yTree *t, const A11yNode *src, const A11yText *text, usize at) {
    A11yNode n = *src;
    n.label = a11y_str(t, n.label);
    n.value = a11y_str(t, n.value);
    n.description = a11y_str(t, n.description);
    n.shortcut = a11y_str(t, n.shortcut);
    n.action = a11y_str(t, n.action);
    n.text = -1;
    if (text) {
        A11yText x = *text;
        x.rope = rope_clone(&text->rope);
        if (x.spot_count) {
            x.spots = arena_push(t->arena, x.spot_count * sizeof *x.spots, _Alignof(A11yLineSpot));
            memcpy(x.spots, text->spots, x.spot_count * sizeof *x.spots);
        }
        n.text = (i32)t->texts.len;
        array_push(&t->texts, x);
    }
    if (at < t->nodes.len) {
        t->nodes.items[at] = n;
    } else {
        map_put(&t->index, n.id, t->nodes.len);
        array_push(&t->nodes, n);
    }
}

static void reindex(A11yTree *t) {
    map_clear(&t->index);
    for (usize i = 0; i < t->nodes.len; i++) map_put(&t->index, t->nodes.items[i].id, i);
}

void a11y_apply(A11yTree *t, const A11yEvent *events, u32 count) {
    for (u32 e = 0; e < count; e++) {
        const A11yEvent *ev = &events[e];
        u64 i;
        switch (ev->kind) {
        case A11Y_EV_REMOVED:
            if (map_get(&t->index, ev->id, &i)) {
                array_remove(&t->nodes, i);
                reindex(t);
            }
            break;
        case A11Y_EV_ADDED:
        case A11Y_EV_CHANGED:
            if (!ev->node) break;
            if (!map_get(&t->index, ev->id, &i)) i = t->nodes.len;
            put_node(t, ev->node, ev->text, (usize)i);
            break;
        case A11Y_EV_FOCUS:
            t->focus = ev->id;
            break;
        }
    }
}

static bool texts_eq(const A11yText *a, const A11yText *b) {
    if (!a || !b) return a == b;
    return rope_eq(&a->rope, &b->rope) && a->anchor == b->anchor && a->head == b->head &&
           a->cursors == b->cursors && a->line_h == b->line_h && a->cell_w == b->cell_w &&
           a->tab_width == b->tab_width && a->edits == b->edits && a->edit_at == b->edit_at &&
           a->edit_removed == b->edit_removed && a->edit_inserted == b->edit_inserted &&
           spots_eq(a, b);
}

bool a11y_tree_equal(const A11yTree *a, const A11yTree *b) {
    if (a->nodes.len != b->nodes.len || a->focus != b->focus) return false;
    for (usize i = 0; i < a->nodes.len; i++) {
        const A11yNode *x = &a->nodes.items[i];
        const A11yNode *y = a11y_find(b, x->id);
        if (!y || node_changes(a, x, b, y)) return false;
        if (!texts_eq(text_of(a, x), text_of(b, y))) return false;
    }
    return true;
}

// --- text ---------------------------------------------------------------------------------

static u32 bytes_len(const A11yText *x) {
    return rope_len(&x->rope);
}

u32 a11y_text_length(const A11yText *x, A11yUnits units) {
    TextSummary s = rope_summary(&x->rope);
    return units == A11Y_UTF16 ? s.utf16 : s.chars;
}

u32 a11y_text_to_bytes(const A11yText *x, A11yUnits units, u32 index) {
    return units == A11Y_UTF16 ? rope_offset_of_utf16(&x->rope, index)
                               : rope_offset_of_chars(&x->rope, index);
}

u32 a11y_text_to_units(const A11yText *x, A11yUnits units, u32 bytes) {
    bytes = rope_clip(&x->rope, MIN(bytes, bytes_len(x)), false);
    TextSummary s = rope_summary_at(&x->rope, bytes);
    return units == A11Y_UTF16 ? s.utf16 : s.chars;
}

static Str read_bytes(const A11yText *x, u32 start, u32 end, Arena *arena) {
    if (end <= start) return S(""); // mutate: ignore: an empty range read is empty too
    char *buf = arena_push(arena, end - start + 1, 1);
    rope_read(&x->rope, start, end, buf);
    buf[end - start] = 0;
    return (Str){buf, end - start};
}

Str a11y_text_range(const A11yText *x, A11yUnits units, u32 start, u32 len, Arena *arena) {
    u32 a = a11y_text_to_bytes(x, units, start);
    u32 end_units = len > UINT32_MAX - start ? UINT32_MAX : start + len;
    u32 b = a11y_text_to_bytes(x, units, end_units);
    if (b > a + A11Y_RANGE_MAX) b = rope_clip(&x->rope, a + A11Y_RANGE_MAX, false);
    return read_bytes(x, a, b, arena);
}

Str a11y_text_value(const A11yText *x, Arena *arena) {
    u32 len = bytes_len(x);
    if (len <= A11Y_VALUE_MAX) return read_bytes(x, 0, len, arena);
    // Cut at the end of the last whole line inside the limit (or at a code point when the
    // first line alone is longer).
    TextPoint p = rope_offset_to_point(&x->rope, A11Y_VALUE_MAX);
    u32 end = p.row ? rope_line_start(&x->rope, p.row) : rope_clip(&x->rope, A11Y_VALUE_MAX, false);
    return read_bytes(x, 0, end, arena);
}

u32 a11y_text_line_count(const A11yText *x) {
    return rope_line_count(&x->rope);
}

u32 a11y_text_line_of(const A11yText *x, A11yUnits units, u32 index) {
    return rope_offset_to_point(&x->rope, a11y_text_to_bytes(x, units, index)).row;
}

void a11y_text_line_range(const A11yText *x, A11yUnits units, u32 line, u32 *start, u32 *len) {
    u32 lines = rope_line_count(&x->rope);
    if (line >= lines) line = lines - 1;
    u32 a = rope_line_start(&x->rope, line);
    u32 b = line + 1 < lines ? rope_line_start(&x->rope, line + 1) : bytes_len(x);
    u32 ua = a11y_text_to_units(x, units, a);
    *start = ua;
    *len = a11y_text_to_units(x, units, b) - ua;
}

void a11y_text_selection(const A11yText *x, A11yUnits units, u32 *start, u32 *len) {
    u32 a = a11y_text_to_units(x, units, MIN(x->anchor, x->head));
    u32 b = a11y_text_to_units(x, units, MAX(x->anchor, x->head));
    *start = a;
    *len = b - a;
}

// The spot of a line, or NULL when it is not on screen.
static const A11yLineSpot *spot_of(const A11yText *x, u32 line) {
    u32 lo = 0, hi = x->spot_count;
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2;
        if (x->spots[mid].line < line)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < x->spot_count && x->spots[lo].line == line ? &x->spots[lo] : NULL;
}

// Beyond this many bytes into a line, a column is not worth counting: it is off screen.
#define COLUMN_SCAN_MAX 4096u

// Columns from the start of a line to `bytes` into it, tabs and wide characters counted.
static u32 columns_to(const A11yText *x, u32 line_start, u32 bytes) {
    bytes = MIN(bytes, COLUMN_SCAN_MAX);
    char buf[COLUMN_SCAN_MAX];
    u32 end = MIN(line_start + bytes, bytes_len(x));
    rope_read(&x->rope, line_start, end, buf);
    u32 n = end - line_start, cols = 0, tab = MAX(x->tab_width, 1);
    for (u32 i = 0; i < n;) {
        u32 cp;
        bool valid;
        u32 step = utf8_decode((const u8 *)buf + i, n - i, &cp, &valid);
        if (!step) step = 1;
        if (cp == '\t')
            cols += tab - cols % tab;
        else
            cols += grapheme_width((Str){buf + i, step});
        i += step;
    }
    return cols;
}

A11yRect a11y_text_range_rect(const A11yText *x, A11yUnits units, u32 start, u32 len) {
    u32 a = a11y_text_to_bytes(x, units, start);
    u32 end_units = len > UINT32_MAX - start ? UINT32_MAX : start + len;
    u32 b = a11y_text_to_bytes(x, units, end_units);
    TextPoint pa = rope_offset_to_point(&x->rope, a);
    const A11yLineSpot *spot = spot_of(x, pa.row);
    if (!spot) return (A11yRect){0};
    u32 line_start = a - pa.col;
    u32 line_end = rope_line_end(&x->rope, pa.row);
    u32 stop = MIN(b, line_end);
    f32 x0 = spot->x + (f32)columns_to(x, line_start, pa.col) * x->cell_w;
    f32 x1 = spot->x + (f32)columns_to(x, line_start, stop - line_start) * x->cell_w;
    return (A11yRect){x0, spot->y, MAX(x1 - x0, x->cell_w > 0 ? 1.0f : 0.0f), x->line_h};
}

u32 a11y_text_index_at(const A11yText *x, A11yUnits units, f32 px, f32 py) {
    if (!x->spot_count) return a11y_text_to_units(x, units, x->head);
    // The last line that starts at or above the point.
    u32 pick = 0;
    for (u32 i = 0; i < x->spot_count; i++)
        if (x->spots[i].y <= py) pick = i;
    const A11yLineSpot *spot = &x->spots[pick];
    u32 line = spot->line;
    if (line >= rope_line_count(&x->rope)) return a11y_text_length(x, units);
    u32 start = rope_line_start(&x->rope, line), end = rope_line_end(&x->rope, line);
    f32 want = x->cell_w > 0 ? (px - spot->x) / x->cell_w : 0;
    if (!(want > 0)) return a11y_text_to_units(x, units, start);
    u32 limit = MIN(end, start + COLUMN_SCAN_MAX);
    char buf[COLUMN_SCAN_MAX];
    rope_read(&x->rope, start, limit, buf);
    u32 n = limit - start, cols = 0, tab = MAX(x->tab_width, 1);
    for (u32 i = 0; i < n;) {
        u32 cp;
        bool valid;
        u32 step = utf8_decode((const u8 *)buf + i, n - i, &cp, &valid);
        if (!step) step = 1;
        u32 w = cp == '\t' ? tab - cols % tab : grapheme_width((Str){buf + i, step});
        if ((f32)cols + (f32)w * 0.5f > want) return a11y_text_to_units(x, units, start + i);
        cols += w;
        i += step;
    }
    return a11y_text_to_units(x, units, limit);
}

// --- requests -----------------------------------------------------------------------------

static const u16 k_request_action[A11Y_REQ_COUNT] = {
    [A11Y_REQ_PRESS] = A11Y_PRESS,
    [A11Y_REQ_FOCUS] = A11Y_FOCUS,
    [A11Y_REQ_SET_SELECTION] = A11Y_SET_SELECTION,
    [A11Y_REQ_SET_VALUE] = A11Y_SET_VALUE,
    [A11Y_REQ_SHOW_MENU] = A11Y_SHOW_MENU,
    [A11Y_REQ_SCROLL_TO] = A11Y_SCROLL_TO,
};

static bool refuse(const char **why, const char *reason) {
    if (why) *why = reason;
    return false;
}

bool a11y_request_resolve(const A11yTree *t, A11yUnits units, const A11yRequest *req,
                          A11yResolved *out, const char **why) {
    memset(out, 0, sizeof *out);
    if (req->kind >= A11Y_REQ_COUNT) return refuse(why, "no such request");
    const A11yNode *n = a11y_find(t, req->id);
    if (!n) return refuse(why, "the element is gone");
    if (!(n->actions & k_request_action[req->kind])) return refuse(why, "it does not do that");
    if ((n->state & A11Y_DISABLED) && req->kind != A11Y_REQ_SCROLL_TO)
        return refuse(why, "it is disabled");
    out->kind = req->kind;
    out->node = n;
    out->text = text_of(t, n);
    if (req->kind == A11Y_REQ_SET_SELECTION) {
        if (!out->text) return refuse(why, "it holds no text");
        out->start = a11y_text_to_bytes(out->text, units, req->start);
        u32 end = req->len > UINT32_MAX - req->start ? UINT32_MAX : req->start + req->len;
        out->end = a11y_text_to_bytes(out->text, units, end);
    }
    if (req->kind == A11Y_REQ_SET_VALUE) {
        if ((n->state & A11Y_READ_ONLY)) return refuse(why, "it is read-only");
        if (!utf8_valid(req->value)) return refuse(why, "the value is not text");
        out->value = req->value;
    }
    return true;
}
