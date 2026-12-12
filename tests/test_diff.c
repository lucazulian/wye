#include "test.h"

#include "base/array.h"
#include "base/rng.h"
#include "text/diff.h"

#include <stdlib.h>
#include <string.h>

typedef Array(Str) Lines;

static void split(Str text, Lines *out) {
    usize start = 0;
    for (usize i = 0; i < text.len; i++) {
        if (text.ptr[i] != '\n') continue;
        array_push(out, str_sub(text, start, i));
        start = i + 1;
    }
    if (start < text.len) array_push(out, str_sub(text, start, text.len));
}

// Length of the longest common subsequence, the slow and obvious way.
static usize lcs(const Lines *a, const Lines *b) {
    usize *row = calloc(b->len + 1, sizeof *row);
    for (usize i = 0; i < a->len; i++) {
        usize diag = 0;
        for (usize j = 0; j < b->len; j++) {
            usize up = row[j + 1];
            row[j + 1] = str_eq(a->items[i], b->items[j]) ? diag + 1 : MAX(up, row[j]);
            diag = up;
        }
    }
    usize len = row[b->len];
    free(row);
    return len;
}

// Checks that the hunks are well formed and that applying them to the old
// lines gives the new lines. Returns the number of changed lines, or -1.
static i64 apply_hunks(Str old_text, Str new_text, const DiffHunks *hunks) {
    Lines a = {0}, b = {0};
    split(old_text, &a);
    split(new_text, &b);
    bool ok = true;
    usize i = 0, j = 0, edits = 0;
    for (usize h = 0; h < hunks->len && ok; h++) {
        DiffHunk hunk = hunks->items[h];
        ok = hunk.old_count + hunk.new_count > 0 && hunk.old_start >= i && hunk.new_start >= j &&
             (usize)hunk.old_start + hunk.old_count <= a.len &&
             (usize)hunk.new_start + hunk.new_count <= b.len &&
             hunk.old_start - i == hunk.new_start - j;
        // Hunks are maximal: at least one unchanged line separates two of them.
        if (ok && h > 0 && hunk.old_start == i) ok = false;
        // Unchanged old lines are copied...
        for (; ok && i < hunk.old_start; i++, j++) ok = str_eq(a.items[i], b.items[j]);
        // ...and the hunk's old lines are replaced by its new lines.
        i += hunk.old_count;
        j += hunk.new_count;
        edits += hunk.old_count + hunk.new_count;
    }
    ok = ok && a.len - i == b.len - j;
    for (; ok && i < a.len; i++, j++) ok = str_eq(a.items[i], b.items[j]);
    array_free(&a);
    array_free(&b);
    return ok ? (i64)edits : -1;
}

static usize shortest_edit(Str old_text, Str new_text) {
    Lines a = {0}, b = {0};
    split(old_text, &a);
    split(new_text, &b);
    usize edits = a.len + b.len - 2 * lcs(&a, &b);
    array_free(&a);
    array_free(&b);
    return edits;
}

// Diffs, checks the reconstruction property and returns the hunks as text:
// "old_start,old_count>new_start,new_count" separated by spaces.
static Str hunks_of(Arena *arena, const char *old_text, const char *new_text) {
    DiffHunks hunks = {0};
    Str a = str_from_cstr(old_text), b = str_from_cstr(new_text);
    diff_lines(a, b, &hunks);
    CHECK(apply_hunks(a, b, &hunks) >= 0);
    Str s = S("");
    for (usize i = 0; i < hunks.len; i++) {
        DiffHunk h = hunks.items[i];
        s = str_fmt(arena, "%.*s%s%u,%u>%u,%u", STR_ARG(s), i ? " " : "", h.old_start, h.old_count,
                    h.new_start, h.new_count);
    }
    array_free(&hunks);
    return s;
}

TEST(diff_identical) {
    Arena *a = arena_new(0);
    CHECK_STR(hunks_of(a, "", ""), S(""));
    CHECK_STR(hunks_of(a, "a\n", "a\n"), S(""));
    CHECK_STR(hunks_of(a, "a\nb\nc\n", "a\nb\nc\n"), S(""));
    CHECK_STR(hunks_of(a, "\n\n\n", "\n\n\n"), S(""));
    CHECK_STR(hunks_of(a, "no newline", "no newline"), S(""));
    arena_free(a);
}

