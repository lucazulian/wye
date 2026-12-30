#include "test.h"

#include "base/json.h"
#include "platform/os.h"
#include "workspace/git.h"
#include "workspace/review.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

TEST(review_base_specs) {
    ReviewBase b;
    char spec[256];
    CHECK(review_base_parse(S("head"), &b) && b.kind == REVIEW_HEAD);
    CHECK(review_base_parse(S(" index "), &b) && b.kind == REVIEW_INDEX);
    CHECK(review_base_parse(S("main"), &b) && b.kind == REVIEW_MERGE_BASE);
    CHECK_STR(str_from_cstr(b.a), S("main"));
    CHECK(review_base_parse(S("origin/feature-x"), &b) && b.kind == REVIEW_MERGE_BASE);
    CHECK(review_base_parse(S("1a2b3c^!"), &b) && b.kind == REVIEW_COMMIT);
    CHECK_STR(str_from_cstr(b.a), S("1a2b3c"));
    CHECK(review_base_parse(S("v1.0..v2.0"), &b) && b.kind == REVIEW_RANGE && !b.symmetric);
    CHECK_STR(str_from_cstr(b.b), S("v2.0"));
    review_base_spec(&b, spec, sizeof spec);
    CHECK_STR(str_from_cstr(spec), S("v1.0..v2.0"));
    CHECK(review_base_parse(S("main...topic"), &b) && b.symmetric);
    CHECK_STR(str_from_cstr(b.a), S("main"));
    CHECK_STR(str_from_cstr(b.b), S("topic"));
    review_base_spec(&b, spec, sizeof spec);
    CHECK_STR(str_from_cstr(spec), S("main...topic"));
    // What git would read as an option, or as more than one word, is refused.
    CHECK(!review_base_parse(S("--output=/tmp/x"), &b));
    CHECK(!review_base_parse(S("main topic"), &b));
    CHECK(!review_base_parse(S("HEAD:secret.txt"), &b));
    CHECK(!review_base_parse(S("a..-b"), &b));
    CHECK(!review_base_parse(S(""), &b));
    CHECK(!review_base_parse(S("..b"), &b));
    // A dot at either end of a ref would join the dots of a range.
    CHECK(!review_base_parse(S("."), &b));
    CHECK(!review_base_parse(S("a...."), &b));
    CHECK(!review_base_parse(S(".a..b"), &b));
    CHECK(!review_base_compose(S("."), S("a"), true, &b));
    CHECK(!review_base_compose(S("b"), S("a."), false, &b));
    // One commit is not a side of two.
    CHECK(!review_base_compose(S("b^!"), S("a"), false, &b));
    CHECK(!review_base_compose(S("b"), S("a^!"), false, &b));
}

