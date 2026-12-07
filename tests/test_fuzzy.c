#include "test.h"

#include "base/fuzzy.h"

#include <stdlib.h>

static i32 score_of(const char *pattern, const char *candidate) {
    i32 score = -99999;
    bool ok = fuzzy_match(str_from_cstr(pattern), str_from_cstr(candidate), &score, NULL);
    if (!ok) test_fail(__FILE__, __LINE__, "\"%s\" should match \"%s\"", pattern, candidate);
    return score;
}

// Fails unless `better` outranks `worse` for the pattern.
static void check_order(const char *pattern, const char *better, const char *worse) {
    i32 a = score_of(pattern, better), b = score_of(pattern, worse);
    if (a <= b)
        test_fail(__FILE__, __LINE__, "\"%s\": %s (%d) should beat %s (%d)", pattern, better, a,
                  worse, b);
}

static void check_positions(const char *pattern, const char *candidate, const u32 *want) {
    u32 got[32];
    Str p = str_from_cstr(pattern);
    ASSERT(p.len <= ARRAY_LEN(got));
    CHECK(fuzzy_match(p, str_from_cstr(candidate), NULL, got));
    for (usize i = 0; i < p.len; i++)
        if (got[i] != want[i])
            test_fail(__FILE__, __LINE__, "\"%s\" in \"%s\": position %d is %u, want %u", pattern,
                      candidate, (int)i, got[i], want[i]);
}

TEST(fuzzy_matches_subsequences) {
    CHECK(fuzzy_match(S("abc"), S("a_b_c"), NULL, NULL));
    CHECK(fuzzy_match(S("abc"), S("abc"), NULL, NULL));
    CHECK(fuzzy_match(S("c"), S("abc"), NULL, NULL));
    CHECK(!fuzzy_match(S("abc"), S("acb"), NULL, NULL));
    CHECK(!fuzzy_match(S("abc"), S("ab"), NULL, NULL));
    CHECK(!fuzzy_match(S("aa"), S("a"), NULL, NULL));
    CHECK(!fuzzy_match(S("x"), S(""), NULL, NULL));
    CHECK(!fuzzy_match(S("buf"), S("src/base/arena.c"), NULL, NULL));
    // Non-ASCII bytes match exactly.
    CHECK(fuzzy_match(S("\xC3\xA9t"),
                      S("caf\xC3\xA9 "
                        "t"),
                      NULL, NULL));
    CHECK(!fuzzy_match(S("\xC3\xA9"), S("\xC3\x89"), NULL, NULL));

    i32 score = 123;
    CHECK(!fuzzy_match(S("zz"), S("abc"), &score, NULL));
}

TEST(fuzzy_empty_pattern) {
    i32 score = 123;
    CHECK(fuzzy_match(S(""), S("anything"), &score, NULL));
    CHECK_EQ(score, 0);
    score = 123;
    CHECK(fuzzy_match(S(""), S(""), &score, NULL));
    CHECK_EQ(score, 0);
}

TEST(fuzzy_smart_case) {
    CHECK(fuzzy_match(S("buf"), S("Buffer"), NULL, NULL));
    CHECK(fuzzy_match(S("buf"), S("BUFFER"), NULL, NULL));
    CHECK(fuzzy_match(S("Buf"), S("Buffer"), NULL, NULL));
    CHECK(!fuzzy_match(S("Buf"), S("buffer"), NULL, NULL));
    CHECK(!fuzzy_match(S("bUf"), S("buffer"), NULL, NULL));
    // The uppercase letter must land on the hump, not on the first 'b'.
    check_positions("bB", "bigBuffer", (u32[]){0, 3});
    // With everything else equal the exact case wins.
    check_order("readme", "readme.md", "README.md");
    check_order("mk", "docs/make.txt", "docs/Make.txt");
}

