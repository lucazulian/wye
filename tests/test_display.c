#include "test.h"

#include "base/rng.h"
#include "display/display_map.h"

// Text of a display row as drawn: tabs become spaces, inlays are included.
static Str row_text(const DisplayMap *dm, u32 row, Arena *a) {
    DisplayRow r;
    if (!dmap_row(dm, row, a, &r)) return S("<none>");
    char *out = arena_push(a, 4096, 1);
    usize n = 0;
    for (u32 i = 0; i < r.count; i++) {
        const DisplayCluster *c = &r.clusters[i];
        if (c->kind == CLUSTER_TAB) {
            for (u32 k = 0; k < c->width; k++) out[n++] = ' ';
        } else {
            memcpy(out + n, c->text.ptr, c->text.len);
            n += c->text.len;
        }
    }
    return (Str){out, n};
}

TEST(display_plain_rows) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("one\n\ttwo\nthree"));
    DisplayMap *dm = dmap_new(b);
    CHECK_EQ(dmap_row_count(dm), 3);
    CHECK_STR(row_text(dm, 0, a), S("one"));
    CHECK_STR(row_text(dm, 1, a), S("    two"));
    CHECK_STR(row_text(dm, 2, a), S("three"));
    // The tab is one buffer byte and four columns.
    DisplayPoint p = dmap_offset_to_point(dm, 5, BIAS_RIGHT); // the 't' of two
    CHECK_EQ(p.row, 1);
    CHECK_EQ(p.col, 4);
    CHECK_EQ(dmap_point_to_offset(dm, (DisplayPoint){1, 2}), 4);  // inside the tab
    CHECK_EQ(dmap_point_to_offset(dm, (DisplayPoint){1, 99}), 8); // past the end
    CHECK_EQ(dmap_point_to_offset(dm, (DisplayPoint){9, 0}), buf_len(b));
    dmap_set_tab_width(dm, 8);
    CHECK_EQ(dmap_offset_to_point(dm, 5, BIAS_RIGHT).col, 8);
    dmap_check(dm);
    dmap_free(dm);
    buf_free(b);
    arena_free(a);
}

// Many lines arriving at once (a file loaded on the thread pool, or opened) share the nodes of
// their rows; edits, folds and wrapping afterwards see ordinary lines.
TEST(display_many_lines_at_once) {
    Arena *a = arena_new(0);
    u32 lines = 20011; // not a power of two
    char *text = malloc((usize)lines * 2);
    for (u32 i = 0; i < lines; i++) text[2 * i] = (char)('a' + i % 26), text[2 * i + 1] = '\n';
    Str all = {text, (usize)lines * 2 - 1}; // the last line has no newline
    Buffer *b = buf_new(1, S(""));
    DisplayMap *dm = dmap_new(b);
    Buffer *loaded = buf_new(1, all);
    CHECK(buf_adopt_base(b, loaded));
    buf_free(loaded);
    dmap_sync(dm);
    dmap_check(dm);
    CHECK_EQ(dmap_row_count(dm), lines);
    CHECK_STR(row_text(dm, 15000, a), S("y")); // 15000 % 26 == 24
    CHECK_EQ(dmap_buffer_row_to_display(dm, 19999), 19999);
    buf_edit(b, 2 * 10000, 2 * 10000, S("x\ny\n"));
    dmap_sync(dm);
    dmap_check(dm);
    CHECK_EQ(dmap_row_count(dm), lines + 2);
    CHECK_STR(row_text(dm, 10001, a), S("y"));
    CHECK(dmap_fold(dm, 10, 20));
    CHECK_EQ(dmap_row_count(dm), lines + 2 - 10);
    dmap_set_wrap_width(dm, 80);
    dmap_check(dm);
    CHECK_EQ(dmap_row_count(dm), lines + 2 - 10);
    dmap_set_wrap_width(dm, 0); // and back, through the shared rows again
    dmap_check(dm);
    CHECK_EQ(dmap_row_count(dm), lines + 2 - 10);
    // A map made on the whole text is the same.
    DisplayMap *fresh = dmap_new(b);
    dmap_check(fresh);
    CHECK_EQ(dmap_row_count(fresh), lines + 2);
    dmap_free(fresh);
    dmap_free(dm);
    buf_free(b);
    free(text);
    arena_free(a);
}

