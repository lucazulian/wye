#include "test.h"

#include "workspace/conflict.h"

#include <stdlib.h>
#include <string.h>

static Str span(Str text, ConflictSpan s) {
    return str_sub(text, s.start, s.end);
}

TEST(conflict_parses_a_merge_region) {
    Str t = S("a\n"
              "<<<<<<< HEAD\n"
              "ours 1\nours 2\n"
              "=======\n"
              "theirs\n"
              ">>>>>>> env/prod\n"
              "z\n");
    ConflictRegions r = {0};
    conflict_parse(t, &r);
    CHECK_EQ(r.len, 1);
    if (r.len == 1) {
        ConflictRegion c = r.items[0];
        CHECK_EQ(c.whole.start, 2);
        CHECK_EQ(c.whole.end, t.len - 2);
        CHECK_STR(span(t, c.ours), S("ours 1\nours 2\n"));
        CHECK_STR(span(t, c.theirs), S("theirs\n"));
        CHECK_STR(span(t, c.ours_label), S("HEAD"));
        CHECK_STR(span(t, c.theirs_label), S("env/prod"));
        CHECK(!c.has_base);
        CHECK(!c.open_end);
        CHECK_EQ(c.base.end - c.base.start, 0);
    }
    array_free(&r);
}

TEST(conflict_parses_diff3_with_its_base) {
    Str t = S("<<<<<<< HEAD\n"
              "  alias A.CostCenters\n"
              "||||||| 3c86260a37\n"
              "=======\n"
              "  alias A.CashProvisionalBalance\n"
              ">>>>>>> env/prod\n");
    ConflictRegions r = {0};
    conflict_parse(t, &r);
    CHECK_EQ(r.len, 1);
    if (r.len == 1) {
        ConflictRegion c = r.items[0];
        CHECK(c.has_base);
        CHECK_STR(span(t, c.base_label), S("3c86260a37"));
        CHECK_STR(span(t, c.base), S(""));
        CHECK_STR(span(t, c.ours), S("  alias A.CostCenters\n"));
        CHECK_STR(span(t, c.theirs), S("  alias A.CashProvisionalBalance\n"));
        CHECK_EQ(c.whole.start, 0);
        CHECK_EQ(c.whole.end, t.len);
    }
    array_free(&r);
}

TEST(conflict_resolves_each_choice) {
    Str t = S("x\n<<<<<<< HEAD\nmine\n||||||| base\nold\n=======\nyours\n>>>>>>> other\ny\n");
    ConflictRegions r = {0};
    conflict_parse(t, &r);
    CHECK_EQ(r.len, 1);
    Arena *a = arena_new(0);
    if (r.len == 1) {
        CHECK_STR(conflict_resolve(t, &r.items[0], CONFLICT_OURS, a), S("mine\n"));
        CHECK_STR(conflict_resolve(t, &r.items[0], CONFLICT_THEIRS, a), S("yours\n"));
        CHECK_STR(conflict_resolve(t, &r.items[0], CONFLICT_BOTH, a), S("mine\nyours\n"));
        CHECK_STR(conflict_resolve(t, &r.items[0], CONFLICT_BASE, a), S("old\n"));
    }
    // Without a base, the base choice keeps ours.
    Str two = S("<<<<<<< a\nmine\n=======\nyours\n>>>>>>> b\n");
    conflict_parse(two, &r);
    CHECK_EQ(r.len, 1);
    if (r.len == 1) CHECK_STR(conflict_resolve(two, &r.items[0], CONFLICT_BASE, a), S("mine\n"));
    arena_free(a);
    array_free(&r);
}

TEST(conflict_at_the_end_of_a_file_without_newline) {
    Str t = S("a\n<<<<<<< HEAD\nmine\n=======\nyours\n>>>>>>> b");
    ConflictRegions r = {0};
    conflict_parse(t, &r);
    CHECK_EQ(r.len, 1);
    Arena *a = arena_new(0);
    if (r.len == 1) {
        CHECK(r.items[0].open_end);
        CHECK_EQ(r.items[0].whole.end, t.len);
        CHECK_STR(span(t, r.items[0].theirs_label), S("b"));
        CHECK_STR(conflict_resolve(t, &r.items[0], CONFLICT_THEIRS, a), S("yours"));
        CHECK_STR(conflict_resolve(t, &r.items[0], CONFLICT_BOTH, a), S("mine\nyours"));
        CHECK_EQ(conflict_index_at(r.items, r.len, (u32)t.len), 0);
    }
    // After the second of two regions, the second.
    Str two = S("<<<<<<< a\nx\n=======\ny\n>>>>>>> b\n<<<<<<< a\nx\n=======\ny\n>>>>>>> b");
    conflict_parse(two, &r);
    CHECK_EQ(r.len, 2);
    if (r.len == 2) CHECK_EQ(conflict_index_at(r.items, r.len, (u32)two.len), 1);
    arena_free(a);
    array_free(&r);
}

