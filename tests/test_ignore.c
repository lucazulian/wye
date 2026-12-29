#include "test.h"

#include "workspace/ignore.h"

#include <stdlib.h>

static IgnoreSet *set_of(const char *contents) {
    IgnoreSet *set = ignore_new();
    ignore_add(set, S(""), str_from_cstr(contents));
    return set;
}

#define FILE_IGNORED(set, path) ignore_match((set), S(path), false)
#define DIR_IGNORED(set, path) ignore_match((set), S(path), true)

TEST(ignore_empty_set) {
    IgnoreSet *set = ignore_new();
    CHECK(!FILE_IGNORED(set, "a.c"));
    CHECK(!DIR_IGNORED(set, "src"));
    ignore_add(set, S(""), S(""));
    ignore_add(set, S(""), S("\n\n"));
    CHECK(!FILE_IGNORED(set, "a.c"));
    CHECK(!FILE_IGNORED(set, ""));
    ignore_free(set);
    ignore_free(NULL);
}

TEST(ignore_plain_names_match_at_any_depth) {
    IgnoreSet *set = set_of("build\n*.o\n");
    CHECK(FILE_IGNORED(set, "build"));
    CHECK(DIR_IGNORED(set, "build"));
    CHECK(DIR_IGNORED(set, "src/build"));
    CHECK(FILE_IGNORED(set, "a/b/c/build"));
    CHECK(FILE_IGNORED(set, "main.o"));
    CHECK(FILE_IGNORED(set, "src/base/arena.o"));
    CHECK(!FILE_IGNORED(set, "build.c"));
    CHECK(!FILE_IGNORED(set, "rebuild"));
    CHECK(!FILE_IGNORED(set, "main.oo"));
    CHECK(!FILE_IGNORED(set, "src/main.c"));
    ignore_free(set);
}

TEST(ignore_comments_blank_lines_and_spaces) {
    IgnoreSet *set = set_of("# a comment\n"
                            "\n"
                            "   \n"
                            "*.log   \n"
                            "\\#notes\n"
                            "keep\\ \n"
                            "two  words  \n"
                            "crlf.txt\r\n"
                            "last");
    CHECK(!FILE_IGNORED(set, "# a comment"));
    CHECK(!FILE_IGNORED(set, "a comment"));
    CHECK(FILE_IGNORED(set, "x.log"));
    CHECK(!FILE_IGNORED(set, "x.log   "));
    CHECK(FILE_IGNORED(set, "#notes"));
    CHECK(FILE_IGNORED(set, "keep "));
    CHECK(!FILE_IGNORED(set, "keep"));
    CHECK(FILE_IGNORED(set, "two  words"));
    CHECK(FILE_IGNORED(set, "crlf.txt"));
    // The final line needs no newline.
    CHECK(FILE_IGNORED(set, "last"));
    ignore_free(set);
}

TEST(ignore_negation_and_order) {
    IgnoreSet *set = set_of("*.log\n!keep.log\n");
    CHECK(FILE_IGNORED(set, "debug.log"));
    CHECK(!FILE_IGNORED(set, "keep.log"));
    CHECK(!FILE_IGNORED(set, "sub/keep.log"));
    ignore_free(set);

    // The last matching rule wins, whichever way it points.
    set = set_of("!keep.log\n*.log\n");
    CHECK(FILE_IGNORED(set, "keep.log"));
    ignore_free(set);
    set = set_of("*.log\n!keep.log\nkeep.*\n!/keep.log\n");
    CHECK(!FILE_IGNORED(set, "keep.log"));
    CHECK(FILE_IGNORED(set, "sub/keep.log"));
    ignore_free(set);

    // An escaped '!' is a literal.
    set = set_of("\\!important\n");
    CHECK(FILE_IGNORED(set, "!important"));
    CHECK(!FILE_IGNORED(set, "important"));
    ignore_free(set);
}

TEST(ignore_directory_only) {
    IgnoreSet *set = set_of("build/\ndocs/out/\n*.d/\n");
    CHECK(DIR_IGNORED(set, "build"));
    CHECK(!FILE_IGNORED(set, "build"));
    CHECK(DIR_IGNORED(set, "src/build"));
    CHECK(!FILE_IGNORED(set, "src/build"));
    // "docs/out/" has a slash in the middle, so it is anchored as well.
    CHECK(DIR_IGNORED(set, "docs/out"));
    CHECK(!FILE_IGNORED(set, "docs/out"));
    CHECK(!DIR_IGNORED(set, "x/docs/out"));
    CHECK(DIR_IGNORED(set, "etc/conf.d"));
    CHECK(!FILE_IGNORED(set, "etc/conf.d"));
    ignore_free(set);
}

