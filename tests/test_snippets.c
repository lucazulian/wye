// User snippets (workspace/user_snippets.c) and tab stops with several cursors.
#include "test.h"

#include "base/rng.h"

#include "editor/editor.h"
#include "platform/os.h"
#include "text/buffer.h"
#include "workspace/user_snippets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
    return test_temp_dir(path);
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
    Snippet s = editor_expand_snippet(ed, a, S("for (${1:i}; $2) {$0}"), NULL);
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
    Snippet s = editor_expand_snippet(ed, a, S("[${1:x}]$0"), NULL);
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
    Snippet s = editor_expand_snippet(ed, a, S("f(${1:a}, ${2:b})"), NULL);
    editor_complete(ed, 0, 0, &s);
    // Inside the first stop, another snippet completes: its stops are the ones Tab visits.
    Snippet inner = editor_expand_snippet(ed, a, S("g(${1:c})"), NULL);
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
    Snippet s = editor_expand_snippet(ed, a, S("($1|$1)"), NULL);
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

// 2026-03-07 08:05:09 UTC, a Saturday; shown at UTC+1.
static SnippetContext test_context(void) {
    SnippetContext c = {0};
    c.file_path = S("/home/me/proj/src/main.test.c");
    c.relative_path = S("src/main.test.c");
    c.workspace_folder = S("/home/me/proj");
    c.clipboard = S("pasted");
    c.line_comment = S("//");
    c.block_comment_start = S("/*");
    c.block_comment_end = S("*/");
    c.time = 1772870709;
    c.utc_offset = 3600;
    c.random = 42;
    c.line_index = 6;
    c.cursor_index = 1;
    return c;
}

static Str expand(Arena *a, const char *source, const SnippetContext *c) {
    return snippet_parse(a, str_from_cstr(source), S("  "), S("\t"), c).text;
}

TEST(snippet_variables) {
    Arena *a = arena_new(0);
    SnippetContext c = test_context();
    CHECK_STR(expand(a, "$TM_FILENAME ${TM_FILENAME_BASE} $TM_DIRECTORY", &c),
              S("main.test.c main.test /home/me/proj/src"));
    CHECK_STR(expand(a, "$TM_FILEPATH|$RELATIVE_FILEPATH", &c),
              S("/home/me/proj/src/main.test.c|src/main.test.c"));
    CHECK_STR(expand(a, "$WORKSPACE_NAME $WORKSPACE_FOLDER $CLIPBOARD", &c),
              S("proj /home/me/proj pasted"));
    CHECK_STR(expand(a, "$TM_LINE_INDEX $TM_LINE_NUMBER $CURSOR_INDEX $CURSOR_NUMBER", &c),
              S("6 7 1 2"));
    CHECK_STR(expand(a, "$LINE_COMMENT $BLOCK_COMMENT_START x $BLOCK_COMMENT_END", &c),
              S("// /* x */"));
    CHECK_STR(expand(a,
                     "$CURRENT_YEAR-$CURRENT_MONTH-$CURRENT_DATE $CURRENT_HOUR:"
                     "$CURRENT_MINUTE:$CURRENT_SECOND",
                     &c),
              S("2026-03-07 09:05:09"));
    CHECK_STR(expand(a,
                     "$CURRENT_YEAR_SHORT $CURRENT_MONTH_NAME $CURRENT_MONTH_NAME_SHORT "
                     "$CURRENT_DAY_NAME $CURRENT_DAY_NAME_SHORT",
                     &c),
              S("26 March Mar Saturday Sat"));
    CHECK_STR(expand(a, "$CURRENT_SECONDS_UNIX $CURRENT_TIMEZONE_OFFSET", &c),
              S("1772870709 +01:00"));
    c.utc_offset = -(9 * 3600 + 30 * 60); // the day before, west of UTC
    CHECK_STR(expand(a, "$CURRENT_DATE $CURRENT_HOUR:$CURRENT_MINUTE $CURRENT_TIMEZONE_OFFSET", &c),
              S("06 22:35 -09:30"));
    c.utc_offset = 0;
    // An empty value, an unknown name, or no context: the default, or nothing.
    CHECK_STR(expand(a, "[${TM_SELECTED_TEXT:none}] [$TM_SELECTED_TEXT] [${NOPE:x}] [$NOPE]", &c),
              S("[none] [] [x] []"));
    CHECK_STR(expand(a, "[${TM_FILENAME:x}] [$TM_FILENAME]", NULL), S("[x] []"));
    // A value with a default that holds a tab stop: the stop goes with the default.
    Snippet sn = snippet_parse(a, S("${CLIPBOARD:${1:a}}$2"), S(""), S("\t"), &c);
    CHECK_STR(sn.text, S("pasted"));
    CHECK_EQ(sn.count, 2); // $2 and the end
    // A value of several lines takes the snippet's indentation; its tabs stay tabs.
    c.clipboard = S("one\n\ttwo");
    CHECK_STR(expand(a, "x $CLIPBOARD", &c), S("x one\n  \ttwo"));
    // Random values differ at each use, and follow the seed.
    Str r = expand(a, "$RANDOM $RANDOM $RANDOM_HEX $UUID", &c);
    CHECK_EQ(r.len, 6 + 1 + 6 + 1 + 6 + 1 + 36);
    CHECK(!str_eq(str_sub(r, 0, 6), str_sub(r, 7, 13)));
    CHECK_STR(expand(a, "$RANDOM $RANDOM $RANDOM_HEX $UUID", &c), r);
    Str uuid = str_sub(r, r.len - 36, r.len);
    CHECK(uuid.ptr[8] == '-' && uuid.ptr[13] == '-' && uuid.ptr[14] == '4' && uuid.ptr[18] == '-' &&
          strchr("89ab", uuid.ptr[19]) && uuid.ptr[23] == '-');
    arena_free(a);
}