TEST(diff_pure_insert) {
    Arena *a = arena_new(0);
    CHECK_STR(hunks_of(a, "a\nc\n", "a\nb\nc\n"), S("1,0>1,1"));
    CHECK_STR(hunks_of(a, "a\nb\n", "x\ny\na\nb\n"), S("0,0>0,2"));
    CHECK_STR(hunks_of(a, "a\nb\n", "a\nb\nx\ny\nz\n"), S("2,0>2,3"));
    CHECK_STR(hunks_of(a, "a\nb\nc\n", "a\n1\nb\n2\nc\n"), S("1,0>1,1 2,0>3,1"));
    // Inserting a copy of a neighbour is still one line.
    CHECK_STR(hunks_of(a, "a\na\n", "a\na\na\n"), S("2,0>2,1"));
    CHECK_STR(hunks_of(a, "a\n", "a\n\n"), S("1,0>1,1"));
    arena_free(a);
}

TEST(diff_pure_delete) {
    Arena *a = arena_new(0);
    CHECK_STR(hunks_of(a, "a\nb\nc\n", "a\nc\n"), S("1,1>1,0"));
    CHECK_STR(hunks_of(a, "a\nb\nc\n", "c\n"), S("0,2>0,0"));
    CHECK_STR(hunks_of(a, "a\nb\nc\n", "a\n"), S("1,2>1,0"));
    CHECK_STR(hunks_of(a, "a\nb\nc\nd\ne\n", "a\nc\ne\n"), S("1,1>1,0 3,1>2,0"));
    arena_free(a);
}

TEST(diff_change) {
    Arena *a = arena_new(0);
    CHECK_STR(hunks_of(a, "a\nb\nc\n", "a\nB\nc\n"), S("1,1>1,1"));
    CHECK_STR(hunks_of(a, "a\nb\nc\n", "a\nx\ny\nz\nc\n"), S("1,1>1,3"));
    CHECK_STR(hunks_of(a, "a\nb1\nb2\nb3\nc\n", "a\nx\nc\n"), S("1,3>1,1"));
    CHECK_STR(hunks_of(a, "a\n", "b\n"), S("0,1>0,1"));
    CHECK_STR(hunks_of(a, "a\nb\n", "c\nd\n"), S("0,2>0,2"));
    // Lines that only share a prefix are different lines.
    CHECK_STR(hunks_of(a, "ab\n", "a\n"), S("0,1>0,1"));
    // '\r' is part of the line.
    CHECK_STR(hunks_of(a, "a\r\nb\n", "a\nb\n"), S("0,1>0,1"));
    arena_free(a);
}

TEST(diff_multiple_hunks) {
    Arena *a = arena_new(0);
    CHECK_STR(hunks_of(a, "1\n2\n3\n4\n5\n6\n7\n8\n9\n", "1\ntwo\n3\n4\n6\n7\n7.5\n8\nnine\n"),
              S("1,1>1,1 4,1>4,0 7,0>6,1 8,1>8,1"));
    CHECK_STR(hunks_of(a, "a\nb\nc\nd\n", "b\nc\nd\ne\n"), S("0,1>0,0 4,0>3,1"));
    CHECK_STR(hunks_of(a, "x\na\nb\nc\n", "a\nb\nc\ny\n"), S("0,1>0,0 4,0>3,1"));
    arena_free(a);
}

TEST(diff_no_trailing_newline) {
    Arena *a = arena_new(0);
    // The final newline is a separator, not part of the last line.
    CHECK_STR(hunks_of(a, "a\nb", "a\nb\n"), S(""));
    CHECK_STR(hunks_of(a, "a\nb", "a\nc"), S("1,1>1,1"));
    CHECK_STR(hunks_of(a, "a\nb", "a\nb\nc"), S("2,0>2,1"));
    CHECK_STR(hunks_of(a, "a\nb\nc", "a\nb"), S("2,1>2,0"));
    CHECK_STR(hunks_of(a, "a", "b"), S("0,1>0,1"));
    CHECK_STR(hunks_of(a, "a\n\n", "a\n"), S("1,1>1,0"));
    arena_free(a);
}

