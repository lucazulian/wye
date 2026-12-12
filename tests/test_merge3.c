#include "test.h"

#include "text/merge3.h"
#include "workspace/conflict.h"

#include <stdlib.h>
#include <string.h>

// One letter per chunk: = unchanged, o ours, t theirs, s both the same, x a conflict.
static Str kinds(const Merge3 *m, Arena *a) {
    char *out = arena_alloc_n(a, char, m->chunk_count + 1);
    for (u32 i = 0; i < m->chunk_count; i++) out[i] = "=otsx"[m->chunks[i].kind];
    return (Str){out, m->chunk_count};
}

static const Merge3Labels k_labels = {{"HEAD", 4}, {"base", 4}, {"topic", 5}};

// The merge with every conflict resolved one way.
static Str merged(const Merge3 *m, Merge3Choice choice, Arena *a) {
    Merge3Choice *choices = arena_alloc_n(a, Merge3Choice, m->conflict_count + 1);
    for (u32 i = 0; i < m->conflict_count; i++) choices[i] = choice;
    return merge3_result(m, choices, m->conflict_count, &k_labels, a);
}

static void check_range(const Merge3 *m, u32 chunk, Merge3Side side, u32 start, u32 count) {
    CHECK(chunk < m->chunk_count);
    if (chunk >= m->chunk_count) return;
    CHECK_EQ(m->chunks[chunk].side[side].start, start);
    CHECK_EQ(m->chunks[chunk].side[side].count, count);
}

TEST(merge3_takes_changes_of_different_lines) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S("1\n2\n3\n4\n5\n"), S("1\nO\nO2\n3\n4\n5\n"), S("1\n2\n3\n4\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=o=t"));
    CHECK_EQ(m.conflict_count, 0);
    CHECK_EQ(m.line_count[MERGE3_BASE], 5);
    CHECK_EQ(m.line_count[MERGE3_OURS], 6);
    CHECK_EQ(m.line_count[MERGE3_THEIRS], 4);
    check_range(&m, 0, MERGE3_BASE, 0, 1);
    check_range(&m, 0, MERGE3_OURS, 0, 1);
    check_range(&m, 0, MERGE3_THEIRS, 0, 1);
    check_range(&m, 1, MERGE3_BASE, 1, 1);
    check_range(&m, 1, MERGE3_OURS, 1, 2);
    check_range(&m, 1, MERGE3_THEIRS, 1, 1);
    check_range(&m, 2, MERGE3_BASE, 2, 2);
    check_range(&m, 2, MERGE3_OURS, 3, 2);
    check_range(&m, 2, MERGE3_THEIRS, 2, 2);
    check_range(&m, 3, MERGE3_BASE, 4, 1);
    check_range(&m, 3, MERGE3_OURS, 5, 1);
    check_range(&m, 3, MERGE3_THEIRS, 4, 0);
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\nO\nO2\n3\n4\n"));
    arena_free(a);
}

