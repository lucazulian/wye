// User snippets (workspace/user_snippets.c) and tab stops with several cursors.
#include "test.h"

#include "editor/editor.h"
#include "platform/os.h"
#include "text/buffer.h"
#include "workspace/user_snippets.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>

static const UserSnippet *named(const UserSnippets *set, Str name) {
    for (usize i = 0; i < set->items.len; i++)
        if (str_eq(set->items.items[i].name, name)) return &set->items.items[i];
    return NULL;
}

TEST(user_snippets_parse_code_snippets_format) {
    UserSnippets set = {0};
    Str error = {0};
    CHECK(user_snippets_parse(&set,
                              S("// comments and trailing commas are allowed\n{\n"
                                "  \"For loop\": {\n"
                                "    \"prefix\": [\"for\", \"fori\", \"\", 3],\n"
                                "    \"body\": [\"for (${1:i} = 0; $1 < $2; $1++) {\", \"\\t$0\", "
                                "\"}\"],\n"
                                "    \"description\": \"A counting loop\",\n"
                                "    \"scope\": \"c, cpp\",\n"
                                "  },\n"
                                "  \"Log\": { \"prefix\": \"log\", \"body\": \"log($1);\" },\n"
                                "  \"No prefix\": { \"body\": \"x\" },\n"
                                "  \"Empty prefix\": { \"prefix\": \"\", \"body\": \"x\" },\n"
                                "  \"No body\": { \"prefix\": \"nb\" },\n"
                                "  \"Bad body\": { \"prefix\": \"bb\", \"body\": [\"a\", 1] },\n"
                                "  \"Not an object\": \"x\",\n"
                                "}\n"),
                              S(""), &error));
    CHECK_EQ(set.items.len, 2);
    const UserSnippet *loop = named(&set, S("For loop"));
    CHECK(loop != NULL);
    if (loop) {
        CHECK_EQ(loop->prefix_count, 2);
        CHECK_STR(loop->prefixes[0], S("for"));
        CHECK_STR(loop->prefixes[1], S("fori"));
        CHECK_STR(loop->body, S("for (${1:i} = 0; $1 < $2; $1++) {\n\t$0\n}"));
        CHECK_STR(loop->description, S("A counting loop"));
        CHECK_STR(loop->scope, S("c, cpp"));
        CHECK(user_snippet_applies(loop, S("c")));
        CHECK(user_snippet_applies(loop, S("CPP")));
        CHECK(!user_snippet_applies(loop, S("rust")));
        CHECK(!user_snippet_applies(loop, S("")));
    }
    const UserSnippet *log = named(&set, S("Log"));
    CHECK(log && log->prefix_count == 1 && str_eq(log->body, S("log($1);")));
    CHECK(log && !log->description.len && user_snippet_applies(log, S("anything")));
    // A file of one language: its "scope" does not matter.
    CHECK(user_snippets_parse(
        &set, S("{\"x\": {\"prefix\": \"px\", \"body\": \"b\", \"scope\": \"rust\"}}"), S("go"),
        NULL));
    const UserSnippet *x = named(&set, S("x"));
    CHECK(x && user_snippet_applies(x, S("go")) && !user_snippet_applies(x, S("rust")));
    CHECK_EQ(set.items.len, 3);
    user_snippets_free(&set);
}

TEST(user_snippets_parse_refuses_what_is_not_snippets) {
    UserSnippets set = {0};
    Str error = {0};
    CHECK(!user_snippets_parse(&set, S("{\"a\": {\"prefix\": \"a\", \"body\": \"b\""), S(""),
                               &error));
    CHECK(error.len > 0);
    error = (Str){0};
    CHECK(!user_snippets_parse(&set, S("[{\"prefix\": \"a\", \"body\": \"b\"}]"), S(""), &error));
    CHECK(str_find(error, S("object")) != STR_NPOS);
    CHECK(!user_snippets_parse(&set, S(""), S(""), NULL));
    CHECK_EQ(set.items.len, 0);
    CHECK(user_snippets_parse(&set, S("{}"), S(""), NULL));
    CHECK_EQ(set.items.len, 0);
    user_snippets_free(&set);
}