TEST(ignore_anchored) {
    IgnoreSet *set = set_of("/TODO\ndoc/frotz\n/src/*.tmp\n");
    CHECK(FILE_IGNORED(set, "TODO"));
    CHECK(!FILE_IGNORED(set, "src/TODO"));
    CHECK(FILE_IGNORED(set, "doc/frotz"));
    CHECK(DIR_IGNORED(set, "doc/frotz"));
    CHECK(!FILE_IGNORED(set, "a/doc/frotz"));
    CHECK(!FILE_IGNORED(set, "doc/frotz/x"));
    CHECK(FILE_IGNORED(set, "src/a.tmp"));
    CHECK(!FILE_IGNORED(set, "src/sub/a.tmp"));
    CHECK(!FILE_IGNORED(set, "a.tmp"));
    ignore_free(set);
}

TEST(ignore_wildcards_stay_in_one_component) {
    IgnoreSet *set = set_of("/a*z\n/doc/*.txt\nfile?.c\n/x/?/y\n*\\*lit\n");
    CHECK(FILE_IGNORED(set, "az"));
    CHECK(FILE_IGNORED(set, "abcz"));
    CHECK(!FILE_IGNORED(set, "ab/cz"));
    CHECK(!FILE_IGNORED(set, "a/z"));
    CHECK(FILE_IGNORED(set, "doc/a.txt"));
    CHECK(FILE_IGNORED(set, "doc/.txt"));
    CHECK(!FILE_IGNORED(set, "doc/sub/a.txt"));
    CHECK(FILE_IGNORED(set, "file1.c"));
    CHECK(FILE_IGNORED(set, "src/fileA.c"));
    CHECK(!FILE_IGNORED(set, "file.c"));
    CHECK(!FILE_IGNORED(set, "file12.c"));
    // '?' is one code point, not one byte.
    CHECK(FILE_IGNORED(set, "file\xC3\xA9.c"));
    CHECK(FILE_IGNORED(set, "x/q/y"));
    CHECK(!FILE_IGNORED(set, "x//y"));
    CHECK(!FILE_IGNORED(set, "x/y"));
    // Escaped wildcards are literals.
    CHECK(FILE_IGNORED(set, "a*lit"));
    CHECK(!FILE_IGNORED(set, "aXlit"));
    ignore_free(set);

    // Several stars need retries; none may be lost.
    set = set_of("*a*b*c*\n");
    CHECK(FILE_IGNORED(set, "abc"));
    CHECK(FILE_IGNORED(set, "xxaxxbxxcxx"));
    CHECK(FILE_IGNORED(set, "aabbabcc"));
    CHECK(!FILE_IGNORED(set, "acb"));
    CHECK(!FILE_IGNORED(set, "ab"));
    ignore_free(set);
}

TEST(ignore_brackets) {
    IgnoreSet *set = set_of("*.[oa]\nlog[0-9].txt\nv[!0-9]\nw[^a-c]\nq[]x]\ne[a\\]]\nodd[\n"
                            "r[a-]\n");
    CHECK(FILE_IGNORED(set, "x.o"));
    CHECK(FILE_IGNORED(set, "lib/x.a"));
    CHECK(!FILE_IGNORED(set, "x.c"));
    CHECK(!FILE_IGNORED(set, "x.oa"));
    CHECK(FILE_IGNORED(set, "log7.txt"));
    CHECK(!FILE_IGNORED(set, "logx.txt"));
    CHECK(!FILE_IGNORED(set, "log.txt"));
    CHECK(FILE_IGNORED(set, "vx"));
    CHECK(!FILE_IGNORED(set, "v1"));
    CHECK(FILE_IGNORED(set, "wd"));
    CHECK(!FILE_IGNORED(set, "wb"));
    CHECK(FILE_IGNORED(set, "q]"));
    CHECK(FILE_IGNORED(set, "qx"));
    CHECK(!FILE_IGNORED(set, "qy"));
    CHECK(FILE_IGNORED(set, "e]"));
    CHECK(FILE_IGNORED(set, "ea"));
    CHECK(!FILE_IGNORED(set, "e\\"));
    // An unterminated bracket is an ordinary character.
    CHECK(FILE_IGNORED(set, "odd["));
    CHECK(!FILE_IGNORED(set, "odd"));
    CHECK(FILE_IGNORED(set, "r-"));
    CHECK(FILE_IGNORED(set, "ra"));
    CHECK(!FILE_IGNORED(set, "rb"));
    ignore_free(set);

    // A bracket never matches the separator.
    set = set_of("/a[/x]b\n");
    CHECK(FILE_IGNORED(set, "axb"));
    CHECK(!FILE_IGNORED(set, "a/b"));
    ignore_free(set);
}