TEST(merge3_same_line_changed_by_both_is_a_conflict) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S("1\n2\n3\n"), S("1\nours\n3\n"), S("1\ntheirs\n3\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=x="));
    CHECK_EQ(m.conflict_count, 1);
    check_range(&m, 1, MERGE3_BASE, 1, 1);
    check_range(&m, 1, MERGE3_OURS, 1, 1);
    check_range(&m, 1, MERGE3_THEIRS, 1, 1);
    check_range(&m, 2, MERGE3_THEIRS, 2, 1);
    Str marked = merge3_result(&m, NULL, 0, &k_labels, a);
    CHECK_STR(marked, S("1\n"
                        "<<<<<<< HEAD\n"
                        "ours\n"
                        "||||||| base\n"
                        "2\n"
                        "=======\n"
                        "theirs\n"
                        ">>>>>>> topic\n"
                        "3\n"));
    CHECK_STR(merged(&m, MERGE3_UNRESOLVED, a), marked);
    CHECK_STR(merged(&m, MERGE3_TAKE_OURS, a), S("1\nours\n3\n"));
    CHECK_STR(merged(&m, MERGE3_TAKE_THEIRS, a), S("1\ntheirs\n3\n"));
    CHECK_STR(merged(&m, MERGE3_TAKE_BOTH, a), S("1\nours\ntheirs\n3\n"));
    CHECK_STR(merged(&m, MERGE3_TAKE_BASE, a), S("1\n2\n3\n"));

    ConflictRegions regions = {0};
    conflict_parse(marked, &regions);
    CHECK_EQ(regions.len, 1);
    if (regions.len == 1) {
        ConflictRegion r = regions.items[0];
        CHECK(r.has_base);
        CHECK_STR(str_sub(marked, r.ours.start, r.ours.end), S("ours\n"));
        CHECK_STR(str_sub(marked, r.base.start, r.base.end), S("2\n"));
        CHECK_STR(str_sub(marked, r.theirs.start, r.theirs.end), S("theirs\n"));
        CHECK_STR(str_sub(marked, r.ours_label.start, r.ours_label.end), S("HEAD"));
        CHECK_STR(str_sub(marked, r.base_label.start, r.base_label.end), S("base"));
        CHECK_STR(str_sub(marked, r.theirs_label.start, r.theirs_label.end), S("topic"));
    }
    array_free(&regions);
    arena_free(a);
}

TEST(merge3_markers_without_labels_are_bare) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S("2\n"), S("ours\n"), S("theirs\n"), a, &m));
    Str bare = S("<<<<<<<\nours\n|||||||\n2\n=======\ntheirs\n>>>>>>>\n");
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), bare);
    Merge3Labels empty = {0};
    CHECK_STR(merge3_result(&m, NULL, 0, &empty, a), bare);
    // A label ends at its first line break: a marker is one line.
    Merge3Labels broken = {S("a\nb"), S("\rc"), S("d e\r\nf")};
    CHECK_STR(merge3_result(&m, NULL, 0, &broken, a),
              S("<<<<<<< a\nours\n|||||||\n2\n=======\ntheirs\n>>>>>>> d e\n"));
    arena_free(a);
}