TEST(user_snippets_parse_limits) {
    ByteBuf b = {0};
    array_append(&b, (const u8 *)"{\"s\": {\"prefix\": [", 18);
    for (int i = 0; i < USER_SNIPPETS_MAX_PREFIXES + 5; i++)
        array_append(&b, (const u8 *)"\"p\",", 4);
    array_append(&b, (const u8 *)"\"q\"], \"body\": \"\"}}", 18);
    UserSnippets set = {0};
    CHECK(user_snippets_parse(&set, (Str){(const char *)b.items, b.len}, S(""), NULL));
    CHECK_EQ(set.items.len, 1);
    if (set.items.len) {
        CHECK_EQ(set.items.items[0].prefix_count, USER_SNIPPETS_MAX_PREFIXES);
        CHECK_STR(set.items.items[0].body, S("")); // an empty body is a snippet still
    }
    user_snippets_free(&set);
    array_free(&b);
}

TEST(user_snippets_file_names) {
    Str lang;
    CHECK(user_snippets_file_language(S("c.json"), &lang) && str_eq(lang, S("c")));
    CHECK(user_snippets_file_language(S("python.json"), &lang) && str_eq(lang, S("python")));
    CHECK(user_snippets_file_language(S("snippets.json"), &lang) && lang.len == 0);
    CHECK(user_snippets_file_language(S("mine.code-snippets"), &lang) && lang.len == 0);
    CHECK(!user_snippets_file_language(S(".c.json"), &lang));
    CHECK(!user_snippets_file_language(S("c.json~"), &lang));
    CHECK(!user_snippets_file_language(S("notes.txt"), &lang));
    CHECK(!user_snippets_file_language(S(""), &lang));
    CHECK(!user_snippets_file_language(S("."), &lang));
}

static u32 match(const UserSnippets *set, Str language, Str before, u32 word, UserSnippetMatch *m) {
    return user_snippets_match(set, language, before, word, m, 16);
}

TEST(user_snippets_match_by_prefix) {
    UserSnippets set = {0};
    CHECK(user_snippets_parse(&set,
                              S("{\"loop\": {\"prefix\": [\"for\", \"fori\"], \"body\": \"L\"},"
                                " \"inc\": {\"prefix\": \"#include\", \"body\": \"I\"},"
                                " \"rs\": {\"prefix\": \"fn\", \"body\": \"F\", \"scope\": "
                                "\"rust\"}}"),
                              S(""), NULL));
    UserSnippetMatch m[16];
    // The word typed begins the prefix, letter case aside.
    u32 n = match(&set, S("c"), S("    fo"), 2, m);
    CHECK_EQ(n, 2);
    CHECK(n == 2 && str_eq(m[0].prefix, S("for")) && m[0].replace == 2);
    CHECK(n == 2 && str_eq(m[1].prefix, S("fori")) && m[1].replace == 2);
    CHECK_EQ(match(&set, S("c"), S("x = FOR"), 3, m), 2);
    CHECK_EQ(match(&set, S("c"), S("forx"), 4, m), 0);
    // Inside a longer word nothing matches: "xfo" does not begin "for".
    CHECK_EQ(match(&set, S("c"), S("xfo"), 3, m), 0);
    // Punctuation that begins a prefix is taken along with the word.
    n = match(&set, S("c"), S("#inc"), 3, m);
    CHECK(n == 1 && str_eq(m[0].prefix, S("#include")) && m[0].replace == 4);
    n = match(&set, S("c"), S("#"), 0, m);
    CHECK(n == 1 && m[0].replace == 1);
    // Scope: fn only in Rust.
    CHECK_EQ(match(&set, S("c"), S("f"), 1, m), 2);
    n = match(&set, S("rust"), S("f"), 1, m);
    CHECK(n == 3 && str_eq(m[2].prefix, S("fn")));
    // Nothing typed at the start of a line or after a space: all of them.
    CHECK_EQ(match(&set, S("c"), S(""), 0, m), 3);
    n = match(&set, S("c"), S("  "), 0, m);
    CHECK(n == 3 && m[0].replace == 0);
    CHECK_EQ(match(&set, S("c"), S("x\t"), 0, m), 3);
    // After other punctuation, nothing.
    CHECK_EQ(match(&set, S("c"), S("a."), 0, m), 0);
    // The cap.
    CHECK_EQ(user_snippets_match(&set, S("c"), S(""), 0, m, 2), 2);
    CHECK_EQ(user_snippets_match(&set, S("c"), S(""), 0, m, 0), 0);
    user_snippets_free(&set);
}