TEST(snippet_variable_from_the_editor) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("  int value = 1;\nnext"));
    Editor *ed = editor_new(b);
    SnippetContext c = test_context();
    editor_select(ed, 6, 11);
    Snippet sn = editor_expand_snippet(
        ed, a, S("[$TM_SELECTED_TEXT|$TM_CURRENT_WORD|$TM_CURRENT_LINE|$TM_LINE_NUMBER]"), &c);
    CHECK_STR(sn.text, S("[value|value|  int value = 1;|1]"));
    editor_set_cursor(ed, 13); // on "=": no word
    sn = editor_expand_snippet(ed, a, S("[${TM_CURRENT_WORD:w}|${TM_SELECTED_TEXT:s}]"), &c);
    CHECK_STR(sn.text, S("[w|s]"));
    editor_free(ed);
    buf_free(b);
    arena_free(a);
}

TEST(snippet_transformations) {
    Arena *a = arena_new(0);
    CHECK_STR(snippet_transform(a, S("main.test.c"), S("(.*)\\..+$"), S("$1"), S("")),
              S("main.test"));
    CHECK_STR(snippet_transform(a, S("a-b-c"), S("-"), S("_"), S("")), S("a_b-c"));
    CHECK_STR(snippet_transform(a, S("a-b-c"), S("-"), S("_"), S("g")), S("a_b_c"));
    CHECK_STR(snippet_transform(a, S("ABC"), S("b"), S("x"), S("i")), S("AxC"));
    CHECK_STR(snippet_transform(a, S("ABC"), S("b"), S("x"), S("")), S("ABC")); // no match
    CHECK_STR(snippet_transform(a, S("abc"), S("("), S("x"), S("")), S("abc")); // no regex
    CHECK_STR(snippet_transform(a, S("ab"), S("x*"), S("-"), S("g")), S("-a-b-"));
    CHECK_STR(snippet_transform(a, S("h\xc3\xa9llo world"), S("(\\w+) (\\w+)"),
                                S("${2:/upcase} ${1:/capitalize}"), S("")),
              S("h\xc3\xa9WORLD Llo")); // \w is ASCII: é splits the word
    CHECK_STR(snippet_transform(a, S("hello world"), S("(\\w+) (\\w+)"),
                                S("${2:/upcase} ${1:/capitalize} ${1:/downcase}"), S("")),
              S("WORLD Hello hello"));
    CHECK_STR(snippet_transform(a, S("my_var-name x"), S(".*"), S("${0:/camelcase}"), S("")),
              S("myVarNameX"));
    CHECK_STR(snippet_transform(a, S("my_var-name"), S(".*"), S("${0:/pascalcase}"), S("")),
              S("MyVarName"));
    CHECK_STR(snippet_transform(a, S("--"), S(".*"), S("${0:/pascalcase}"), S("")), S("--"));
    // Conditions on a group.
    CHECK_STR(snippet_transform(a, S("ab"), S("(a)(x)?"), S("${1:+yes}${2:+no}"), S("")),
              S("yesb"));
    CHECK_STR(
        snippet_transform(a, S("ab"), S("(a)(x)?"), S("${2:-none}|${2:other}|${1:-n}"), S("")),
        S("none|other|ab"));
    CHECK_STR(snippet_transform(a, S("a"), S("(a)(x)?"), S("${1:?one:two}${2:?one:two}"), S("")),
              S("onetwo"));
    // Escapes and literal dollars; a group past the last is empty.
    CHECK_STR(snippet_transform(a, S("a"), S("(a)"), S("\\$1 $ $x ${ $9 \\\\ $1"), S("")),
              S("$1 $ $x ${  \\ a"));
    arena_free(a);
}