TEST(diff_empty_sides) {
    Arena *a = arena_new(0);
    CHECK_STR(hunks_of(a, "", "a\nb\n"), S("0,0>0,2"));
    CHECK_STR(hunks_of(a, "a\nb\nc", ""), S("0,3>0,0"));
    CHECK_STR(hunks_of(a, "", "\n"), S("0,0>0,1"));
    CHECK_STR(hunks_of(a, "", "x"), S("0,0>0,1"));

    // NULL strings are empty texts, and hunks are appended, not replaced.
    DiffHunks hunks = {0};
    diff_lines((Str){0}, (Str){0}, &hunks);
    CHECK_EQ(hunks.len, 0);
    diff_lines((Str){0}, S("a\n"), &hunks);
    diff_lines(S("a\nb\n"), S("b\n"), &hunks);
    CHECK_EQ(hunks.len, 2);
    CHECK_EQ(hunks.items[1].old_count, 1);
    CHECK_EQ(hunks.items[1].new_count, 0);
    array_free(&hunks);
    arena_free(a);
}

TEST(diff_minimal_on_known_cases) {
    Arena *a = arena_new(0);
    // The example from Myers' paper: ABCABBA -> CBABAC takes 5 edits.
    const char *old_text = "A\nB\nC\nA\nB\nB\nA\n", *new_text = "C\nB\nA\nB\nA\nC\n";
    DiffHunks hunks = {0};
    diff_lines(str_from_cstr(old_text), str_from_cstr(new_text), &hunks);
    CHECK_EQ(apply_hunks(str_from_cstr(old_text), str_from_cstr(new_text), &hunks), 5);
    array_clear(&hunks);

    // A moved block costs the block twice, not everything around it.
    old_text = "h1\nh2\na\nb\nm1\nm2\nm3\nc\nd\nt1\n";
    new_text = "h1\nh2\nm1\na\nb\nm2\nm3\nc\nd\nt1\n";
    diff_lines(str_from_cstr(old_text), str_from_cstr(new_text), &hunks);
    CHECK_EQ(apply_hunks(str_from_cstr(old_text), str_from_cstr(new_text), &hunks), 2);
    array_clear(&hunks);

    // Repeated lines must not confuse the matching.
    old_text = "{\n}\n{\n}\n{\n}\n";
    new_text = "{\n}\n{\nx\n}\n{\n}\n";
    diff_lines(str_from_cstr(old_text), str_from_cstr(new_text), &hunks);
    CHECK_EQ(apply_hunks(str_from_cstr(old_text), str_from_cstr(new_text), &hunks), 1);
    CHECK_EQ(hunks.len, 1);
    array_free(&hunks);

    CHECK_STR(hunks_of(a, "a\nb\nc\na\nb\nc\n", "a\nb\nc\n"), S("3,3>3,0"));
    CHECK_STR(hunks_of(a, "a\nx\nb\ny\nc\n", "a\nb\nc\n"), S("1,1>1,0 3,1>2,0"));
    arena_free(a);
}

static void put_line(ByteBuf *out, Rng *rng, u32 vocabulary) {
    char line[16];
    int len = snprintf(line, sizeof line, "w%u\n", rng_below(rng, vocabulary));
    array_append(out, (const u8 *)line, (usize)len);
}

TEST(diff_random_edits_reconstruct) {
    Rng rng = rng_seed(2024);
    ByteBuf old_buf = {0}, new_buf = {0};
    DiffHunks hunks = {0};
    for (u32 round = 0; round < 3000; round++) {
        array_clear(&old_buf);
        array_clear(&new_buf);
        array_clear(&hunks);
        // A small vocabulary gives many repeated lines, the hard case.
        u32 vocabulary = 1 + rng_below(&rng, round % 3 ? 4 : 40);
        u32 count = rng_below(&rng, 60);
        u32 edit_rate = 1 + rng_below(&rng, 12);
        for (u32 i = 0; i < count; i++) {
            usize start = old_buf.len;
            put_line(&old_buf, &rng, vocabulary);
            u32 action = rng_below(&rng, edit_rate * 4);
            if (action == 0) continue;                             // delete
            if (action == 1) put_line(&new_buf, &rng, vocabulary); // insert before
            if (action == 2) {
                put_line(&new_buf, &rng, vocabulary); // replace
                continue;
            }
            array_append(&new_buf, old_buf.items + start, old_buf.len - start);
        }
        if (rng_below(&rng, 8) == 0) put_line(&new_buf, &rng, vocabulary);
        // Sometimes drop the final newline on either side.
        if (old_buf.len && rng_below(&rng, 4) == 0) old_buf.len--;
        if (new_buf.len && rng_below(&rng, 4) == 0) new_buf.len--;

        Str a = {(const char *)old_buf.items, old_buf.len};
        Str b = {(const char *)new_buf.items, new_buf.len};
        diff_lines(a, b, &hunks);
        i64 edits = apply_hunks(a, b, &hunks);
        if (edits < 0 || (usize)edits != shortest_edit(a, b)) {
            test_fail(__FILE__, __LINE__, "round %u: %lld edits, shortest is %llu", round,
                      (long long)edits, (unsigned long long)shortest_edit(a, b));
            break;
        }
    }
    array_free(&old_buf);
    array_free(&new_buf);
    array_free(&hunks);
}

