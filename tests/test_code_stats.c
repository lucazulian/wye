// What a folder's files are made of (workspace/code_stats): lines counted by kind, and a scan
// of a folder made for each test.
#include "test.h"

#include "base/arena.h"
#include "platform/os.h"
#include "platform/process.h"
#include "workspace/code_stats.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static CodeLines lines_of(const char *path, const char *text) {
    return code_count_lines(str_from_cstr(text), code_syntax_for_path(str_from_cstr(path)));
}

#define CHECK_LINES(l, c, m, b)                                                                    \
    do {                                                                                           \
        CodeLines got_ = (l);                                                                      \
        CHECK_EQ(got_.code, (u64)(c));                                                             \
        CHECK_EQ(got_.comment, (u64)(m));                                                          \
        CHECK_EQ(got_.blank, (u64)(b));                                                            \
    } while (0)

TEST(code_stats_knows_languages_by_name_and_extension) {
    CHECK_STR(str_from_cstr(code_syntax_for_path(S("src/a.c"))->name), S("C"));
    CHECK_STR(str_from_cstr(code_syntax_for_path(S("A.CPP"))->name), S("C++"));
    CHECK_STR(str_from_cstr(code_syntax_for_path(S("x/y/main.Go"))->name), S("Go"));
    CHECK_STR(str_from_cstr(code_syntax_for_path(S("CMakeLists.txt"))->name), S("CMake"));
    CHECK_STR(str_from_cstr(code_syntax_for_path(S("notes.txt"))->name), S("Text"));
    CHECK_STR(str_from_cstr(code_syntax_for_path(S("tools/Makefile"))->name), S("Makefile"));
    CHECK_STR(str_from_cstr(code_syntax_for_path(S(".gitignore"))->name), S("Ignore rules"));
    CHECK_STR(str_from_cstr(code_syntax_for_path(S("a.tar.json"))->name), S("JSON"));
    // Both ends of the capitals fold.
    CHECK_STR(str_from_cstr(code_syntax_for_path(S("A.ZIG"))->name), S("Zig"));
    CHECK_STR(str_from_cstr(code_syntax_for_path(S("B.JAVA"))->name), S("Java"));
    // Names are matched as they are written, extensions in any case.
    CHECK(code_syntax_for_path(S("makefile.zz")) == NULL);
    CHECK(code_syntax_for_path(S("MAKEFILE")) == NULL);
    // A name that only starts with a dot has no extension; nor has a name that ends with one.
    CHECK(code_syntax_for_path(S(".c")) == NULL);
    CHECK(code_syntax_for_path(S("a.")) == NULL);
    CHECK(code_syntax_for_path(S("LICENSE")) == NULL);
    CHECK(code_syntax_for_path(S("")) == NULL);
    // A folder's dot is not the file's.
    CHECK(code_syntax_for_path(S("v1.c/README")) == NULL);
    // An extension is a whole word of the list, not a part of one.
    CHECK(code_syntax_for_path(S("a.pp")) == NULL);
    CHECK(code_syntax_for_path(S("a.cppx")) == NULL);
}

TEST(code_stats_counts_lines_as_editors_do) {
    CHECK_LINES(lines_of("a.c", ""), 0, 0, 0);
    CHECK_LINES(lines_of("a.c", "\n"), 0, 0, 1);
    CHECK_LINES(lines_of("a.c", "x"), 1, 0, 0);
    CHECK_LINES(lines_of("a.c", "x\n"), 1, 0, 0);
    CHECK_LINES(lines_of("a.c", "x\ny"), 2, 0, 0);
    CHECK_LINES(lines_of("a.c", "x\n\n \t\r\ny\n"), 2, 0, 2);
    // Form feeds and vertical tabs are blank space too.
    CHECK_LINES(lines_of("a.c", "\f\v\n\v\n"), 0, 0, 2);
    // Windows line ends are blank space at the end of each line.
    CHECK_LINES(lines_of("a.c", "x\r\n\r\n// c\r\n"), 1, 1, 1);
}