TEST(review_base_sides_changed_one_at_a_time) {
    ReviewBase b;
    char newer[200], older[200], spec[256];
    // The working tree against a branch: the newer side is empty.
    CHECK(review_base_parse(S("main"), &b));
    review_base_sides(&b, newer, sizeof newer, older, sizeof older);
    CHECK_STR(str_from_cstr(newer), S(""));
    CHECK_STR(str_from_cstr(older), S("main"));
    // Another base for the working tree.
    CHECK(review_base_compose(S(""), S("develop"), false, &b) && b.kind == REVIEW_MERGE_BASE);
    CHECK_STR(str_from_cstr(b.a), S("develop"));
    CHECK(review_base_compose(S(""), S("head"), false, &b) && b.kind == REVIEW_HEAD);
    CHECK(review_base_compose(S(""), S("index"), false, &b) && b.kind == REVIEW_INDEX);
    // Another branch reviewed: what it did since it parted from the base.
    CHECK(review_base_compose(S("topic"), S("main"), false, &b));
    review_base_spec(&b, spec, sizeof spec);
    CHECK_STR(str_from_cstr(spec), S("main...topic"));
    review_base_sides(&b, newer, sizeof newer, older, sizeof older);
    CHECK_STR(str_from_cstr(newer), S("topic"));
    CHECK_STR(str_from_cstr(older), S("main"));
    CHECK(review_base_compose(S("topic"), S("main"), true, &b));
    review_base_spec(&b, spec, sizeof spec);
    CHECK_STR(str_from_cstr(spec), S("main..topic"));
    // Blanks around a side, as a picker's text may have them, are not part of the name.
    CHECK(review_base_compose(S(" topic\n"), S("\tmain "), false, &b));
    review_base_spec(&b, spec, sizeof spec);
    CHECK_STR(str_from_cstr(spec), S("main...topic"));
    CHECK(review_base_compose(S("  "), S(" develop "), false, &b) && b.kind == REVIEW_MERGE_BASE);
    CHECK_STR(str_from_cstr(b.a), S("develop"));
    // One commit: it is the newer side, and its parent the older, which has no name of its own.
    CHECK(review_base_parse(S("abc1234^!"), &b));
    review_base_sides(&b, newer, sizeof newer, older, sizeof older);
    CHECK_STR(str_from_cstr(newer), S("abc1234"));
    CHECK_STR(str_from_cstr(older), S(""));
    // The last commit and the index are no base for a branch that is not checked out: HEAD is.
    CHECK(review_base_compose(S("topic"), S("head"), false, &b));
    review_base_spec(&b, spec, sizeof spec);
    CHECK_STR(str_from_cstr(spec), S("HEAD...topic"));
    CHECK(review_base_compose(S("topic"), S("index"), false, &b));
    CHECK_STR(str_from_cstr(b.a), S("HEAD"));
    // One commit has itself as the newer side, and nothing chosen as the older one.
    CHECK(review_base_parse(S("1a2b3c^!"), &b));
    review_base_sides(&b, newer, sizeof newer, older, sizeof older);
    CHECK_STR(str_from_cstr(newer), S("1a2b3c"));
    CHECK_STR(str_from_cstr(older), S(""));
    CHECK(review_base_parse(S("index"), &b));
    review_base_sides(&b, newer, sizeof newer, older, sizeof older);
    CHECK_STR(str_from_cstr(older), S("index"));
    // Refused: a branch against itself, a range or a commit as one side, an option.
    CHECK(!review_base_compose(S("main"), S("main"), false, &b));
    CHECK(!review_base_compose(S("HEAD"), S("head"), false, &b));
    CHECK(!review_base_compose(S(""), S("a..b"), false, &b));
    CHECK(!review_base_compose(S(""), S("a^!"), false, &b));
    CHECK(!review_base_compose(S(""), S(""), false, &b));
    CHECK(!review_base_compose(S("a..b"), S("main"), false, &b));
    CHECK(!review_base_compose(S("topic"), S("--all"), false, &b));
    CHECK(!review_base_compose(S("-x"), S("main"), false, &b));
    CHECK(!review_base_compose(S("topic"), S(""), false, &b));
}

TEST(review_name_status_and_numstat) {
    Arena *a = arena_new(0);
    ReviewFile *f;
    // Spaces, a newline, brackets and bytes that are not UTF-8 are names like any other.
    Str names = S("M\0src/a b.c\0R087\0old name.c\0new\nname.c\0A\0[id].tsx\0D\0gone\xff.c\0");
    u32 n = review_parse_name_status(names, a, &f);
    CHECK_EQ(n, 4);
    CHECK_STR(f[0].path, S("src/a b.c"));
    CHECK(f[1].status == 'R');
    CHECK_STR(f[1].from, S("old name.c"));
    CHECK_STR(f[1].path, S("new\nname.c"));
    CHECK_STR(f[3].path, S("gone\xff.c"));
    review_apply_numstat(S("3\t1\tsrc/a b.c\0"
                           "2\t2\t\0old name.c\0new\nname.c\0"
                           "-\t-\t[id].tsx\0"
                           "0\t9\tgone\xff.c\0"),
                         f, n);
    CHECK(f[0].added == 3 && f[0].removed == 1);
    CHECK(f[1].added == 2 && f[1].removed == 2);
    CHECK(f[2].binary);
    CHECK_EQ(f[3].removed, 9);
    // Malformed input ends the list without reading past it.
    CHECK_EQ(review_parse_name_status(S("R100\0only-one"), a, &f), 0);
    CHECK_EQ(review_parse_name_status(S("x\0y\0"), a, &f), 0);
    CHECK_EQ(review_parse_name_status(S(""), a, &f), 0);
    review_apply_numstat(S("garbage\0\t\t"), f, 0);
    arena_free(a);
}