TEST(diff_large_with_scattered_edits) {
    Rng rng = rng_seed(7);
    ByteBuf old_buf = {0}, new_buf = {0};
    u32 expected_hunks = 0;
    for (u32 i = 0; i < 60000; i++) {
        char line[32];
        // Every tenth line is a common one ("}"), the rest are unique.
        int len = i % 10 ? snprintf(line, sizeof line, "line %u\n", i)
                         : snprintf(line, sizeof line, "}\n");
        array_append(&old_buf, (const u8 *)line, (usize)len);
        if (i % 1000 == 500) {
            expected_hunks++;
            u32 kind = rng_below(&rng, 3);
            if (kind == 0) continue; // delete
            if (kind == 1) array_append(&new_buf, (const u8 *)"added\n", 6);
            if (kind == 2) {
                array_append(&new_buf, (const u8 *)"changed\n", 8);
                continue;
            }
        }
        array_append(&new_buf, (const u8 *)line, (usize)len);
    }
    Str a = {(const char *)old_buf.items, old_buf.len};
    Str b = {(const char *)new_buf.items, new_buf.len};
    DiffHunks hunks = {0};
    diff_lines(a, b, &hunks);
    CHECK(apply_hunks(a, b, &hunks) >= 0);
    CHECK_EQ(hunks.len, expected_hunks);
    for (usize i = 0; i < hunks.len; i++)
        CHECK(hunks.items[i].old_count <= 1 && hunks.items[i].new_count <= 1);
    array_free(&hunks);
    array_free(&old_buf);
    array_free(&new_buf);
}

TEST(diff_unrelated_texts_stay_bounded) {
    // More differing lines than the search is willing to follow: the result
    // is coarse but still a correct diff, and the common ends are kept.
    ByteBuf old_buf = {0}, new_buf = {0};
    array_append(&old_buf, (const u8 *)"head\n", 5);
    array_append(&new_buf, (const u8 *)"head\n", 5);
    for (u32 i = 0; i < 12000; i++) {
        char line[32];
        int len = snprintf(line, sizeof line, "old %u\n", i);
        array_append(&old_buf, (const u8 *)line, (usize)len);
        len = snprintf(line, sizeof line, "new %u\n", i);
        array_append(&new_buf, (const u8 *)line, (usize)len);
        if (i == 6000) array_append(&new_buf, (const u8 *)"extra\n", 6);
    }
    array_append(&old_buf, (const u8 *)"tail\n", 5);
    array_append(&new_buf, (const u8 *)"tail\n", 5);
    Str a = {(const char *)old_buf.items, old_buf.len};
    Str b = {(const char *)new_buf.items, new_buf.len};
    DiffHunks hunks = {0};
    diff_lines(a, b, &hunks);
    CHECK_EQ(apply_hunks(a, b, &hunks), 24001);
    CHECK_EQ(hunks.len, 1);
    if (hunks.len == 1) {
        CHECK_EQ(hunks.items[0].old_start, 1);
        CHECK_EQ(hunks.items[0].old_count, 12000);
        CHECK_EQ(hunks.items[0].new_start, 1);
        CHECK_EQ(hunks.items[0].new_count, 12001);
    }
    array_free(&hunks);
    array_free(&old_buf);
    array_free(&new_buf);
}

// The text of every span, joined with '|', for checks that read like the change.
static Str spans_text(Str line, const DiffSpans *s, char *buf, usize cap) {
    usize n = 0;
    for (usize i = 0; i < s->len && n + 1 < cap; i++) {
        if (i) buf[n++] = '|';
        for (u32 k = s->items[i].start; k < s->items[i].end && n + 1 < cap; k++)
            buf[n++] = line.ptr[k];
    }
    return (Str){buf, n};
}