TEST(code_stats_tells_comments_from_code) {
    // A comment after code is a line of code; one alone is a comment.
    CHECK_LINES(lines_of("a.c", "int x; // why\n   // alone\n"), 1, 1, 0);
    // Every line of a block is a comment, the blank ones blank.
    CHECK_LINES(lines_of("a.c", "/* one\n\n   two\n*/\nint x;\n"), 1, 3, 1);
    // Code before or after a block on its line makes it code.
    CHECK_LINES(lines_of("a.c", "x /* a\n b */ y\n/* c */\n"), 2, 1, 0);
    CHECK_LINES(lines_of("a.c", "/* a */ /* b */\n"), 0, 1, 0);
    // A marker inside a string is not one, escaped quotes included.
    CHECK_LINES(lines_of("a.c", "s = \"// no\";\nt = \"\\\" /* no\";\nu;\n"), 3, 0, 0);
    CHECK_LINES(lines_of("a.c", "c = '\"'; // yes\n"), 1, 0, 0);
    // What follows a string's closing quote is read: here a block opens right after it.
    CHECK_LINES(lines_of("a.c", "s = \"a\"/* c\n*/\n"), 1, 1, 0);
    CHECK_LINES(lines_of("a.c", "x = 1; /* a\n b\n*/\n"), 1, 2, 0);
    // A string ends with its line, so a quote left open does not hide the next one.
    CHECK_LINES(lines_of("a.c", "\"open\n// closed\n"), 1, 1, 0);
    // An escape at the very end of a line.
    CHECK_LINES(lines_of("a.c", "\"a\\\n// b\n"), 1, 1, 0);
    // A block left open runs to the end of the file.
    CHECK_LINES(lines_of("a.c", "/*\nx\ny"), 0, 3, 0);
    // A block's opening inside a line comment opens nothing.
    CHECK_LINES(lines_of("a.c", "// /*\nx\n"), 1, 1, 0);
}

TEST(code_stats_follows_each_language_markers) {
    CHECK_LINES(lines_of("a.py", "# c\nx = 1  # c\n'#' \n"), 2, 1, 0);
    // Lua's block starts with its line marker.
    CHECK_LINES(lines_of("a.lua", "--[[ a\n b ]] x\n-- c\n"), 1, 2, 0);
    CHECK_LINES(lines_of("a.sql", "-- c\nselect '--' /* c */;\n"), 1, 1, 0);
    CHECK_LINES(lines_of("a.html", "<!-- a\n b -->\n<p>\n"), 1, 2, 0);
    CHECK_LINES(lines_of("a.php", "# c\n// c\n$x;\n"), 1, 2, 0);
    // Rust's blocks nest; C's do not.
    CHECK_LINES(lines_of("a.rs", "/* /* */ x */\ny\n"), 1, 1, 0);
    CHECK_LINES(lines_of("a.c", "/* /* */ x */\ny\n"), 2, 0, 0);
    CHECK_LINES(lines_of("a.hs", "{- {- -}\n-}\nmain\n"), 1, 2, 0);
    // Without strings, a quote is code like anything else and does not hide a marker.
    CHECK_LINES(lines_of("Makefile", "a: \"x # y\n\t# c\n"), 1, 1, 0);
    // A language with no comments, and a file the table does not know.
    CHECK_LINES(lines_of("a.txt", "// x\n# y\n\n"), 2, 0, 1);
    CHECK_LINES(lines_of("a.unknown", "// x\n\n"), 1, 0, 1);
    // A string left open at the very end of the text is not read past it: the bytes are a
    // buffer of their own size, where the sanitizer sees a byte too many.
    char *open = malloc(3);
    memcpy(open, "\"ab", 3);
    CHECK_LINES(code_count_lines((Str){open, 3}, code_syntax_for_path(S("a.c"))), 1, 0, 0);
    memcpy(open, "\"a\\", 3);
    CHECK_LINES(code_count_lines((Str){open, 3}, code_syntax_for_path(S("a.c"))), 1, 0, 0);
    free(open);
    // A NUL byte is code, not the end of a string or of the quotes' list.
    CHECK_LINES(code_count_lines((Str){"\0x", 2}, code_syntax_for_path(S("a.c"))), 1, 0, 0);
}

