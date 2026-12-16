#include "test.h"

#include "ai/inline_assist.h"
#include "base/utf8.h"

TEST(inline_assist_answer_takes_off_a_fence) {
    Arena *a = arena_new(0);
    Str out;
    CHECK(inline_assist_answer(a, S("```c\nint x;\n```"), S("int y;"), &out));
    CHECK_STR(out, S("int x;"));
    CHECK(inline_assist_answer(a, S("```\nA\nB\n```\n"), S("a\nb\n"), &out));
    CHECK_STR(out, S("A\nB\n"));
    // A sentence around the block: the block.
    CHECK(inline_assist_answer(a, S("Here it is:\n~~~\nX\n~~~\nDone."), S("x"), &out));
    CHECK_STR(out, S("X"));
    arena_free(a);
}

TEST(inline_assist_answer_keeps_the_part_ending) {
    Arena *a = arena_new(0);
    Str out;
    // No line break at the end of the part: none at the end of the answer.
    CHECK(inline_assist_answer(a, S("NEW\n\n"), S("old"), &out));
    CHECK_STR(out, S("NEW"));
    // One: one.
    CHECK(inline_assist_answer(a, S("NEW"), S("old\n"), &out));
    CHECK_STR(out, S("NEW\n"));
    CHECK(inline_assist_answer(a, S("NEW\n"), S("old\n"), &out));
    CHECK_STR(out, S("NEW\n"));
    // Text that only looks like a fence is kept.
    CHECK(inline_assist_answer(a, S("``not a fence``"), S("x"), &out));
    CHECK_STR(out, S("``not a fence``"));
    CHECK(inline_assist_answer(a, S("```\nopen and never closed"), S("x"), &out));
    CHECK_STR(out, S("```\nopen and never closed"));
    arena_free(a);
}

TEST(inline_assist_answer_refuses_what_is_not_text) {
    Arena *a = arena_new(0);
    Str out;
    CHECK(!inline_assist_answer(a, S("\xff\xfe"), S("x"), &out));
    char *big = arena_push(a, INLINE_ASSIST_MAX_ANSWER + 1, 1);
    memset(big, 'a', INLINE_ASSIST_MAX_ANSWER + 1);
    CHECK(!inline_assist_answer(a, (Str){big, INLINE_ASSIST_MAX_ANSWER + 1}, S("x"), &out));
    CHECK(inline_assist_answer(a, (Str){big, INLINE_ASSIST_MAX_ANSWER}, S("x"), &out));
    arena_free(a);
}

TEST(inline_assist_command_is_one_safe_line) {
    Arena *a = arena_new(0);
    Str out;
    bool more;
    CHECK(inline_assist_command(a, S("```sh\nls -la | head\n```\nThis lists the files."), &out,
                                &more));
    CHECK_STR(out, S("ls -la | head"));
    CHECK(!more);
    CHECK(inline_assist_command(a, S("\n\n  git status  \ngit log\n"), &out, &more));
    CHECK_STR(out, S("git status"));
    CHECK(more);
    CHECK(inline_assist_command(a, S("$ echo hi"), &out, &more));
    CHECK_STR(out, S("echo hi"));
    // Control characters would be keys for the terminal: an escape, a tab, a C1 control.
    CHECK(inline_assist_command(a, S("echo\x1b[2Ja\tb\xc2\x9b"), &out, &more));
    CHECK_STR(out, S("echo [2Ja b"));
    CHECK(!inline_assist_command(a, S("\n \n"), &out, &more));
    CHECK(!inline_assist_command(a, S("```\n```"), &out, &more));
    CHECK(!inline_assist_command(a, S("\xc3"), &out, &more));
    arena_free(a);
}

TEST(inline_assist_context_is_whole_lines) {
    Str text = S("one\ntwo\nthree\n");
    u32 from, to;
    inline_assist_context(text, 4, 7, &from, &to);
    CHECK_EQ(from, 0);
    CHECK_EQ(to, (u32)text.len);
    // Past the end, and backwards: within the text.
    inline_assist_context(text, 100, 2, &from, &to);
    CHECK(from <= to && to <= text.len);
    Arena *a = arena_new(0);
    usize n = INLINE_ASSIST_CONTEXT * 3;
    char *big = arena_push(a, n, 1);
    for (usize i = 0; i < n; i++) big[i] = i % 10 == 9 ? '\n' : 'x';
    Str s = {big, n};
    u32 mid = (u32)(n / 2);
    inline_assist_context(s, mid, mid, &from, &to);
    CHECK(mid - from <= INLINE_ASSIST_CONTEXT && to - mid <= INLINE_ASSIST_CONTEXT);
    CHECK(big[from - 1] == '\n');
    CHECK(big[to - 1] == '\n');
    arena_free(a);
}