TEST(diff_words_marks_what_changed) {
    DiffSpans a = {0}, b = {0};
    Str old_line = S("config :phoenix, :filter_parameters, [\"password\", \"pdf\"]");
    Str new_line = S("config :phoenix, :filter_parameters, [");
    CHECK(diff_words(old_line, new_line, &a, &b));
    char buf[128];
    CHECK_STR(spans_text(old_line, &a, buf, sizeof buf), S("\"password\", \"pdf\"]"));
    CHECK_EQ(b.len, 0);
    array_clear(&a);
    array_clear(&b);
    // A word in the middle; the blanks around it stay unmarked.
    Str x = S("let total = price * count;"), y = S("let total = cost * count;");
    CHECK(diff_words(x, y, &a, &b));
    CHECK_STR(spans_text(x, &a, buf, sizeof buf), S("price"));
    CHECK_STR(spans_text(y, &b, buf, sizeof buf), S("cost"));
    array_clear(&a);
    array_clear(&b);
    // Two changed words with a blank between them are one span.
    Str p = S("a b c d"), q = S("a x y d");
    CHECK(diff_words(p, q, &a, &b));
    CHECK_STR(spans_text(p, &a, buf, sizeof buf), S("b c"));
    CHECK_STR(spans_text(q, &b, buf, sizeof buf), S("x y"));
    array_free(&a);
    array_free(&b);
}

TEST(diff_words_gives_up_on_unrelated_or_long_lines) {
    DiffSpans a = {0}, b = {0};
    CHECK(!diff_words(S("alpha beta gamma delta"), S("one two three four"), &a, &b));
    CHECK_EQ(a.len + b.len, 0);
    char long_line[DIFF_WORDS_MAX_BYTES + 10];
    memset(long_line, 'a', sizeof long_line);
    CHECK(!diff_words((Str){long_line, sizeof long_line}, S("a"), &a, &b));
    // Many short words are too many tokens.
    char many[DIFF_WORDS_MAX_TOKENS * 2 + 2];
    for (usize i = 0; i < sizeof many; i++) many[i] = i % 2 ? ' ' : 'w';
    CHECK(!diff_words((Str){many, sizeof many}, S("w"), &a, &b));
    // Equal lines: nothing marked.
    CHECK(diff_words(S("same line"), S("same line"), &a, &b));
    CHECK_EQ(a.len + b.len, 0);
    CHECK(diff_words(S(""), S(""), &a, &b));
    // Multi-byte characters are part of words, never cut.
    CHECK(diff_words(S("città vecchia"), S("città nuova"), &a, &b));
    CHECK(a.len == 1 && b.len == 1);
    if (a.len == 1) CHECK_EQ(a.items[0].start, 7);
    array_free(&a);
    array_free(&b);
}

TEST(diff_ignoring_space) {
    DiffHunks h = {0};
    diff_lines_ignoring_space(S("a\n  b\nc\n"), S("a\nb\t\nc\nd\n"), &h);
    CHECK_EQ(h.len, 1);
    if (h.len) {
        CHECK_EQ(h.items[0].old_start, 3);
        CHECK_EQ(h.items[0].new_start, 3);
        CHECK_EQ(h.items[0].new_count, 1);
    }
    array_free(&h);
}

static DiffBlock blk(u8 kind, u32 os, u32 oc, u32 ns, u32 nc) {
    return (DiffBlock){
        .kind = kind, .old_start = os, .old_count = oc, .new_start = ns, .new_count = nc};
}

// The hunk of a change and the place of a fold are checked apart; other blocks have neither.
static bool same_block(DiffBlock a, DiffBlock b) {
    return a.kind == b.kind && (a.kind == DIFF_CHANGE || a.hunk == 0) &&
           (a.kind == DIFF_FOLD || a.place == 0) && a.old_start == b.old_start &&
           a.old_count == b.old_count && a.new_start == b.new_start && a.new_count == b.new_count;
}