TEST(merge3_adjacent_lines_conflict_as_in_git) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S("1\n2\n3\n4\n"), S("1\nO\n3\n4\n"), S("1\n2\nT\n4\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=x="));
    check_range(&m, 1, MERGE3_BASE, 1, 2);
    check_range(&m, 1, MERGE3_OURS, 1, 2);
    check_range(&m, 1, MERGE3_THEIRS, 1, 2);
    CHECK_STR(merge3_result(&m, NULL, 0, &k_labels, a),
              S("1\n<<<<<<< HEAD\nO\n3\n||||||| base\n2\n3\n=======\n2\nT\n>>>>>>> topic\n4\n"));
    // One line between the two changes is enough.
    CHECK(merge3(S("1\n2\n3\n4\n"), S("O\n2\n3\n4\n"), S("1\n2\nT\n4\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("o=t="));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("O\n2\nT\n4\n"));
    // The same with theirs first.
    CHECK(merge3(S("1\n2\n3\n4\n"), S("1\n2\nT\n4\n"), S("O\n2\n3\n4\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("t=o="));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("O\n2\nT\n4\n"));
    arena_free(a);
}

TEST(merge3_insertions_at_the_same_place) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S("1\n2\n"), S("1\nO\n2\n"), S("1\nT\nT2\n2\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=x="));
    check_range(&m, 1, MERGE3_BASE, 1, 0);
    check_range(&m, 1, MERGE3_OURS, 1, 1);
    check_range(&m, 1, MERGE3_THEIRS, 1, 2);
    CHECK_STR(merged(&m, MERGE3_TAKE_BOTH, a), S("1\nO\nT\nT2\n2\n"));
    CHECK_STR(merged(&m, MERGE3_TAKE_BASE, a), S("1\n2\n"));
    CHECK_STR(merge3_result(&m, NULL, 0, &k_labels, a),
              S("1\n<<<<<<< HEAD\nO\n||||||| base\n=======\nT\nT2\n>>>>>>> topic\n2\n"));
    // The same lines added by both are added once.
    CHECK(merge3(S("1\n2\n"), S("1\nN\n2\n"), S("1\nN\n2\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=s="));
    CHECK_EQ(m.conflict_count, 0);
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\nN\n2\n"));
    // As many lines, but not the same ones.
    CHECK(merge3(S("1\n2\n"), S("1\nN\nP\n2\n"), S("1\nN\nQ\n2\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=x="));
    // An insertion before a line the other side changed touches it.
    CHECK(merge3(S("1\n2\n3\n"), S("1\nN\n2\n3\n"), S("1\nT\n3\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=x="));
    check_range(&m, 1, MERGE3_BASE, 1, 1);
    check_range(&m, 1, MERGE3_OURS, 1, 2);
    // And one after it.
    CHECK(merge3(S("1\n2\n3\n"), S("1\n2\nN\n3\n"), S("1\nT\n3\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=x="));
    check_range(&m, 1, MERGE3_OURS, 1, 2);
    check_range(&m, 1, MERGE3_THEIRS, 1, 1);
    arena_free(a);
}

TEST(merge3_deletion_against_an_edit_is_a_conflict) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S("1\n2\n3\n"), S("1\n3\n"), S("1\nT\n3\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=x="));
    check_range(&m, 1, MERGE3_OURS, 1, 0);
    check_range(&m, 1, MERGE3_THEIRS, 1, 1);
    check_range(&m, 2, MERGE3_OURS, 1, 1);
    CHECK_STR(merged(&m, MERGE3_TAKE_OURS, a), S("1\n3\n"));
    CHECK_STR(merged(&m, MERGE3_TAKE_THEIRS, a), S("1\nT\n3\n"));
    CHECK_STR(merged(&m, MERGE3_TAKE_BOTH, a), S("1\nT\n3\n"));
    CHECK_STR(merged(&m, MERGE3_UNRESOLVED, a),
              S("1\n<<<<<<< HEAD\n||||||| base\n2\n=======\nT\n>>>>>>> topic\n3\n"));
    arena_free(a);
}

TEST(merge3_identical_changes_are_taken_once) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S("1\n2\n3\n"), S("1\nN\n3\n"), S("1\nN\n3\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=s="));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\nN\n3\n"));
    // The same deletion.
    CHECK(merge3(S("1\n2\n3\n"), S("1\n3\n"), S("1\n3\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=s="));
    check_range(&m, 1, MERGE3_BASE, 1, 1);
    check_range(&m, 1, MERGE3_OURS, 1, 0);
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\n3\n"));
    // The same lines put in place of other base lines are not the same change.
    CHECK(merge3(S("1\n2\n3\n4\n"), S("1\nN\n4\n"), S("1\nN\n3\n4\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=x="));
    CHECK(merge3(S("1\n2\n3\n4\n"), S("1\nN\n3\n4\n"), S("1\n2\nN\n4\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=x="));
    arena_free(a);
}

TEST(merge3_conflict_grows_over_what_it_touches) {
    Arena *a = arena_new(0);
    Merge3 m;
    // Ours changes lines 2 and 4, theirs 3: one conflict from 2 to 4.
    CHECK(merge3(S("1\n2\n3\n4\n5\n6\n"), S("1\nA\n3\nB\nB2\n5\n6\n"), S("1\n2\nT\n4\n5\nU\n"), a,
                 &m));
    CHECK_STR(kinds(&m, a), S("=x=t"));
    check_range(&m, 1, MERGE3_BASE, 1, 3);
    check_range(&m, 1, MERGE3_OURS, 1, 4);
    check_range(&m, 1, MERGE3_THEIRS, 1, 3);
    check_range(&m, 2, MERGE3_BASE, 4, 1);
    check_range(&m, 2, MERGE3_OURS, 5, 1);
    check_range(&m, 2, MERGE3_THEIRS, 4, 1);
    check_range(&m, 3, MERGE3_OURS, 6, 1);
    CHECK_STR(merged(&m, MERGE3_TAKE_OURS, a), S("1\nA\n3\nB\nB2\n5\nU\n"));
    CHECK_STR(merged(&m, MERGE3_TAKE_THEIRS, a), S("1\n2\nT\n4\n5\nU\n"));
    // One long change of theirs over two of ours.
    CHECK(merge3(S("1\n2\n3\n4\n5\n"), S("A\n2\n3\n4\nB\n"), S("T\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("x"));
    check_range(&m, 0, MERGE3_BASE, 0, 5);
    check_range(&m, 0, MERGE3_OURS, 0, 5);
    check_range(&m, 0, MERGE3_THEIRS, 0, 1);
    arena_free(a);
}

TEST(merge3_each_conflict_has_its_choice) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S("1\n2\n3\n4\n5\n"), S("A\n2\n3\n4\nB\n"), S("T\n2\nN\n4\nU\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("x=t=x"));
    CHECK_EQ(m.conflict_count, 2);
    Merge3Choice choices[] = {MERGE3_TAKE_THEIRS, MERGE3_TAKE_OURS};
    CHECK_STR(merge3_result(&m, choices, 2, &k_labels, a), S("T\n2\nN\n4\nB\n"));
    choices[0] = MERGE3_TAKE_BOTH;
    choices[1] = MERGE3_TAKE_BASE;
    CHECK_STR(merge3_result(&m, choices, 2, &k_labels, a), S("A\nT\n2\nN\n4\n5\n"));
    // Conflicts past the choices given stay.
    CHECK_STR(merge3_result(&m, choices, 1, &k_labels, a),
              S("A\nT\n2\nN\n4\n<<<<<<< HEAD\nB\n||||||| base\n5\n=======\nU\n>>>>>>> topic\n"));
    CHECK_STR(merge3_result(&m, choices, 0, &k_labels, a),
              merge3_result(&m, NULL, 2, &k_labels, a));
    // A choice that is none of them leaves the conflict.
    choices[0] = (Merge3Choice)17;
    CHECK_STR(merge3_result(&m, choices, 1, &k_labels, a), merged(&m, MERGE3_UNRESOLVED, a));
    arena_free(a);
}

TEST(merge3_everything_deleted) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S("1\n2\n"), S(""), S("1\n2\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("o"));
    check_range(&m, 0, MERGE3_BASE, 0, 2);
    check_range(&m, 0, MERGE3_OURS, 0, 0);
    check_range(&m, 0, MERGE3_THEIRS, 0, 2);
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S(""));
    CHECK(merge3(S("1\n2\n"), S(""), S(""), a, &m));
    CHECK_STR(kinds(&m, a), S("s"));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S(""));
    CHECK(merge3(S("1\n2\n"), S(""), S("1\nT\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("x"));
    CHECK_STR(merged(&m, MERGE3_TAKE_OURS, a), S(""));
    CHECK_STR(merged(&m, MERGE3_TAKE_THEIRS, a), S("1\nT\n"));
    CHECK_STR(merged(&m, MERGE3_UNRESOLVED, a),
              S("<<<<<<< HEAD\n||||||| base\n1\n2\n=======\n1\nT\n>>>>>>> topic\n"));
    arena_free(a);
}

TEST(merge3_empty_base_is_two_added_files) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S(""), S("a\nb\n"), S("a\nc\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("x"));
    check_range(&m, 0, MERGE3_BASE, 0, 0);
    check_range(&m, 0, MERGE3_OURS, 0, 2);
    CHECK_STR(merged(&m, MERGE3_UNRESOLVED, a),
              S("<<<<<<< HEAD\na\nb\n||||||| base\n=======\na\nc\n>>>>>>> topic\n"));
    CHECK(merge3(S(""), S("a\nb\n"), S("a\nb\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("s"));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("a\nb\n"));
    CHECK(merge3(S(""), S("a\n"), S(""), a, &m));
    CHECK_STR(kinds(&m, a), S("o"));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("a\n"));
    CHECK(merge3(S(""), S(""), S("b\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("t"));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("b\n"));
    arena_free(a);
}

TEST(merge3_empty_texts_have_no_chunk) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S(""), S(""), S(""), a, &m));
    CHECK_EQ(m.chunk_count, 0);
    CHECK_EQ(m.conflict_count, 0);
    CHECK_EQ(m.line_count[MERGE3_OURS], 0);
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S(""));
    CHECK_STR(merge3_lines(&m, MERGE3_OURS, (Merge3Range){0, 3}), S(""));
    // Three equal texts are one chunk.
    CHECK(merge3(S("a\nb\n"), S("a\nb\n"), S("a\nb\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("="));
    check_range(&m, 0, MERGE3_THEIRS, 0, 2);
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("a\nb\n"));
    arena_free(a);
}

TEST(merge3_lines_are_the_bytes_of_the_text) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S("a\n\nb"), S("x\r\ny\n"), S("\n"), a, &m));
    CHECK_EQ(m.line_count[MERGE3_BASE], 3);
    CHECK_EQ(m.line_count[MERGE3_OURS], 2);
    CHECK_EQ(m.line_count[MERGE3_THEIRS], 1);
    CHECK_EQ(m.line_start[MERGE3_BASE][0], 0);
    CHECK_EQ(m.line_start[MERGE3_BASE][1], 2);
    CHECK_EQ(m.line_start[MERGE3_BASE][2], 3);
    CHECK_EQ(m.line_start[MERGE3_BASE][3], 5); // one past the end: the last line has no newline
    CHECK_EQ(m.line_start[MERGE3_OURS][2], 5);
    CHECK_STR(merge3_lines(&m, MERGE3_BASE, (Merge3Range){0, 1}), S("a\n"));
    CHECK_STR(merge3_lines(&m, MERGE3_BASE, (Merge3Range){1, 1}), S("\n"));
    CHECK_STR(merge3_lines(&m, MERGE3_BASE, (Merge3Range){1, 2}), S("\nb"));
    CHECK_STR(merge3_lines(&m, MERGE3_BASE, (Merge3Range){2, 0}), S(""));
    CHECK_STR(merge3_lines(&m, MERGE3_OURS, (Merge3Range){0, 2}), S("x\r\ny\n"));
    CHECK_STR(merge3_lines(&m, MERGE3_OURS, (Merge3Range){1, 1}), S("y\n"));
    // A range past the text is cut to it.
    CHECK_STR(merge3_lines(&m, MERGE3_BASE, (Merge3Range){2, 9}), S("b"));
    CHECK_STR(merge3_lines(&m, MERGE3_BASE, (Merge3Range){1, UINT32_MAX}), S("\nb"));
    CHECK_STR(merge3_lines(&m, MERGE3_BASE, (Merge3Range){3, 1}), S(""));
    CHECK_STR(merge3_lines(&m, MERGE3_BASE, (Merge3Range){7, 1}), S(""));
    CHECK_STR(merge3_lines(&m, MERGE3_THEIRS, (Merge3Range){0, 1}), S("\n"));
    arena_free(a);
}

TEST(merge3_missing_final_newline) {
    Arena *a = arena_new(0);
    Merge3 m;
    // A last line without its newline is the same line: no change, and the side that took the
    // newline away decides how the result ends.
    CHECK(merge3(S("1\n2\n"), S("1\n2"), S("1\n2\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("="));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\n2"));
    CHECK(merge3(S("1\n2\n"), S("1\n2\n"), S("1\n2"), a, &m));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\n2"));
    CHECK(merge3(S("1\n2"), S("1\n2\n"), S("1\n2"), a, &m));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\n2\n"));
    CHECK(merge3(S("1\n2"), S("1\n2"), S("1\n2\n"), a, &m));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\n2\n"));
    CHECK(merge3(S("1\n2"), S("1\n2"), S("1\n2"), a, &m));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\n2"));
    // A line that ends one text and not another gets its newline when lines follow it.
    CHECK(merge3(S("1\n2"), S("1\n2\n3\n"), S("0\n1\n2"), a, &m));
    CHECK_STR(kinds(&m, a), S("t=o"));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("0\n1\n2\n3\n"));
    CHECK(merge3(S("1\n2"), S("1\n2\n3"), S("0\n1\n2"), a, &m));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("0\n1\n2\n3"));
    // Theirs cut the end off, and ends without a newline.
    CHECK(merge3(S("1\n2\n3\n"), S("1\n2\n3\n"), S("1\n2"), a, &m));
    CHECK_STR(kinds(&m, a), S("=t"));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\n2"));
    CHECK(merge3(S("1\n2\n3\n"), S("1\n2"), S("1\n2\n3\n"), a, &m));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\n2"));
    // Both changed the last line to the same one: without a newline only if both say so.
    CHECK(merge3(S("1\n2\n"), S("1\nN"), S("1\nN"), a, &m));
    CHECK_STR(kinds(&m, a), S("=s"));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\nN"));
    CHECK(merge3(S("1\n2\n"), S("1\nN"), S("1\nN\n"), a, &m));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\nN\n"));
    CHECK(merge3(S("1\n2\n"), S("1\nN\n"), S("1\nN"), a, &m));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\nN\n"));
    // Both deleted the end: what is left ends as it did.
    CHECK(merge3(S("1\n2"), S("1\n"), S("1\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=s"));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\n"));
    arena_free(a);
}

TEST(merge3_conflict_at_a_missing_final_newline) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S("1\n2"), S("1\nO"), S("1\nT"), a, &m));
    CHECK_STR(kinds(&m, a), S("=x"));
    // Markers are whole lines, so every side's last line gets a newline.
    CHECK_STR(merged(&m, MERGE3_UNRESOLVED, a),
              S("1\n<<<<<<< HEAD\nO\n||||||| base\n2\n=======\nT\n>>>>>>> topic\n"));
    CHECK_STR(merged(&m, MERGE3_TAKE_OURS, a), S("1\nO"));
    CHECK_STR(merged(&m, MERGE3_TAKE_THEIRS, a), S("1\nT"));
    CHECK_STR(merged(&m, MERGE3_TAKE_BASE, a), S("1\n2"));
    CHECK_STR(merged(&m, MERGE3_TAKE_BOTH, a), S("1\nO\nT"));
    CHECK(merge3(S("1\n2\n"), S("1\nO"), S("1\nT\n"), a, &m));
    CHECK_STR(merged(&m, MERGE3_TAKE_OURS, a), S("1\nO"));
    CHECK_STR(merged(&m, MERGE3_TAKE_THEIRS, a), S("1\nT\n"));
    CHECK_STR(merged(&m, MERGE3_TAKE_BASE, a), S("1\n2\n"));
    CHECK_STR(merged(&m, MERGE3_TAKE_BOTH, a), S("1\nO\nT\n"));
    // Theirs is empty here: the text ends with ours' line.
    CHECK(merge3(S("1\n2\n"), S("1\nO"), S("1\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=x"));
    CHECK_STR(merged(&m, MERGE3_TAKE_BOTH, a), S("1\nO"));
    CHECK_STR(merged(&m, MERGE3_TAKE_THEIRS, a), S("1\n"));
    arena_free(a);
}

TEST(merge3_crlf_lines_are_compared_as_they_are) {
    Arena *a = arena_new(0);
    Merge3 m;
    CHECK(merge3(S("1\r\n2\r\n3\r\n"), S("1\r\nO\r\n3\r\n"), S("1\r\n2\r\n3\r\nT\r\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=o=t"));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\r\nO\r\n3\r\nT\r\n"));
    // A line that lost its carriage return is a changed line.
    CHECK(merge3(S("1\r\n2\r\n"), S("1\n2\r\n"), S("1\r\n2\r\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("o="));
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("1\n2\r\n"));
    // Markers end as the first line of ours does.
    CHECK(merge3(S("1\r\n2\r\n"), S("1\r\nO\r\n"), S("1\r\nT\r\n"), a, &m));
    CHECK_STR(
        merged(&m, MERGE3_UNRESOLVED, a),
        S("1\r\n<<<<<<< HEAD\r\nO\r\n||||||| base\r\n2\r\n=======\r\nT\r\n>>>>>>> topic\r\n"));
    ConflictRegions regions = {0};
    conflict_parse(merged(&m, MERGE3_UNRESOLVED, a), &regions);
    CHECK_EQ(regions.len, 1);
    array_free(&regions);
    CHECK(merge3(S("1\r\n2\r\n"), S("O\n2\r\n"), S("T\r\n2\r\n"), a, &m));
    CHECK_STR(merged(&m, MERGE3_UNRESOLVED, a),
              S("<<<<<<< HEAD\nO\n||||||| base\n1\r\n=======\nT\r\n>>>>>>> topic\n2\r\n"));
    // Ours has no line: theirs' first line says, then the base's.
    CHECK(merge3(S("1\n"), S(""), S("T\r\n"), a, &m));
    CHECK_STR(merged(&m, MERGE3_UNRESOLVED, a),
              S("<<<<<<< HEAD\r\n||||||| base\r\n1\n=======\r\nT\r\n>>>>>>> topic\r\n"));
    CHECK(merge3(S("1\r\n"), S(""), S(""), a, &m));
    CHECK_STR(kinds(&m, a), S("s"));
    CHECK(merge3(S("1\r\n2\n"), S("O\n"), S("T\n"), a, &m));
    CHECK_STR(merged(&m, MERGE3_UNRESOLVED, a),
              S("<<<<<<< HEAD\nO\n||||||| base\n1\r\n2\n=======\nT\n>>>>>>> topic\n"));
    arena_free(a);
}

// A change that could be told at several places among equal lines is told where git tells it,
// which decides what it touches.
TEST(merge3_changes_among_equal_lines_sit_where_git_puts_them) {
    Arena *a = arena_new(0);
    Merge3 m;
    // One of five equal lines is gone: the last one, so a change of the third stays apart.
    CHECK(merge3(S("a\na\na\na\na\n"), S("a\na\na\na\n"), S("a\na\nx\na\na\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=t=o"));
    check_range(&m, 3, MERGE3_BASE, 4, 1);
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("a\na\nx\na\n"));
    // A line added among equal ones is added after them.
    CHECK(merge3(S("a\na\nb\n"), S("a\na\na\nb\n"), S("x\na\nb\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("t=o="));
    check_range(&m, 2, MERGE3_BASE, 2, 0);
    check_range(&m, 2, MERGE3_OURS, 2, 1);
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("x\na\na\nb\n"));
    // A block removed from a run that repeats: the last "a b" goes, not the first.
    CHECK(merge3(S("a\nb\na\nb\nc\n"), S("a\nb\nc\n"), S("x\nb\na\nb\nc\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("t=o="));
    check_range(&m, 2, MERGE3_BASE, 2, 2);
    CHECK_STR(merge3_result(&m, NULL, 0, NULL, a), S("x\nb\nc\n"));
    // A line removed next to one that was added: the two are one change, not two apart.
    CHECK(merge3(S("a\na\na\nz\n"), S("a\nN\na\nz\n"), S("a\na\na\nT\n"), a, &m));
    CHECK_STR(kinds(&m, a), S("=o=t"));
    check_range(&m, 1, MERGE3_BASE, 1, 1);
    check_range(&m, 1, MERGE3_OURS, 1, 1);
    arena_free(a);
}

TEST(merge3_refuses_texts_over_the_limit) {
    Arena *a = arena_new(0);
    usize len = MERGE3_MAX_BYTES + 1;
    char *big = malloc(len);
    CHECK(big != NULL);
    if (big) {
        memset(big, 'a', len);
        Str over = {big, len}, at = {big, len - 1}, small = S("a\n");
        Merge3 m;
        m.chunk_count = 7;
        CHECK(!merge3(over, small, small, a, &m));
        CHECK_EQ(m.chunk_count, 0);
        CHECK(m.chunks == NULL);
        CHECK(!merge3(small, over, small, a, &m));
        CHECK(!merge3(small, small, over, a, &m));
        // The limit itself is merged.
        CHECK(merge3(at, at, small, a, &m));
        CHECK_STR(kinds(&m, a), S("t"));
        CHECK(merge3(small, small, at, a, &m));
        CHECK_STR(kinds(&m, a), S("t"));
        CHECK(merge3(small, at, small, a, &m));
        CHECK_STR(kinds(&m, a), S("o"));
        CHECK_EQ(m.line_start[MERGE3_OURS][1], len);
    }
    free(big);
    arena_free(a);
}