TEST(review_store_round_trip) {
    ReviewStore s;
    review_store_init(&s);
    char k1[33], k2[33];
    review_hunk_key(S("a.c"), S("old\n"), S("new\n"), k1);
    review_hunk_key(S("a.c"), S("old\n"), S("newer\n"), k2);
    CHECK(strcmp(k1, k2) != 0);
    CHECK_EQ(strlen(k1), 32);
    review_set_reviewed(&s, k1, true);
    review_set_reviewed(&s, k1, true);
    review_mark_path(&s, S("src/a.c"), true);
    CHECK_EQ(s.reviewed.len, 1);
    CHECK(review_is_reviewed(&s, k1) && !review_is_reviewed(&s, k2));
    ReviewComment c = {.path = S("src/a.c"),
                       .first = 4,
                       .last = 6,
                       .quote = S("x\ny\nz"),
                       .author = S("Ada"),
                       .text = S("Is \"this\" right?\nSecond line."),
                       .time = 1700000000};
    ReviewComment *added = review_add_comment(&s, &c);
    u64 id = added->id;
    review_add_reply(&s, added, S("Bob"), S("Yes."), 1700000100);
    ReviewComment old = {.path = S("b.c"), .old_side = true, .object = S("abc"), .text = S("x")};
    review_add_comment(&s, &old)->resolved = true;
    ReviewGuideHunk h[1] = {{.path = S("a.c")}};
    memcpy(h[0].key, k1, 33);
    ReviewGuide g;
    review_guide_by_folder(h, 1, s.arena, &g);
    review_guide_copy(&s, &g, k2);
    ByteBuf out = {0};
    review_store_write(&s, &out);
    ReviewStore t;
    review_store_init(&t);
    CHECK(review_store_load(&t, (Str){(const char *)out.items, out.len}));
    CHECK(review_is_reviewed(&t, k1));
    CHECK(review_path_marked(&t, S("src/a.c")) && !review_path_marked(&t, S("b.c")));
    CHECK_EQ(t.comments.len, 2);
    ReviewComment *back = review_find_comment(&t, id);
    CHECK(back != NULL);
    if (back) {
        CHECK_STR(back->text, S("Is \"this\" right?\nSecond line."));
        CHECK(back->first == 4 && back->last == 6 && !back->old_side);
        CHECK_EQ(back->reply_count, 1);
        if (back->reply_count) CHECK_STR(back->replies[0].author, S("Bob"));
    }
    CHECK(t.comments.items[1].old_side && t.comments.items[1].resolved);
    CHECK_STR(t.comments.items[1].object, S("abc"));
    CHECK_EQ(t.guide.step_count, 1);
    CHECK_STR(str_from_cstr(t.guide_diff), str_from_cstr(k2));
    // A new comment does not take the id of a stored one.
    ReviewComment more = {.path = S("c.c"), .text = S("y")};
    CHECK(review_add_comment(&t, &more)->id > id);
    // The export says where each comment is, from line 1.
    ByteBuf md = {0};
    review_comments_markdown(&t, S("main"), true, &md);
    Str text = {(const char *)md.items, md.len};
    CHECK(str_find(text, S("- [ ] `src/a.c` lines 5-7, Ada:")) != STR_NPOS);
    CHECK(str_find(text, S("  - Bob: Yes.")) != STR_NPOS);
    CHECK(str_find(text, S("b.c")) == STR_NPOS);
    array_free(&md);
    review_remove_comment(&t, id);
    CHECK(review_find_comment(&t, id) == NULL);
    array_free(&out);
    review_store_free(&s);
    review_store_free(&t);
}

