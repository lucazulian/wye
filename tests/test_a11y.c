#include "test.h"

#include "a11y/a11y.h"
#include "a11y/sounds.h"
#include "base/utf8.h"

#include <stdlib.h>
#include <string.h>

static A11yRect box(f32 x, f32 y, f32 w, f32 h) {
    return (A11yRect){x, y, w, h};
}

// A window with a panel of two buttons and a list of three rows, the second selected.
static void build_panel(A11yTree *t, Str second_label, bool with_list) {
    a11y_tree_clear(t);
    u64 win = a11y_id(0, S("window"));
    a11y_add(t, win, A11Y_WINDOW, S("Wye"), box(0, 0, 800, 600));
    a11y_push(t, win);
    u64 panel = a11y_id(win, S("panel"));
    a11y_add(t, panel, A11Y_GROUP, S("Git"), box(0, 0, 200, 600));
    a11y_push(t, panel);
    A11yNode *b =
        a11y_add(t, a11y_id(panel, S("Commit")), A11Y_BUTTON, S("Commit"), box(10, 10, 60, 20));
    b->actions = A11Y_PRESS;
    b = a11y_add(t, a11y_id(panel, second_label), A11Y_BUTTON, second_label, box(80, 10, 60, 20));
    b->actions = A11Y_PRESS;
    if (with_list) {
        u64 list = a11y_id(panel, S("changes"));
        a11y_add(t, list, A11Y_LIST, S("Changes"), box(0, 40, 200, 300));
        a11y_push(t, list);
        for (u32 i = 0; i < 3; i++) {
            A11yNode *row = a11y_add(t, a11y_id_n(list, i), A11Y_LIST_ITEM,
                                     i == 1 ? S("b.c") : S("a.c"), box(0, 40 + 20 * i, 200, 20));
            row->index = i + 1;
            row->count = 17;
            row->actions = A11Y_PRESS;
            if (i == 1) row->state = A11Y_SELECTED;
        }
        a11y_pop(t);
    }
    a11y_pop(t);
    a11y_pop(t);
}

TEST(a11y_tree_parents_orders_and_lookup) {
    A11yTree *t = a11y_tree_new();
    build_panel(t, S("Push"), true);
    CHECK_EQ(t->nodes.len, 8);
    const A11yNode *win = &t->nodes.items[0];
    CHECK_EQ(win->parent, 0);
    const A11yNode *panel = &t->nodes.items[1];
    CHECK_EQ(panel->parent, win->id);
    CHECK_EQ(t->nodes.items[3].order, 1);
    CHECK(a11y_find(t, panel->id) == panel);
    CHECK(a11y_find(t, 12345) == NULL);
    CHECK(a11y_find(t, 0) == NULL);
    CHECK(a11y_is_below(t, t->nodes.items[6].id, panel->id));
    CHECK(!a11y_is_below(t, panel->id, t->nodes.items[6].id));
    // The deepest node under a point.
    const A11yNode *hit = a11y_hit(t, 20, 65);
    CHECK(hit && hit->role == A11Y_LIST_ITEM && hit->index == 2);
    CHECK(a11y_hit(t, 900, 900) == NULL);
    a11y_tree_free(t);
}

TEST(a11y_ids_are_stable_and_unique) {
    A11yTree *a = a11y_tree_new(), *b = a11y_tree_new();
    build_panel(a, S("Push"), true);
    build_panel(b, S("Push"), true);
    CHECK_EQ(a->nodes.len, b->nodes.len);
    for (usize i = 0; i < a->nodes.len; i++) CHECK_EQ(a->nodes.items[i].id, b->nodes.items[i].id);
    // Two buttons with one label get two ids, the same in both frames.
    build_panel(a, S("Commit"), false);
    build_panel(b, S("Commit"), false);
    CHECK(a->nodes.items[2].id != a->nodes.items[3].id);
    CHECK_EQ(a->nodes.items[3].id, b->nodes.items[3].id);
    CHECK(a11y_id(0, S("")) != 0);
    CHECK(a11y_id_n(0, 0) != 0);
    a11y_tree_free(a);
    a11y_tree_free(b);
}

TEST(a11y_diff_says_what_changed) {
    A11yTree *old = a11y_tree_new(), *now = a11y_tree_new();
    build_panel(old, S("Push"), true);
    build_panel(now, S("Pull"), false);
    now->focus = now->nodes.items[2].id;
    A11yEvents ev = {0};
    a11y_diff(old, now, &ev);
    u32 added = 0, removed = 0, focus = 0;
    for (usize i = 0; i < ev.len; i++) {
        added += ev.items[i].kind == A11Y_EV_ADDED;
        removed += ev.items[i].kind == A11Y_EV_REMOVED;
        focus += ev.items[i].kind == A11Y_EV_FOCUS;
    }
    CHECK_EQ(added, 1);   // Pull
    CHECK_EQ(removed, 5); // Push, the list and its rows
    CHECK_EQ(focus, 1);
    // Removals come first.
    CHECK_EQ(ev.items[0].kind, A11Y_EV_REMOVED);
    // The same frame twice: nothing.
    array_clear(&ev);
    a11y_diff(now, now, &ev);
    CHECK_EQ(ev.len, 0);
    array_free(&ev);
    a11y_tree_free(old);
    a11y_tree_free(now);
}

TEST(a11y_diff_reports_a_selection_moving) {
    A11yTree *old = a11y_tree_new(), *now = a11y_tree_new();
    build_panel(old, S("Push"), true);
    build_panel(now, S("Push"), true);
    now->nodes.items[6].state = 0;
    now->nodes.items[7].state = A11Y_SELECTED;
    A11yEvents ev = {0};
    a11y_diff(old, now, &ev);
    CHECK_EQ(ev.len, 2);
    CHECK(ev.items[0].kind == A11Y_EV_CHANGED && ev.items[0].changes == A11Y_CH_STATE);
    a11y_apply(old, ev.items, (u32)ev.len);
    CHECK(a11y_tree_equal(old, now));
    array_free(&ev);
    a11y_tree_free(old);
    a11y_tree_free(now);
}