TEST(user_snippets_match_edges) {
    UserSnippets set = {0};
    CHECK(user_snippets_parse(&set,
                              S("{\"a\": {\"prefix\": [\"Zap\", \"..x\", \"z1\", \"z2\"], "
                                "\"body\": \"A\"}}"),
                              S(""), NULL));
    UserSnippetMatch m[16];
    // Z and z are the same letter.
    u32 n = match(&set, S("c"), S("zA"), 2, m);
    CHECK(n == 1 && str_eq(m[0].prefix, S("Zap")));
    // The longest end of the text that begins the prefix: "..", not ".".
    n = match(&set, S("c"), S("a.."), 0, m);
    CHECK(n == 1 && m[0].replace == 2);
    // Never more than the room given, even inside one snippet's prefixes.
    UserSnippetMatch two[2];
    CHECK_EQ(user_snippets_match(&set, S("c"), S("z"), 1, two, 2), 2);
    user_snippets_free(&set);
}

TEST(user_snippets_parse_keeps_at_most_the_limit) {
    ByteBuf b = {0};
    array_push(&b, '{');
    for (u32 i = 0; i < USER_SNIPPETS_MAX + 1; i++) {
        char entry[64];
        int len = snprintf(entry, sizeof entry, "%s\"s%u\": {\"prefix\": \"p\", \"body\": \"\"}",
                           i ? "," : "", i);
        array_append(&b, (const u8 *)entry, (usize)len);
    }
    array_push(&b, '}');
    UserSnippets set = {0};
    CHECK(user_snippets_parse(&set, (Str){(const char *)b.items, b.len}, S(""), NULL));
    CHECK_EQ(set.items.len, USER_SNIPPETS_MAX);
    user_snippets_free(&set);
    array_free(&b);
}

TEST(user_snippets_match_long_lines) {
    UserSnippets set = {0};
    CHECK(user_snippets_parse(&set, S("{\"a\": {\"prefix\": \"abc\", \"body\": \"A\"}}"), S(""),
                              NULL));
    char line[400];
    memset(line, ' ', sizeof line);
    memcpy(line + sizeof line - 2, "ab", 2);
    UserSnippetMatch m[4];
    u32 n = user_snippets_match(&set, S("c"), (Str){line, sizeof line}, 2, m, 4);
    CHECK(n == 1 && m[0].replace == 2);
    // A word said to be longer than the text given is the whole text.
    n = user_snippets_match(&set, S("c"), S("ab"), 50, m, 4);
    CHECK(n == 1 && m[0].replace == 2);
    user_snippets_free(&set);
}

static char *make_dir(Arena *a, const char *name) {
    const char *tmp = getenv("TMPDIR");
    char *path =
        str_cstr(a, str_fmt(a, "%s/wye-snippets-%s-XXXXXX", tmp && *tmp ? tmp : "/tmp", name));
    return mkdtemp(path);
}

static void put(Arena *a, const char *dir, const char *name, const char *text) {
    CHECK(os_write_file(str_cstr(a, str_fmt(a, "%s/%s", dir, name)), str_from_cstr(text)));
}

static void drop(Arena *a, const char *dir, const char *name) {
    os_remove_file(str_cstr(a, str_fmt(a, "%s/%s", dir, name)));
}