TEST(code_stats_tells_binary_files_from_text) {
    CHECK(!code_is_binary(S("")));
    CHECK(!code_is_binary(S("plain text\n")));
    CHECK(code_is_binary((Str){"PK\0\3", 4}));
    // Only the first 8 KB are looked at.
    char *big = calloc(1, 9000);
    memset(big, 'x', 9000);
    big[8191] = 0;
    CHECK(code_is_binary((Str){big, 9000}));
    big[8191] = 'x';
    big[8192] = 0;
    CHECK(!code_is_binary((Str){big, 9000}));
    free(big);
}

typedef struct Folder {
    Arena *a;
    char dir[64];
} Folder;

static Folder folder_make(void) {
    Folder f = {.a = arena_new(0)};
    snprintf(f.dir, sizeof f.dir, "/tmp/wye-stats-XXXXXX");
    CHECK(test_temp_dir(f.dir) != NULL);
    return f;
}

static void put(Folder *f, const char *path, Str text) {
    CHECK(os_write_file(str_cstr(f->a, str_fmt(f->a, "%s/%s", f->dir, path)), text));
}

static void mkdir_in(Folder *f, const char *path) {
    CHECK(os_make_dir(str_cstr(f->a, str_fmt(f->a, "%s/%s", f->dir, path))));
}

static void folder_free(Folder *f) {
    char *argv[] = {"rm", "-rf", f->dir, NULL};
    char out[16], err[64];
    usize len;
    process_capture(argv, out, sizeof out, &len, err, sizeof err, 5000);
    arena_free(f->a);
}

static const CodeLanguage *find_language(const CodeStats *s, Str name) {
    for (u32 i = 0; i < s->language_count; i++)
        if (str_eq(s->languages[i].name, name)) return &s->languages[i];
    return NULL;
}

static const CodeFolder *find_folder(const CodeStats *s, Str path) {
    for (u32 i = 0; i < s->folder_count; i++)
        if (str_eq(s->folders[i].path, path)) return &s->folders[i];
    return NULL;
}

static Folder sample(void) {
    Folder f = folder_make();
    mkdir_in(&f, "src");
    mkdir_in(&f, "src/app");
    mkdir_in(&f, "docs");
    mkdir_in(&f, "build");
    put(&f, ".gitignore", S("build/\n"));
    put(&f, "README.md", S("# Title\n\nText.\n"));
    put(&f, "src/a.c", S("// a\nint a;\n\nint b;\n"));
    put(&f, "src/app/b.c", S("/* b\n */\nint c;\n"));
    put(&f, "src/app/c.py", S("x = 1\ny = 2\n"));
    put(&f, "src/data.bin", (Str){"\x01\x00\x02", 3});
    put(&f, "docs/notes.weird", S("one\ntwo\n"));
    put(&f, "docs/LICENSE", S("free\n"));
    put(&f, "build/out.c", S("int ignored;\n"));
    return f;
}