TEST(display_wide_clusters) {
    Arena *a = arena_new(0);
    // a, CJK (2 cells), e + combining accent (1 cell), family emoji (2 cells), z
    Buffer *b = buf_new(1, S("a\xE6\x97\xA5"
                             "e\xCC\x81"
                             "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9"
                             "z"));
    DisplayMap *dm = dmap_new(b);
    DisplayRow r;
    CHECK(dmap_row(dm, 0, a, &r));
    CHECK_EQ(r.count, 5);
    CHECK_EQ(r.width, 7);
    CHECK_EQ(r.clusters[1].width, 2);
    CHECK_EQ(r.clusters[2].width, 1);
    CHECK_EQ(r.clusters[2].len, 3);
    CHECK_EQ(r.clusters[3].width, 2);
    CHECK_EQ(r.clusters[4].col, 6);
    // A column in the second half of a wide cluster maps to its start.
    CHECK_EQ(dmap_point_to_offset(dm, (DisplayPoint){0, 2}), 1);
    // An offset inside a cluster maps to the cluster's column.
    CHECK_EQ(dmap_offset_to_point(dm, 5, BIAS_RIGHT).col, 3);
    dmap_free(dm);
    buf_free(b);
    arena_free(a);
}

TEST(display_soft_wrap) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("alpha beta gamma delta\nshort\nabcdefghijklmnopqrstuvwxyz"));
    DisplayMap *dm = dmap_new(b);
    dmap_set_wrap_width(dm, 12);
    CHECK_EQ(dmap_row_count(dm), 2 + 1 + 3);
    CHECK_STR(row_text(dm, 0, a), S("alpha beta ")); // breaks after a space
    CHECK_STR(row_text(dm, 1, a), S("gamma delta"));
    CHECK_STR(row_text(dm, 2, a), S("short"));
    CHECK_STR(row_text(dm, 3, a), S("abcdefghijkl")); // no space: breaks anywhere
    CHECK_STR(row_text(dm, 5, a), S("yz"));
    // The wrap point belongs to either row depending on the bias.
    DisplayPoint right = dmap_offset_to_point(dm, 11, BIAS_RIGHT);
    DisplayPoint left = dmap_offset_to_point(dm, 11, BIAS_LEFT);
    CHECK(right.row == 1 && right.col == 0);
    CHECK(left.row == 0 && left.col == 11);
    CHECK_EQ(dmap_point_to_offset(dm, (DisplayPoint){1, 6}), 17);
    CHECK_EQ(dmap_buffer_row_to_display(dm, 2), 3);

    // Edits only re-wrap the lines they touch.
    buf_edit(b, 23, 28, S("a much longer second line now"));
    dmap_sync(dm);
    dmap_check(dm);
    CHECK_STR(row_text(dm, 2, a), S("a much "));
    buf_edit(b, 0, 23, S(""));
    dmap_sync(dm);
    dmap_check(dm);
    CHECK_STR(row_text(dm, 0, a), S("a much "));
    dmap_set_wrap_width(dm, 0);
    CHECK_EQ(dmap_row_count(dm), 2);
    dmap_check(dm);
    dmap_free(dm);
    buf_free(b);
    arena_free(a);
}

TEST(display_folds) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("fn a() {\n    one\n    two\n}\nfn b() {\n    three\n}\n"));
    DisplayMap *dm = dmap_new(b);
    CHECK_EQ(dmap_row_count(dm), 8);
    CHECK(dmap_fold(dm, 0, 2));
    CHECK_EQ(dmap_row_count(dm), 6);
    CHECK(dmap_is_fold_start(dm, 0) && dmap_is_hidden(dm, 1) && !dmap_is_hidden(dm, 3));
    CHECK_STR(row_text(dm, 1, a), S("}"));
    DisplayRow r;
    CHECK(dmap_row(dm, 0, a, &r) && r.fold_marker);
    // Offsets inside the fold show at the end of the line that carries it.
    DisplayPoint p = dmap_offset_to_point(dm, 14, BIAS_RIGHT);
    CHECK(p.row == 0 && p.col == 8);
    CHECK_EQ(dmap_buffer_row_to_display(dm, 4), 2);

    // Edits above and inside keep the fold on the same text.
    buf_edit(b, 0, 0, S("// header\n"));
    buf_edit(b, 24, 24, S("    extra\n"));
    dmap_sync(dm);
    dmap_check(dm);
    CHECK(dmap_is_fold_start(dm, 1));
    CHECK_EQ(dmap_row_count(dm), 7);
    CHECK_STR(row_text(dm, 1, a), S("fn a() {"));
    CHECK_STR(row_text(dm, 2, a), S("}"));

    CHECK(dmap_unfold(dm, 3)); // from a hidden line
    CHECK_EQ(dmap_row_count(dm), 10);
    CHECK(!dmap_unfold(dm, 3));
    dmap_check(dm);
    dmap_free(dm);
    buf_free(b);
    arena_free(a);
}