TEST(a11y_apply_turns_the_old_tree_into_the_new) {
    A11yTree *old = a11y_tree_new(), *now = a11y_tree_new();
    build_panel(old, S("Push"), true);
    build_panel(now, S("Pull"), false);
    now->focus = now->nodes.items[3].id;
    CHECK(!a11y_tree_equal(old, now));
    A11yEvents ev = {0};
    a11y_diff(old, now, &ev);
    a11y_apply(old, ev.items, (u32)ev.len);
    CHECK(a11y_tree_equal(old, now));
    array_free(&ev);
    a11y_tree_free(old);
    a11y_tree_free(now);
}

TEST(a11y_unlabeled_finds_buttons_without_a_name) {
    A11yTree *t = a11y_tree_new();
    build_panel(t, S("Push"), false);
    u64 ids[4];
    CHECK_EQ(a11y_unlabeled(t, ids, 4), 0);
    A11yNode *n = a11y_add(t, 77, A11Y_BUTTON, S(""), box(0, 0, 10, 10));
    n->actions = A11Y_PRESS;
    A11yNode *off = a11y_add(t, 78, A11Y_BUTTON, S(""), box(0, 0, 10, 10));
    off->actions = A11Y_PRESS;
    off->state = A11Y_DISABLED; // not reachable: not counted
    A11yNode *plain = a11y_add(t, 79, A11Y_STATIC_TEXT, S(""), box(0, 0, 10, 10));
    UNUSED(plain);
    CHECK_EQ(a11y_unlabeled(t, ids, 4), 1);
    CHECK_EQ(ids[0], 77);
    a11y_tree_free(t);
}

TEST(a11y_push_beyond_the_stack_is_ignored) {
    A11yTree *t = a11y_tree_new();
    for (u32 i = 0; i < 40; i++) {
        a11y_add(t, a11y_id_n(1, i), A11Y_GROUP, S("g"), box(0, 0, 1, 1));
        a11y_push(t, a11y_id_n(1, i));
    }
    for (u32 i = 0; i < 45; i++) a11y_pop(t);
    CHECK_EQ(t->depth, 0);
    CHECK_EQ(t->nodes.len, 40);
    a11y_tree_free(t);
}

// --- text ---------------------------------------------------------------------------------

static A11yText *text_node(A11yTree *t, Rope *rope, const char *s) {
    *rope = rope_from_str(str_from_cstr(s));
    A11yNode *n = a11y_add(t, 5, A11Y_TEXT_AREA, S("main.c"), box(0, 0, 400, 300));
    n->actions = A11Y_FOCUS | A11Y_SET_SELECTION;
    A11yText *x = a11y_set_text(t, n, rope);
    rope_free(rope);
    return x;
}

TEST(a11y_text_counts_in_utf16_and_in_code_points) {
    A11yTree *t = a11y_tree_new();
    Rope r;
    // "é" is 2 bytes and 1 unit; "😀" is 4 bytes, 2 UTF-16 units and 1 code point.
    A11yText *x = text_node(t, &r, "aé😀b\nline two\n");
    CHECK_EQ(a11y_text_length(x, A11Y_UTF16), 15);
    CHECK_EQ(a11y_text_length(x, A11Y_CHARS), 14);
    CHECK_EQ(a11y_text_to_bytes(x, A11Y_UTF16, 2), 3);
    CHECK_EQ(a11y_text_to_bytes(x, A11Y_UTF16, 4), 7);
    // Inside the surrogate pair: back to the emoji's start.
    CHECK_EQ(a11y_text_to_bytes(x, A11Y_UTF16, 3), 3);
    CHECK_EQ(a11y_text_to_bytes(x, A11Y_CHARS, 3), 7);
    CHECK_EQ(a11y_text_to_units(x, A11Y_UTF16, 7), 4);
    // Inside a code point: back to its start.
    CHECK_EQ(a11y_text_to_units(x, A11Y_UTF16, 2), 1);
    CHECK_EQ(a11y_text_to_bytes(x, A11Y_UTF16, 9999), 18);
    CHECK_EQ(a11y_text_to_units(x, A11Y_UTF16, 9999), 15);
    Arena *arena = arena_new(4096);
    CHECK_STR(a11y_text_range(x, A11Y_UTF16, 1, 3, arena), S("é😀"));
    CHECK_STR(a11y_text_range(x, A11Y_CHARS, 1, 2, arena), S("é😀"));
    CHECK_STR(a11y_text_range(x, A11Y_UTF16, 14, 100, arena), S("\n"));
    CHECK_STR(a11y_text_range(x, A11Y_UTF16, UINT32_MAX, UINT32_MAX, arena), S(""));
    CHECK_STR(a11y_text_value(x, arena), S("aé😀b\nline two\n"));
    arena_free(arena);
    a11y_tree_free(t);
}

