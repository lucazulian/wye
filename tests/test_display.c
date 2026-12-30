#include "test.h"
#include "display/indent_guides.h"
#include "display/minimap.h"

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

TEST(display_row_starts_read_only_the_beginning_of_long_lines) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("abcdefgh\nij\nklmnopqr"));
    DisplayMap *dm = dmap_new(b);
    DisplayRow rows[8];
    CHECK_EQ(dmap_row_starts(dm, 0, 8, 3, a, rows), 3);
    CHECK_EQ(rows[0].count, 3);
    CHECK_EQ(rows[1].count, 2);
    CHECK_EQ(rows[2].start, 12);
    CHECK_EQ(rows[2].end, 15);
    CHECK_EQ(dmap_row_starts(dm, 1, 1, 3, a, rows), 1);
    CHECK_EQ(rows[0].buffer_row, 1);
    CHECK_EQ(dmap_row_starts(dm, 3, 8, 3, a, rows), 0);
    CHECK(!dmap_row(dm, 3, a, rows));
    // A character is not cut in two, and an empty line is a row of no width.
    Buffer *u = buf_new(1, S("ab\xc3\xa0"
                             "cd\n\nx"));
    DisplayMap *cut = dmap_new(u);
    CHECK_EQ(dmap_row_starts(cut, 0, 8, 3, a, rows), 3);
    CHECK_EQ(rows[0].count, 2);
    CHECK_EQ(rows[0].end, 2);
    CHECK_EQ(rows[1].width, 0);
    dmap_free(cut);
    buf_free(u);
    // A wrapped line keeps all its rows, from any of them on.
    Buffer *w = buf_new(1, S("0123456789abcdefghijklmno\nij"));
    DisplayMap *wrapped = dmap_new(w);
    dmap_set_wrap_width(wrapped, 10);
    dmap_sync(wrapped);
    CHECK_EQ(dmap_row_starts(wrapped, 1, 8, 3, a, rows), 3);
    CHECK_EQ(rows[0].start, 10);
    CHECK_EQ(rows[0].segment, 1);
    CHECK_EQ(rows[0].count, 10);
    CHECK_EQ(rows[1].start, 20);
    CHECK_EQ(rows[1].count, 5);
    CHECK_EQ(rows[2].buffer_row, 1);
    dmap_free(wrapped);
    buf_free(w);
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

// --- indent guides ---------------------------------------------------------------------------

TEST(indent_guides_of_rows_with_text_reach_their_own_indentation) {
    u32 indent[] = {0, 4, 8, 4, 0};
    bool blank[] = {false, false, false, false, false};
    u32 extent[5];
    indent_guide_extents(indent, blank, 5, extent);
    for (u32 i = 0; i < 5; i++) CHECK_EQ(extent[i], indent[i]);
}

TEST(indent_guides_go_through_blank_rows_as_far_as_the_less_indented_neighbour) {
    //           text  blank  text  blank blank text  blank
    u32 indent[] = {8, 0, 8, 2, 0, 4, 0};
    bool blank[] = {false, true, false, true, true, false, true};
    u32 extent[7];
    indent_guide_extents(indent, blank, 7, extent);
    CHECK_EQ(extent[0], 8);
    CHECK_EQ(extent[1], 8); // between two rows at 8
    CHECK_EQ(extent[2], 8);
    CHECK_EQ(extent[3], 4); // between 8 above and 4 below: its own blanks do not count
    CHECK_EQ(extent[4], 4);
    CHECK_EQ(extent[5], 4);
    CHECK_EQ(extent[6], 4); // nothing below: what is above
}

TEST(indent_guides_of_blank_rows_at_the_top_take_what_is_below) {
    u32 indent[] = {0, 0, 6};
    bool blank[] = {true, true, false};
    u32 extent[3];
    indent_guide_extents(indent, blank, 3, extent);
    CHECK_EQ(extent[0], 6);
    CHECK_EQ(extent[1], 6);
    CHECK_EQ(extent[2], 6);
    // Nothing but blank rows, and no rows at all.
    u32 none[] = {3, 9};
    bool all[] = {true, true};
    indent_guide_extents(none, all, 2, extent);
    CHECK_EQ(extent[0], 0);
    CHECK_EQ(extent[1], 0);
    extent[0] = 77;
    indent_guide_extents(none, all, 0, extent);
    CHECK_EQ(extent[0], 77);
}

TEST(indent_guides_are_counted_from_column_zero_every_step) {
    CHECK_EQ(indent_guide_count(0, 4), 0);
    CHECK_EQ(indent_guide_count(1, 4), 1);
    CHECK_EQ(indent_guide_count(4, 4), 1);
    CHECK_EQ(indent_guide_count(5, 4), 2);
    CHECK_EQ(indent_guide_count(8, 4), 2);
    CHECK_EQ(indent_guide_count(9, 4), 3);
    CHECK_EQ(indent_guide_count(6, 2), 3);
    CHECK_EQ(indent_guide_count(3, 1), 3);
    CHECK_EQ(indent_guide_count(8, 0), 0);
}

// --- minimap ---------------------------------------------------------------------------------