TEST(fuzzy_ranking) {
    // A contiguous word-start match beats letters scattered over the path.
    check_order("buf", "src/text/buffer.c", "src/base/utf8.c");
    check_order("buf", "src/text/buffer.c", "src/base/unbuffered.c");
    check_order("buf", "src/text/buffer.c", "src/gfx/blur_fx.c");
    // Word starts beat the same letters inside words.
    check_order("tb", "test_buffer.c", "table.c");
    check_order("tb", "tests/test_buffer.c", "src/text/rope_stub.c");
    check_order("fb", "FooBar.java", "fabric.java");
    check_order("gr", "src/base/grapheme.c", "src/gfx/font_render.c");
    // A basename prefix beats the same string in a directory or mid-name.
    check_order("main", "src/app/main.c", "src/main/app.c");
    check_order("main", "src/app/main.c", "src/app/domain.c");
    check_order("rope", "src/text/rope.c", "src/text/rope_iter.c");
    check_order("rope", "src/text/rope.c", "tests/test_rope.c");
    check_order("test", "test.h", "tests/data/latest.txt");
    // Consecutive beats spread out.
    check_order("abc", "xabcx", "xaxbxcx");
    // Small gaps beat big ones.
    check_order("ac", "abc", "abbbbc");
    // Shorter candidates win a tie.
    check_order("buffer", "src/text/buffer.c", "src/text/editor/buffer.c");
    check_order("os", "os.c", "os_posix_helpers.c");
}

TEST(fuzzy_positions) {
    check_positions("abc", "abc", (u32[]){0, 1, 2});
    check_positions("abc", "a_b_c", (u32[]){0, 2, 4});
    // The greedy leftmost alignment would be 4, 9, 11.
    check_positions("buf", "src/base/buffer.c", (u32[]){9, 10, 11});
    check_positions("buf", "b_u_f_buf", (u32[]){6, 7, 8});
    // Word starts, not the first 't' and 'b' that happen to fit.
    check_positions("tb", "test_buffer.c", (u32[]){0, 5});
    check_positions("tb", "tab_test_buffer.c", (u32[]){0, 9});
    check_positions("tb", "attribute_test_buffer", (u32[]){10, 15});
    check_positions("fb", "src/fooBar.c", (u32[]){4, 7});
    // The file name is preferred over an identical directory name.
    check_positions("rope", "rope/rope.c", (u32[]){5, 6, 7, 8});
    check_positions("x", "x", (u32[]){0});

    // The reported score is the score of the reported alignment.
    i32 with_pos, without;
    u32 pos[3];
    CHECK(fuzzy_match(S("buf"), S("src/base/buffer.c"), &with_pos, pos));
    CHECK(fuzzy_match(S("buf"), S("src/base/buffer.c"), &without, NULL));
    CHECK_EQ(with_pos, without);
}

// Positions must be increasing offsets of bytes that match the pattern.
static void check_alignment(Str pattern, Str cand, const u32 *pos) {
    for (usize i = 0; i < pattern.len; i++) {
        CHECK(pos[i] < cand.len);
        if (i > 0) CHECK(pos[i] > pos[i - 1]);
        char p = pattern.ptr[i], c = cand.ptr[pos[i]];
        CHECK(p == c || (p >= 'a' && p <= 'z' && c == p - 32));
    }
}

TEST(fuzzy_long_candidates) {
    // Above the stack table, still optimal.
    enum { N = 900 };
    char *buf = malloc(4096);
    memset(buf, 'x', 4096);
    memcpy(buf + 10, "b-u-f", 5);
    memcpy(buf + 700, "/buf", 4);
    u32 pos[3];
    i32 score;
    CHECK(fuzzy_match(S("buf"), (Str){buf, N}, &score, pos));
    CHECK(pos[0] == 701 && pos[1] == 702 && pos[2] == 703);
    check_alignment(S("buf"), (Str){buf, N}, pos);

    // Past 1024 bytes the leftmost alignment is good enough.
    i32 long_score;
    CHECK(fuzzy_match(S("buf"), (Str){buf, 4096}, &long_score, pos));
    CHECK(pos[0] == 10 && pos[1] == 12 && pos[2] == 14);
    CHECK(long_score < score);
    CHECK(fuzzy_match(S("buf"), (Str){buf, 4096}, &long_score, NULL));
    CHECK(!fuzzy_match(S("bufq"), (Str){buf, 4096}, NULL, pos));

    // A pattern as long as the candidate.
    Str same = {buf + 100, 600};
    u32 *all = malloc(600 * sizeof *all);
    CHECK(fuzzy_match(same, same, &score, all));
    check_alignment(same, same, all);
    CHECK(all[0] == 0 && all[599] == 599);
    free(all);
    free(buf);
}
