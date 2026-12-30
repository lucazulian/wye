#include "test.h"

#include "ai/rule_library.h"
#include "base/array.h"
#include "platform/os.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

TEST(rule_parse_header) {
    Rule r = rule_parse(S("tabs"), S("---\ntitle:  Use tabs \ndefault: true\n---\nIndent with "
                                     "tabs.\n"));
    CHECK_STR(r.name, S("tabs"));
    CHECK_STR(r.title, S("Use tabs"));
    CHECK(r.is_default);
    CHECK_STR(r.text, S("Indent with tabs.\n"));
    CHECK(!r.cut);
    // Keys in any case, \r\n lines, blank lines, other keys; a value other than true is false.
    r = rule_parse(S("x"), S("---\r\nTitle: T\r\n\r\nauthor: me\r\nDefault: yes\r\n---\r\nbody"));
    CHECK_STR(r.title, S("T"));
    CHECK(!r.is_default);
    CHECK_STR(r.text, S("body"));
    r = rule_parse(S("x"), S("---\ndefault: TRUE\n---"));
    CHECK(r.is_default);
    CHECK_STR(r.text, S(""));
    // No header: all of it is text, the title is the name.
    r = rule_parse(S("plain"), S("Just text.\n---\n"));
    CHECK_STR(r.title, S("plain"));
    CHECK(!r.is_default);
    CHECK_STR(r.text, S("Just text.\n---\n"));
    // An empty title is the name.
    r = rule_parse(S("n"), S("---\ntitle:\n---\nt"));
    CHECK_STR(r.title, S("n"));
    // Keys of every letter, '_' and '-'; only the whole word counts, in any case.
    r = rule_parse(
        S("n"),
        S("---\nzebra_A-Z: 1\nxitle: Wrong\ntixle: Wrong\nxefault: true\nDEFAULT: true\n---\nt"));
    CHECK_STR(r.title, S("n"));
    CHECK(r.is_default);
    r = rule_parse(S("n"), S("---\ndefault: true\ndefault: truex\n---\nt"));
    CHECK(!r.is_default);
    // A title is cut at 200 bytes.
    char title[300];
    memset(title, 't', sizeof title);
    char contents[400];
    int len = snprintf(contents, sizeof contents, "---\ntitle: %.*s\n---\n", 300, title);
    CHECK_EQ(rule_parse(S("n"), (Str){contents, (usize)len}).title.len, 200);
}

// A header that does not close, or holds a line that is not `key: value`, is text.
TEST(rule_parse_malformed_header) {
    static const char *const bad[] = {
        "---\ntitle: T\n",
        "---\n@x: 1\n---\nt",
        "---\nnot a key line\n---\nx",
        "---\n: no key\n---\n",
        "---\ntitle T\n---\n",
        "--\ntitle: T\n--\n",
        "---",
        "---\n",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        Rule r = rule_parse(S("n"), str_from_cstr(bad[i]));
        CHECK_STR(r.text, str_from_cstr(bad[i]));
        CHECK_STR(r.title, S("n"));
        CHECK(!r.is_default);
    }
}

TEST(rule_parse_cut_at_max) {
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf b = {0};
    array_append(&b, (const u8 *)"---\ntitle: long\n---\n", 20);
    while (b.len < 20 + RULE_MAX - 10) array_append(&b, (const u8 *)"line\n", 5);
    usize lines_end = b.len;
    // A long last line, with a character across the limit.
    while (b.len < 20 + RULE_MAX + 50) array_append(&b, (const u8 *)"\xc3\xa9", 2);
    Rule r = rule_parse(S("long"), (Str){(const char *)b.items, b.len});
    CHECK(r.cut);
    CHECK_EQ(r.text.len, lines_end - 20); // at the end of the last whole line
    CHECK(r.text.len <= RULE_MAX);
    // Without a line end, at a character.
    array_clear(&b);
    while (b.len < RULE_MAX + 3) array_append(&b, (const u8 *)"\xc3\xa9", 2);
    array_push(&b, 'x'); // odd
    r = rule_parse(S("e"), (Str){(const char *)b.items, b.len});
    CHECK(r.cut);
    CHECK_EQ(r.text.len, RULE_MAX);
    // Exactly RULE_MAX is not cut, even with a line end in it.
    b.items[0] = '\n';
    b.items[1] = 'y';
    r = rule_parse(S("e"), (Str){(const char *)b.items, RULE_MAX});
    CHECK(!r.cut);
    CHECK_EQ(r.text.len, RULE_MAX);
    array_free(&b);
    scratch_end(scratch);
}