TEST(ignore_double_star) {
    // Leading: any depth, including none.
    IgnoreSet *set = set_of("**/foo\n**/gen/out\n");
    CHECK(FILE_IGNORED(set, "foo"));
    CHECK(FILE_IGNORED(set, "a/foo"));
    CHECK(FILE_IGNORED(set, "a/b/c/foo"));
    CHECK(!FILE_IGNORED(set, "a/foox"));
    CHECK(FILE_IGNORED(set, "gen/out"));
    CHECK(FILE_IGNORED(set, "x/y/gen/out"));
    CHECK(!FILE_IGNORED(set, "gen/x/out"));
    ignore_free(set);

    // Trailing: everything inside, but not the directory itself.
    set = set_of("abc/**\n");
    CHECK(FILE_IGNORED(set, "abc/x"));
    CHECK(DIR_IGNORED(set, "abc/x"));
    CHECK(FILE_IGNORED(set, "abc/x/y/z"));
    CHECK(!DIR_IGNORED(set, "abc"));
    CHECK(!FILE_IGNORED(set, "x/abc/y"));
    CHECK(!FILE_IGNORED(set, "abcd/x"));
    ignore_free(set);

    // In the middle: zero or more directories.
    set = set_of("a/**/b\n/src/**/*.gen.c\n");
    CHECK(FILE_IGNORED(set, "a/b"));
    CHECK(FILE_IGNORED(set, "a/x/b"));
    CHECK(FILE_IGNORED(set, "a/x/y/b"));
    CHECK(!FILE_IGNORED(set, "a/x/y/c"));
    CHECK(!FILE_IGNORED(set, "z/a/b"));
    CHECK(!FILE_IGNORED(set, "ab"));
    CHECK(FILE_IGNORED(set, "src/t.gen.c"));
    CHECK(FILE_IGNORED(set, "src/a/b/t.gen.c"));
    CHECK(!FILE_IGNORED(set, "lib/src/t.gen.c"));
    ignore_free(set);

    // Several at once, which needs the retry to pick the right split.
    set = set_of("**/a/**/b/**/c\n");
    CHECK(FILE_IGNORED(set, "a/b/c"));
    CHECK(FILE_IGNORED(set, "x/a/b/a/y/b/z/c"));
    CHECK(FILE_IGNORED(set, "a/a/b/b/c/c"));
    CHECK(!FILE_IGNORED(set, "a/c/b"));
    CHECK(!FILE_IGNORED(set, "a/b/c/d"));
    ignore_free(set);

    // Both ends, and directory-only on top.
    set = set_of("**/node_modules/**\n**/cache/\n");
    CHECK(FILE_IGNORED(set, "node_modules/x.js"));
    CHECK(FILE_IGNORED(set, "web/node_modules/p/x.js"));
    CHECK(!DIR_IGNORED(set, "web/node_modules"));
    CHECK(DIR_IGNORED(set, "a/b/cache"));
    CHECK(DIR_IGNORED(set, "cache"));
    CHECK(!FILE_IGNORED(set, "a/b/cache"));
    ignore_free(set);

    // Without slashes around it, "**" is just "*".
    set = set_of("/a**z\n");
    CHECK(FILE_IGNORED(set, "abcz"));
    CHECK(!FILE_IGNORED(set, "ab/cz"));
    ignore_free(set);
}

TEST(ignore_rules_are_scoped_to_their_directory) {
    IgnoreSet *set = ignore_new();
    ignore_add(set, S(""), S("*.log\n/top\n"));
    ignore_add(set, S("src/gen"), S("*.c\n/only_here\nsub/x\n!keep.c\n!*.log\n"));
    CHECK(FILE_IGNORED(set, "src/gen/a.c"));
    CHECK(FILE_IGNORED(set, "src/gen/deep/er/a.c"));
    CHECK(!FILE_IGNORED(set, "src/a.c"));
    CHECK(!FILE_IGNORED(set, "a.c"));
    // A sibling whose name merely starts with the directory is not inside it.
    CHECK(!FILE_IGNORED(set, "src/generated/a.c"));
    CHECK(!FILE_IGNORED(set, "src/gen.c"));
    // Anchors are relative to the .gitignore's directory.
    CHECK(FILE_IGNORED(set, "src/gen/only_here"));
    CHECK(!FILE_IGNORED(set, "src/gen/x/only_here"));
    CHECK(!FILE_IGNORED(set, "only_here"));
    CHECK(FILE_IGNORED(set, "src/gen/sub/x"));
    CHECK(!FILE_IGNORED(set, "sub/x"));
    CHECK(!FILE_IGNORED(set, "src/gen/a/sub/x"));
    // The deeper file, added later, overrides the root one inside its tree.
    CHECK(!FILE_IGNORED(set, "src/gen/keep.c"));
    CHECK(!FILE_IGNORED(set, "src/gen/x.log"));
    CHECK(FILE_IGNORED(set, "src/x.log"));
    CHECK(FILE_IGNORED(set, "top"));
    // The directory holding the .gitignore is not subject to its own rules.
    ignore_add(set, S("vendor"), S("*\n"));
    CHECK(!DIR_IGNORED(set, "vendor"));
    CHECK(FILE_IGNORED(set, "vendor/anything"));
    ignore_free(set);
}