TEST(code_stats_adds_up_a_project) {
    Folder f = sample();
    ProjectSnapshot *snap = project_scan(f.dir);
    CHECK(snap != NULL);
    CHECK_EQ(code_stats_file_count(snap, S("")), 8);
    atomic_uint done = 0;
    CodeStats *s = code_stats_scan(snap, S(""), NULL, &done);
    CHECK(s != NULL);
    CHECK_EQ(atomic_load(&done), 8);
    // What the result holds is its own: the snapshot can go first.
    project_snapshot_free(snap);
    snap = NULL;
    // What .gitignore hides is not in the snapshot, so not here.
    CHECK_EQ(s->files, 8);
    CHECK_EQ(s->dirs, 3);
    CHECK_EQ(s->binary, 1);
    CHECK_EQ(s->binary_bytes, 3);
    CHECK_EQ(s->unread, 0);
    CHECK(!s->truncated);
    CHECK_LINES(s->lines, 11, 3, 2);
    // C first, with the most code; then by lines.
    CHECK_STR(s->languages[0].name, S("C"));
    const CodeLanguage *c = find_language(s, S("C"));
    CHECK_EQ(c->files, 2);
    CHECK(c->known);
    CHECK_LINES(c->lines, 3, 3, 1);
    CHECK_EQ(c->bytes, 20 + 16);
    const CodeLanguage *md = find_language(s, S("Markdown"));
    CHECK_LINES(md->lines, 2, 0, 1);
    // What the table does not know goes by its extension, or as Other.
    const CodeLanguage *weird = find_language(s, S(".weird"));
    CHECK(weird && !weird->known);
    CHECK_LINES(weird->lines, 2, 0, 0);
    CHECK(find_language(s, S("Other")) && find_language(s, S("Other"))->files == 1);
    CHECK(find_language(s, S("Ignore rules")) != NULL);
    CHECK_EQ(s->language_count, 6);
    // Folders just under the one scanned, and its own files as "".
    CHECK_EQ(s->folder_count, 3);
    const CodeFolder *src = find_folder(s, S("src"));
    CHECK_EQ(src->files, 4);
    CHECK_EQ(src->lines, 9);
    CHECK_EQ(src->code, 5);
    CHECK_EQ(src->bytes, 20 + 16 + 12 + 3);
    CHECK_EQ(find_folder(s, S(""))->files, 2);
    CHECK_STR(s->folders[0].path, S("src"));
    // The files with the most lines, by name when they have as many.
    CHECK_EQ(s->largest_count, 7);
    CHECK_STR(s->largest[0].path, S("src/a.c"));
    CHECK_EQ(s->largest[0].lines, 4);
    CHECK_STR(s->largest[0].language, S("C"));
    CHECK_STR(s->largest[1].path, S("README.md"));
    CHECK_STR(s->largest[2].path, S("src/app/b.c"));
    code_stats_free(s);
    folder_free(&f);
}

TEST(code_stats_scans_one_folder) {
    Folder f = sample();
    ProjectSnapshot *snap = project_scan(f.dir);
    CHECK_EQ(code_stats_file_count(snap, S("src")), 4);
    CHECK_EQ(code_stats_file_count(snap, S("sr")), 0);
    CodeStats *s = code_stats_scan(snap, S("src"), NULL, NULL);
    CHECK_STR(s->scope, S("src"));
    CHECK_EQ(s->files, 4);
    CHECK_EQ(s->dirs, 1);
    // Folders are named from the one scanned; its own files are "".
    CHECK_STR(s->folders[0].path, S("app"));
    CHECK_EQ(s->folders[0].files, 2);
    CHECK_STR(s->folders[1].path, S(""));
    CHECK_EQ(s->folders[1].files, 2);
    // Files keep their project paths, to be opened.
    CHECK_STR(s->largest[0].path, S("src/a.c"));
    code_stats_free(s);
    // A folder that is not there has nothing.
    s = code_stats_scan(snap, S("nothing"), NULL, NULL);
    CHECK_EQ(s->files, 0);
    CHECK_EQ(s->language_count, 0);
    CHECK_EQ(s->folder_count, 0);
    CHECK_EQ(s->largest_count, 0);
    code_stats_free(s);
    project_snapshot_free(snap);
    folder_free(&f);
}

