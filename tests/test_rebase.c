#include "test.h"

#include "workspace/rebase.h"

#include <stdlib.h>
#include <string.h>

static void check_entry(const RebaseTodo *t, u32 i, RebaseAction action, const char *hash,
                        const char *subject, const char *text) {
    CHECK(i < t->len);
    if (i >= t->len) return;
    CHECK_EQ(t->items[i].action, action);
    CHECK_STR(t->items[i].hash, str_from_cstr(hash));
    CHECK_STR(t->items[i].subject, str_from_cstr(subject));
    CHECK_STR(t->items[i].text, str_from_cstr(text));
}

// The hashes of the commits and the first words of the other lines, in order.
static Str order(const RebaseTodo *t, Arena *a) {
    Str out = S("");
    for (usize i = 0; i < t->len; i++) {
        Str word = t->items[i].hash.len ? t->items[i].hash : str_sub(t->items[i].text, 0, 4);
        out = str_fmt(a, "%.*s%s%.*s", STR_ARG(out), i ? " " : "", STR_ARG(word));
    }
    return out;
}

TEST(rebase_parses_the_todo_git_writes) {
    Str text = S("pick 8b7f1d9 # commit 1 # x\n"
                 "pick b488fab # Add the parser\n"
                 "pick 7eca7a2 # \n"
                 "\n"
                 "# Rebase 7eca7a2 onto b106ad6 (3 commands)\n"
                 "#\n"
                 "# Commands:\n"
                 "# p, pick <commit> = use commit\n");
    RebaseTodo t = {0};
    CHECK(rebase_parse(text, &t));
    CHECK_EQ(t.len, 3);
    check_entry(&t, 0, REBASE_PICK, "8b7f1d9", "commit 1 # x", "# commit 1 # x");
    check_entry(&t, 1, REBASE_PICK, "b488fab", "Add the parser", "# Add the parser");
    check_entry(&t, 2, REBASE_PICK, "7eca7a2", "", "#");
    // The entries are parts of the text.
    CHECK(t.items[0].hash.ptr == text.ptr + 5);
    CHECK(t.items[0].text.ptr == text.ptr + 13);
    CHECK(t.items[0].subject.ptr == text.ptr + 15);
    array_free(&t);
}

TEST(rebase_parses_every_action_and_its_letter) {
    RebaseTodo t = {0};
    CHECK(rebase_parse(S("pick 1111 one\nreword 2222 two\nedit 3333 three\nsquash 4444 four\n"
                         "fixup 5555 five\ndrop 6666 six\n"
                         "p aaaa one\nr bbbb two\ne cccc three\ns dddd four\nf eeee five\n"
                         "d ffff six"),
                       &t));
    CHECK_EQ(t.len, 12);
    static const char *const subjects[] = {"one", "two", "three", "four", "five", "six"};
    static const char *const hashes[] = {"1111", "2222", "3333", "4444", "5555", "6666",
                                         "aaaa", "bbbb", "cccc", "dddd", "eeee", "ffff"};
    for (u32 i = 0; i < 12; i++)
        check_entry(&t, i, (RebaseAction)(i % 6), hashes[i], subjects[i % 6], subjects[i % 6]);
    CHECK_STR(rebase_action_name(REBASE_PICK), S("pick"));
    CHECK_STR(rebase_action_name(REBASE_REWORD), S("reword"));
    CHECK_STR(rebase_action_name(REBASE_EDIT), S("edit"));
    CHECK_STR(rebase_action_name(REBASE_SQUASH), S("squash"));
    CHECK_STR(rebase_action_name(REBASE_FIXUP), S("fixup"));
    CHECK_STR(rebase_action_name(REBASE_DROP), S("drop"));
    CHECK_STR(rebase_action_name(REBASE_OTHER), S(""));
    CHECK_STR(rebase_action_name((RebaseAction)99), S(""));
    CHECK_STR(rebase_action_name((RebaseAction)-1), S(""));
    array_free(&t);
}