TEST(diff_layout_folds_lines_far_from_a_change) {
    DiffHunk h = {5, 1, 5, 1};
    DiffBlocks out = {0};
    diff_layout(&h, 1, 10, 10, 2, NULL, 0, &out);
    CHECK_EQ(out.len, 5);
    if (out.len == 5) {
        CHECK(same_block(out.items[0], blk(DIFF_FOLD, 0, 3, 0, 3)));
        CHECK_EQ(out.items[0].place, DIFF_FOLD_ABOVE);
        CHECK(same_block(out.items[1], blk(DIFF_SAME, 3, 2, 3, 2)));
        CHECK(same_block(out.items[2], blk(DIFF_CHANGE, 5, 1, 5, 1)));
        CHECK_EQ(out.items[2].hunk, 0);
        CHECK(same_block(out.items[3], blk(DIFF_SAME, 6, 2, 6, 2)));
        CHECK(same_block(out.items[4], blk(DIFF_FOLD, 8, 2, 8, 2)));
        CHECK_EQ(out.items[4].place, DIFF_FOLD_BELOW);
    }
    array_free(&out);
}

TEST(diff_layout_of_the_same_texts_is_empty) {
    DiffBlocks out = {0};
    diff_layout(NULL, 0, 10, 10, 3, NULL, 0, &out);
    CHECK_EQ(out.len, 0);
    array_free(&out);
}

TEST(diff_layout_keeps_close_changes_together) {
    // Four unchanged lines between two changes, with two of context on each side: no fold.
    DiffHunk h[2] = {{1, 1, 1, 2}, {6, 1, 7, 0}};
    DiffBlocks out = {0};
    diff_layout(h, 2, 8, 8, 2, NULL, 0, &out);
    CHECK_EQ(out.len, 5);
    if (out.len == 5) {
        CHECK(same_block(out.items[0], blk(DIFF_SAME, 0, 1, 0, 1)));
        CHECK(same_block(out.items[1], blk(DIFF_CHANGE, 1, 1, 1, 2)));
        CHECK(same_block(out.items[2], blk(DIFF_SAME, 2, 4, 3, 4)));
        CHECK(same_block(out.items[3], blk(DIFF_CHANGE, 6, 1, 7, 0)));
        CHECK_EQ(out.items[3].hunk, 1);
        CHECK(same_block(out.items[4], blk(DIFF_SAME, 7, 1, 7, 1)));
    }
    array_free(&out);
}

TEST(diff_layout_folds_between_far_changes) {
    DiffHunk h[2] = {{0, 1, 0, 1}, {9, 1, 9, 1}};
    DiffBlocks out = {0};
    diff_layout(h, 2, 10, 10, 1, NULL, 0, &out);
    CHECK_EQ(out.len, 5);
    if (out.len == 5) {
        CHECK(same_block(out.items[1], blk(DIFF_SAME, 1, 1, 1, 1)));
        CHECK(same_block(out.items[2], blk(DIFF_FOLD, 2, 6, 2, 6)));
        CHECK_EQ(out.items[2].place, DIFF_FOLD_BETWEEN);
        CHECK(same_block(out.items[3], blk(DIFF_SAME, 8, 1, 8, 1)));
    }
    array_free(&out);
}

TEST(diff_layout_shows_revealed_rows) {
    DiffHunk h = {10, 1, 10, 1};
    DiffBlocks out = {0};
    // Rows 2..4 alone, and 7..8 joined to the context above the change (8..9).
    u32 reveal[] = {2, 4, 7, 8};
    diff_layout(&h, 1, 12, 12, 2, reveal, 4, &out);
    CHECK_EQ(out.len, 6);
    if (out.len == 6) {
        CHECK(same_block(out.items[0], blk(DIFF_FOLD, 0, 2, 0, 2)));
        CHECK(same_block(out.items[1], blk(DIFF_SAME, 2, 2, 2, 2)));
        CHECK(same_block(out.items[2], blk(DIFF_FOLD, 4, 3, 4, 3)));
        CHECK(same_block(out.items[3], blk(DIFF_SAME, 7, 3, 7, 3)));
        CHECK(same_block(out.items[4], blk(DIFF_CHANGE, 10, 1, 10, 1)));
        CHECK(same_block(out.items[5], blk(DIFF_SAME, 11, 1, 11, 1)));
    }
    array_free(&out);
}

TEST(diff_layout_of_a_deleted_file_is_one_change) {
    DiffHunk h = {0, 3, 0, 0};
    DiffBlocks out = {0};
    diff_layout(&h, 1, 3, 0, 3, NULL, 0, &out);
    CHECK_EQ(out.len, 1);
    if (out.len == 1) CHECK(same_block(out.items[0], blk(DIFF_CHANGE, 0, 3, 0, 0)));
    array_free(&out);
}