TEST(a11y_text_lines) {
    A11yTree *t = a11y_tree_new();
    Rope r;
    A11yText *x = text_node(t, &r, "one\ntwo😀\nthree");
    CHECK_EQ(a11y_text_line_count(x), 3);
    CHECK_EQ(a11y_text_line_of(x, A11Y_UTF16, 0), 0);
    CHECK_EQ(a11y_text_line_of(x, A11Y_UTF16, 4), 1);
    CHECK_EQ(a11y_text_line_of(x, A11Y_UTF16, 10), 2);
    u32 start, len;
    a11y_text_line_range(x, A11Y_UTF16, 1, &start, &len);
    CHECK_EQ(start, 4);
    CHECK_EQ(len, 6); // "two", the emoji's two units and the newline
    a11y_text_line_range(x, A11Y_CHARS, 1, &start, &len);
    CHECK_EQ(len, 5);
    a11y_text_line_range(x, A11Y_UTF16, 99, &start, &len);
    CHECK_EQ(start, 10);
    CHECK_EQ(len, 5);
    a11y_tree_free(t);
}

TEST(a11y_text_selection_and_geometry) {
    A11yTree *t = a11y_tree_new();
    Rope r;
    A11yText *x = text_node(t, &r, "ab\tc\nsecond line\nthird");
    x->anchor = 9;
    x->head = 6;
    x->cell_w = 10;
    x->line_h = 20;
    x->tab_width = 4;
    A11yLineSpot spots[2] = {{0, 100, 50}, {1, 120, 50}};
    x->spots = spots;
    x->spot_count = 2;
    u32 start, len;
    a11y_text_selection(x, A11Y_UTF16, &start, &len);
    CHECK_EQ(start, 6);
    CHECK_EQ(len, 3);
    // "c" is after a tab that reaches column 4.
    A11yRect c = a11y_text_range_rect(x, A11Y_UTF16, 3, 1);
    CHECK(c.x == 90 && c.y == 100 && c.w == 10 && c.h == 20);
    A11yRect second = a11y_text_range_rect(x, A11Y_UTF16, 5, 6);
    CHECK(second.x == 50 && second.y == 120 && second.w == 60);
    // The third line is not on screen.
    A11yRect off = a11y_text_range_rect(x, A11Y_UTF16, 18, 1);
    CHECK(off.w == 0 && off.h == 0);
    CHECK_EQ(a11y_text_index_at(x, A11Y_UTF16, 92, 105), 3);
    CHECK_EQ(a11y_text_index_at(x, A11Y_UTF16, 50, 130), 5);
    CHECK_EQ(a11y_text_index_at(x, A11Y_UTF16, 10, 130), 5);
    CHECK_EQ(a11y_text_index_at(x, A11Y_UTF16, 9000, 125), 16);
    x->spots = NULL;
    x->spot_count = 0;
    a11y_tree_free(t);
}

TEST(a11y_text_value_of_a_large_text_is_cut_at_a_line) {
    A11yTree *t = a11y_tree_new();
    usize len = A11Y_VALUE_MAX + 100;
    char *big = malloc(len);
    for (usize i = 0; i < len; i++) big[i] = (i % 100 == 99) ? '\n' : 'x';
    Rope rope = rope_from_str((Str){big, len});
    A11yNode *n = a11y_add(t, 5, A11Y_TEXT_AREA, S("big"), box(0, 0, 1, 1));
    A11yText *x = a11y_set_text(t, n, &rope);
    rope_free(&rope);
    Arena *arena = arena_new(1 << 16);
    Str v = a11y_text_value(x, arena);
    CHECK(v.len <= A11Y_VALUE_MAX);
    CHECK(v.len > A11Y_VALUE_MAX - 100);
    CHECK(v.ptr[v.len - 1] == '\n');
    Str range = a11y_text_range(x, A11Y_UTF16, 0, UINT32_MAX, arena);
    CHECK_EQ(range.len, A11Y_RANGE_MAX);
    arena_free(arena);
    free(big);
    a11y_tree_free(t);
}

// --- requests -----------------------------------------------------------------------------

TEST(a11y_requests_are_checked_against_the_tree) {
    A11yTree *t = a11y_tree_new();
    build_panel(t, S("Push"), false);
    A11yResolved r;
    const char *why = NULL;
    u64 commit = t->nodes.items[2].id;
    CHECK(a11y_request_resolve(t, A11Y_UTF16, &(A11yRequest){.kind = A11Y_REQ_PRESS, .id = commit},
                               &r, &why));
    CHECK(r.node && r.node->id == commit);
    // Gone, wrong action, unknown kind, disabled.
    CHECK(!a11y_request_resolve(t, A11Y_UTF16, &(A11yRequest){.kind = A11Y_REQ_PRESS, .id = 999},
                                &r, &why));
    CHECK(why && strstr(why, "gone"));
    CHECK(!a11y_request_resolve(
        t, A11Y_UTF16, &(A11yRequest){.kind = A11Y_REQ_SET_VALUE, .id = commit}, &r, &why));
    CHECK(
        !a11y_request_resolve(t, A11Y_UTF16, &(A11yRequest){.kind = 200, .id = commit}, &r, &why));
    t->nodes.items[2].state = A11Y_DISABLED;
    CHECK(!a11y_request_resolve(t, A11Y_UTF16, &(A11yRequest){.kind = A11Y_REQ_PRESS, .id = commit},
                                &r, &why));
    a11y_tree_free(t);
}