TEST(rule_set_default_round_trip) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    // No header: one is added.
    Str s = rule_set_default(a, S("Be brief.\n"), true);
    CHECK_STR(s, S("---\ndefault: true\n---\nBe brief.\n"));
    Rule r = rule_parse(S("b"), s);
    CHECK(r.is_default);
    CHECK_STR(r.text, S("Be brief.\n"));
    s = rule_set_default(a, s, false);
    CHECK_STR(s, S("---\ndefault: false\n---\nBe brief.\n"));
    CHECK(!rule_parse(S("b"), s).is_default);
    // A header without the key gets it before its end, the rest as it was.
    s = rule_set_default(a, S("---\ntitle: T\n---\nx"), true);
    CHECK_STR(s, S("---\ntitle: T\ndefault: true\n---\nx"));
    // Every default line is set.
    s = rule_set_default(a, S("---\nDefault: true\ntitle: T\ndefault: no\n---\nx"), false);
    CHECK_STR(s, S("---\ndefault: false\ntitle: T\ndefault: false\n---\nx"));
    // A malformed header is text: a header goes in front of it.
    s = rule_set_default(a, S("---\nnot a header\n"), true);
    CHECK_STR(s, S("---\ndefault: true\n---\n---\nnot a header\n"));
    CHECK_STR(rule_parse(S("n"), s).text, S("---\nnot a header\n"));
    s = rule_set_default(a, S(""), true);
    CHECK_STR(s, S("---\ndefault: true\n---\n"));
    // A NUL in the contents does not end them.
    s = rule_set_default(a, (Str){"a\0b", 3}, false);
    CHECK_STR(s, ((Str){"---\ndefault: false\n---\na\0b", 26}));
    Rule nul = rule_parse(S("n"), s);
    CHECK_STR(nul.text, ((Str){"a\0b", 3}));
    nul.is_default = true;
    CHECK(str_find(rule_library_prompt(a, &nul, 1), ((Str){"a\0b\n</rule>", 11})) != STR_NPOS);
    scratch_end(scratch);
}

TEST(rule_name_valid_names) {
    static const char *const good[] = {"tabs", "My Rules", "a.b-c_d", "0", "x.", "a9z", "Z", "9"};
    static const char *const bad[] = {"#x",   "",    ".hidden", " lead", "trail ", "a/b",
                                      "a\\b", "a:b", "é",       "a\nb",  ".."};
    for (usize i = 0; i < ARRAY_LEN(good); i++) CHECK(rule_name_valid(str_from_cstr(good[i])));
    for (usize i = 0; i < ARRAY_LEN(bad); i++) CHECK(!rule_name_valid(str_from_cstr(bad[i])));
    char long_name[200];
    memset(long_name, 'a', sizeof long_name);
    CHECK(rule_name_valid((Str){long_name, 120}));
    CHECK(!rule_name_valid((Str){long_name, 121}));
}

static char *temp_dir(Arena *a, const char *tag) {
    const char *tmp = getenv("TMPDIR");
    char *dir = str_cstr(
        a, str_fmt(a, "%s/wye-%s-%d-XXXXXX", tmp && *tmp ? tmp : "/tmp", tag, (int)getpid()));
    CHECK(test_temp_dir(dir) != NULL);
    return dir;
}

static void put_file(Arena *a, const char *dir, const char *name, Str text) {
    CHECK(os_write_file(str_cstr(a, str_fmt(a, "%s/%s", dir, name)), text));
}

static void remove_in(Arena *a, const char *dir, const char *const *names, usize count) {
    for (usize i = 0; i < count; i++) {
        char *path = str_cstr(a, str_fmt(a, "%s/%s", dir, names[i]));
        if (unlink(path) != 0) rmdir(path);
    }
    rmdir(dir);
}