TEST(conflict_ignores_what_is_not_a_region) {
    ConflictRegions r = {0};
    // Never closed; out of order; markers of eight; markers not at the start of a line; a
    // separator with text after it; a marker glued to its label.
    const char *const texts[] = {
        "<<<<<<< a\nx\n=======\ny\n",
        ">>>>>>> b\n=======\n<<<<<<< a\n",
        "<<<<<<< a\nx\n>>>>>>> b\n",
        "<<<<<<<< a\nx\n========\ny\n>>>>>>>> b\n",
        " <<<<<<< a\nx\n=======\ny\n>>>>>>> b\n",
        "<<<<<<< a\nx\n======= no\ny\n>>>>>>> b\n",
        "<<<<<<<a\nx\n=======\ny\n>>>>>>> b\n",
        "<<<<<<x a\nx\n=======\ny\n>>>>>>> b\n",
        "<<xxxxx a\nx\n=======\ny\n>>>>>>> b\n",
        "x<<<<<< a\nx\n=======\ny\n>>>>>>> b\n",
        "<<<<<<< a\nx\n= =====\ny\n>>>>>>> b\n",
        "<<<<<<< a\nx\n||||||| o\n||||||| o\n=======\ny\n>>>>>>> b\n",
        "",
        "<<<<<<",
    };
    for (usize i = 0; i < ARRAY_LEN(texts); i++) {
        conflict_parse(str_from_cstr(texts[i]), &r);
        CHECK_EQ(r.len, 0);
    }
    array_free(&r);
}

TEST(conflict_keeps_the_last_opening_and_parses_several) {
    Str t = S("<<<<<<< stray\n"
              "<<<<<<< HEAD\na\n=======\nb\n>>>>>>> x\n"
              "between\n"
              "<<<<<<< HEAD\r\nc\r\n=======  \r\n\r\n>>>>>>> y  \r\n");
    ConflictRegions r = {0};
    conflict_parse(t, &r);
    CHECK_EQ(r.len, 2);
    if (r.len == 2) {
        CHECK_EQ(r.items[0].whole.start, 14);
        CHECK_STR(span(t, r.items[0].ours), S("a\n"));
        CHECK_STR(span(t, r.items[1].ours), S("c\r\n"));
        CHECK_STR(span(t, r.items[1].theirs), S("\r\n"));
        CHECK_STR(span(t, r.items[1].ours_label), S("HEAD"));
        CHECK_STR(span(t, r.items[1].theirs_label), S("y"));
        CHECK(r.items[0].whole.end <= r.items[1].whole.start);
    }
    // A separator inside their lines is their text.
    conflict_parse(S("<<<<<<<\na\n=======\nb\n=======\n>>>>>>>\n"), &r);
    CHECK_EQ(r.len, 1);
    if (r.len == 1) {
        CHECK_EQ(r.items[0].ours_label.end - r.items[0].ours_label.start, 0);
        CHECK_EQ(r.items[0].theirs.end - r.items[0].theirs.start, 10);
    }
    array_free(&r);
}

// A marker that ends the text is read without a byte past it (ASan would say so).
TEST(conflict_reads_nothing_past_the_text) {
    const char *const texts[] = {"<<<<<<<", "x\n=======", "<<<<<<< a\nx\n=======\ny\n>>>>>>>"};
    ConflictRegions r = {0};
    for (usize i = 0; i < ARRAY_LEN(texts); i++) {
        usize n = strlen(texts[i]);
        char *exact = malloc(n);
        memcpy(exact, texts[i], n);
        conflict_parse((Str){exact, n}, &r);
        CHECK_EQ(r.len, i == 2 ? 1 : 0);
        free(exact);
    }
    array_free(&r);
}

TEST(conflict_labels_without_blanks_around_them) {
    Str t = S("<<<<<<<  \nx\n======= \t\ny\n>>>>>>> \tfeature/x \t\n");
    ConflictRegions r = {0};
    conflict_parse(t, &r);
    CHECK_EQ(r.len, 1);
    if (r.len == 1) {
        CHECK_EQ(r.items[0].ours_label.start, 7);
        CHECK_EQ(r.items[0].ours_label.end, 7);
        CHECK_STR(span(t, r.items[0].theirs_label), S("feature/x"));
        CHECK_STR(span(t, r.items[0].theirs), S("y\n"));
    }
    array_free(&r);
}