TEST(a11y_text_requests_are_clamped_and_converted) {
    A11yTree *t = a11y_tree_new();
    Rope rope;
    A11yText *x = text_node(t, &rope, "a😀b");
    UNUSED(x);
    A11yResolved r;
    CHECK(a11y_request_resolve(
        t, A11Y_UTF16,
        &(A11yRequest){.kind = A11Y_REQ_SET_SELECTION, .id = 5, .start = 2, .len = 9}, &r, NULL));
    CHECK_EQ(r.start, 1); // inside the pair: its start
    CHECK_EQ(r.end, 6);   // past the end: the end
    CHECK(a11y_request_resolve(
        t, A11Y_UTF16,
        &(A11yRequest){
            .kind = A11Y_REQ_SET_SELECTION, .id = 5, .start = UINT32_MAX, .len = UINT32_MAX},
        &r, NULL));
    CHECK_EQ(r.start, 6);
    t->nodes.items[0].actions |= A11Y_SET_VALUE;
    CHECK(a11y_request_resolve(
        t, A11Y_UTF16, &(A11yRequest){.kind = A11Y_REQ_SET_VALUE, .id = 5, .value = S("new")}, &r,
        NULL));
    CHECK_STR(r.value, S("new"));
    CHECK(!a11y_request_resolve(
        t, A11Y_UTF16,
        &(A11yRequest){.kind = A11Y_REQ_SET_VALUE, .id = 5, .value = (Str){"\xff\xfe", 2}}, &r,
        NULL));
    t->nodes.items[0].state = A11Y_READ_ONLY;
    CHECK(!a11y_request_resolve(
        t, A11Y_UTF16, &(A11yRequest){.kind = A11Y_REQ_SET_VALUE, .id = 5, .value = S("x")}, &r,
        NULL));
    a11y_tree_free(t);
}

TEST(a11y_rope_offsets_of_units) {
    Rope r = rope_from_str(S("x😀é\ny"));
    CHECK_EQ(rope_offset_of_utf16(&r, 0), 0);
    CHECK_EQ(rope_offset_of_utf16(&r, 1), 1);
    CHECK_EQ(rope_offset_of_utf16(&r, 2), 1);
    CHECK_EQ(rope_offset_of_utf16(&r, 3), 5);
    CHECK_EQ(rope_offset_of_utf16(&r, 4), 7);
    CHECK_EQ(rope_offset_of_utf16(&r, 100), 9);
    CHECK_EQ(rope_offset_of_chars(&r, 2), 5);
    CHECK_EQ(rope_offset_of_chars(&r, 4), 8);
    rope_free(&r);
    Rope empty = rope_new();
    CHECK_EQ(rope_offset_of_utf16(&empty, 3), 0);
    rope_free(&empty);
}

// What the comparison says changed in node 2 (Commit) when `now` differs from `old` there.
static u32 changes_of(const A11yTree *old, const A11yTree *now) {
    A11yEvents ev = {0};
    a11y_diff(old, now, &ev);
    u32 changes = 0, count = 0;
    for (usize i = 0; i < ev.len; i++) {
        if (ev.items[i].kind != A11Y_EV_CHANGED) continue;
        changes = ev.items[i].changes;
        count++;
    }
    array_free(&ev);
    return count == 1 ? changes : UINT32_MAX;
}

TEST(a11y_diff_names_each_kind_of_change) {
    A11yTree *old = a11y_tree_new(), *now = a11y_tree_new();
    build_panel(old, S("Push"), false);
#define CHANGED(edit, flag)                                                                        \
    do {                                                                                           \
        build_panel(now, S("Push"), false);                                                        \
        A11yNode *n = &now->nodes.items[2];                                                        \
        edit;                                                                                      \
        CHECK_EQ(changes_of(old, now), (u32)(flag));                                               \
        CHECK(!a11y_tree_equal(old, now));                                                         \
    } while (0)
    CHANGED(n->label = S("Amend"), A11Y_CH_LABEL);
    CHANGED(n->value = S("2 files"), A11Y_CH_VALUE);
    CHANGED(n->state = A11Y_BUSY, A11Y_CH_STATE);
    CHANGED(n->rect.x += 1, A11Y_CH_RECT);
    CHANGED(n->rect.y += 1, A11Y_CH_RECT);
    CHANGED(n->rect.w += 1, A11Y_CH_RECT);
    CHANGED(n->rect.h += 1, A11Y_CH_RECT);
    CHANGED(n->order = 7, A11Y_CH_PLACE);
    CHANGED(n->parent = now->nodes.items[0].id, A11Y_CH_PLACE);
    CHANGED(n->role = A11Y_CHECKBOX, A11Y_CH_OTHER);
    CHANGED(n->actions |= A11Y_SHOW_MENU, A11Y_CH_OTHER);
    CHANGED(n->level = 2, A11Y_CH_OTHER);
    CHANGED(n->index = 2, A11Y_CH_OTHER);
    CHANGED(n->count = 9, A11Y_CH_OTHER);
    CHANGED(n->row = 3, A11Y_CH_OTHER);
    CHANGED(n->column = 3, A11Y_CH_OTHER);
    CHANGED(n->description = S("with a message"), A11Y_CH_OTHER);
    CHANGED(n->shortcut = S("cmd-enter"), A11Y_CH_OTHER);
    CHANGED(n->action = S("git-commit"), A11Y_CH_OTHER);
#undef CHANGED
    build_panel(now, S("Push"), false);
    CHECK(a11y_tree_equal(old, now));
    a11y_tree_free(old);
    a11y_tree_free(now);
}