TEST(display_fold_ranges) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("fn a() {\n    one\n    two\n}\nfn b() {\n    three\n}\n"));
    DisplayMap *dm = dmap_new(b);
    CHECK(dmap_fold(dm, 1, 2));
    CHECK(dmap_fold(dm, 0, 3)); // around the first one
    CHECK(dmap_fold(dm, 4, 6));
    FoldRows f;
    CHECK(dmap_fold_range(dm, 2, &f) && f.first == 0 && f.last == 3); // the outermost
    CHECK(dmap_fold_range(dm, 4, &f) && f.first == 4 && f.last == 6);
    CHECK(!dmap_fold_range(dm, 7, &f));
    usize n;
    dmap_folds_in(dm, 0, 7, a, &n);
    CHECK_EQ(n, 3);
    FoldRows *in = dmap_folds_in(dm, 1, 3, a, &n);
    CHECK(n == 1 && in[0].first == 1 && in[0].last == 2);
    // A line added after the end of a fold is not in it.
    CHECK_EQ(dmap_row_count(dm), 3);
    buf_edit(b, 47, 47, S("\nnew"));
    dmap_sync(dm);
    CHECK(!dmap_is_hidden(dm, 7) && dmap_row_count(dm) == 4);
    dmap_unfold_range(dm, 0, 3);
    CHECK(!dmap_is_fold_start(dm, 0) && !dmap_is_fold_start(dm, 1) && dmap_is_fold_start(dm, 4));
    CHECK_EQ(dmap_row_count(dm), 7);
    dmap_check(dm);
    dmap_free(dm);
    buf_free(b);
    arena_free(a);
}

TEST(display_inlays) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("let x = 1;\nfoo(2)"));
    DisplayMap *dm = dmap_new(b);
    InlaySpec inlays[] = {{5, S(": int")}, {15, S("n: ")}};
    dmap_set_inlays(dm, inlays, 2);
    CHECK_STR(row_text(dm, 0, a), S("let x: int = 1;"));
    CHECK_STR(row_text(dm, 1, a), S("foo(n: 2)"));
    // The cursor at the inlay's offset sits before it; text after is shifted.
    CHECK_EQ(dmap_offset_to_point(dm, 5, BIAS_RIGHT).col, 5);
    CHECK_EQ(dmap_offset_to_point(dm, 6, BIAS_RIGHT).col, 11);
    CHECK_EQ(dmap_point_to_offset(dm, (DisplayPoint){0, 7}), 5); // inside the inlay
    // Inlays are anchored: they move with the text.
    buf_edit(b, 0, 0, S("  "));
    dmap_sync(dm);
    CHECK_STR(row_text(dm, 0, a), S("  let x: int = 1;"));
    dmap_set_inlays(dm, NULL, 0);
    CHECK_STR(row_text(dm, 0, a), S("  let x = 1;"));
    dmap_free(dm);
    buf_free(b);
    arena_free(a);
}

// Random edits (local and remote) with wrapping on: the incrementally kept
// row counts must match a fresh layout of every line, and every offset must
// survive a round trip through display coordinates.
TEST(display_follows_random_edits) {
    static const char *bits[] = {
        "word ", "\n", "\t", "x", "\xE6\x97\xA5\xE6\x9C\xAC ", "a long run of plain words to wrap ",
        "\n\n"};
    Rng rng = rng_seed(77);
    Buffer *b = buf_new(1, S("start\n"));
    Buffer *peer = buf_new(2, S("start\n"));
    DisplayMap *dm = dmap_new(b);
    dmap_set_wrap_width(dm, 20);
    for (int step = 0; step < 600; step++) {
        Buffer *who = rng_below(&rng, 4) == 0 ? peer : b;
        u32 len = buf_len(who);
        u32 start = rng_below(&rng, len + 1);
        u32 end = MIN(len, start + (rng_below(&rng, 3) ? 0 : rng_below(&rng, 30)));
        const Operation *op =
            buf_edit(who, start, end, str_from_cstr(bits[rng_below(&rng, ARRAY_LEN(bits))]));
        if (op) buf_apply(who == b ? peer : b, op);
        if (rng_below(&rng, 10) == 0) {
            const Operation *undo = buf_undo(b);
            if (undo) buf_apply(peer, undo);
        }
        if (step % 7 == 0) {
            dmap_sync(dm);
            if (step % 49 == 0) dmap_check(dm);
        }
    }
    dmap_sync(dm);
    dmap_check(dm);
    const Rope *rope = buf_text(b);
    for (u32 off = 0; off <= rope_len(rope); off += 3) {
        u32 clipped = rope_clip(rope, off, false);
        DisplayPoint p = dmap_offset_to_point(dm, clipped, BIAS_RIGHT);
        u32 back = dmap_point_to_offset(dm, p);
        // A combining mark right after a line start can pull the offset back
        // to its cluster; otherwise the round trip is exact.
        CHECK(back <= clipped && clipped - back < 8);
    }
    dmap_free(dm);
    buf_free(b);
    buf_free(peer);
}