TEST(review_store_keeps_the_service_threads_out_of_the_file) {
    ReviewStore s, back;
    review_store_init(&s);
    review_store_init(&back);
    ReviewComment mine = {.path = S("a.c"), .first = 1, .last = 1, .text = S("mine")};
    ReviewComment theirs = {
        .path = S("a.c"), .first = 2, .last = 2, .text = S("theirs"), .host = 503};
    review_add_comment(&s, &theirs);
    review_add_comment(&s, &mine);
    review_add_comment(&s, &theirs);
    CHECK_EQ(s.comments.len, 3);
    CHECK_EQ(s.comments.items[0].host, 503);
    ByteBuf out = {0};
    review_store_write(&s, &out);
    CHECK(review_store_load(&back, (Str){(const char *)out.items, out.len}));
    CHECK_EQ(back.comments.len, 1);
    CHECK_STR(back.comments.items[0].text, S("mine"));
    CHECK_EQ(back.comments.items[0].host, 0);
    review_remove_host_comments(&s);
    CHECK_EQ(s.comments.len, 1);
    CHECK_STR(s.comments.items[0].text, S("mine"));
    review_remove_host_comments(&s);
    CHECK_EQ(s.comments.len, 1);
    array_free(&out);
    review_store_free(&s);
    review_store_free(&back);
}

TEST(review_store_refuses_bad_files) {
    ReviewStore s;
    review_store_init(&s);
    static const char *const bad[] = {
        "not json",
        "[]",
        "{\"version\": 2}",
        "{\"version\": 1, \"reviewed\": [\"short\"]}",
        "{\"version\": 1, \"reviewed\": \"0123\"}",
        "{\"version\": 1, \"comments\": [{\"path\": \"a\"}]}",
        ("{\"version\": 1, \"comments\": [{\"path\": \"a\", \"text\": \"t\", \"first\": 5, "
         "\"last\": 2}]}"),
        "{\"version\": 1, \"comments\": [{\"path\": \"a\", \"text\": \"t\", \"side\": \"left\"}]}",
        "{\"version\": 1, \"comments\": [{\"path\": \"a\", \"text\": \"t\", \"replies\": [1]}]}",
        "{\"version\": 1, \"guide\": {\"diff\": \"x\", \"steps\": []}}",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        CHECK(!review_store_load(&s, str_from_cstr(bad[i])));
        CHECK(s.reviewed.len == 0 && s.comments.len == 0 && s.guide.step_count == 0);
    }
    // Part of a file is not taken: one good key does not survive a bad comment.
    CHECK(!review_store_load(&s, S("{\"version\": 1, \"reviewed\": "
                                   "[\"0123456789abcdef0123456789abcdef\"], \"comments\": [7]}")));
    CHECK_EQ(s.reviewed.len, 0);
    CHECK(review_store_load(&s, S("{\"version\": 1}")));
    review_store_free(&s);
}

static ReviewGuideHunk guide_hunk(const char *path, u32 row, const char *key_seed) {
    ReviewGuideHunk h = {
        .path = str_from_cstr(path), .new_start = row, .new_count = 1, .lines = S("+x\n")};
    review_hunk_key(h.path, S(""), str_from_cstr(key_seed), h.key);
    return h;
}