TEST(a11y_diff_names_each_change_of_a_text) {
    A11yTree *old = a11y_tree_new(), *now = a11y_tree_new();
    Rope r;
    A11yLineSpot spots[2] = {{0, 100, 50}, {1, 120, 50}}, moved[2] = {{0, 100, 50}, {1, 140, 50}};
    A11yText *a = text_node(old, &r, "one\ntwo");
    a->spots = spots;
    a->spot_count = 2;
#define CHANGED(edit, flag)                                                                        \
    do {                                                                                           \
        a11y_tree_clear(now);                                                                      \
        A11yText *x = text_node(now, &r, "one\ntwo");                                              \
        x->spots = spots;                                                                          \
        x->spot_count = 2;                                                                         \
        edit;                                                                                      \
        CHECK_EQ(changes_of(old, now), (u32)(flag));                                               \
        CHECK(!a11y_tree_equal(old, now));                                                         \
    } while (0)
    CHANGED(x->head = 2, A11Y_CH_SELECTION);
    CHANGED(x->anchor = 2, A11Y_CH_SELECTION);
    CHANGED(x->edits = 4, A11Y_CH_TEXT);
    CHANGED(x->cursors = 3, A11Y_CH_OTHER);
    CHANGED(x->line_h = 18, A11Y_CH_OTHER);
    CHANGED(x->cell_w = 9, A11Y_CH_OTHER);
    CHANGED(x->tab_width = 8, A11Y_CH_OTHER);
    CHANGED(x->edit_at = 1, A11Y_CH_OTHER);
    CHANGED(x->edit_removed = 1, A11Y_CH_OTHER);
    CHANGED(x->edit_inserted = 1, A11Y_CH_OTHER);
    CHANGED(x->spots = moved, A11Y_CH_OTHER);
    CHANGED(x->spot_count = 1, A11Y_CH_OTHER);
#undef CHANGED
    // The same lines at the same places, in another array: nothing changed.
    a11y_tree_clear(now);
    A11yLineSpot copy[2] = {{0, 100, 50}, {1, 120, 50}};
    A11yText *same = text_node(now, &r, "one\ntwo");
    same->spots = copy;
    same->spot_count = 2;
    CHECK_EQ(changes_of(old, now), UINT32_MAX); // no event
    CHECK(a11y_tree_equal(old, now));
    // Other words of the same length are another text.
    a11y_tree_clear(now);
    A11yText *other = text_node(now, &r, "one\ntwi");
    other->spots = spots;
    other->spot_count = 2;
    CHECK_EQ(changes_of(old, now), (u32)A11Y_CH_TEXT);
    CHECK(!a11y_tree_equal(old, now));
    a11y_tree_free(old);
    a11y_tree_free(now);
}

TEST(a11y_hit_takes_the_left_and_top_edges_and_not_the_others) {
    A11yTree *t = a11y_tree_new();
    build_panel(t, S("Push"), false);
    // Commit is at 10,10 and 60 by 20.
    const A11yNode *hit = a11y_hit(t, 10, 10);
    CHECK(hit && str_eq(hit->label, S("Commit")));
    hit = a11y_hit(t, 69.5f, 29.5f);
    CHECK(hit && str_eq(hit->label, S("Commit")));
    hit = a11y_hit(t, 70, 10);
    CHECK(hit && !str_eq(hit->label, S("Commit")));
    hit = a11y_hit(t, 10, 30);
    CHECK(hit && !str_eq(hit->label, S("Commit")));
    a11y_tree_free(t);
}

TEST(a11y_unlabeled_stops_at_the_room_it_was_given) {
    A11yTree *t = a11y_tree_new();
    for (u64 id = 70; id < 73; id++) {
        A11yNode *n = a11y_add(t, id, A11Y_BUTTON, S(""), box(0, 0, 10, 10));
        n->actions = A11Y_PRESS;
    }
    u64 ids[3] = {0, 0, 4242};
    CHECK_EQ(a11y_unlabeled(t, ids, 2), 2);
    CHECK_EQ(ids[0], 70);
    CHECK_EQ(ids[1], 71);
    CHECK_EQ(ids[2], 4242); // not written past the room
    a11y_tree_free(t);
}

TEST(a11y_clear_starts_the_roots_again) {
    A11yTree *t = a11y_tree_new();
    build_panel(t, S("Push"), true);
    a11y_tree_clear(t);
    CHECK_EQ(t->nodes.len, 0);
    CHECK_EQ(a11y_add(t, 9, A11Y_WINDOW, S("Wye"), box(0, 0, 1, 1))->order, 0);
    CHECK_EQ(a11y_add(t, 10, A11Y_WINDOW, S("Wye"), box(0, 0, 1, 1))->order, 1);
    a11y_tree_free(t);
}

TEST(a11y_text_range_is_cut_before_a_character_not_inside_it) {
    A11yTree *t = a11y_tree_new();
    usize n = A11Y_RANGE_MAX + 2;
    char *big = malloc(n + 1);
    memset(big, 'a', n);
    memcpy(big + A11Y_RANGE_MAX - 1, "\xc3\xa9", 2); // é astride the limit
    big[n] = 0;
    Rope r;
    A11yText *x = text_node(t, &r, big);
    Arena *a = arena_new(0);
    Str got = a11y_text_range(x, A11Y_CHARS, 0, UINT32_MAX, a);
    CHECK_EQ(got.len, A11Y_RANGE_MAX - 1);
    CHECK(utf8_valid(got));
    arena_free(a);
    free(big);
    a11y_tree_free(t);
}

TEST(a11y_text_geometry_of_long_lines_tabs_and_points_outside) {
    A11yTree *t = a11y_tree_new();
    char *big = malloc(5001 + 8);
    memset(big, 'a', 5000);
    memcpy(big + 5000, "\nx\ty", 5);
    Rope r;
    A11yText *x = text_node(t, &r, big);
    x->cell_w = 10;
    x->line_h = 20;
    x->tab_width = 4;
    A11yLineSpot spots[2] = {{0, 100, 50}, {1, 120, 50}};
    x->spots = spots;
    x->spot_count = 2;
    // Past 4096 bytes into a line a column is not counted further.
    A11yRect far = a11y_text_range_rect(x, A11Y_CHARS, 4999, 1);
    CHECK(far.x == 50 + 4096 * 10);
    CHECK_EQ(a11y_text_index_at(x, A11Y_CHARS, 50 + 6000 * 10, 105), 4096);
    // A point above the first line is on the first line.
    CHECK_EQ(a11y_text_index_at(x, A11Y_CHARS, 0, 10), 0);
    CHECK_EQ(a11y_text_index_at(x, A11Y_CHARS, 71, 10), 2);
    // The last line's range has no line end to count.
    u32 start, len;
    a11y_text_line_range(x, A11Y_CHARS, 1, &start, &len);
    CHECK_EQ(start, 5001);
    CHECK_EQ(len, 3);
    // A tab width of nothing is one column, not a division by zero.
    x->tab_width = 0;
    A11yRect y = a11y_text_range_rect(x, A11Y_CHARS, 5003, 1);
    CHECK(y.x == 50 + 2 * 10);
    CHECK_EQ(a11y_text_index_at(x, A11Y_CHARS, 50 + 21, 125), 5003);
    x->spots = NULL;
    x->spot_count = 0;
    free(big);
    a11y_tree_free(t);
}