TEST(diff_layout_with_no_context_shows_only_changes) {
    DiffHunk h = {2, 0, 2, 1};
    DiffBlocks out = {0};
    diff_layout(&h, 1, 4, 5, 0, NULL, 0, &out);
    CHECK_EQ(out.len, 3);
    if (out.len == 3) {
        CHECK(same_block(out.items[0], blk(DIFF_FOLD, 0, 2, 0, 2)));
        CHECK(same_block(out.items[1], blk(DIFF_CHANGE, 2, 0, 2, 1)));
        CHECK(same_block(out.items[2], blk(DIFF_FOLD, 2, 2, 3, 2)));
    }
    array_free(&out);
}

TEST(diff_layout_reveals_rows_above_the_first_change) {
    // The revealed rows come before the context of the change in the run, not after it.
    DiffHunk h = {10, 1, 10, 1};
    DiffBlocks out = {0};
    u32 reveal[] = {0, 2};
    diff_layout(&h, 1, 11, 11, 3, reveal, 2, &out);
    CHECK_EQ(out.len, 4);
    if (out.len == 4) {
        CHECK(same_block(out.items[0], blk(DIFF_SAME, 0, 2, 0, 2)));
        CHECK(same_block(out.items[1], blk(DIFF_FOLD, 2, 5, 2, 5)));
        CHECK(same_block(out.items[2], blk(DIFF_SAME, 7, 3, 7, 3)));
        CHECK(same_block(out.items[3], blk(DIFF_CHANGE, 10, 1, 10, 1)));
    }
    array_free(&out);
}

TEST(diff_layout_ignores_the_last_row_of_an_odd_reveal_list) {
    DiffHunk h = {10, 1, 10, 1};
    DiffBlocks out = {0};
    u32 reveal[] = {2, 4, 6};
    diff_layout(&h, 1, 11, 11, 1, reveal, 3, &out);
    CHECK_EQ(out.len, 5);
    if (out.len == 5) {
        CHECK(same_block(out.items[1], blk(DIFF_SAME, 2, 2, 2, 2)));
        CHECK(same_block(out.items[2], blk(DIFF_FOLD, 4, 5, 4, 5)));
    }
    array_free(&out);
}

TEST(diff_layout_keeps_blocks_inside_uneven_hunks) {
    // Hunks that do not leave as many unchanged lines on both sides, or that overlap, never
    // give a block reaching into a change.
    DiffHunk h[2] = {{2, 1, 4, 1}, {1, 1, 6, 1}};
    DiffBlocks out = {0};
    diff_layout(h, 2, 3, 8, 5, NULL, 0, &out);
    CHECK_EQ(out.len, 4);
    if (out.len == 4) {
        CHECK(same_block(out.items[0], blk(DIFF_SAME, 0, 2, 0, 2)));
        CHECK(same_block(out.items[1], blk(DIFF_CHANGE, 2, 1, 4, 1)));
        CHECK(same_block(out.items[2], blk(DIFF_CHANGE, 1, 1, 6, 1)));
        CHECK(same_block(out.items[3], blk(DIFF_SAME, 2, 1, 7, 1)));
    }
    array_free(&out);
}

// The rows between two hunks that the layout shows unchanged, with every row in context.
static u32 rows_between(DiffHunk a, DiffHunk b, u32 old_rows, u32 new_rows) {
    DiffHunk h[2] = {a, b};
    DiffBlocks out = {0};
    diff_layout(h, 2, old_rows, new_rows, 20, NULL, 0, &out);
    u32 rows = 0;
    bool between = false;
    for (usize i = 0; i < out.len; i++) {
        if (out.items[i].kind == DIFF_CHANGE)
            between = out.items[i].hunk == 0;
        else if (between)
            rows += out.items[i].old_count;
    }
    array_free(&out);
    return rows;
}

TEST(diff_layout_takes_the_shorter_side_between_hunks) {
    // One unchanged row on the old side, four on the new: one row is shown, and the other way.
    CHECK_EQ(rows_between((DiffHunk){1, 1, 1, 1}, (DiffHunk){3, 1, 6, 1}, 5, 8), 1);
    CHECK_EQ(rows_between((DiffHunk){1, 1, 1, 1}, (DiffHunk){6, 1, 3, 1}, 8, 5), 1);
    // The second hunk starts before the first ends on the new side: nothing between.
    CHECK_EQ(rows_between((DiffHunk){1, 1, 1, 2}, (DiffHunk){4, 1, 2, 1}, 6, 4), 0);
}