TEST(snippet_transform_in_snippets) {
    Arena *a = arena_new(0);
    SnippetContext c = test_context();
    // A variable's value, transformed; "\/" is a slash.
    CHECK_STR(expand(a, "${TM_FILENAME/(.*)\\..+$/${1:/upcase}/}", &c), S("MAIN.TEST"));
    CHECK_STR(expand(a, "${RELATIVE_FILEPATH/\\//./g}", &c), S("src.main.test.c"));
    CHECK_STR(expand(a, "${NOPE/^$/empty/}", &c), S("empty"));
    // A stop's transformation is written from its placeholder, and moves what comes after it.
    Snippet sn =
        snippet_parse(a, S("${1:my_name}: ${1/(.*)/${1:/upcase}/} = $2;"), S(""), S("\t"), &c);
    CHECK_STR(sn.text, S("my_name: MY_NAME = ;"));
    CHECK_EQ(sn.mirror_count, 1);
    CHECK_EQ(sn.mirrors[0].start, 9);
    CHECK_EQ(sn.mirrors[0].end, 16);
    CHECK_EQ(sn.stops[1].number, 2);
    CHECK_EQ(sn.stops[1].start, 19);
    // Before its stop, inside another stop, and next to a stop.
    sn = snippet_parse(a, S("${1/a/b/}|${2:x${1/a/c/}}|${1:a}$3"), S(""), S("\t"), &c);
    CHECK_STR(sn.text, S("b|xc|a"));
    CHECK_EQ(sn.stops[0].number, 1);
    CHECK_EQ(sn.stops[0].start, 5);
    CHECK_EQ(sn.stops[1].number, 2);
    CHECK_EQ(sn.stops[1].start, 2);
    CHECK_EQ(sn.stops[1].end, 4);
    CHECK_EQ(sn.stops[2].number, 3);
    CHECK_EQ(sn.stops[2].start, 6);
    // A transformation that does not close is text.
    CHECK_STR(expand(a, "${1/a/b", &c), S("${1/a/b"));
    arena_free(a);
}

TEST(editor_snippet_mirrors_follow_their_stop) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("x\nx\n"));
    Editor *ed = editor_new(b);
    editor_set_cursor(ed, 1);
    editor_add_selection(ed, 3, 3);
    Snippet sn = editor_expand_snippet(
        ed, a, S("${1:name} ${1/(.*)/${1:/upcase}/}${2:}.${1/(.*)/[$1]/}"), NULL);
    editor_complete(ed, 1, 0, &sn);
    CHECK_STR(all_text(b, a), S("name NAME.[name]\nname NAME.[name]\n"));
    editor_type(ed, S("id"));
    CHECK_STR(all_text(b, a), S("id NAME.[name]\nid NAME.[name]\n"));
    // Leaving the stop writes the mirrors again, in every copy.
    CHECK(editor_snippet_next(ed, false));
    CHECK_STR(all_text(b, a), S("id ID.[id]\nid ID.[id]\n"));
    editor_type(ed, S("Z"));
    CHECK_STR(all_text(b, a), S("id IDZ.[id]\nid IDZ.[id]\n"));
    // Back to stop 1, edited again: written again when it is left.
    CHECK(editor_snippet_next(ed, true));
    editor_type(ed, S("ok"));
    CHECK(editor_snippet_next(ed, false));
    CHECK_STR(all_text(b, a), S("ok OKZ.[ok]\nok OKZ.[ok]\n"));
    editor_free(ed);
    buf_free(b);
    arena_free(a);
}