TEST(rebase_blanks_comments_and_line_ends) {
    RebaseTodo t = {0};
    CHECK(rebase_parse(S("  \t pick\t 1234abc \t  subject  with  blanks \t \r\n"
                         "   # an indented comment\r\n"
                         " \t \r\n"
                         "\r\n"
                         "#pick 1111 not this\n"
                         "pick 5678\r\n"
                         "pick 9abc   \n"
                         "  exec make test  \r\n"
                         "squash DEADBEEF #no blank\n"
                         "fixup 0123 \r\r\n"
                         "drop 4567 a\rb"),
                       &t));
    CHECK_EQ(t.len, 7);
    check_entry(&t, 0, REBASE_PICK, "1234abc", "subject  with  blanks", "subject  with  blanks");
    check_entry(&t, 1, REBASE_PICK, "5678", "", "");
    check_entry(&t, 2, REBASE_PICK, "9abc", "", "");
    check_entry(&t, 3, REBASE_OTHER, "", "", "exec make test");
    check_entry(&t, 4, REBASE_SQUASH, "DEADBEEF", "no blank", "#no blank");
    check_entry(&t, 5, REBASE_FIXUP, "0123", "", "");
    check_entry(&t, 6, REBASE_DROP, "4567", "a\rb", "a\rb");
    CHECK(rebase_parse(S(""), &t));
    CHECK_EQ(t.len, 0);
    CHECK(rebase_parse(S("\n\n# only\n   \n#"), &t));
    CHECK_EQ(t.len, 0);
    array_free(&t);
}

TEST(rebase_keeps_other_commands_as_they_are) {
    Str text = S("label onto\n"
                 "reset onto\n"
                 "pick 1234567 # one\n"
                 "exec make test # not a subject\n"
                 "x true\n"
                 "break\n"
                 "b\n"
                 "merge -C 7654321 topic # Merge topic\n"
                 "update-ref refs/heads/topic\n"
                 "fixup -C 2345678 # two\n"
                 "f -c 2345678\n"
                 "noop\n"
                 "revert 1234567 # one\n"
                 "pick\n"
                 "pick main\n"
                 "pick 123 short\n"
                 "pick 12345g7 not hex\n"
                 "picky 1234567 no such command\n"
                 "pi 1234567\n"
                 "PICK 1234567 capitals\n"
                 "pick 11111111112222222222333333333344444444445555555555666666666677777 long\n"
                 "garbage\n");
    RebaseTodo t = {0};
    CHECK(rebase_parse(text, &t));
    CHECK_EQ(t.len, 22);
    for (u32 i = 0; i < t.len; i++) {
        if (i == 2) continue;
        CHECK_EQ(t.items[i].action, REBASE_OTHER);
        CHECK_EQ(t.items[i].hash.len, 0);
        CHECK_EQ(t.items[i].subject.len, 0);
    }
    check_entry(&t, 2, REBASE_PICK, "1234567", "one", "# one");
    check_entry(&t, 3, REBASE_OTHER, "", "", "exec make test # not a subject");
    check_entry(&t, 9, REBASE_OTHER, "", "", "fixup -C 2345678 # two");
    check_entry(&t, 13, REBASE_OTHER, "", "", "pick");
    Arena *a = arena_new(0);
    // Written back as they were.
    CHECK_STR(rebase_serialize(&t, a), text);
    // They are not changed or moved.
    CHECK(!rebase_set_action(&t, 3, REBASE_DROP));
    CHECK(!rebase_move(&t, 3, 2));
    CHECK(!rebase_move(&t, 0, 5));
    CHECK_STR(rebase_serialize(&t, a), text);
    // The longest and the shortest hash.
    CHECK(rebase_parse(
        S("pick 1111111111222222222233333333334444444444555555555566666666667777 l\nd 1234\n"),
        &t));
    CHECK_EQ(t.len, 2);
    CHECK_EQ(t.items[0].action, REBASE_PICK);
    CHECK_EQ(t.items[0].hash.len, 64);
    CHECK_EQ(t.items[1].action, REBASE_DROP);
    arena_free(a);
    array_free(&t);
}