TEST(a11y_set_value_of_a_read_only_text_says_why) {
    A11yTree *t = a11y_tree_new();
    Rope r;
    text_node(t, &r, "kept");
    t->nodes.items[0].actions |= A11Y_SET_VALUE;
    A11yResolved out;
    const char *why = NULL;
    A11yRequest req = {.kind = A11Y_REQ_SET_VALUE, .id = 5, .value = S("new")};
    CHECK(a11y_request_resolve(t, A11Y_UTF16, &req, &out, &why));
    CHECK_STR(out.value, S("new"));
    t->nodes.items[0].state |= A11Y_READ_ONLY;
    why = NULL;
    CHECK(!a11y_request_resolve(t, A11Y_UTF16, &req, &out, &why));
    CHECK(why && strstr(why, "read-only"));
    a11y_tree_free(t);
}

TEST(a11y_clear_forgets_the_frame_before) {
    A11yTree *t = a11y_tree_new();
    Rope r;
    text_node(t, &r, "text");
    for (u32 i = 0; i < 40; i++) a11y_push(t, 5); // deeper than the stack: some are not kept
    t->focus = 5;
    a11y_tree_clear(t);
    CHECK_EQ(t->focus, 0);
    CHECK_EQ(t->depth, 0);
    CHECK_EQ(t->overflow, 0);
    CHECK_EQ(t->texts.len, 0);
    CHECK_EQ(a11y_scope(t), 0);
    // A push after it is kept, and a pop takes it back.
    a11y_push(t, 9);
    CHECK_EQ(a11y_scope(t), 9);
    a11y_pop(t);
    CHECK_EQ(a11y_scope(t), 0);
    a11y_tree_free(t);
    a11y_tree_free(NULL); // nothing to free
}

TEST(a11y_pushes_past_the_stack_are_popped_before_the_ones_kept) {
    A11yTree *t = a11y_tree_new();
    for (u32 i = 0; i < 34; i++) a11y_push(t, 100 + i);
    CHECK_EQ(t->depth, 32);
    CHECK_EQ(t->overflow, 2);
    CHECK_EQ(a11y_scope(t), 131);
    a11y_pop(t);
    a11y_pop(t);
    CHECK_EQ(t->overflow, 0);
    CHECK_EQ(a11y_scope(t), 131); // the two that were not kept
    a11y_pop(t);
    CHECK_EQ(a11y_scope(t), 130);
    a11y_tree_free(t);
}

TEST(a11y_is_below_follows_the_parents) {
    A11yTree *t = a11y_tree_new();
    build_panel(t, S("Push"), true);
    u64 win = t->nodes.items[0].id, panel = t->nodes.items[1].id, row = t->nodes.items[6].id;
    CHECK(a11y_is_below(t, row, win));
    CHECK(a11y_is_below(t, row, row)); // a node is below itself
    CHECK(a11y_is_below(t, row, 0));   // everything is below the top
    CHECK(a11y_is_below(t, 0, 0));
    CHECK(!a11y_is_below(t, win, panel));
    CHECK(!a11y_is_below(t, 0, panel));
    CHECK(!a11y_is_below(t, 999, panel)); // not in the tree
    CHECK(!a11y_is_below(t, 999, 0));
    a11y_tree_free(t);
}

TEST(a11y_apply_keeps_nothing_of_the_tree_the_events_came_from) {
    A11yTree *old = a11y_tree_new(), *now = a11y_tree_new();
    Rope r;
    A11yLineSpot spots[2] = {{0, 100, 50}, {1, 120, 50}};
    A11yText *x = text_node(now, &r, "one\ntwo");
    x->spots = spots;
    x->spot_count = 2;
    A11yNode *n = &now->nodes.items[0];
    n->value = a11y_str(now, S("a value"));
    n->description = a11y_str(now, S("a description"));
    n->shortcut = a11y_str(now, S("cmd-k"));
    n->action = a11y_str(now, S("an-action"));
    A11yEvents ev = {0};
    a11y_diff(old, now, &ev);
    CHECK_EQ(ev.len, 1);
    CHECK_EQ(ev.items[0].kind, A11Y_EV_ADDED);
    a11y_apply(old, ev.items, (u32)ev.len);
    CHECK(a11y_tree_equal(old, now));
    array_free(&ev);
    spots[1].y = 999; // the applied tree has its own
    a11y_tree_free(now);
    const A11yNode *got = a11y_find(old, 5);
    CHECK(got != NULL);
    CHECK_STR(got->label, S("main.c"));
    CHECK_STR(got->value, S("a value"));
    CHECK_STR(got->description, S("a description"));
    CHECK_STR(got->shortcut, S("cmd-k"));
    CHECK_STR(got->action, S("an-action"));
    CHECK_EQ(got->text, 0);
    CHECK_EQ(old->texts.len, 1);
    CHECK_EQ(old->texts.items[0].spot_count, 2);
    CHECK(old->texts.items[0].spots[1].y == 120);
    a11y_tree_free(old);
}