TEST(minimap_shows_every_row_of_a_text_that_fits) {
    CHECK_EQ(minimap_first_row(0, 100, 0.5), 0);
    CHECK_EQ(minimap_first_row(40, 100, 0), 0);
    CHECK_EQ(minimap_first_row(40, 100, 1), 0);
    CHECK_EQ(minimap_first_row(100, 100, 1), 0);
}

TEST(minimap_window_moves_with_the_scrolling) {
    // 1000 rows, 200 lines in the strip: from row 0 at the top to row 800 at the bottom.
    CHECK_EQ(minimap_first_row(1000, 200, 0), 0);
    CHECK_EQ(minimap_first_row(1000, 200, 1), 800);
    CHECK_EQ(minimap_first_row(1000, 200, 0.5), 400);
    CHECK_EQ(minimap_first_row(1000, 200, 0.25), 200);
    CHECK_EQ(minimap_first_row(101, 100, 0.49), 0);
    CHECK_EQ(minimap_first_row(101, 100, 0.5), 1);
    // Out of range, or no number at all: the nearer end.
    CHECK_EQ(minimap_first_row(1000, 200, -3), 0);
    CHECK_EQ(minimap_first_row(1000, 200, 7), 800);
    CHECK_EQ(minimap_first_row(1000, 200, 0.0 / 0.0), 0);
    CHECK_EQ(minimap_first_row(1000, 0, 1), 1000);
}

TEST(minimap_row_under_a_point) {
    CHECK_EQ(minimap_row_at(0, 50, 0, 2), 0);
    CHECK_EQ(minimap_row_at(0, 50, 1.9f, 2), 0);
    CHECK_EQ(minimap_row_at(0, 50, 2, 2), 1);
    CHECK_EQ(minimap_row_at(0, 50, 21, 2), 10);
    CHECK_EQ(minimap_row_at(400, 1000, 21, 2), 410);
    // Below the last line, above the first, and what makes no sense.
    CHECK_EQ(minimap_row_at(0, 50, 5000, 2), 49);
    CHECK_EQ(minimap_row_at(0, 50, 100, 2), 49);
    CHECK_EQ(minimap_row_at(0, 50, 98, 2), 49);
    CHECK_EQ(minimap_row_at(0, 50, 97.9f, 2), 48);
    CHECK_EQ(minimap_row_at(7, 50, -4, 2), 7);
    CHECK_EQ(minimap_row_at(7, 50, 10, 0), 7);
    CHECK_EQ(minimap_row_at(7, 50, 10, -1), 7);
    CHECK_EQ(minimap_row_at(90, 50, 10, 2), 49);
    CHECK_EQ(minimap_row_at(0, 0, 10, 2), 0);
    // A first row at or past the end of the text is the last row, wherever the point is.
    CHECK_EQ(minimap_row_at(50, 50, 0, 2), 49);
    CHECK_EQ(minimap_row_at(90, 50, -1, 2), 49);
    CHECK_EQ(minimap_row_at(50, 50, 10, 2), 49);
    // Lines thinner than a pixel, and a point less than a pixel down.
    CHECK_EQ(minimap_row_at(0, 50, 1, 0.5f), 2);
    CHECK_EQ(minimap_row_at(0, 50, 0.5f, 0.25f), 2);
    CHECK_EQ(minimap_row_at(0, 50, 0.0f / 0.0f, 2), 0);
}

TEST(minimap_click_puts_the_row_in_the_middle) {
    // 30 rows on screen of 1000: row 500 in the middle means 485 at the top.
    CHECK_EQ(minimap_top_for(500, 30, 1000), 485);
    CHECK_EQ(minimap_top_for(15, 30, 1000), 0);
    CHECK_EQ(minimap_top_for(16, 30, 1000), 1);
    CHECK_EQ(minimap_top_for(3, 30, 1000), 0);
    CHECK_EQ(minimap_top_for(12, 30, 1000), 0);
    CHECK_EQ(minimap_top_for(14, 30, 1000), 0);
    CHECK_EQ(minimap_top_for(999, 30, 1000), 970);
    CHECK_EQ(minimap_top_for(985, 30, 1000), 970);
    CHECK_EQ(minimap_top_for(984, 30, 1000), 969);
    // A text shorter than the screen does not scroll.
    CHECK_EQ(minimap_top_for(10, 30, 20), 0);
    CHECK_EQ(minimap_top_for(10, 30, 30), 0);
    CHECK_EQ(minimap_top_for(0, 0, 10), 0);
    CHECK_EQ(minimap_top_for(4, 1, 10), 4);
}

TEST(minimap_band_dragged_scrolls_in_proportion) {
    CHECK(minimap_dragged(0, 50, 200) == 0.25);
    CHECK(minimap_dragged(0.5, 50, 200) == 0.75);
    CHECK(minimap_dragged(0.5, -50, 200) == 0.25);
    CHECK(minimap_dragged(0.5, 0, 200) == 0.5);
    // Past either end the text stops.
    CHECK(minimap_dragged(0.5, 500, 200) == 1);
    CHECK(minimap_dragged(0.5, -500, 200) == 0);
    // A band with nowhere to go stays where it is.
    CHECK(minimap_dragged(0.5, 30, 0) == 0.5);
    CHECK(minimap_dragged(0.5, 30, -4) == 0.5);
    CHECK(minimap_dragged(0.5, 0.25f, 0.5f) == 1);
}