TEST(editor_snippet_one_mirror_and_its_end) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S(""));
    Editor *ed = editor_new(b);
    Snippet sn = editor_expand_snippet(ed, a, S("${1:a}=${1/(.*)/<$1>/}"), NULL);
    editor_complete(ed, 0, 0, &sn);
    editor_type(ed, S("k"));
    CHECK(editor_snippet_next(ed, false));
    CHECK_STR(all_text(b, a), S("k=<k>"));
    // Once the snippet is over, its mirrors are gone: a later snippet's stop 1 leaves them.
    editor_snippet_end(ed);
    editor_move(ed, MOVE_DOC_END, false);
    sn = editor_expand_snippet(ed, a, S(" ${1:x}$2"), NULL);
    editor_complete(ed, 0, 0, &sn);
    editor_type(ed, S("y"));
    CHECK(editor_snippet_next(ed, false));
    CHECK_STR(all_text(b, a), S("k=<k> y"));
    editor_free(ed);
    buf_free(b);
    arena_free(a);
}

TEST(editor_snippet_cursor_index) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("a\nb\n"));
    Editor *ed = editor_new(b);
    SnippetContext c = test_context();
    editor_set_cursor(ed, 0);
    editor_add_selection(ed, 2, 2); // the primary cursor is the second
    Snippet sn = editor_expand_snippet(ed, a, S("$CURSOR_INDEX $CURSOR_NUMBER"), &c);
    CHECK_STR(sn.text, S("1 2"));
    editor_free(ed);
    buf_free(b);
    arena_free(a);
}

// A transformation of copies in buffers of their exact size, so that a read past the end of
// the value or of the format is seen.
static Str transform_exact(Arena *a, Str value, const char *regex, const char *format,
                           const char *options) {
    char *v = malloc(value.len ? value.len : 1), *f = malloc(strlen(format) + 1);
    memcpy(v, value.ptr, value.len);
    memcpy(f, format, strlen(format));
    Str out = snippet_transform(a, (Str){v, value.len}, str_from_cstr(regex),
                                (Str){f, strlen(format)}, str_from_cstr(options));
    free(v);
    free(f);
    return out;
}

TEST(snippet_format_edges) {
    Arena *a = arena_new(0);
    // What is not a reference stays as written, to the very end of the format.
    CHECK_STR(transform_exact(a, S("a"), "(a)", "${1x}", ""), S("${1x}"));
    CHECK_STR(transform_exact(a, S("a"), "(a)", "x\\", ""), S("x\\"));
    CHECK_STR(transform_exact(a, S("a"), "(a)", "x$", ""), S("x$"));
    CHECK_STR(transform_exact(a, S("a"), "(a)", "x${", ""), S("x${"));
    CHECK_STR(transform_exact(a, S("a"), "(a)", "x${1", ""), S("x${1"));
    CHECK_STR(transform_exact(a, S("a"), "(a)", "x${1:", ""), S("xa"));
    CHECK_STR(transform_exact(a, S("a"), "(a)", "x${1:/upcase", ""), S("xA"));
    CHECK_STR(transform_exact(a, S("a"), "(a)", "x${1:+y", ""), S("xy"));
    CHECK_STR(transform_exact(a, S("a"), "(a)", "x${1:+y\\", ""), S("xy\\"));
    CHECK_STR(transform_exact(a, S("a"), "(a)", "${1:+y\\}z}!", ""), S("y}z!"));
    CHECK_STR(transform_exact(a, S("a"), "(a)", "${1:?y:n\\}}!", ""), S("y!"));
    CHECK_STR(transform_exact(a, S("a"), "(x)?a", "${1:?y:n\\}}!", ""), S("n}!"));
    CHECK_STR(transform_exact(a, S("a"), "(a)", "${1:/nonsense}", ""), S("a"));
    // References of several digits; a group the pattern does not have, or that did not take
    // part, is empty.
    CHECK_STR(transform_exact(a, S("abcdefghijk"), "(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)(k)",
                              "$9|${9}|$10|${10}|$1000000", ""),
              S("i|i|||"));
    CHECK_STR(transform_exact(a, S("a"), "(a)|(b)", "[$2][${2}][${2:/upcase}][$3]", ""),
              S("[][][][]"));
    // An empty match moves on by a whole character.
    CHECK_STR(transform_exact(a, S("\xc3\xa9"), "x*", "-", "g"), S("-\xc3\xa9-"));
    // Case changes and joined words, at the edges of each range of letters and digits.
    CHECK_STR(transform_exact(a, S("\xc3\xa9t\xc3\xa9"), ".*", "${0:/upcase}", ""),
              S("\xc3\x89T\xc3\x89"));
    CHECK_STR(transform_exact(a, S("ab\xc3"), ".*", "${0:/upcase}", ""), S("AB\xef\xbf\xbd"));
    CHECK_STR(transform_exact(a, S("Zed_apple 0x9 @b[c`d{e/f:g"), ".*", "${0:/camelcase}", ""),
              S("zedApple0x9BCDEFG"));
    CHECK_STR(transform_exact(a, S("zed_Apple 9z"), ".*", "${0:/pascalcase}", ""), S("ZedApple9z"));
    CHECK_STR(transform_exact(a, S("AZ az 09"), ".*", "${0:/camelcase}", ""), S("aZAz09"));
    arena_free(a);
}