TEST(ignore_copies_its_input) {
    IgnoreSet *set = ignore_new();
    char *dir = malloc(3), *rules = malloc(8);
    memcpy(dir, "sub", 3);
    memcpy(rules, "*.o\n/x/y", 8);
    ignore_add(set, (Str){dir, 3}, (Str){rules, 8});
    // ASan reports any later read of these buffers.
    free(dir);
    free(rules);
    CHECK(FILE_IGNORED(set, "sub/a.o"));
    CHECK(FILE_IGNORED(set, "sub/x/y"));
    CHECK(!FILE_IGNORED(set, "a.o"));
    ignore_free(set);
}

TEST(ignore_match_within_folders_above) {
    IgnoreSet *set = set_of("**/.git\n**/.DS_Store\nnode_modules/\n/out\n");
    // Anything below an excluded folder.
    CHECK(ignore_match_within(set, S(".git/index")));
    CHECK(ignore_match_within(set, S("sub/.git/refs/heads/main")));
    CHECK(ignore_match_within(set, S("node_modules/a/b.js")));
    CHECK(ignore_match_within(set, S("out/x")));
    CHECK(!ignore_match_within(set, S("src/out/x")));
    // The path itself must match whatever its kind.
    CHECK(ignore_match_within(set, S(".git")));
    CHECK(ignore_match_within(set, S("src/.DS_Store")));
    CHECK(!ignore_match_within(set, S("node_modules"))); // a file of that name is shown
    CHECK(!ignore_match_within(set, S("src/main.c")));
    CHECK(!ignore_match_within(set, S("")));
    ignore_free(set);
}

// Add to .gitignore names one path: the characters git reads as a pattern are written so
// that they stand for themselves.
TEST(ignore_rule_for_names_one_path) {
    Arena *a = arena_new(0);
    static const struct {
        const char *path;
        bool is_dir;
        const char *rule;
    } k_cases[] = {
        {"a.txt", false, "/a.txt"},
        {"src/gen/a.c", false, "/src/gen/a.c"},
        {"build", true, "/build/"},
        {"a[1].txt", false, "/a\\[1].txt"},
        {"what?.c", false, "/what\\?.c"},
        {"x*y", false, "/x\\*y"},
        {"back\\slash", false, "/back\\\\slash"},
        // Only at the start of a line do these mean something, and a rule starts with '/'.
        {"#notes", false, "/#notes"},
        {"!important", false, "/!important"},
        // Spaces at the end of a line are dropped unless written with a backslash.
        {"trail ", false, "/trail\\ "},
        {"two  ", false, "/two\\ \\ "},
        {"in side", false, "/in side"},
        {"dir /f", false, "/dir /f"},
        {"dir ", true, "/dir /"},
        // What no line can say.
        {"", false, ""},
        {"a\nb", false, ""},
        {"a\r", false, ""},
    };
    for (usize i = 0; i < ARRAY_LEN(k_cases); i++)
        CHECK_STR(ignore_rule_for(a, str_from_cstr(k_cases[i].path), k_cases[i].is_dir),
                  str_from_cstr(k_cases[i].rule));

    // The file is ignored, and not another the unescaped name would have matched as a pattern.
    IgnoreSet *set = ignore_new();
    ignore_add(set, S(""), str_concat(a, ignore_rule_for(a, S("a[1].txt"), false), S("\n")));
    CHECK(FILE_IGNORED(set, "a[1].txt"));
    CHECK(!FILE_IGNORED(set, "a1.txt"));
    CHECK(!FILE_IGNORED(set, "sub/a[1].txt")); // only where it is
    ignore_free(set);
    arena_free(a);
}