TEST(review_guide_from_a_model) {
    Arena *a = arena_new(0);
    ReviewGuideHunk h[4] = {guide_hunk("lib/a.ex", 1, "1"), guide_hunk("lib/a.ex", 9, "2"),
                            guide_hunk("priv/m.exs", 0, "3"), guide_hunk("config/c.exs", 3, "4")};
    ReviewGuide g;
    Str err;
    // In a fence, naming a change that does not exist and one twice.
    Str answer = S("```json\n{\"steps\": [{\"title\": \"Record attempts\", \"body\": \"Each one "
                   "once.\", \"hunks\": [\"H1\", \"H3\", \"H9\"]}, {\"title\": \"Deliver\", "
                   "\"hunks\": [\"H3\", \"h2\"]}, {\"title\": \"Nothing\", \"hunks\": []}]}\n```");
    CHECK(review_parse_guide(answer, h, 4, a, &g, &err));
    CHECK_EQ(g.step_count, 3);
    if (g.step_count == 3) {
        CHECK_STR(g.steps[0].title, S("Record attempts"));
        CHECK_EQ(g.steps[0].hunk_count, 2);
        CHECK_EQ(g.steps[1].hunk_count, 1);
        CHECK(!memcmp(g.steps[1].hunks[0], h[1].key, 32));
        // The change nobody claimed is not hidden.
        CHECK_STR(g.steps[2].title, S("Other changes"));
        CHECK(g.steps[2].hunk_count == 1 && !memcmp(g.steps[2].hunks[0], h[3].key, 32));
    }
    CHECK(!review_parse_guide(S("I cannot do that."), h, 4, a, &g, &err));
    CHECK(err.len > 0);
    CHECK(!review_parse_guide(S("{\"steps\": [{\"title\": \"x\", \"hunks\": [\"H77\"]}]}"), h, 4, a,
                              &g, &err));
    CHECK(!review_parse_guide(S("{\"steps\": [{\"title\": \"cut"), h, 4, a, &g, &err));
    CHECK(!review_parse_guide(S("{\"other\": 1}"), h, 4, a, &g, &err));
    // The prompt names every change, and leaves out the text beyond the budget.
    Str system, user;
    review_guide_prompt(h, 4, 6, a, &system, &user);
    CHECK(str_find(user, S("H4 config/c.exs")) != STR_NPOS);
    CHECK(str_find(user, S("not shown")) != STR_NPOS);
    CHECK(system.len > 0);
    review_guide_by_folder(h, 4, a, &g);
    CHECK_EQ(g.step_count, 3);
    if (g.step_count) CHECK_STR(g.steps[0].title, S("lib"));
    arena_free(a);
}

// --- a repository with two branches ----------------------------------------------------------

static bool git_in(const char *dir, const char *const *args) {
    ArenaMark s = scratch_begin(NULL);
    const char *argv[24] = {"-c", "user.name=Test",       "-c", "user.email=test@example.com",
                            "-c", "commit.gpgsign=false", "-c", "core.hooksPath=/dev/null"};
    u32 n = 8;
    for (u32 i = 0; args[i] && n < 23; i++) argv[n++] = args[i];
    argv[n] = NULL;
    GitResult r = git_run(s.arena, dir, argv);
    scratch_end(s);
    return r.code == 0;
}

static void write_in(const char *dir, const char *name, const char *text) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    os_write_file(path, str_from_cstr(text));
}

static void remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char child[1024];
            snprintf(child, sizeof child, "%s/%s", path, e->d_name);
            remove_tree(child);
        }
        if (d) closedir(d);
        rmdir(path);
    } else {
        unlink(path);
    }
}