TEST(conflict_parts_and_index_of_an_offset) {
    Str t = S("x\n<<<<<<< o\nA\n||||||| b\nB\n=======\nC\n>>>>>>> t\ny\n");
    ConflictRegions r = {0};
    conflict_parse(t, &r);
    CHECK_EQ(r.len, 1);
    if (r.len == 1) {
        const ConflictRegion *c = &r.items[0];
        bool marker;
        CHECK_EQ(conflict_part_at(c, 0, &marker), CONFLICT_PART_NONE);
        CHECK_EQ(conflict_part_at(c, 2, &marker), CONFLICT_PART_OURS);
        CHECK(marker);
        CHECK_EQ(conflict_part_at(c, (u32)str_find(t, S("A")), &marker), CONFLICT_PART_OURS);
        CHECK(!marker);
        CHECK_EQ(conflict_part_at(c, (u32)str_find(t, S("|||")), &marker), CONFLICT_PART_BASE);
        CHECK(marker);
        CHECK_EQ(conflict_part_at(c, (u32)str_find(t, S("B")), &marker), CONFLICT_PART_BASE);
        CHECK(!marker);
        CHECK_EQ(conflict_part_at(c, (u32)str_find(t, S("===")), &marker), CONFLICT_PART_THEIRS);
        CHECK(marker);
        CHECK_EQ(conflict_part_at(c, (u32)str_find(t, S("C")), &marker), CONFLICT_PART_THEIRS);
        CHECK(!marker);
        CHECK_EQ(conflict_part_at(c, (u32)str_find(t, S(">>>")), &marker), CONFLICT_PART_THEIRS);
        CHECK(marker);
        CHECK_EQ(conflict_part_at(c, c->whole.end, &marker), CONFLICT_PART_NONE);
        CHECK_EQ(conflict_index_at(r.items, r.len, 0), -1);
        CHECK_EQ(conflict_index_at(r.items, r.len, 2), 0);
        CHECK_EQ(conflict_index_at(r.items, r.len, c->whole.end - 1), 0);
        CHECK_EQ(conflict_index_at(r.items, r.len, c->whole.end), -1);
        CHECK_EQ(conflict_index_at(r.items, 0, 2), -1);
    }
    array_free(&r);
}

TEST(conflict_names_its_marker_lines) {
    Str three = S("x\n<<<<<<< o\nA\n||||||| b\nB\n=======\nC\n>>>>>>> t\ny\n");
    Str two = S("<<<<<<< o\n=======\n>>>>>>> t");
    ConflictRegions r = {0};
    conflict_parse(three, &r);
    CHECK_EQ(r.len, 1);
    if (r.len == 1) {
        const ConflictRegion *c = &r.items[0];
        CHECK_EQ(conflict_marker_at(c, 0), CONFLICT_MARKER_NONE);
        CHECK_EQ(conflict_marker_at(c, 2), CONFLICT_MARKER_OURS);
        CHECK_EQ(conflict_marker_at(c, (u32)str_find(three, S("A"))), CONFLICT_MARKER_NONE);
        CHECK_EQ(conflict_marker_at(c, (u32)str_find(three, S("|"))), CONFLICT_MARKER_BASE);
        CHECK_EQ(conflict_marker_at(c, (u32)str_find(three, S("B"))), CONFLICT_MARKER_NONE);
        CHECK_EQ(conflict_marker_at(c, (u32)str_find(three, S("="))), CONFLICT_MARKER_SEPARATOR);
        CHECK_EQ(conflict_marker_at(c, (u32)str_find(three, S("C"))), CONFLICT_MARKER_NONE);
        CHECK_EQ(conflict_marker_at(c, (u32)str_find(three, S(">"))), CONFLICT_MARKER_THEIRS);
        CHECK_EQ(conflict_marker_at(c, (u32)str_find(three, S("y"))), CONFLICT_MARKER_NONE);
    }
    // Empty sides, no base and no final newline: every marker line follows the one before.
    conflict_parse(two, &r);
    CHECK_EQ(r.len, 1);
    if (r.len == 1) {
        const ConflictRegion *c = &r.items[0];
        CHECK_EQ(conflict_marker_at(c, 0), CONFLICT_MARKER_OURS);
        CHECK_EQ(conflict_marker_at(c, 10), CONFLICT_MARKER_SEPARATOR);
        CHECK_EQ(conflict_marker_at(c, 18), CONFLICT_MARKER_THEIRS);
        CHECK_EQ(conflict_marker_at(c, 5), CONFLICT_MARKER_NONE);
    }
    array_free(&r);
}