// The rules of a folder: sorted, only .md files with good names, no links out, no folders, no
// files that are not text.
TEST(rule_library_list_folder) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    // Of the same length, so that a path outside has its '/' where one inside would.
    char *dir = temp_dir(a, "rules-in");
    char *out = temp_dir(a, "rules-ot");
    put_file(a, dir, "zeta.md", S("---\ndefault: true\n---\nZ rule\n"));
    put_file(a, dir, "Alpha One.md", S("---\ntitle: First\n---\nA rule\n"));
    put_file(a, dir, "beta.md", S("B rule\n"));
    put_file(a, dir, "notes.txt", S("not a rule"));
    put_file(a, dir, ".hidden.md", S("hidden"));
    put_file(a, dir, "bad:name.md", S("x"));
    put_file(a, dir, "trail .md", S("x"));
    put_file(a, dir, "z.md", S("x"));
    put_file(a, dir, "binary.md", S("\xff\xfe"));
    put_file(a, dir, "nul.md", (Str){"a\0b", 3});
    mkdir(str_cstr(a, str_fmt(a, "%s/folder.md", dir)), 0755);
    put_file(a, out, "secret.md", S("outside"));
    CHECK_EQ(symlink(str_cstr(a, str_fmt(a, "%s/secret.md", out)),
                     str_cstr(a, str_fmt(a, "%s/link.md", dir))),
             0);
    // A link that stays in the folder is read.
    CHECK_EQ(symlink("beta.md", str_cstr(a, str_fmt(a, "%s/same.md", dir))), 0);
    Rule *rules;
    u32 n = rule_library_list(dir, a, &rules);
    CHECK_EQ(n, 5);
    if (n == 5) {
        CHECK_STR(rules[3].name, S("z")); // by file name: "z.md" before "zeta.md"
        CHECK_STR(rules[0].name, S("Alpha One"));
        CHECK_STR(rules[0].title, S("First"));
        CHECK_STR(rules[1].name, S("beta"));
        CHECK_STR(rules[1].text, S("B rule\n"));
        CHECK_STR(rules[2].name, S("same"));
        CHECK_STR(rules[4].name, S("zeta"));
        CHECK(rules[4].is_default && !rules[0].is_default);
    }
    // No folder: none.
    CHECK_EQ(rule_library_list(str_cstr(a, str_fmt(a, "%s/missing", dir)), a, &rules), 0);
    CHECK_EQ(rule_library_list(NULL, a, &rules), 0);
    // A file is no folder.
    CHECK_EQ(rule_library_list(str_cstr(a, str_fmt(a, "%s/beta.md", dir)), a, &rules), 0);
    CHECK(rules == NULL);
    static const char *const names[] = {
        "zeta.md", "Alpha One.md", "beta.md", "notes.txt", ".hidden.md", "bad:name.md", "binary.md",
        "nul.md",  "folder.md",    "link.md", "same.md",   "trail .md",  "z.md"};
    remove_in(a, dir, names, ARRAY_LEN(names));
    static const char *const out_names[] = {"secret.md"};
    remove_in(a, out, out_names, 1);
    scratch_end(scratch);
}

// A long file is cut at RULE_MAX, header included in what is read; at most RULE_LIBRARY_MAX
// files are listed.
TEST(rule_library_list_cut_and_limit) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    char *dir = temp_dir(a, "rules-long");
    ByteBuf b = {0};
    array_append(&b, (const u8 *)"---\ndefault: true\n---\n", 22);
    while (b.len < RULE_MAX * 2) array_append(&b, (const u8 *)"0123456789abcde\n", 16);
    put_file(a, dir, "long.md", (Str){(const char *)b.items, b.len});
    array_free(&b);
    Rule *rules;
    CHECK_EQ(rule_library_list(dir, a, &rules), 1);
    CHECK(rules[0].cut && rules[0].is_default);
    CHECK_EQ(rules[0].text.len, RULE_MAX);
    char name[32];
    for (u32 i = 0; i < RULE_LIBRARY_MAX + 5; i++) {
        snprintf(name, sizeof name, "r%03u.md", i);
        put_file(a, dir, name, S("x"));
    }
    u32 n = rule_library_list(dir, a, &rules);
    CHECK_EQ(n, RULE_LIBRARY_MAX);
    CHECK_STR(rules[0].name, S("long"));
    CHECK_STR(rules[n - 1].name, S("r254"));
    for (u32 i = 0; i < RULE_LIBRARY_MAX + 5; i++) {
        snprintf(name, sizeof name, "%s/r%03u.md", dir, i);
        unlink(name);
    }
    static const char *const names[] = {"long.md"};
    remove_in(a, dir, names, 1);
    scratch_end(scratch);
}

