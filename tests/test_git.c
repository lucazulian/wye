#include "test.h"

#include "base/rng.h"
#include "workspace/config.h"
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

#define H(c) c c c c c c c c c c c c c c c c c c c c c c c c c c c c c c c c c c c c c c c c
#define HA H("a")
#define HB H("b")
#define HC H("c")
#define HD H("d")

TEST(git_log_parsing) {
    Arena *a = arena_new(0);
    GitCommit *c;
    u32 n = git_parse_log(S(HA "\0" HB " " HC "\0Ada L\0"
                               "1700000000\0HEAD -> main\0Merge x\n" HB "\0" HD "\0Bob\0"
                               "1600000000\0\0Second\n"
                               "short\0\0x\0"
                               "1\0\0bad hash\n" HC "\0nothex\0x\0"
                               "1\0\0bad parent\n" HC "\0\0x\0"
                               "12a\0\0bad time\n" HC "\0\0x\0"
                               "1\0\0too\0many\n" HD "\0\0Cy\0"
                               "1\0tag: v1\0First"),
                          a, &c);
    CHECK_EQ(n, 3);
    CHECK_STR(c[0].hash, S(HA));
    CHECK_EQ(c[0].parent_count, 2);
    CHECK_STR(c[0].parents[1], S(HC));
    CHECK_STR(c[0].author, S("Ada L"));
    CHECK_EQ(c[0].time, 1700000000);
    CHECK_STR(c[0].refs, S("HEAD -> main"));
    CHECK_STR(c[0].subject, S("Merge x"));
    CHECK_EQ(c[1].parent_count, 1);
    CHECK_EQ(c[2].parent_count, 0);
    CHECK_STR(c[2].refs, S("tag: v1"));
    // SHA-256 hashes; hashes with a letter that is not hexadecimal, at the start or in capitals;
    // a time too long to be one, or none.
    Str h64 = S("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    Str bad = S("g123456789abcdef0123456789abcdef01234567");
    Str caps = S("0123456789abcdef0123456789Abcdef01234567");
    const Str lines[][6] = {{h64, h64, S("x"), S("123456789012345"), S(""), S("long ok")},
                            {bad, S(""), S("x"), S("1"), S(""), S("bad first")},
                            {caps, S(""), S("x"), S("1"), S(""), S("capital")},
                            {h64, S(""), S("x"), S("1234567890123456"), S(""), S("too long")},
                            {h64, S(""), S("x"), S(""), S(""), S("no time")}};
    ByteBuf b = {0};
    for (usize i = 0; i < ARRAY_LEN(lines); i++)
        for (u32 k = 0; k < 6; k++) {
            array_append(&b, (const u8 *)lines[i][k].ptr, lines[i][k].len);
            array_push(&b, k < 5 ? 0 : '\n');
        }
    Str text = str_dup(a, (Str){(const char *)b.items, b.len});
    array_free(&b);
    CHECK_EQ(git_parse_log(text, a, &c), 1);
    CHECK_STR(c[0].hash, h64);
    CHECK_EQ(c[0].time, 123456789012345);
    CHECK_STR(c[0].subject, S("long ok"));
    arena_free(a);
}

TEST(git_refs_parsing) {
    Arena *a = arena_new(0);
    GitRef *r;
    u32 n = git_parse_refs(S("HEAD -> refs/heads/main, refs/remotes/origin/main, "
                             "refs/remotes/origin/HEAD, tag: refs/tags/v1.0, refs/heads/wye/x"),
                           a, &r);
    CHECK_EQ(n, 5);
    CHECK_EQ(r[0].kind, GIT_REF_BRANCH);
    CHECK_STR(r[0].name, S("main"));
    CHECK(r[0].checked_out);
    CHECK_EQ(r[1].kind, GIT_REF_REMOTE);
    CHECK_STR(r[1].name, S("origin/main"));
    CHECK(!r[1].checked_out);
    CHECK_EQ(r[2].kind, GIT_REF_REMOTE);
    CHECK_STR(r[2].name, S("origin/HEAD"));
    CHECK_EQ(r[3].kind, GIT_REF_TAG);
    CHECK_STR(r[3].name, S("v1.0"));
    CHECK_EQ(r[4].kind, GIT_REF_BRANCH);
    CHECK_STR(r[4].name, S("wye/x"));
    // Detached, and names that are not full.
    n = git_parse_refs(S("HEAD, main, tag: v2, refs/stash"), a, &r);
    CHECK_EQ(n, 4);
    CHECK_EQ(r[0].kind, GIT_REF_HEAD);
    CHECK_STR(r[0].name, S("HEAD"));
    CHECK_EQ(r[1].kind, GIT_REF_OTHER);
    CHECK_STR(r[1].name, S("main"));
    CHECK_EQ(r[2].kind, GIT_REF_TAG);
    CHECK_STR(r[2].name, S("v2"));
    CHECK_EQ(r[3].kind, GIT_REF_OTHER);
    CHECK_STR(r[3].name, S("refs/stash"));
    // Nothing, and empty entries.
    CHECK_EQ(git_parse_refs(S(""), a, &r), 0);
    n = git_parse_refs(S(", refs/heads/a,, "), a, &r);
    CHECK_EQ(n, 1);
    CHECK_STR(r[0].name, S("a"));
    // The arrow without the space after it.
    CHECK_EQ(git_parse_refs(S("HEAD ->main"), a, &r), 1);
    CHECK_STR(r[0].name, S("main"));
    CHECK(r[0].checked_out);
    // "HEAD -> " with nothing after it is not a branch.
    CHECK_EQ(git_parse_refs(S("HEAD -> "), a, &r), 0);
    arena_free(a);
}

static Str graph_lines(Arena *a, const char *spec) {
    // spec: one commit per line, "hash:parent,parent"; hashes are single letters.
    GitCommit c[32];
    Str parents[32][4];
    u32 n = 0;
    Str s = str_from_cstr(spec);
    while (s.len && n < 32) {
        usize nl = MIN(str_find_char(s, '\n'), s.len);
        Str line = str_sub(s, 0, nl);
        s = str_sub(s, MIN(nl + 1, s.len), s.len);
        c[n] = (GitCommit){.hash = str_sub(line, 0, 1), .parents = parents[n]};
        for (usize i = 2; i < line.len; i += 2)
            parents[n][c[n].parent_count++] = str_sub(line, i, i + 1);
        n++;
    }
    GitGraphRow rows[32];
    git_log_graph(c, n, a, rows);
    Str out = S("");
    for (u32 i = 0; i < n; i++)
        out = str_fmt(a, "%.*s%.*s\n", STR_ARG(out), STR_ARG(git_graph_text(&rows[i], a)));
    return out;
}

TEST(git_log_graph_shapes) {
    Arena *a = arena_new(0);
    // A line.
    CHECK_STR(graph_lines(a, "c:b\nb:a\na"), S("●\n●\n●\n"));
    // A branch merged back: the merge opens a lane for its second parent, which ends in the
    // commit both started from.
    CHECK_STR(graph_lines(a, "m:a,b\nb:o\na:o\no"), S("◎─╮\n│ ●\n● │\n●─╯\n"));
    // Two branch tips over one parent.
    CHECK_STR(graph_lines(a, "x:o\ny:o\no"), S("●\n│ ●\n●─╯\n"));
    // A merge whose second parent a lane already waits for joins that lane.
    CHECK_STR(graph_lines(a, "x:b\nm:a,b\na:o\nb:o\no"), S("●\n├─◎\n│ ●\n● │\n●─╯\n"));
    // Three parents: a lane for each.
    CHECK_STR(graph_lines(a, "m:a,b,c\nc:o\nb:o\na:o\no"),
              S("◎─┬─╮\n│ │ ●\n│ ● │\n● │ │\n●─┴─╯\n"));
    // A lane that has ended is taken again by the next branch, before a new one is opened.
    CHECK_STR(graph_lines(a, "x:o\ny:p\no\nz:q\np\nq"), S("●\n│ ●\n● │\n● │\n│ ●\n●\n"));
    CHECK_STR(graph_lines(a, "x:o\ny:m\no\nm:q,r\nq\nr"), S("●\n│ ●\n● │\n╭─◎\n│ ●\n●\n"));
    // The first free lane is taken, even between two busy ones.
    Str middle = graph_lines(a, "x:o\ny:p\nz:q\np\nw:r\no\nq\nr");
    CHECK(str_find(middle, S("\n│ ● │\n│ ● │\n")) != STR_NPOS);
    // A commit whose parent is not listed keeps its lane to the end.
    CHECK_STR(graph_lines(a, "b:z\na"), S("●\n│ ●\n"));
    // More branches than lanes: the last lane holds the rest, and every row its commit.
    GitCommit many[80];
    Str missing[80];
    for (u32 i = 0; i < 80; i++) {
        missing[i] = str_fmt(a, "p%u", i);
        many[i] =
            (GitCommit){.hash = str_fmt(a, "c%u", i), .parents = &missing[i], .parent_count = 1};
    }
    GitGraphRow rows[80];
    git_log_graph(many, 80, a, rows);
    CHECK_EQ(rows[70].column, GIT_GRAPH_MAX_LANES - 1);
    for (u32 i = 0; i < 80; i++)
        CHECK(rows[i].width <= GIT_GRAPH_MAX_LANES && (rows[i].cells[rows[i].column] & GRAPH_NODE));
    arena_free(a);
}

// A command for a remote is run so that nothing asks on a terminal: git is told not to, and
// ssh is given a program to ask that answers nothing, unless the person has one of their own.
TEST(git_run_remote_asks_nothing_on_a_terminal) {
    Arena *a = arena_new(0);
    const char *const say[] = {
        "-c",
        "alias.say=!echo $GIT_TERMINAL_PROMPT ${SSH_ASKPASS:-none} ${SSH_ASKPASS_REQUIRE:-none}",
        "say", NULL};
    GitResult r = git_run_remote(a, "/tmp", say);
    CHECK_EQ(r.code, 0);
    if (!getenv("SSH_ASKPASS")) CHECK_STR(str_trim(r.out), S("0 false force"));
    CHECK(str_starts_with(r.out, S("0 ")));
    // The same command run plainly is left as it is.
    r = git_run(a, "/tmp", say);
    CHECK_EQ(r.code, 0);
    if (!getenv("GIT_TERMINAL_PROMPT") && !getenv("SSH_ASKPASS_REQUIRE"))
        CHECK(str_ends_with(str_trim(r.out), S(" none")) && !str_starts_with(r.out, S("0 ")));
    // A remote that is not there fails, with git's words.
    const char *const fetch[] = {"ls-remote", "/nowhere/at/all.git", NULL};
    r = git_run_remote(a, "/tmp", fetch);
    CHECK(r.code != 0);
    CHECK(r.err.len > 0);
    arena_free(a);
}

TEST(git_unstage_lines_examples) {
    Arena *a = arena_new(0);
    Str head = S("a\nb\nc\nd\n");
    // B and C are staged, nothing else changed: one goes back, the other stays.
    Str index = S("a\nB\nC\nd\n");
    CHECK_STR(git_unstage_lines(a, head, index, index, 1, 1), S("a\nb\nC\nd\n"));
    CHECK_STR(git_unstage_lines(a, head, index, index, 2, 2), S("a\nB\nc\nd\n"));
    CHECK_STR(git_unstage_lines(a, head, index, index, 1, 2), head);
    CHECK_STR(git_unstage_lines(a, head, index, index, 0, 9), head);
    // Lines with no staged change, or no lines.
    CHECK_STR(git_unstage_lines(a, head, index, index, 0, 0), index);
    CHECK_STR(git_unstage_lines(a, head, index, index, 3, 3), index);
    CHECK_STR(git_unstage_lines(a, head, index, index, 2, 1), index);
    // Two lines added and staged: the second leaves the index.
    Str added = S("a\nx\ny\nb\nc\nd\n");
    CHECK_STR(git_unstage_lines(a, head, added, added, 2, 2), S("a\nx\nb\nc\nd\n"));
    CHECK_STR(git_unstage_lines(a, head, added, added, 1, 2), head);
    // A staged removal comes back from the line after it, where its mark is.
    Str removed = S("a\nd\n");
    CHECK_STR(git_unstage_lines(a, head, removed, removed, 1, 1), head);
    CHECK_STR(git_unstage_lines(a, head, removed, removed, 0, 0), removed);
    // The text has moved on since: a line added above shifts the rows, and is in none of the
    // index's.
    Str text = S("new\na\nB\nC\nd\n");
    CHECK_STR(git_unstage_lines(a, head, index, text, 2, 2), S("a\nb\nC\nd\n"));
    CHECK_STR(git_unstage_lines(a, head, index, text, 0, 0), index);
    CHECK_STR(git_unstage_lines(a, head, index, text, 0, 2), S("a\nb\nC\nd\n"));
    // A line staged and then changed again: its staged change goes back all the same.
    CHECK_STR(git_unstage_lines(a, head, index, S("a\nB2\nC\nd\n"), 1, 1), S("a\nb\nC\nd\n"));
    // Lines the text added at the end are past the index's.
    CHECK_STR(git_unstage_lines(a, head, index, S("a\nB\nC\nd\ne\nf\n"), 4, 5), index);
    arena_free(a);
}

// The rows are the text's, and the text has changed since the index was written.
TEST(git_unstage_lines_of_a_text_that_moved_on) {
    Arena *a = arena_new(0);
    Str head = S("a\nb\nc\n"), index = S("A\nB\nC\n");
    // Each row alone, with staged changes before it and after it.
    CHECK_STR(git_unstage_lines(a, head, index, index, 0, 0), S("a\nB\nC\n"));
    CHECK_STR(git_unstage_lines(a, head, index, index, 1, 1), S("A\nb\nC\n"));
    CHECK_STR(git_unstage_lines(a, head, index, index, 2, 2), S("A\nB\nc\n"));
    // Two lines changed again: the second is the index's second.
    CHECK_STR(git_unstage_lines(a, head, index, S("A2\nB2\nC\n"), 1, 1), S("A\nb\nC\n"));
    // B changed again and a line added under it, which is no line of the index: alone it
    // takes nothing back, and a selection that begins or ends on it stops at its neighbour.
    Str text = S("A\nB2\nX\nC\n");
    CHECK_STR(git_unstage_lines(a, head, index, text, 2, 2), index);
    CHECK_STR(git_unstage_lines(a, head, index, text, 2, 3), S("A\nB\nc\n"));
    CHECK_STR(git_unstage_lines(a, head, index, text, 1, 2), S("A\nb\nC\n"));
    CHECK_STR(git_unstage_lines(a, head, index, text, 3, 3), S("A\nB\nc\n"));
    // The same with a line added between two the index has.
    text = S("A\nX\nB\nC\n");
    CHECK_STR(git_unstage_lines(a, head, index, text, 1, 1), index);
    CHECK_STR(git_unstage_lines(a, head, index, text, 2, 2), S("A\nb\nC\n"));
    // Lines added in two places: the rows after both are counted from both.
    CHECK_STR(git_unstage_lines(a, head, index, S("new\nA\nB\nmid\nC\n"), 4, 4), S("A\nB\nc\n"));
    arena_free(a);
}

TEST(git_unstage_lines_at_the_end_of_the_index) {
    Arena *a = arena_new(0);
    // An index that does not end with a newline has its last line all the same.
    Str head = S("a\nb\nc"), index = S("a\nB\nC");
    CHECK_STR(git_unstage_lines(a, head, index, index, 1, 1), S("a\nb\nC"));
    CHECK_STR(git_unstage_lines(a, head, index, index, 2, 2), S("a\nB\nc"));
    // The newline at the end goes with the last line: staged with it, and taken back with it.
    CHECK_STR(git_unstage_lines(a, S("a\nb"), S("a\nB\n"), S("a\nB\n"), 1, 1), S("a\nb"));
    CHECK_STR(git_unstage_lines(a, S("a\nb\n"), S("a\nB"), S("a\nB"), 1, 1), S("a\nb\n"));
    CHECK_STR(git_unstage_lines(a, S("a\n"), S("a\nb\n"), S("a\nb\n"), 1, 1), S("a\n"));
    CHECK_STR(git_unstage_lines(a, S("a\n"), S("A\nb"), S("A\nb"), 1, 1), S("A\n"));
    // An empty first line is a line.
    CHECK_STR(git_unstage_lines(a, S("x\nb\n"), S("\nB\n"), S("\nB\n"), 0, 0), S("x\nB\n"));
    arena_free(a);
}

TEST(git_stage_lines_examples) {
    Arena *a = arena_new(0);
    Str index = S("a\nb\nc\nd\n");
    // b and c changed to B and C: only the first.
    CHECK_STR(git_stage_lines(a, index, S("a\nB\nC\nd\n"), 1, 1), S("a\nB\nc\nd\n"));
    CHECK_STR(git_stage_lines(a, index, S("a\nB\nC\nd\n"), 2, 3), S("a\nb\nC\nd\n"));
    // Two lines added: the second.
    CHECK_STR(git_stage_lines(a, index, S("a\nx\ny\nb\nc\nd\n"), 2, 2), S("a\ny\nb\nc\nd\n"));
    // b and c became one line: the removal of c goes with it.
    CHECK_STR(git_stage_lines(a, index, S("a\nBC\nd\n"), 1, 1), S("a\nBC\nd\n"));
    // A removal is taken where it was.
    CHECK_STR(git_stage_lines(a, index, S("a\nd\n"), 1, 1), S("a\nd\n"));
    CHECK_STR(git_stage_lines(a, index, S("a\nd\n"), 0, 0), S("a\nb\nc\nd\n"));
    // Nothing selected that changed.
    CHECK_STR(git_stage_lines(a, index, S("a\nB\nc\nd\n"), 3, 3), index);
    // A last line without its newline.
    CHECK_STR(git_stage_lines(a, S("a"), S("a\nb"), 1, 1), S("a\nb"));
    // The newline at the end goes with the last line, and only with it.
    CHECK_STR(git_stage_lines(a, S("a\nb"), S("a\nb\n"), 1, 1), S("a\nb\n"));
    CHECK_STR(git_stage_lines(a, S("a\nb\n"), S("a\nb"), 1, 1), S("a\nb"));
    CHECK_STR(git_stage_lines(a, S("a\nb"), S("a\nb\n"), 0, 0), S("a\nb"));
    arena_free(a);
}

TEST(git_blame_label_examples) {
    char out[GIT_BLAME_BYTES];
    i64 now = 2000000000;
    GitBlameLine b = {.author = S("Ada Lovelace"), .time = now - 90 * 86400};
    git_blame_label(&b, now, out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("Ada Lovelace  3mo"));
    static const struct {
        i64 ago;
        const char *want;
    } k_ages[] = {{0, "Ada Lovelace  now"},
                  {59, "Ada Lovelace  now"},
                  {60, "Ada Lovelace   1m"},
                  {3599, "Ada Lovelace  59m"},
                  {3600, "Ada Lovelace   1h"},
                  {86399, "Ada Lovelace  23h"},
                  {86400, "Ada Lovelace   1d"},
                  {30 * 86400 - 1, "Ada Lovelace  29d"},
                  {30 * 86400, "Ada Lovelace  1mo"},
                  {60 * 86400 - 1, "Ada Lovelace  1mo"},
                  {365 * 86400 - 1, "Ada Lovelace 12mo"},
                  {2 * 365 * 86400 - 1, "Ada Lovelace   1y"},
                  {1500ll * 365 * 86400, "Ada Lovelace 999y"},
                  {365 * 86400, "Ada Lovelace   1y"},
                  {-500, "Ada Lovelace  now"},
                  {40ll * 365 * 86400, "Ada Lovelace  40y"}};
    for (usize i = 0; i < ARRAY_LEN(k_ages); i++) {
        b.time = now - k_ages[i].ago;
        git_blame_label(&b, now, out, sizeof out);
        CHECK_STR(str_from_cstr(out), str_from_cstr(k_ages[i].want));
    }
    // A long name is cut to whole characters; a short one is padded; nothing breaks the column.
    b = (GitBlameLine){.author = S("Augusta Ada King, Countess"), .time = now - 7200};
    git_blame_label(&b, now, out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("Augusta Ada Ki 2h"));
    b.author = S("J\xc3\xb6rg \xe6\x9d\x8e");
    git_blame_label(&b, now, out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("J\xc3\xb6rg \xe6\x9d\x8e         2h"));
    b.author = S(" a\tb\x01\xff ");
    git_blame_label(&b, now, out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("ab             2h"));
    b.author = S("");
    git_blame_label(&b, now, out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("               2h"));
    // Characters of four bytes fill the cell's columns and still fit.
    b.author = S("\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80"
                 "\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80"
                 "\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80"
                 "\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80");
    git_blame_label(&b, now, out, sizeof out);
    CHECK_EQ(strlen(out), 14 * 4 + 3);
    // A buffer too small for a cell gets nothing rather than a part.
    char tiny[12] = "x";
    git_blame_label(&b, now, tiny, sizeof tiny);
    CHECK_STR(str_from_cstr(tiny), S(""));
    char almost[GIT_BLAME_BYTES - 1] = "x";
    git_blame_label(&b, now, almost, sizeof almost);
    CHECK_STR(str_from_cstr(almost), S(""));
    git_blame_label(&b, now, almost, 0);
    CHECK_STR(str_from_cstr(almost), S(""));
}

TEST(git_log_filter_examples) {
    Arena *a = arena_new(0);
    const char *option, *path;
    CHECK(git_log_filter(S("fix the lexer"), a, &option, &path));
    CHECK(!strcmp(option, "--grep=fix the lexer") && !path);
    CHECK(git_log_filter(S("  author: Ada  "), a, &option, &path));
    CHECK(!strcmp(option, "--author=Ada") && !path);
    CHECK(git_log_filter(S("code:rope_split("), a, &option, &path));
    CHECK(!strcmp(option, "-Srope_split(") && !path);
    CHECK(git_log_filter(S("path: src/text"), a, &option, &path));
    CHECK(!option && !strcmp(path, "src/text"));
    // A word that only looks like an option is searched for, never passed as one.
    CHECK(git_log_filter(S("--all"), a, &option, &path));
    CHECK(!strcmp(option, "--grep=--all") && !path);
    CHECK(git_log_filter(S("Author:x"), a, &option, &path));
    CHECK(!strcmp(option, "--grep=Author:x"));
    CHECK(!git_log_filter(S(""), a, &option, &path) && !option && !path);
    CHECK(!git_log_filter(S("  \t"), a, &option, &path));
    CHECK(!git_log_filter(S("author:"), a, &option, &path) && !option && !path);
    CHECK(!git_log_filter(S("path:  "), a, &option, &path) && !option && !path);
    CHECK(!git_log_filter(S("code:"), a, &option, &path));
    arena_free(a);
}

TEST(git_pull_and_push_commands) {
    CHECK(!strcmp(git_pull_command(GIT_PULL_FF_ONLY), "git pull --ff-only"));
    CHECK(!strcmp(git_pull_command(GIT_PULL_REBASE), "git pull --rebase"));
    CHECK(!strcmp(git_pull_command(GIT_PULL_MERGE), "git pull --no-rebase"));
    CHECK(!strcmp(git_pull_command(200), "git pull --ff-only"));
    CHECK(!strcmp(git_push_command(true, false), "git push"));
    CHECK(!strcmp(git_push_command(false, false), "git push -u origin HEAD"));
    CHECK(!strcmp(git_push_command(true, true), "git push --force-with-lease"));
    CHECK(!strcmp(git_push_command(false, true), "git push --force-with-lease -u origin HEAD"));
    // Never the force that does not look first.
    CHECK(!strstr(git_push_command(true, true), "--force "));
}

TEST(git_message_prompt_holds_the_diff_and_the_style) {
    Arena *a = arena_new(0);
    Str system, user;
    git_message_prompt(S("+one\n-two\n"), S("Add the parser\nFix the lexer\n"), 1000, a, &system,
                       &user);
    CHECK(str_find(system, S("imperative")) != STR_NPOS);
    CHECK_STR(user, S("Recent subjects:\nAdd the parser\nFix the lexer\n\n"
                      "Staged changes:\n```diff\n+one\n-two\n```\n"));
    // No commits yet: no subjects, and nothing said of them. A last line without its end
    // still closes before the fence.
    git_message_prompt(S("+one"), S(" \n"), 1000, a, &system, &user);
    CHECK_STR(user, S("Staged changes:\n```diff\n+one\n```\n"));
    // Over the budget: cut after a whole line, and said.
    git_message_prompt(S("+one\n-two\n+three\n"), S(""), 8, a, &system, &user);
    CHECK_STR(user, S("Staged changes:\n```diff\n+one\n```\n"
                      "(the rest of the diff is not shown: over the size limit)\n"));
    git_message_prompt(S("+one\n-two\n"), S(""), 10, a, &system, &user);
    CHECK_STR(user, S("Staged changes:\n```diff\n+one\n-two\n```\n"));
    git_message_prompt(S("+one\n-two\n"), S(""), 9, a, &system, &user);
    CHECK_STR(user, S("Staged changes:\n```diff\n+one\n```\n"
                      "(the rest of the diff is not shown: over the size limit)\n"));
    // A first line longer than the budget: nothing of it, but still said.
    git_message_prompt(S("+a very long line\n"), S(""), 4, a, &system, &user);
    CHECK_STR(user, S("Staged changes:\n```diff\n```\n"
                      "(the rest of the diff is not shown: over the size limit)\n"));
    arena_free(a);
}

TEST(git_message_clean_examples) {
    Arena *a = arena_new(0);
    CHECK_STR(git_message_clean(S("Add the parser"), a), S("Add the parser"));
    CHECK_STR(git_message_clean(S("  Add the parser \n\n"), a), S("Add the parser"));
    // Quotes alone are an empty answer; a fence with no line between is one too.
    CHECK_STR(git_message_clean(S("\"\""), a), S(""));
    CHECK_STR(git_message_clean(S("``"), a), S(""));
    CHECK_STR(git_message_clean(S("\"x"), a), S("\"x"));
    CHECK_STR(git_message_clean(S("```\n```"), a), S(""));
    CHECK_STR(git_message_clean(S("```\nAdd it"), a), S("```\n\nAdd it"));
    CHECK_STR(git_message_clean(S("```\nAdd the parser\n```"), a), S("Add the parser"));
    CHECK_STR(git_message_clean(S("```text\nAdd the parser\n\nBody.\n```\n"), a),
              S("Add the parser\n\nBody."));
    CHECK_STR(git_message_clean(S("\"Add the parser\""), a), S("Add the parser"));
    CHECK_STR(git_message_clean(S("'Add the parser'"), a), S("Add the parser"));
    CHECK_STR(git_message_clean(S("`Add the parser`"), a), S("Add the parser"));
    // Quotes that are part of the subject stay, and so does a lone one.
    CHECK_STR(git_message_clean(S("Rename \"a\" to \"b\""), a), S("Rename \"a\" to \"b\""));
    CHECK_STR(git_message_clean(S("\"Quoted\" start, 'end"), a), S("\"Quoted\" start, 'end"));
    CHECK_STR(git_message_clean(S("\""), a), S("\""));
    // One blank line after the subject, whether the answer had none or many.
    CHECK_STR(git_message_clean(S("Subject\nBody one\nBody two"), a),
              S("Subject\n\nBody one\nBody two"));
    CHECK_STR(git_message_clean(S("Subject\n\n\n\nBody one\n\n\nBody two\n"), a),
              S("Subject\n\nBody one\n\nBody two"));
    CHECK_STR(git_message_clean(S("Subject  \r\n\r\nBody\t\r\n"), a), S("Subject\n\nBody"));
    // A fence that only opens, or one inside the body, is kept as written.
    CHECK_STR(git_message_clean(S("```\nSubject"), a), S("```\n\nSubject"));
    CHECK_STR(git_message_clean(S("Subject\n\n```\ncode\n```"), a), S("Subject\n\n```\ncode\n```"));
    CHECK_STR(git_message_clean(S(""), a), S(""));
    CHECK_STR(git_message_clean(S(" \n\t\n"), a), S(""));
    CHECK_STR(git_message_clean(S("```\n```"), a), S(""));
    arena_free(a);
}