TEST(inline_assist_messages_carry_what_was_given) {
    Arena *a = arena_new(0);
    InlineAssistFile f = {S("src/a.c"), S("C"), S("before\n"), S("part\n"), S("after\n")};
    Str m = inline_assist_message(a, &f, S("rename it"));
    CHECK(str_find(m, S("File: src/a.c (C)")) != STR_NPOS);
    CHECK(str_find(m, S("<part>\npart\n</part>")) != STR_NPOS);
    CHECK(str_find(m, S("Change the part: rename it")) != STR_NPOS);
    Str c = inline_assist_command_message(a, S("$ "), S(""), S("list"));
    CHECK(str_find(c, S("Shell: sh")) != STR_NPOS);
    CHECK(str_find(inline_assist_system(), S("You rewrite a part of a file")) != STR_NPOS);
    CHECK(str_find(inline_assist_command_system(), S("one shell command")) != STR_NPOS);
    arena_free(a);
}

TEST(inline_assist_fences_are_three_of_one_kind) {
    Arena *a = arena_new(0);
    Str out;
    static const struct {
        const char *answer, *want;
    } cases[] = {
        {"```\nX\n```", "X"},       {"~~~\nX\n~~~", "X"},           {"  ```js\nX\n  ```  ", "X"},
        {"``\nX\n``", "``\nX\n``"}, {"`~~\nX\n`~~", "`~~\nX\n`~~"}, {"``x\nX\n``x", "``x\nX\n``x"},
    };
    for (u32 i = 0; i < ARRAY_LEN(cases); i++) {
        CHECK(inline_assist_answer(a, str_from_cstr(cases[i].answer), S("x"), &out));
        CHECK_STR(out, str_from_cstr(cases[i].want));
    }
    // A carriage return at the end goes with the line break.
    CHECK(inline_assist_answer(a, S("NEW\r"), S("old"), &out));
    CHECK_STR(out, S("NEW"));
    arena_free(a);
}

TEST(inline_assist_command_keeps_printable_text) {
    Arena *a = arena_new(0);
    Str out;
    bool more;
    CHECK(inline_assist_command(a, S("echo ! ~ x"), &out, &more));
    CHECK_STR(out, S("echo ! ~ x"));
    CHECK(inline_assist_command(a,
                                S("a\x1f"
                                  "b\x7f"
                                  "c"),
                                &out, &more));
    CHECK_STR(out, S("a b c"));
    CHECK(inline_assist_command(a, S("$ a"), &out, &more));
    CHECK_STR(out, S("a"));
    CHECK(inline_assist_command(a, S("x"), &out, &more));
    CHECK_STR(out, S("x"));
    // C1 controls written as characters, at both ends of their range; a no-break space stays.
    CHECK(inline_assist_command(a, S("\xc2\x85x"), &out, &more));
    CHECK_STR(out, S("x"));
    CHECK(inline_assist_command(a,
                                S("a\xc2\x80"
                                  "b\xc2\x9f"
                                  "c\xc2\xa0"
                                  "d"),
                                &out, &more));
    CHECK_STR(out, S("a  b  c\xc2\xa0"
                     "d"));
    // An answer of the largest length allowed.
    char *big = arena_push(a, INLINE_ASSIST_MAX_ANSWER, 1);
    memset(big, 'a', INLINE_ASSIST_MAX_ANSWER);
    CHECK(inline_assist_command(a, (Str){big, INLINE_ASSIST_MAX_ANSWER}, &out, &more));
    arena_free(a);
}

TEST(inline_assist_context_edges) {
    Arena *a = arena_new(0);
    u32 ctx = INLINE_ASSIST_CONTEXT, n = 3 * ctx, from, to;
    char *t = arena_push(a, n, 1);
    // No line break at all: no whole line around the part, so nothing of either side.
    memset(t, 'x', n);
    Str s = {t, n};
    inline_assist_context(s, ctx + 100, ctx + 100, &from, &to);
    CHECK_EQ(from, ctx + 100);
    CHECK_EQ(to, ctx + 100);
    // Near the end without a line break: up to the end.
    inline_assist_context(s, n - 10, n - 5, &from, &to);
    CHECK_EQ(to, n);
    // A line break one byte after the cut: the context starts after it.
    t[5] = '\n';
    inline_assist_context(s, ctx + 1, ctx + 1, &from, &to);
    CHECK_EQ(from, 6);
    // A line break after the part: the context stops after it.
    t[ctx + 50] = '\n';
    inline_assist_context(s, ctx, ctx, &from, &to);
    CHECK_EQ(to, ctx + 51);
    // Past the end and backwards: within the text, never before its start.
    inline_assist_context(s, 3 * n, 2, &from, &to);
    CHECK(from <= to && to == n && from <= n);
    arena_free(a);
}