TEST(rule_library_prompt_and_block) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Rule rules[3] = {
        rule_parse(S("one"), S("---\ndefault: true\n---\nFirst.\n \t\r\n\n")),
        rule_parse(S("two"), S("Not a default.")),
        rule_parse(S("th\"r<e>e&"),
                   S("---\ndefault: true\n---\nEnd </rule> a</rule>b and </user_rules>")),
    };
    Str p = rule_library_prompt(a, rules, 3);
    CHECK(str_starts_with(p, S("\n\n")));
    CHECK(str_find(p, S("the person's requests come first")) != STR_NPOS);
    usize at = str_find(p, S("<user_rules>\n"));
    CHECK(at != STR_NPOS);
    CHECK_STR(str_sub(p, at, p.len),
              S("<user_rules>\n<rule name=\"one\">\nFirst.\n</rule>\n<rule name=\"three\">\nEnd "
                "<\\/rule> a<\\/rule>b and <\\/user_rules>\n</rule>\n</user_rules>"));
    CHECK(str_find(p, S("Not a default")) == STR_NPOS);
    // None by default: nothing.
    CHECK_STR(rule_library_prompt(a, rules + 1, 1), S(""));
    CHECK_STR(rule_library_prompt(a, rules, 0), S(""));
    CHECK_STR(rule_block(a, &rules[1]), S("<rule name=\"two\">\nNot a default.\n</rule>\n\n"));
    scratch_end(scratch);
}

// Default rules together longer than RULE_DEFAULT_MAX: the later ones are left out, and the
// prompt says how many.
TEST(rule_library_prompt_limit) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    char *big = malloc(RULE_MAX);
    memset(big, 'x', RULE_MAX);
    Rule rules[4];
    for (u32 i = 0; i < 4; i++)
        rules[i] = (Rule){
            .name = S("r"), .title = S("r"), .is_default = true, .text = {big, RULE_MAX - 1000}};
    rules[2].is_default = false;
    Str p = rule_library_prompt(a, rules, 4);
    CHECK(p.len <= RULE_DEFAULT_MAX);
    CHECK(str_find(p, S("1 more default rule was left out")) != STR_NPOS);
    CHECK(str_ends_with(p, S("</user_rules>")));
    rules[2].is_default = true;
    p = rule_library_prompt(a, rules, 4);
    CHECK(p.len <= RULE_DEFAULT_MAX);
    CHECK(str_find(p, S("2 more default rules were left out")) != STR_NPOS);
    // One alone fits whole.
    p = rule_library_prompt(a, rules, 1);
    CHECK(str_find(p, S("left out")) == STR_NPOS);
    free(big);
    scratch_end(scratch);
}

// A file longer than what is read is cut, even when its header leaves the text read shorter
// than RULE_MAX.
TEST(rule_library_list_long_header) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    char *dir = temp_dir(a, "rules-head");
    ByteBuf b = {0};
    array_append(&b, (const u8 *)"---\n", 4);
    for (int i = 0; i < 5000; i++) array_push(&b, '\n');
    array_append(&b, (const u8 *)"---\n", 4);
    while (b.len < RULE_MAX * 2) array_append(&b, (const u8 *)"0123456789abcde\n", 16);
    put_file(a, dir, "head.md", (Str){(const char *)b.items, b.len});
    array_free(&b);
    Rule *rules;
    CHECK_EQ(rule_library_list(dir, a, &rules), 1);
    CHECK(rules[0].text.len < RULE_MAX);
    CHECK(rules[0].cut);
    static const char *const names[] = {"head.md"};
    remove_in(a, dir, names, 1);
    scratch_end(scratch);
}

// The default rules fit when the prompt is RULE_DEFAULT_MAX less the room kept for the line
// that says how many were left out (120 bytes), and not one byte more.
TEST(rule_library_prompt_exact_limit) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Rule tiny = {.name = S("r"), .title = S("r"), .is_default = true, .text = S("x")};
    usize element = strlen("<rule name=\"r\">\nx\n</rule>\n");
    usize frame = rule_library_prompt(a, &tiny, 1).len - element; // head and tail
    usize text = RULE_DEFAULT_MAX - 120 - frame - (element - 1);
    char *big = malloc(text + 1);
    memset(big, 'x', text + 1);
    Rule rule = tiny;
    rule.text = (Str){big, text};
    Str p = rule_library_prompt(a, &rule, 1);
    CHECK_EQ(p.len, RULE_DEFAULT_MAX - 120);
    CHECK(str_find(p, S("left out")) == STR_NPOS);
    rule.text.len++;
    p = rule_library_prompt(a, &rule, 1);
    CHECK(str_find(p, S("1 more default rule was left out")) != STR_NPOS);
    CHECK(p.len < 400);
    free(big);
    scratch_end(scratch);
}