TEST(snippet_variables_at_the_edges) {
    Arena *a = arena_new(0);
    SnippetContext c = test_context();
    // Names without a folder, a dot first, a dot last; the root's folder.
    char *bare = malloc(1);
    bare[0] = 'x';
    c.file_path = (Str){bare, 1};
    CHECK_STR(expand(a, "[$TM_FILENAME][$TM_FILENAME_BASE][$TM_DIRECTORY]", &c), S("[x][x][]"));
    free(bare);
    c.file_path = S("/x");
    CHECK_STR(expand(a, "[$TM_FILENAME][$TM_DIRECTORY]", &c), S("[x][/]"));
    c.file_path = S("/p/.bashrc");
    CHECK_STR(expand(a, "$TM_FILENAME_BASE", &c), S(".bashrc"));
    c.file_path = S("/p/a.");
    CHECK_STR(expand(a, "$TM_FILENAME_BASE", &c), S("a"));
    c.file_path = S("");
    CHECK_STR(expand(a, "[$TM_DIRECTORY][${TM_FILENAME:none}]", &c), S("[][none]"));
    // A variable Wye does not know gives its default.
    CHECK_STR(expand(a, "[$NOPE][${NOPE:d}][${CURRENT_NOPE:d}]", &c), S("[][d][d]"));
    // Offsets west of UTC, and of half an hour.
    c.utc_offset = -(5 * 3600 + 1800);
    CHECK_STR(expand(a, "$CURRENT_TIMEZONE_OFFSET", &c), S("-05:30"));
    c.utc_offset = 3600 + 59 * 60;
    CHECK_STR(expand(a, "$CURRENT_TIMEZONE_OFFSET", &c), S("+01:59"));
    // A value longer than a snippet may be stops at the limit.
    usize big = KB(64) + 10;
    char *text = malloc(big);
    memset(text, 'x', big);
    c.selected_text = (Str){text, big};
    CHECK_EQ(expand(a, "$TM_SELECTED_TEXT", &c).len, KB(64));
    free(text);
    arena_free(a);
}

