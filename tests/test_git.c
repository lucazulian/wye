#include "test.h"

#include "base/rng.h"
#include "workspace/git.h"

TEST(git_status_parsing) {
    Arena *a = arena_new(0);
    GitStatus s;
    git_parse_status(S("# branch.oid 1234\0# branch.head main\0# branch.upstream origin/main\0"
                       "# branch.ab +2 -1\0"
                       "1 .M N... 100644 100644 100644 aaa bbb src/a b.c\0"
                       "2 R. N... 100644 100644 100644 aaa bbb R100 new.c\0old.c\0"
                       "u UU N... 100644 100644 100644 100644 a b c both.c\0"
                       "? untracked file\0"),
                     a, &s);
    CHECK_STR(s.branch, S("main"));
    CHECK_STR(s.head, S("1234"));
    CHECK_EQ(s.ahead, 2);
    CHECK_EQ(s.behind, 1);
    CHECK_EQ(s.count, 4);
    CHECK_STR(s.files[0].path, S("src/a b.c"));
    CHECK(s.files[0].index == '.' && s.files[0].work == 'M');
    CHECK_STR(s.files[1].path, S("new.c"));
    CHECK_STR(s.files[1].from, S("old.c"));
    CHECK(s.files[2].conflict);
    CHECK_STR(s.files[2].path, S("both.c"));
    CHECK(s.files[3].untracked);
    git_parse_status(S("# branch.oid (initial)\0garbage\0001 x"), a, &s);
    CHECK_EQ(s.head.len, 0);
    arena_free(a);
}

TEST(git_blame_parsing) {
    Arena *a = arena_new(0);
#define C1 "1111111111111111111111111111111111111111"
#define C2 "2222222222222222222222222222222222222222"
    GitBlameLine *b;
    u32 n = git_parse_blame(S(C1 " 1 1 2\nauthor Ada L\nauthor-time 1700000000\nsummary First\n"
                                 "filename x\n\tone\n" C1 " 2 2\n\tauthor of this line\n" C2
                                 " 3 3 1\nauthor Bob\nsummary Second\n\t\n"),
                            a, &b);
    CHECK_EQ(n, 3);
    CHECK_STR(b[1].author, S("Ada L"));
    CHECK_EQ(b[1].time, 1700000000);
    CHECK_STR(b[2].summary, S("Second"));
    arena_free(a);
}

TEST(git_branches_parsing) {
    Arena *a = arena_new(0);
    GitBranch *b;
    u32 n = git_parse_branches(S(" \0feat/x\0Ada L\0002 hours ago\0Add the thing\n"
                                 "*\0main\0Bob\0003 days ago\0Merge branch 'a' into main\n"
                                 "\n"
                                 " \0\0nameless\0now\0skipped\n"
                                 " \0short\0of fields\n"
                                 " \0too\0many\0fields\0here\0x\n"
                                 " \0empty-subject\0Eve\0now\0"),
                               a, &b);
    CHECK_EQ(n, 3);
    CHECK_STR(b[0].name, S("feat/x"));
    CHECK_STR(b[0].author, S("Ada L"));
    CHECK_STR(b[0].when, S("2 hours ago"));
    CHECK_STR(b[0].subject, S("Add the thing"));
    CHECK(!b[0].head);
    CHECK_STR(b[1].name, S("main"));
    CHECK(b[1].head);
    CHECK_STR(b[1].subject, S("Merge branch 'a' into main"));
    CHECK_STR(b[2].name, S("empty-subject"));
    CHECK_EQ(b[2].subject.len, 0);
    CHECK_EQ(git_parse_branches(S(""), a, &b), 0);
    arena_free(a);
}

TEST(git_stashes_parsing) {
    Arena *a = arena_new(0);
    GitStash *s;
    u32 n = git_parse_stashes(S("stash@{0}\0005 minutes ago\0WIP on main: 56dd797 first\n"
                                "stash@{12}\0001 week ago\0On feat: kept for later\n"
                                "stash@{}\0now\0no number\n"
                                "stash@{1x}\0now\0not a number\n"
                                "refs/stash\0now\0another name\n"
                                "stash@{3}\0two fields\n"),
                              a, &s);
    CHECK_EQ(n, 2);
    CHECK_STR(s[0].name, S("stash@{0}"));
    CHECK_STR(s[0].when, S("5 minutes ago"));
    CHECK_STR(s[0].subject, S("WIP on main: 56dd797 first"));
    CHECK_STR(s[1].name, S("stash@{12}"));
    CHECK_STR(s[1].subject, S("On feat: kept for later"));
    arena_free(a);
}

static Str random_text(Rng *rng, Arena *a, Str base) {
    ByteBuf out = {0};
    Str s = base;
    while (s.len) {
        usize n = MIN(str_find_char(s, '\n'), s.len - 1) + 1;
        u32 k = rng_below(rng, 8);
        if (k != 0) array_append(&out, (const u8 *)s.ptr, n);
        if (k <= 1) {
            Str l = str_fmt(a, "new %u\n", rng_below(rng, 50));
            array_append(&out, (const u8 *)l.ptr, l.len);
        }
        s = str_sub(s, n, s.len);
    }
    Str r = str_dup(a, (Str){(char *)out.items, out.len});
    array_free(&out);
    return r;
}

// Staging every hunk makes the index the text, unstaging them the commit.
TEST(git_stage_hunks) {
    Arena *a = arena_new(0);
    Str head = S("a\nb\nc\nd\ne\nf\ng\nh\n"), text = S("a\nB\nc\nd\nnew\ne\ng\nh\n");
    GitHunks h = {0};
    git_hunks(head, head, text, &h);
    CHECK_EQ(h.len, 3);
    Str index = git_stage_hunk(a, head, head, text, h.items[1], true);
    CHECK_STR(index, S("a\nb\nc\nd\nnew\ne\nf\ng\nh\n"));
    array_clear(&h);
    git_hunks(head, index, text, &h);
    CHECK(!h.items[0].staged && h.items[1].staged && !h.items[2].staged);
    CHECK_STR(git_stage_hunk(a, head, index, text, h.items[1], false), head);
    Rng rng = rng_seed(3);
    for (int round = 0; round < 300; round++) {
        Str t = random_text(&rng, a, head), i = round % 2 ? head : random_text(&rng, a, head);
        for (int stage = 1; stage >= 0; stage--) {
            for (int step = 0;; step++) {
                array_clear(&h);
                git_hunks(head, i, t, &h);
                usize k = 0;
                while (k < h.len && h.items[k].staged == (stage == 1)) k++;
                if (k == h.len) break;
                i = git_stage_hunk(a, head, i, t, h.items[k], stage);
                if (step > 60) {
                    test_fail(__FILE__, __LINE__, "does not settle");
                    break;
                }
            }
            if (stage && round % 2) CHECK_STR(i, t);
        }
    }
    array_free(&h);
    arena_free(a);
}