TEST(user_snippets_load_folders) {
    Arena *a = arena_new(0);
    char *mine = make_dir(a, "mine"), *project = make_dir(a, "project");
    CHECK(mine && project);
    if (!mine || !project) {
        arena_free(a);
        return;
    }
    put(a, mine, "c.json", "{\"c1\": {\"prefix\": \"cc\", \"body\": \"C\"}}");
    put(a, mine, "snippets.json",
        "{\"g\": {\"prefix\": \"gg\", \"body\": \"G\", \"scope\": \"c\"}}");
    put(a, mine, "all.code-snippets", "{\"all\": {\"prefix\": \"aa\", \"body\": \"A\"}}");
    put(a, mine, "notes.txt", "not snippets");
    char *folder = str_cstr(a, str_fmt(a, "%s/folder.json", mine));
    CHECK(os_make_dir(folder)); // a folder is not a file of snippets
    put(a, project, "c.json", "{\"p\": {\"prefix\": \"pp\", \"body\": \"P\"}}");
    const char *dirs[] = {mine, project, NULL};
    UserSnippets set = {0};
    user_snippets_load(&set, dirs, 3);
    CHECK_EQ(set.failed, 0);
    CHECK_EQ(set.items.len, 4);
    // Sorted by file name in each folder, the person's folder first.
    if (set.items.len == 4) {
        CHECK_STR(set.items.items[0].name, S("all"));
        CHECK_STR(set.items.items[1].name, S("c1"));
        CHECK_STR(set.items.items[2].name, S("g"));
        CHECK_STR(set.items.items[3].name, S("p"));
        CHECK(user_snippet_applies(&set.items.items[1], S("c")));
        CHECK(!user_snippet_applies(&set.items.items[1], S("rust")));
        CHECK(user_snippet_applies(&set.items.items[0], S("rust")));
    }
    u64 stamp = set.stamp;
    CHECK_EQ(stamp, user_snippets_stamp(dirs, 3));
    // A change in the person's folder counts too.
    put(a, mine, "all.code-snippets", "{\"all\": {\"prefix\": \"aa\", \"body\": \"AA\"}}");
    CHECK(user_snippets_stamp(dirs, 3) != stamp);
    stamp = user_snippets_stamp(dirs, 3);
    // Changing a file changes the stamp, and so does a new file.
    put(a, project, "c.json", "{\"p\": {\"prefix\": \"pp\", \"body\": \"PP\"}, \"q\": {}}");
    u64 changed = user_snippets_stamp(dirs, 3);
    CHECK(changed != stamp);
    put(a, project, "rust.json", "{oops");
    CHECK(user_snippets_stamp(dirs, 3) != changed);
    // A file that does not parse is reported, the rest still read.
    user_snippets_load(&set, dirs, 3);
    CHECK_EQ(set.failed, 1);
    CHECK(str_find(set.error, S("rust.json")) != STR_NPOS);
    CHECK_EQ(set.items.len, 4);
    // Removing files changes it back; nothing in the folders gives an empty set.
    drop(a, project, "rust.json");
    put(a, project, "big.json", "");
    CHECK(user_snippets_stamp(dirs, 3) != stamp);
    user_snippets_load(&set, dirs, 3);
    CHECK_EQ(set.failed, 1); // an empty file is not an object
    const char *names[] = {"c.json", "snippets.json", "all.code-snippets", "notes.txt"};
    for (usize i = 0; i < ARRAY_LEN(names); i++) drop(a, mine, names[i]);
    drop(a, project, "c.json");
    drop(a, project, "big.json");
    user_snippets_load(&set, dirs, 3);
    CHECK_EQ(set.items.len, 0);
    CHECK_EQ(set.failed, 0);
    CHECK_EQ(set.stamp, user_snippets_stamp(dirs, 2) + 1);
    // A file of exactly the largest size is read; one byte more and it is not.
    {
        usize size = USER_SNIPPETS_MAX_FILE;
        char *big = calloc(size + 1, 1);
        memset(big, ' ', size + 1);
        const char *json = "{\"b\": {\"prefix\": \"bb\", \"body\": \"B\"}}";
        memcpy(big, json, strlen(json)); // the rest is spaces
        CHECK(os_write_file(str_cstr(a, str_fmt(a, "%s/big.json", project)), (Str){big, size}));
        user_snippets_load(&set, dirs, 3);
        CHECK(set.failed == 0 && set.items.len == 1);
        CHECK(os_write_file(str_cstr(a, str_fmt(a, "%s/big.json", project)), (Str){big, size + 1}));
        user_snippets_load(&set, dirs, 3);
        CHECK(set.failed == 1 && set.items.len == 0);
        free(big);
        drop(a, project, "big.json");
    }
    // A file that cannot be read, alone: reported all the same.
    put(a, project, "go.json", "{}");
    char *locked = str_cstr(a, str_fmt(a, "%s/go.json", project));
    chmod(locked, 0);
    if (access(locked, R_OK) != 0) { // not when the tests run as root
        user_snippets_load(&set, dirs, 3);
        CHECK_EQ(set.failed, 1);
        CHECK(str_find(set.error, S("go.json: cannot be read")) != STR_NPOS);
    }
    chmod(locked, 0644);
    drop(a, project, "go.json");
    rmdir(folder);
    rmdir(mine);
    rmdir(project);
    user_snippets_free(&set);
    arena_free(a);
}

static Str all_text(Buffer *b, Arena *a) {
    return rope_to_str(buf_text(b), a);
}