TEST(snippet_random_values) {
    Arena *a = arena_new(0);
    SnippetContext c = test_context();
    // Drawn from the context's seed, in order: the same seed gives the same values.
    Rng r = rng_seed(c.random);
    u64 n1 = rng_next(&r), n2 = rng_next(&r), hi = rng_next(&r), lo = rng_next(&r);
    hi = (hi & ~0xF000ull) | 0x4000ull;
    lo = (lo & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull;
    Str want =
        str_fmt(a, "%06u %06x %08x-%04x-%04x-%04x-%012llx", (u32)(n1 % 1000000),
                (u32)(n2 & 0xFFFFFF), (u32)(hi >> 32), (u32)(hi >> 16) & 0xFFFF, (u32)hi & 0xFFFF,
                (u32)(lo >> 48), (unsigned long long)(lo & 0xFFFFFFFFFFFFull));
    CHECK_STR(expand(a, "$RANDOM $RANDOM_HEX $UUID", &c), want);
    c.random = 43;
    CHECK(!str_eq(expand(a, "$RANDOM $RANDOM_HEX $UUID", &c), want));
    // Whatever the seed: six digits, six hexadecimal digits, a version 4 UUID.
    for (u64 seed = 0; seed < 200; seed++) {
        c.random = seed;
        Str s = expand(a, "$RANDOM $RANDOM_HEX $UUID", &c);
        CHECK_EQ(s.len, 6 + 1 + 6 + 1 + 36);
        CHECK(s.len == 50 && s.ptr[14 + 14] == '4' && strchr("89ab", s.ptr[14 + 19]));
    }
    arena_free(a);
}

TEST(snippet_mirrors_move_the_stops_around_them) {
    Arena *a = arena_new(0);
    SnippetContext c = test_context();
    // After a placeholder: it keeps its end, the stop after moves.
    Snippet sn = snippet_parse(a, S("${1:a}${1/a/XY/}${2:c}"), S(""), S("\t"), &c);
    CHECK_STR(sn.text, S("aXYc"));
    CHECK(sn.count == 3 && sn.stops[0].start == 0 && sn.stops[0].end == 1);
    CHECK(sn.stops[1].start == 3 && sn.stops[1].end == 4);
    CHECK(sn.mirror_count == 1 && sn.mirrors[0].start == 1 && sn.mirrors[0].end == 3);
    // Inside a placeholder, which grows; at its end, which grows too.
    sn = snippet_parse(a, S("${2:x${1/a/Y/}z}${1:a}"), S(""), S("\t"), &c);
    CHECK_STR(sn.text, S("xYza"));
    CHECK(sn.stops[0].start == 3 && sn.stops[0].end == 4); // stop 1
    CHECK(sn.stops[1].start == 0 && sn.stops[1].end == 3); // stop 2
    sn = snippet_parse(a, S("${2:x${1/a/Y/}}${1:a}"), S(""), S("\t"), &c);
    CHECK_STR(sn.text, S("xYa"));
    CHECK(sn.stops[1].start == 0 && sn.stops[1].end == 2);
    // At the start, before the placeholder it follows; after an empty stop, which stays.
    sn = snippet_parse(a, S("${1/a/Y/}${1:a}"), S(""), S("\t"), &c);
    CHECK_STR(sn.text, S("Ya"));
    CHECK(sn.stops[0].start == 1 && sn.stops[0].end == 2);
    sn = snippet_parse(a, S("${2}${1/a/Y/}${1:a}"), S(""), S("\t"), &c);
    CHECK_STR(sn.text, S("Ya"));
    CHECK(sn.stops[0].start == 1 && sn.stops[1].start == 0 && sn.stops[1].end == 0);
    // Two mirrors side by side.
    sn = snippet_parse(a, S("${1/a/P/}${1/a/Q/}${1:a}"), S(""), S("\t"), &c);
    CHECK_STR(sn.text, S("PQa"));
    CHECK(sn.mirror_count == 2 && sn.mirrors[0].start == 0 && sn.mirrors[0].end == 1);
    CHECK(sn.mirrors[1].start == 1 && sn.mirrors[1].end == 2);
    // A repeat shows the first placeholder that has text.
    CHECK_STR(expand(a, "$1 ${1:x} $1", &c), S(" x x"));
    // The default of a variable that has a value goes, with a mirror in it.
    CHECK_STR(expand(a, "${TM_FILENAME:${1/a/b/}}${1:a}", &c), S("main.test.ca"));
    // "\." in a regular expression stays an escape; a NUL in it is a character.
    CHECK_STR(expand(a, "${TM_FILENAME/\\./_/}", &c), S("main_test.c"));
    CHECK_STR(snippet_parse(a, S("${TM_FILENAME/m\0/x/}"), S(""), S("\t"), &c).text,
              S("main.test.c"));
    arena_free(a);
}

// "$CURRENT_YEAR-$CURRENT_MONTH-$CURRENT_DATE $CURRENT_HOUR:$CURRENT_MINUTE:$CURRENT_SECOND" at
// a time, in UTC.
static Str date_at(Arena *a, i64 time) {
    SnippetContext c = test_context();
    c.time = time;
    c.utc_offset = 0;
    return expand(a,
                  "$CURRENT_YEAR-$CURRENT_MONTH-$CURRENT_DATE $CURRENT_HOUR:$CURRENT_MINUTE:"
                  "$CURRENT_SECOND",
                  &c);
}

TEST(snippet_dates_across_the_calendar) {
    Arena *a = arena_new(0);
    // Leap days, and the days around them, of years divisible by 4, 100 and 400.
    CHECK_STR(date_at(a, 951696000), S("2000-02-28 00:00:00"));
    CHECK_STR(date_at(a, 951782400), S("2000-02-29 00:00:00"));
    CHECK_STR(date_at(a, 951868800), S("2000-03-01 00:00:00"));
    CHECK_STR(date_at(a, 1078012800), S("2004-02-29 00:00:00"));
    CHECK_STR(date_at(a, 1078099200), S("2004-03-01 00:00:00"));
    CHECK_STR(date_at(a, 4107456000), S("2100-02-28 00:00:00"));
    CHECK_STR(date_at(a, 4107542400), S("2100-03-01 00:00:00"));
    // The first day of a month that follows one of 30 days.
    CHECK_STR(date_at(a, 1782864000), S("2026-07-01 00:00:00"));
    CHECK_STR(date_at(a, 1796083200), S("2026-12-01 00:00:00"));
    // Before 1970: the last second, hour and day of 1969.
    CHECK_STR(date_at(a, -1), S("1969-12-31 23:59:59"));
    CHECK_STR(date_at(a, -3600), S("1969-12-31 23:00:00"));
    CHECK_STR(date_at(a, -86400), S("1969-12-31 00:00:00"));
    CHECK_STR(date_at(a, 0), S("1970-01-01 00:00:00"));
    // Around the year 0 and 400 years before it, both leap years.
    CHECK_STR(date_at(a, -62162121600), S("0-02-29 00:00:00"));
    CHECK_STR(date_at(a, -62162035200), S("0-03-01 00:00:00"));
    CHECK_STR(date_at(a, -74784902400), S("-400-02-29 00:00:00"));
    CHECK_STR(date_at(a, -74784816000), S("-400-03-01 00:00:00"));
    arena_free(a);
}

TEST(snippet_timezone_offsets) {
    Arena *a = arena_new(0);
    SnippetContext c = test_context();
    c.utc_offset = 0;
    CHECK_STR(expand(a, "$CURRENT_TIMEZONE_OFFSET", &c), S("+00:00"));
    // An offset with seconds, as old local times had: the minutes it holds whole.
    c.utc_offset = 2 * 3600 - 2;
    CHECK_STR(expand(a, "$CURRENT_TIMEZONE_OFFSET", &c), S("+01:59"));
    c.utc_offset = -(2 * 3600 - 2);
    CHECK_STR(expand(a, "$CURRENT_TIMEZONE_OFFSET", &c), S("-01:59"));
    arena_free(a);
}

TEST(snippet_variable_knows_its_names) {
    Arena *a = arena_new(0);
    SnippetContext c = test_context();
    Str v;
    CHECK(snippet_variable(&c, S("TM_SELECTED_TEXT"), a, &v));
    CHECK_EQ(v.len, 0); // known, with no value
    CHECK(snippet_variable(&c, S("CURRENT_YEAR"), a, &v));
    CHECK_STR(v, S("2026"));
    CHECK(!snippet_variable(&c, S("NOPE"), a, &v));
    CHECK(!snippet_variable(&c, S("CURRENT_NOPE"), a, &v));
    arena_free(a);
}

TEST(snippet_random_values_follow_every_seed) {
    Arena *a = arena_new(0);
    SnippetContext c = test_context();
    for (u64 seed = 0; seed < 64; seed++) {
        c.random = seed;
        Rng r = rng_seed(seed);
        u64 hi = rng_next(&r), lo = rng_next(&r);
        hi = (hi & ~0xF000ull) | 0x4000ull;
        lo = (lo & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull;
        Str want = str_fmt(a, "%08x-%04x-%04x-%04x-%012llx", (u32)(hi >> 32),
                           (u32)(hi >> 16) & 0xFFFF, (u32)hi & 0xFFFF, (u32)(lo >> 48),
                           (unsigned long long)(lo & 0xFFFFFFFFFFFFull));
        CHECK_STR(expand(a, "$UUID", &c), want);
    }
    arena_free(a);
}

// A placeholder of n bytes, then `rest`.
static Str expand_big_placeholder(Arena *a, usize n, const char *rest) {
    usize rest_len = strlen(rest);
    char *src = malloc(4 + n + 1 + rest_len);
    memcpy(src, "${1:", 4);
    memset(src + 4, 'x', n);
    src[4 + n] = '}';
    memcpy(src + 5 + n, rest, rest_len);
    Str text = snippet_parse(a, (Str){src, 5 + n + rest_len}, S(""), S("\t"), NULL).text;
    free(src);
    return text;
}

TEST(snippet_repeats_and_mirrors_stop_at_the_limit) {
    Arena *a = arena_new(0);
    usize half = KB(32);
    // A repeat or a mirror that would pass 64 KB is left out; one that reaches it is written.
    CHECK_EQ(expand_big_placeholder(a, half, "$1").len, 2 * half);
    CHECK_EQ(expand_big_placeholder(a, half + 1, "$1").len, half + 1);
    CHECK_EQ(expand_big_placeholder(a, half, "${1/(.*)/$1/}").len, 2 * half);
    CHECK_EQ(expand_big_placeholder(a, half + 1, "${1/(.*)/$1/}").len, half + 1);
    arena_free(a);
}

TEST(snippet_mirrors_among_many_stops) {
    Arena *a = arena_new(0);
    // Eight stops, and eight mirrors: as many as fit before their lists grow.
    Snippet sn = snippet_parse(a, S("${1:a}${1/a/b/}$2$3$4$5$6$7$8"), S(""), S("\t"), NULL);
    CHECK_STR(sn.text, S("ab"));
    CHECK(sn.count == 9 && sn.stops[0].start == 0 && sn.stops[0].end == 1);
    CHECK(sn.stops[1].start == 2 && sn.stops[8].start == 2);
    sn = snippet_parse(a,
                       S("${1:a}${1/a/b/}${1/a/c/}${1/a/d/}${1/a/e/}${1/a/f/}${1/a/g/}${1/a/h/}"
                         "${1/a/i/}"),
                       S(""), S("\t"), NULL);
    CHECK_STR(sn.text, S("abcdefghi"));
    CHECK(sn.mirror_count == 8 && sn.mirrors[7].start == 8 && sn.mirrors[7].end == 9);
    // A mirror at the start of the placeholder that holds it stays inside it.
    sn = snippet_parse(a, S("${2:${1/a/Y/}z}${1:a}"), S(""), S("\t"), NULL);
    CHECK_STR(sn.text, S("Yza"));
    CHECK(sn.stops[0].number == 1 && sn.stops[0].start == 2 && sn.stops[0].end == 3);
    CHECK(sn.stops[1].number == 2 && sn.stops[1].start == 0 && sn.stops[1].end == 2);
    arena_free(a);
}

// A transformation whose format is in a buffer of exactly its length, with no byte after it,
// so that reading one past its end is seen.
static Str transform_tight(Arena *a, const char *value, const char *regex, const char *format) {
    usize n = strlen(format);
    char *f = malloc(n);
    memcpy(f, format, n);
    Str out = snippet_transform(a, str_from_cstr(value), str_from_cstr(regex), (Str){f, n}, S(""));
    free(f);
    return out;
}

TEST(snippet_format_ends_anywhere) {
    Arena *a = arena_new(0);
    CHECK_STR(transform_tight(a, "a", "(a)", "x$"), S("x$"));
    CHECK_STR(transform_tight(a, "a", "(a)", "x${"), S("x${"));
    CHECK_STR(transform_tight(a, "a", "(a)", "x$1"), S("xa"));
    CHECK_STR(transform_tight(a, "a", "(a)", "x${1"), S("x${1"));
    CHECK_STR(transform_tight(a, "a", "(a)", "x${1:"), S("xa"));
    CHECK_STR(transform_tight(a, "a", "(a)", "x${1:/upcase"), S("xA"));
    CHECK_STR(transform_tight(a, "a", "(a)", "x${1:?y"), S("xy"));
    CHECK_STR(transform_tight(a, "a", "(x)?a", "x${1:?y"), S("x"));
    CHECK_STR(transform_tight(a, "a", "(a)", "x${1:?y:"), S("xy"));
    // Letters before a digit or a brace are text; so is a brace with no number in it.
    CHECK_STR(transform_tight(a, "a", "(a)", "b1c{d[${}]"), S("b1c{d[${}]"));
    // What follows a condition without an "else" is text again.
    CHECK_STR(transform_tight(a, "a", "(a)", "${1:?y}rest"), S("yrest"));
    CHECK_STR(transform_tight(a, "a", "(x)?a", "${1:?y}rest"), S("rest"));
    CHECK_STR(transform_tight(a, "a", "(a)", "${1:/upcase}rest"), S("Arest"));
    arena_free(a);
}