TEST(a11y_text_index_at_without_lines_and_past_the_text) {
    A11yTree *t = a11y_tree_new();
    Rope r;
    A11yText *x = text_node(t, &r, "h\xc3\xa9llo\nworld");
    x->head = 3;
    x->cell_w = 10;
    x->line_h = 20;
    // No line on screen: where the cursor is.
    CHECK_EQ(a11y_text_index_at(x, A11Y_CHARS, 500, 500), 2);
    // A line past the text's last: its end.
    A11yLineSpot spots[2] = {{0, 100, 50}, {7, 120, 50}};
    x->spots = spots;
    x->spot_count = 2;
    CHECK_EQ(a11y_text_index_at(x, A11Y_CHARS, 60, 125), 11);
    // Exactly at a line's top is on that line; past half a character is the next one.
    spots[1].line = 1;
    CHECK_EQ(a11y_text_index_at(x, A11Y_CHARS, 50, 120), 6);
    CHECK_EQ(a11y_text_index_at(x, A11Y_CHARS, 54, 100), 0);
    CHECK_EQ(a11y_text_index_at(x, A11Y_CHARS, 56, 100), 1);
    x->spots = NULL;
    x->spot_count = 0;
    a11y_tree_free(t);
}

TEST(a11y_request_resolved_says_its_kind_and_clamps_an_overflowing_range) {
    A11yTree *t = a11y_tree_new();
    Rope r;
    text_node(t, &r, "0123456789");
    A11yResolved out;
    const char *why = NULL;
    A11yRequest req = {.kind = A11Y_REQ_SET_SELECTION, .id = 5, .start = 4, .len = UINT32_MAX - 4};
    CHECK(a11y_request_resolve(t, A11Y_UTF16, &req, &out, &why));
    CHECK_EQ(out.kind, A11Y_REQ_SET_SELECTION);
    CHECK_EQ(out.start, 4);
    CHECK_EQ(out.end, 10);
    req.len = UINT32_MAX - 3; // start + len is past what a u32 holds
    CHECK(a11y_request_resolve(t, A11Y_UTF16, &req, &out, &why));
    CHECK_EQ(out.start, 4);
    CHECK_EQ(out.end, 10);
    req.len = 2;
    CHECK(a11y_request_resolve(t, A11Y_UTF16, &req, &out, &why));
    CHECK_EQ(out.end, 6);
    a11y_tree_free(t);
}

TEST(a11y_text_value_at_the_limit_and_line_ranges_past_the_last) {
    A11yTree *t = a11y_tree_new();
    Arena *a = arena_new(0);
    usize n = A11Y_VALUE_MAX;
    char *big = malloc(n + 2);
    memset(big, 'a', n + 1);
    big[n] = 0;
    Rope r;
    // Exactly the limit: all of it.
    A11yText *x = text_node(t, &r, big);
    CHECK_EQ(a11y_text_value(x, a).len, A11Y_VALUE_MAX);
    // One line longer than the limit: cut at the limit, on a character.
    a11y_tree_clear(t);
    big[n] = 'a';
    big[n + 1] = 0;
    memcpy(big + n - 1, "\xc3\xa9", 2);
    x = text_node(t, &r, big);
    Str cut = a11y_text_value(x, a);
    CHECK_EQ(cut.len, A11Y_VALUE_MAX - 1);
    CHECK(utf8_valid(cut));
    // A line that does not exist is the last one.
    a11y_tree_clear(t);
    x = text_node(t, &r, "ab\ncd\nef");
    u32 start, len;
    a11y_text_line_range(x, A11Y_CHARS, 2, &start, &len);
    CHECK_EQ(start, 6);
    CHECK_EQ(len, 2);
    a11y_text_line_range(x, A11Y_CHARS, 3, &start, &len);
    CHECK_EQ(start, 6);
    CHECK_EQ(len, 2);
    a11y_text_line_range(x, A11Y_CHARS, 1, &start, &len);
    CHECK_EQ(start, 3);
    CHECK_EQ(len, 3);
    free(big);
    arena_free(a);
    a11y_tree_free(t);
}

// --- sounds ---

TEST(a11y_sound_is_a_short_run_of_samples_that_starts_and_ends_at_nothing) {
    i16 *s = malloc(A11Y_SOUND_MAX * sizeof *s);
    // The lengths of the notes: 230, 120, 140 and 140 ms.
    static const usize k_len[A11Y_SOUND_COUNT] = {10143, 5292, 6174, 6174};
    for (u32 k = 0; k < A11Y_SOUND_COUNT; k++) {
        usize n = a11y_sound_render((A11ySound)k, 100, s, A11Y_SOUND_MAX);
        CHECK_EQ(n, k_len[k]);
        CHECK(n <= A11Y_SOUND_MAX);
        CHECK_EQ(s[0], 0);
        CHECK_EQ(s[n - 1], 0);
        CHECK(s[n - 2] > -200 && s[n - 2] < 200); // and nearly nothing just before
        i32 peak = 0;
        for (usize i = 0; i < n; i++) peak = MAX(peak, s[i] < 0 ? -s[i] : s[i]);
        // Loud enough to hear and never clipped: six tenths of the range at full volume.
        CHECK(peak > 19000 && peak <= 19661);
        // Half the volume is half as loud, and none is silence.
        usize half = a11y_sound_render((A11ySound)k, 50, s, A11Y_SOUND_MAX);
        CHECK_EQ(half, n);
        i32 peak_half = 0;
        for (usize i = 0; i < n; i++) peak_half = MAX(peak_half, s[i] < 0 ? -s[i] : s[i]);
        CHECK(peak_half > peak / 2 - 100 && peak_half <= peak / 2 + 1);
        a11y_sound_render((A11ySound)k, 0, s, A11Y_SOUND_MAX);
        for (usize i = 0; i < n; i++) peak_half = i ? MAX(peak_half, s[i]) : s[0];
        CHECK_EQ(peak_half, 0);
        // More than 100 is 100.
        a11y_sound_render((A11ySound)k, 900, s, A11Y_SOUND_MAX);
        i32 peak_over = 0;
        for (usize i = 0; i < n; i++) peak_over = MAX(peak_over, s[i] < 0 ? -s[i] : s[i]);
        CHECK_EQ(peak_over, peak);
        // No room for it all: what fits, and not a sample more.
        s[10] = 12345;
        CHECK_EQ(a11y_sound_render((A11ySound)k, 100, s, 10), 10);
        CHECK_EQ(s[10], 12345);
    }
    CHECK_EQ(a11y_sound_render(A11Y_SOUND_COUNT, 100, s, A11Y_SOUND_MAX), 0);
    free(s);
}