TEST(code_stats_keeps_only_the_largest_files) {
    Folder f = folder_make();
    // a<k> has k lines and b<k> 16 - k: files come both longer and shorter than those kept,
    // and every length twice, ordered then by path.
    for (u32 k = 1; k <= CODE_STATS_LARGEST + 5; k++) {
        for (u32 which = 0; which < 2; which++) {
            char name[32], text[64] = {0};
            u32 lines = which ? CODE_STATS_LARGEST + 6 - k : k;
            snprintf(name, sizeof name, "%c%02u.c", which ? 'b' : 'a', k);
            for (u32 i = 0; i < lines; i++) text[i] = '\n';
            put(&f, name, str_from_cstr(text));
        }
    }
    ProjectSnapshot *snap = project_scan(f.dir);
    // Only files, so the first entry is one.
    CHECK_EQ(code_stats_file_count(snap, S("")), 2 * (CODE_STATS_LARGEST + 5));
    CodeStats *s = code_stats_scan(snap, S(""), NULL, NULL);
    CHECK_EQ(s->largest_count, CODE_STATS_LARGEST);
    static const char *const want[] = {"a15.c", "b01.c", "a14.c", "b02.c", "a13.c",
                                       "b03.c", "a12.c", "b04.c", "a11.c", "b05.c"};
    for (u32 i = 0; i < s->largest_count && i < ARRAY_LEN(want); i++) {
        CHECK_STR(s->largest[i].path, str_from_cstr(want[i]));
        CHECK_EQ(s->largest[i].lines, CODE_STATS_LARGEST + 5 - i / 2);
    }
    code_stats_free(s);
    project_snapshot_free(snap);
    folder_free(&f);
}

TEST(code_stats_orders_by_name_when_the_numbers_are_the_same) {
    Folder f = folder_make();
    // Listed in the order of their files, which is not the order of their names; and two
    // names where one starts the other.
    put(&f, "0.bb", S("x\n"));
    put(&f, "1.b", S("x\n"));
    put(&f, "2.aa", S("x\n"));
    put(&f, "4.c", S("y\n"));
    put(&f, "5.AZ", S("z\n"));
    ProjectSnapshot *snap = project_scan(f.dir);
    CodeStats *s = code_stats_scan(snap, S(""), NULL, NULL);
    CHECK_EQ(s->language_count, 5);
    if (s->language_count == 5) {
        // ".c" is C, which the table knows; the others go by their extension, in lower case.
        CHECK_STR(s->languages[0].name, S(".aa"));
        CHECK_STR(s->languages[1].name, S(".az"));
        CHECK_STR(s->languages[2].name, S(".b"));
        CHECK_STR(s->languages[3].name, S(".bb"));
        CHECK_STR(s->languages[4].name, S("C"));
    }
    code_stats_free(s);
    project_snapshot_free(snap);
    folder_free(&f);
    // Two alone, the longer name found first: the shorter, which starts it, comes first.
    f = folder_make();
    put(&f, "0.bb", S("x\n"));
    put(&f, "1.b", S("x\n"));
    snap = project_scan(f.dir);
    s = code_stats_scan(snap, S(""), NULL, NULL);
    CHECK_EQ(s->language_count, 2);
    CHECK_STR(s->languages[0].name, S(".b"));
    code_stats_free(s);
    project_snapshot_free(snap);
    folder_free(&f);
}

TEST(code_stats_counts_what_cannot_be_read_by_its_size) {
    Folder f = folder_make();
    put(&f, "a.c", S("int a;\n"));
    put(&f, "secret.c", S("int b;\n"));
    ProjectSnapshot *snap = project_scan(f.dir);
    CHECK(chmod(str_cstr(f.a, str_fmt(f.a, "%s/secret.c", f.dir)), 0) == 0);
    CodeStats *s = code_stats_scan(snap, S(""), NULL, NULL);
    // Running as root reads anything.
    if (getuid() != 0) {
        CHECK_EQ(s->unread, 1);
        CHECK_EQ(s->files, 2);
        CHECK_EQ(s->bytes, 14);
        CHECK_EQ(s->lines.code, 1);
        CHECK_EQ(s->binary, 0);
    }
    code_stats_free(s);
    project_snapshot_free(snap);
    folder_free(&f);
}

TEST(code_stats_stops_when_cancelled) {
    Folder f = sample();
    ProjectSnapshot *snap = project_scan(f.dir);
    atomic_bool cancel = true;
    CHECK(code_stats_scan(snap, S(""), &cancel, NULL) == NULL);
    code_stats_free(NULL); // nothing to free
    project_snapshot_free(snap);
    folder_free(&f);
}