TEST(rebase_sets_actions) {
    RebaseTodo t = {0};
    Arena *a = arena_new(0);
    CHECK(rebase_parse(S("pick 1111 # one\nexec true\np 2222 two\npick 3333\n"), &t));
    CHECK(rebase_set_action(&t, 0, REBASE_REWORD));
    CHECK(rebase_set_action(&t, 2, REBASE_SQUASH));
    CHECK(rebase_set_action(&t, 3, REBASE_DROP));
    CHECK(!rebase_set_action(&t, 1, REBASE_EDIT));
    CHECK(!rebase_set_action(&t, 4, REBASE_EDIT));
    CHECK(!rebase_set_action(&t, UINT32_MAX, REBASE_EDIT));
    CHECK(!rebase_set_action(&t, 0, REBASE_OTHER));
    CHECK(!rebase_set_action(&t, 0, (RebaseAction)42));
    CHECK(!rebase_set_action(&t, 0, (RebaseAction)-1));
    CHECK_EQ(t.items[0].action, REBASE_REWORD);
    CHECK_EQ(t.items[1].action, REBASE_OTHER);
    // Whole words, and a line for each entry.
    CHECK_STR(rebase_serialize(&t, a),
              S("reword 1111 # one\nexec true\nsquash 2222 two\ndrop 3333\n"));
    CHECK(rebase_set_action(&t, 0, REBASE_EDIT));
    CHECK(rebase_set_action(&t, 2, REBASE_FIXUP));
    CHECK(rebase_set_action(&t, 3, REBASE_PICK));
    CHECK_STR(rebase_serialize(&t, a),
              S("edit 1111 # one\nexec true\nfixup 2222 two\npick 3333\n"));
    CHECK(rebase_parse(S(""), &t));
    CHECK(!rebase_set_action(&t, 0, REBASE_EDIT));
    CHECK_STR(rebase_serialize(&t, a), S(""));
    arena_free(a);
    array_free(&t);
}

TEST(rebase_moves_commits) {
    RebaseTodo t = {0};
    Arena *a = arena_new(0);
    CHECK(rebase_parse(S("pick aaaa\npick bbbb\nexec true\npick cccc\npick dddd\n"), &t));
    CHECK(rebase_move(&t, 0, 1)); // down
    CHECK_STR(order(&t, a), S("bbbb aaaa exec cccc dddd"));
    CHECK(rebase_move(&t, 1, 0)); // up
    CHECK_STR(order(&t, a), S("aaaa bbbb exec cccc dddd"));
    CHECK(rebase_move(&t, 0, 4)); // to the end, past the other command
    CHECK_STR(order(&t, a), S("bbbb exec cccc dddd aaaa"));
    CHECK(rebase_move(&t, 3, 0)); // to the start
    CHECK_STR(order(&t, a), S("dddd bbbb exec cccc aaaa"));
    CHECK(rebase_move(&t, 1, 3));
    CHECK_STR(order(&t, a), S("dddd exec cccc bbbb aaaa"));
    CHECK(rebase_move(&t, 3, 2));
    CHECK_STR(order(&t, a), S("dddd exec bbbb cccc aaaa"));
    CHECK(rebase_move(&t, 2, 2)); // where it is
    CHECK_STR(order(&t, a), S("dddd exec bbbb cccc aaaa"));
    CHECK(!rebase_move(&t, 1, 0)); // not a commit
    CHECK(!rebase_move(&t, 0, 5));
    CHECK(!rebase_move(&t, 5, 0));
    CHECK(!rebase_move(&t, 0, UINT32_MAX)); // up from the first
    CHECK(!rebase_move(&t, 4, 5));          // down from the last
    CHECK_STR(order(&t, a), S("dddd exec bbbb cccc aaaa"));
    CHECK_STR(rebase_serialize(&t, a),
              S("pick dddd\nexec true\npick bbbb\npick cccc\npick aaaa\n"));
    arena_free(a);
    array_free(&t);
}

static RebaseProblem problem_of(const char *text, u32 *index) {
    RebaseTodo t = {0};
    CHECK(rebase_parse(str_from_cstr(text), &t));
    *index = 77;
    RebaseProblem p = rebase_validate(&t, index);
    CHECK_EQ(rebase_validate(&t, NULL), p);
    array_free(&t);
    return p;
}

