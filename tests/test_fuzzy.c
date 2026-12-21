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

static bool finds(const char *query, const char *candidate) {
    return fuzzy_find(str_from_cstr(query), str_from_cstr(candidate), NULL);
}

static i32 found_score(const char *query, const char *candidate) {
    i32 score = 0;
    CHECK(fuzzy_find(str_from_cstr(query), str_from_cstr(candidate), &score));
    return score;
}

TEST(fuzzy_find_words_in_any_order) {
    CHECK(finds("agent context", "src/app/agent_context.c"));
    CHECK(finds("context agent", "src/app/agent_context.c"));
    CHECK(finds("ctx agent", "src/app/agent_context.c"));
    CHECK(finds("  agent   context ", "src/app/agent_context.c"));
    CHECK(!finds("agent zebra", "src/app/agent_context.c"));
    // A space in a command's title is no longer needed in the query, nor in its place.
    CHECK(finds("right split", "Split Right"));
    CHECK_EQ(found_score("agent context", "src/app/agent_context.c"),
             found_score("context agent", "src/app/agent_context.c"));
    // No words: everything, with score 0, as the empty query.
    CHECK_EQ(found_score("", "anything"), 0);
    CHECK_EQ(found_score("   ", "anything"), 0);
    // One word is fuzzy_match, score and all.
    i32 alone;
    CHECK(fuzzy_match(S("buf"), S("src/text/buffer.c"), &alone, NULL));
    CHECK_EQ(found_score("buf", "src/text/buffer.c"), alone);
}

TEST(fuzzy_find_forgives_a_typo) {
    // A letter swapped, mistyped, doubled; a missing one is found already.
    CHECK(finds("agnet", "src/app/agent.c"));
    CHECK(finds("agemt", "src/app/agent.c"));
    CHECK(finds("aggent", "src/app/agent.c"));
    CHECK(finds("agnt", "src/app/agent.c"));
    CHECK(finds("contetx", "src/context.c"));
    CHECK(finds("Plit Right", "Split Right"));
    // fuzzy_match itself stays strict: completions filter what is typed.
    CHECK(!fuzzy_match(S("agnet"), S("src/app/agent.c"), NULL, NULL));
    // Below FUZZY_TYPO_MIN bytes nothing is forgiven.
    CHECK(!finds("aqt", "agent.c"));
    CHECK(finds("agwn", "agent.c"));
    // A typo is a slip in one place: letters scattered over a long path are not the word.
    CHECK(!finds("agnet", "packages/module1/src/tree_sitter.c"));
    CHECK(finds("agent", "packages/module1/src/tree_sitter.c") ==
          fuzzy_match(S("agent"), S("packages/module1/src/tree_sitter.c"), NULL, NULL));
    // One mistake under FUZZY_TYPO_TWO bytes, two from there.
    CHECK(!finds("xgemt", "src/app/agent.c"));
    CHECK(finds("agnet_cotnext", "src/app/agent_context.c"));
    CHECK(!finds("agnet_cotnexx", "src/app/agent_context.c"));
    // Three mistakes, though a count the table held for an earlier byte would say two.
    CHECK(!finds("abbbabbb", "bbb//aaabbba"));
    CHECK(!finds("zzzzqq", "a.txt"));
    // Each word of a query is forgiven on its own.
    CHECK(finds("agnet cotnext", "src/app/agent_context.c"));
}

TEST(fuzzy_find_ranks_typos_below_exact_matches) {
    // "notes" is in notes.md as typed, and in nodes.md only with a letter wrong.
    CHECK(found_score("notes", "notes.md") > found_score("notes", "nodes.md"));
    // However good the rest of the match: a long path found as typed comes first.
    CHECK(found_score("agent", "a/very/long/path/to/some/place/a_g_e_n_t.c") >
          found_score("agent", "agnet.c"));
    // One mistake ranks above two.
    CHECK(found_score("agent_context", "agent_contex_.c") >
          found_score("agent_context", "agent_cont_x_.c"));
}

TEST(fuzzy_find_long_words) {
    // Up to 64 bytes a word is forgiven a mistake; past that, only found as typed.
    char name[80], word[80];
    memset(name, 'a', 70);
    memcpy(name + 70, "_x.c", 5);
    memset(word, 'a', 64);
    word[30] = 'b';
    CHECK(fuzzy_find((Str){word, 64}, str_from_cstr(name), NULL));
    word[64] = 'a';
    CHECK(!fuzzy_find((Str){word, 65}, str_from_cstr(name), NULL));
}

TEST(fuzzy_find_reads_nothing_past_the_strings) {
    // The query and the name are slices of longer text: what follows them is not theirs.
    const char *text = "agent and more";
    i32 score = 0;
    // "agen" holds "agent" only with its last letter left out.
    CHECK(fuzzy_find(S("agent"), (Str){text, 4}, &score));
    CHECK(score < -(1 << 19));
    CHECK(fuzzy_find((Str){"ab  zz", 2}, S("ab.c"), &score));
    CHECK(!fuzzy_find((Str){"ab  zz", 6}, S("ab.c"), NULL));
    // A slash after the name does not move the typo out of the file name.
    CHECK(fuzzy_find(S("agent"), (Str){"lib/agnet/x", 9}, &score));
    CHECK_EQ(score, found_score("agent", "lib/agnet"));
}

TEST(fuzzy_find_orders_typos_by_where_they_are) {
    // As long, but the mistyped word in the file name rather than a folder comes first.
    CHECK(found_score("agent", "lib/agnet.c") > found_score("agent", "agnet/lib.c"));
    // A longer path costs less than the file name gains, within reason.
    CHECK(found_score("agent", "library/stuff/agnet.c") > found_score("agent", "agnet/lib.c"));
    // A shorter path first, the rest alike.
    CHECK(found_score("agent", "lib/agnet.c") > found_score("agent", "lib/agnet_tools.c"));
    // A stretch that ends on the slash before the file name is in the folder.
    CHECK_EQ(found_score("agnet/", "x/agent/y.c"), found_score("agnet/", "agent/x/y.c"));
    // One that ends on the file name's first byte is in the file name.
    CHECK(found_score("agnet/x", "agent/x.c.") > found_score("agnet/x", "agent/x/y.c"));
    // Of two stretches with as many mistakes, the one in the file name counts.
    CHECK(found_score("abcd", "bacd/abd.c") > found_score("abcd", "bacd/xyz.c"));
    // A slash right after the stretch, as the last byte, puts it in a folder.
    CHECK_EQ(found_score("agent", "agnet/"), found_score("agent", "agnet/x"));
}