// Whether the samples of [from, to) go from below zero to zero or above about `cycles`
// times: the note's frequency times its length, give or take the one at an end.
static bool rises(const i16 *s, usize from, usize to, u32 cycles) {
    u32 n = 0;
    for (usize i = from + 1; i < to; i++) n += s[i - 1] < 0 && s[i] >= 0;
    return n + 1 >= cycles && n <= cycles + 1;
}

TEST(a11y_sounds_are_told_apart_by_their_notes) {
    i16 *s = malloc(A11Y_SOUND_MAX * sizeof *s);
    // An error falls: 330 Hz for 90 ms (3969 samples), then 220 Hz for 140 ms.
    usize n = a11y_sound_render(A11Y_SOUND_ERROR, 100, s, A11Y_SOUND_MAX);
    CHECK(rises(s, 0, 3969, 29));
    CHECK(rises(s, 3969, n, 30));
    // A warning is one note of 440 Hz.
    n = a11y_sound_render(A11Y_SOUND_WARNING, 100, s, A11Y_SOUND_MAX);
    CHECK(rises(s, 0, n, 52));
    // A breakpoint is two ticks of 880 Hz with silence between them.
    n = a11y_sound_render(A11Y_SOUND_BREAKPOINT, 100, s, A11Y_SOUND_MAX);
    CHECK(rises(s, 0, 2205, 43));
    for (usize i = 2205; i < 2205 + 1764; i++) CHECK_EQ(s[i], 0);
    CHECK(rises(s, 2205 + 1764, n, 43));
    // A fold rises: 520 Hz for 60 ms, then 780 Hz for 80 ms.
    n = a11y_sound_render(A11Y_SOUND_FOLD, 100, s, A11Y_SOUND_MAX);
    CHECK(rises(s, 0, 2646, 31));
    CHECK(rises(s, 2646, n, 62));
    // A note is at full strength 5 ms in, and not before.
    n = a11y_sound_render(A11Y_SOUND_WARNING, 100, s, A11Y_SOUND_MAX);
    i32 early = 0, later = 0;
    for (usize i = 0; i < 100; i++) early = MAX(early, s[i]);
    for (usize i = 220; i < 420; i++) later = MAX(later, s[i]);
    CHECK(early < 9000);
    CHECK(later > 19000);
    free(s);
}

TEST(a11y_line_sounds_are_the_worst_diagnostic_then_breakpoint_then_fold) {
    bool all[A11Y_SOUND_COUNT] = {true, true, true, true};
    A11ySound out[A11Y_SOUND_COUNT];
    CHECK_EQ(a11y_line_sounds((A11yLine){0}, all, out), 0);
    CHECK_EQ(a11y_line_sounds((A11yLine){.error = true, .warning = true}, all, out), 1);
    CHECK_EQ(out[0], A11Y_SOUND_ERROR);
    CHECK_EQ(a11y_line_sounds((A11yLine){.warning = true}, all, out), 1);
    CHECK_EQ(out[0], A11Y_SOUND_WARNING);
    CHECK_EQ(a11y_line_sounds((A11yLine){true, true, true, true}, all, out), 3);
    CHECK_EQ(out[0], A11Y_SOUND_ERROR);
    CHECK_EQ(out[1], A11Y_SOUND_BREAKPOINT);
    CHECK_EQ(out[2], A11Y_SOUND_FOLD);
    CHECK_EQ(a11y_line_sounds((A11yLine){.breakpoint = true}, all, out), 1);
    CHECK_EQ(out[0], A11Y_SOUND_BREAKPOINT);
    CHECK_EQ(a11y_line_sounds((A11yLine){.folded = true}, all, out), 1);
    CHECK_EQ(out[0], A11Y_SOUND_FOLD);
    // Each can be turned off; an error turned off does not let the warning through.
    for (u32 k = 0; k < A11Y_SOUND_COUNT; k++) {
        bool but_one[A11Y_SOUND_COUNT] = {true, true, true, true};
        but_one[k] = false;
        u32 n = a11y_line_sounds((A11yLine){true, true, true, true}, but_one, out);
        CHECK_EQ(n, k == A11Y_SOUND_WARNING ? 3 : 2);
        for (u32 i = 0; i < n; i++) CHECK(out[i] != (A11ySound)k);
        for (u32 i = 0; i < n; i++) CHECK(out[i] != A11Y_SOUND_WARNING);
        bool only[A11Y_SOUND_COUNT] = {0};
        only[k] = true;
        n = a11y_line_sounds((A11yLine){.warning = true, .breakpoint = true, .folded = true}, only,
                             out);
        CHECK_EQ(n, k == A11Y_SOUND_ERROR ? 0 : 1);
        if (n) CHECK_EQ(out[0], k);
    }
}