TEST(rebase_validate_says_why_a_list_cannot_run) {
    u32 at;
    CHECK_EQ(problem_of("pick 1111\nsquash 2222\nfixup 3333\n", &at), REBASE_OK);
    CHECK_EQ(at, 0);
    CHECK_EQ(problem_of("reword 1111\nfixup 2222\n", &at), REBASE_OK);
    CHECK_EQ(problem_of("edit 1111\nsquash 2222\n", &at), REBASE_OK);
    // Nothing to meld into.
    CHECK_EQ(problem_of("squash 1111\npick 2222\n", &at), REBASE_NO_PREVIOUS_COMMIT);
    CHECK_EQ(at, 0);
    CHECK_EQ(problem_of("fixup 1111\npick 2222\n", &at), REBASE_NO_PREVIOUS_COMMIT);
    CHECK_EQ(at, 0);
    // The commits before it were dropped.
    CHECK_EQ(problem_of("drop 1111\nd 2222\nfixup 3333\npick 4444\n", &at),
             REBASE_NO_PREVIOUS_COMMIT);
    CHECK_EQ(at, 2);
    CHECK_EQ(problem_of("noop\ndrop main\nsquash 3333\n", &at), REBASE_NO_PREVIOUS_COMMIT);
    CHECK_EQ(at, 2);
    // git knows a fixup with a flag by its word.
    CHECK_EQ(problem_of("drop 1111\nfixup -C 2222\n", &at), REBASE_NO_PREVIOUS_COMMIT);
    CHECK_EQ(at, 1);
    CHECK_EQ(problem_of("s -c 2222\n", &at), REBASE_NO_PREVIOUS_COMMIT);
    // As in git, any other command before it will do.
    CHECK_EQ(problem_of("exec true\nsquash 2222\n", &at), REBASE_OK);
    CHECK_EQ(problem_of("label onto\nfixup 2222\n", &at), REBASE_OK);
    CHECK_EQ(problem_of("pick main\nfixup 2222\n", &at), REBASE_OK);
    CHECK_EQ(problem_of("noops\nfixup 2222\n", &at), REBASE_OK);
    CHECK_EQ(problem_of("exec true\n", &at), REBASE_OK);
    CHECK_EQ(at, 0);
    // No commit left.
    CHECK_EQ(problem_of("", &at), REBASE_NOTHING_TO_DO);
    CHECK_EQ(at, 0);
    CHECK_EQ(problem_of("# pick 1111\n", &at), REBASE_NOTHING_TO_DO);
    CHECK_EQ(problem_of("drop 1111\ndrop 2222\n", &at), REBASE_NOTHING_TO_DO);
    CHECK_EQ(at, 0);
    CHECK_EQ(problem_of("noop\n", &at), REBASE_NOTHING_TO_DO);
    CHECK_EQ(problem_of("noop\nd 1111\ndrop main\n", &at), REBASE_NOTHING_TO_DO);

    CHECK_STR(rebase_problem_text(REBASE_OK), S(""));
    CHECK_STR(rebase_problem_text(REBASE_NOTHING_TO_DO), S("No commit is left to apply."));
    CHECK_STR(rebase_problem_text(REBASE_NO_PREVIOUS_COMMIT),
              S("A squash or fixup needs a commit before it."));
}

TEST(rebase_serialize_gives_what_parses_the_same) {
    Arena *a = arena_new(0);
    RebaseTodo t = {0}, again = {0};
    CHECK(rebase_parse(S("  p 1234abc   # one \r\n# gone\nr 2345 two\n\ts 3456\n exec  x \n"), &t));
    Str text = rebase_serialize(&t, a);
    CHECK_STR(text, S("pick 1234abc # one\nreword 2345 two\nsquash 3456\nexec  x\n"));
    CHECK(rebase_parse(text, &again));
    CHECK_EQ(again.len, t.len);
    CHECK_STR(rebase_serialize(&again, a), text);
    arena_free(a);
    array_free(&t);
    array_free(&again);
}

TEST(rebase_refuses_a_todo_over_the_limits) {
    RebaseTodo t = {0};
    // One entry too many.
    usize lines = REBASE_MAX_ENTRIES + 1, len = lines * 10;
    char *big = malloc(MAX(len, REBASE_MAX_BYTES + 1));
    CHECK(big != NULL);
    if (big) {
        for (usize i = 0; i < lines; i++) memcpy(big + i * 10, "pick 1234\n", 10);
        CHECK(!rebase_parse((Str){big, len}, &t));
        CHECK_EQ(t.len, 0);
        CHECK(rebase_parse((Str){big, len - 10}, &t));
        CHECK_EQ(t.len, REBASE_MAX_ENTRIES);
        // Comments do not count.
        memcpy(big, "#ick", 4);
        CHECK(rebase_parse((Str){big, len}, &t));
        CHECK_EQ(t.len, REBASE_MAX_ENTRIES);
        // One byte too many.
        memset(big, '\n', REBASE_MAX_BYTES + 1);
        memcpy(big, "pick 1234", 9);
        CHECK(!rebase_parse((Str){big, REBASE_MAX_BYTES + 1}, &t));
        CHECK_EQ(t.len, 0);
        CHECK(rebase_parse((Str){big, REBASE_MAX_BYTES}, &t));
        CHECK_EQ(t.len, 1);
    }
    free(big);
    array_free(&t);
}