TEST(editor_snippet_stops_with_several_cursors) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("fo\nfo\nfo\n"));
    Editor *ed = editor_new(b);
    editor_set_cursor(ed, 2);
    editor_add_selection(ed, 5, 5);
    editor_add_selection(ed, 8, 8);
    CHECK_EQ(editor_sel_count(ed), 3);
    Snippet s = editor_expand_snippet(ed, a, S("for (${1:i}; $2) {$0}"));
    editor_complete(ed, 2, 0, &s);
    CHECK_STR(all_text(b, a), S("for (i; ) {}\nfor (i; ) {}\nfor (i; ) {}\n"));
    // The first stop is selected in every copy: typing fills all three.
    CHECK_EQ(editor_sel_count(ed), 3);
    for (u32 i = 0; i < editor_sel_count(ed); i++) {
        SelRange r = editor_sel(ed, i);
        CHECK_STR(editor_text(ed, a, r.start, r.end), S("i"));
    }
    editor_type(ed, S("k"));
    CHECK_STR(all_text(b, a), S("for (k; ) {}\nfor (k; ) {}\nfor (k; ) {}\n"));
    CHECK(editor_snippet_next(ed, false));
    editor_type(ed, S("n"));
    CHECK_STR(all_text(b, a), S("for (k; n) {}\nfor (k; n) {}\nfor (k; n) {}\n"));
    // Back to the first stop, in every copy.
    CHECK(editor_snippet_next(ed, true));
    CHECK_EQ(editor_sel_count(ed), 3);
    for (u32 i = 0; i < editor_sel_count(ed); i++) {
        SelRange r = editor_sel(ed, i);
        CHECK_STR(editor_text(ed, a, r.start, r.end), S("k"));
    }
    CHECK(editor_snippet_next(ed, false));
    // The last stop: the cursors end inside the braces and the snippet is done.
    CHECK(editor_snippet_next(ed, false));
    CHECK_EQ(editor_sel_count(ed), 3);
    editor_type(ed, S("x"));
    CHECK_STR(all_text(b, a), S("for (k; n) {x}\nfor (k; n) {x}\nfor (k; n) {x}\n"));
    CHECK(!editor_snippet_next(ed, false));
    editor_free(ed);
    buf_free(b);
    arena_free(a);
}

TEST(editor_snippet_first_copy_is_primary) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("a\nb\nc\n"));
    Editor *ed = editor_new(b);
    editor_set_cursor(ed, 5);
    editor_add_selection(ed, 1, 1);
    editor_add_selection(ed, 3, 3);
    Snippet s = editor_expand_snippet(ed, a, S("[${1:x}]$0"));
    editor_complete(ed, 0, 0, &s);
    CHECK_STR(all_text(b, a), S("a[x]\nb[x]\nc[x]\n"));
    // The placeholders in the order of the text, the first one primary.
    CHECK_EQ(editor_sel_count(ed), 3);
    CHECK_EQ(editor_primary(ed).start, 2);
    for (u32 i = 0; i < editor_sel_count(ed); i++) CHECK_EQ(editor_sel(ed, i).start, 2 + i * 5);
    editor_free(ed);
    buf_free(b);
    arena_free(a);
}

TEST(editor_snippet_completion_replaces_the_one_being_filled) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("\n"));
    Editor *ed = editor_new(b);
    Snippet s = editor_expand_snippet(ed, a, S("f(${1:a}, ${2:b})"));
    editor_complete(ed, 0, 0, &s);
    // Inside the first stop, another snippet completes: its stops are the ones Tab visits.
    Snippet inner = editor_expand_snippet(ed, a, S("g(${1:c})"));
    editor_complete(ed, 0, 0, &inner);
    CHECK_STR(all_text(b, a), S("f(g(c), b)\n"));
    editor_type(ed, S("1"));
    CHECK_STR(all_text(b, a), S("f(g(1), b)\n"));
    CHECK(editor_snippet_next(ed, false));
    CHECK(!editor_snippet_next(ed, false));
    // A completion that is plain text, without stops, ends a snippet too.
    editor_complete(ed, 0, 0, &s);
    Snippet word = {.text = S("w")};
    editor_complete(ed, 0, 0, &word);
    CHECK(!editor_snippet_next(ed, false));
    editor_free(ed);
    buf_free(b);
    arena_free(a);
}

TEST(editor_snippet_repeated_stop_with_several_cursors) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("a\nb\n"));
    Editor *ed = editor_new(b);
    editor_set_cursor(ed, 1);
    editor_add_selection(ed, 3, 3);
    Snippet s = editor_expand_snippet(ed, a, S("($1|$1)"));
    editor_complete(ed, 0, 0, &s);
    CHECK_STR(all_text(b, a), S("a(|)\nb(|)\n"));
    // Two places in each copy.
    CHECK_EQ(editor_sel_count(ed), 4);
    editor_type(ed, S("z"));
    CHECK_STR(all_text(b, a), S("a(z|z)\nb(z|z)\n"));
    // Undo takes the typing, then the completion, at once at both cursors.
    editor_undo(ed);
    editor_undo(ed);
    CHECK_STR(all_text(b, a), S("a\nb\n"));
    editor_free(ed);
    buf_free(b);
    arena_free(a);
}