TEST(review_against_a_branch) {
    char dir[] = "/tmp/wye-review-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    Arena *a = arena_new(0);
    if (!git_in(dir, (const char *[]){"init", "-q", "-b", "main", NULL})) {
        // No git here (a minimal container): nothing to compare with.
        remove_tree(dir);
        arena_free(a);
        return;
    }
    ReviewBase base;
    ReviewSides sides;
    Str error;
    // Nothing committed: the head is the empty tree, and every file is new.
    write_in(dir, "a.txt", "one\ntwo\n");
    CHECK(review_base_parse(S("head"), &base));
    CHECK(review_resolve(a, dir, &base, &sides, &error));
    ReviewFile *files;
    u32 total;
    CHECK_EQ(review_list(a, dir, &sides, false, &files, &total, &error), 1);
    CHECK(git_in(dir, (const char *[]){"add", "-A", NULL}));
    CHECK(git_in(dir, (const char *[]){"commit", "-q", "-m", "first", NULL}));
    CHECK(git_in(dir, (const char *[]){"switch", "-q", "-c", "topic", NULL}));
    write_in(dir, "a.txt", "one\ntwo changed\n");
    write_in(dir, "b c.txt", "new file\n");
    CHECK(git_in(dir, (const char *[]){"add", "-A", NULL}));
    CHECK(git_in(dir, (const char *[]){"commit", "-q", "-m", "topic work", NULL}));
    // Uncommitted, and not tracked at all.
    write_in(dir, "a.txt", "one\ntwo changed\nthree\n");
    write_in(dir, "untracked.txt", "u\n");
    CHECK(review_base_parse(S("main"), &base));
    CHECK(review_resolve(a, dir, &base, &sides, &error));
    CHECK(!sides.new_rev[0] && sides.old_rev[0]);
    u32 n = review_list(a, dir, &sides, false, &files, &total, &error);
    CHECK_EQ(n, 3);
    if (n == 3) {
        CHECK_STR(files[0].path, S("a.txt"));
        CHECK_EQ(files[0].added, 2);
        CHECK_STR(files[1].path, S("b c.txt"));
        CHECK(files[1].status == 'A');
        CHECK_STR(files[2].path, S("untracked.txt"));
    }
    Str old;
    CHECK(review_read_side(a, dir, &sides, true, S("a.txt"), &old));
    CHECK_STR(old, S("one\ntwo\n"));
    CHECK(!review_read_side(a, dir, &sides, true, S("b c.txt"), &old));
    // The commit alone, both sides from git.
    CHECK(review_base_parse(S("topic^!"), &base));
    CHECK(review_resolve(a, dir, &base, &sides, &error));
    CHECK_EQ(review_list(a, dir, &sides, false, &files, &total, &error), 2);
    Str after;
    CHECK(review_read_side(a, dir, &sides, false, S("a.txt"), &after));
    CHECK_STR(after, S("one\ntwo changed\n"));
    CHECK(review_base_parse(S("main..topic"), &base));
    CHECK(review_resolve(a, dir, &base, &sides, &error));
    CHECK_EQ(review_list(a, dir, &sides, false, &files, &total, &error), 2);
    CHECK(review_base_parse(S("nowhere"), &base));
    CHECK(!review_resolve(a, dir, &base, &sides, &error));
    CHECK(error.len > 0);
    CHECK_STR(review_default_branch(a, dir), S("main"));
    // Detached: a review still works from the commit.
    CHECK(git_in(dir, (const char *[]){"switch", "-q", "--detach", "topic", NULL}));
    CHECK(review_base_parse(S("main"), &base));
    CHECK(review_resolve(a, dir, &base, &sides, &error));
    CHECK_EQ(review_list(a, dir, &sides, false, &files, &total, &error), 3);
    // Two branches, neither checked out, after main moved on: "main...topic" is what topic did
    // since it parted from main, as a pull request shows it; "main..topic" also undoes main's.
    CHECK(git_in(dir, (const char *[]){"checkout", "-q", "--", "a.txt", NULL}));
    char untracked[512];
    snprintf(untracked, sizeof untracked, "%s/untracked.txt", dir);
    CHECK(unlink(untracked) == 0);
    CHECK(git_in(dir, (const char *[]){"switch", "-q", "main", NULL}));
    write_in(dir, "m.txt", "on main\n");
    CHECK(git_in(dir, (const char *[]){"add", "-A", NULL}));
    CHECK(git_in(dir, (const char *[]){"commit", "-q", "-m", "main moves", NULL}));
    CHECK(review_base_parse(S("main...topic"), &base));
    CHECK(review_resolve(a, dir, &base, &sides, &error));
    CHECK(sides.new_rev[0] && sides.old_rev[0]);
    CHECK(str_starts_with(str_from_cstr(sides.label), S("main (merge base ")));
    CHECK_EQ(review_list(a, dir, &sides, false, &files, &total, &error), 2);
    CHECK(review_base_parse(S("main..topic"), &base));
    CHECK(review_resolve(a, dir, &base, &sides, &error));
    CHECK_STR(str_from_cstr(sides.label), S("main"));
    CHECK_EQ(review_list(a, dir, &sides, false, &files, &total, &error), 3);
    CHECK(review_base_parse(S("topic...main"), &base));
    CHECK(review_resolve(a, dir, &base, &sides, &error));
    n = review_list(a, dir, &sides, false, &files, &total, &error);
    CHECK_EQ(n, 1);
    if (n == 1) CHECK_STR(files[0].path, S("m.txt"));
    remove_tree(dir);
    arena_free(a);
}
