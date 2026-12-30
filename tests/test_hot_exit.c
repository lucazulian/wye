// Texts kept for hot exit (workspace/hot_exit): their names, the file they are written as,
// and what is refused when one is read back.
#include "test.h"

#include "platform/os.h"
#include "workspace/hot_exit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static Str temp_dir(Arena *arena) {
    char dir[] = "/tmp/wye_hot_exit_XXXXXX";
    ASSERT(test_temp_dir(dir) != NULL);
    return str_dup(arena, str_from_cstr(dir));
}

static void remove_dir(Str dir) {
    char command[512];
    snprintf(command, sizeof command, "rm -rf '%.*s'", STR_ARG(dir));
    ASSERT(system(command) == 0);
}

static Str encoded(Arena *arena, const HotExitBackup *b) {
    ByteBuf out = {0};
    hot_exit_encode(b, &out);
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

static bool decodes(Arena *arena, const char *data) {
    HotExitBackup b;
    return hot_exit_decode(arena, str_from_cstr(data), &b);
}

TEST(hot_exit_dir_is_beside_the_session) {
    Arena *arena = arena_new(0);
    CHECK_STR(hot_exit_dir(arena, S("/c/sessions/00ab.json")), S("/c/sessions/00ab.unsaved"));
    CHECK_STR(hot_exit_dir(arena, S("/c/sessions/00ab")), S("/c/sessions/00ab.unsaved"));
    CHECK_STR(hot_exit_dir(arena, S("json")), S("json.unsaved"));
    arena_free(arena);
}

TEST(hot_exit_names_of_files_and_untitled_tabs) {
    Arena *arena = arena_new(0);
    Str a = hot_exit_file_name(arena, S("/p/a.c")), b = hot_exit_file_name(arena, S("/p/b.c"));
    CHECK_EQ(a.len, 66);
    CHECK(str_starts_with(a, S("f-")));
    CHECK(!str_eq(a, b));
    CHECK_STR(hot_exit_file_name(arena, S("/p/a.c")), a);
    CHECK(hot_exit_name_ok(a));
    CHECK_EQ(hot_exit_untitled_id(a), 0);
    CHECK_STR(hot_exit_untitled_name(arena, 7), S("u-7"));
    CHECK_STR(hot_exit_untitled_name(arena, 999), S("u-999"));
    CHECK_EQ(hot_exit_untitled_id(S("u-7")), 7);
    CHECK_EQ(hot_exit_untitled_id(S("u-10")), 10);
    CHECK_EQ(hot_exit_untitled_id(S("u-999")), 999);
    CHECK(hot_exit_name_ok(S("u-1")));
    arena_free(arena);
}

TEST(hot_exit_refuses_names_it_did_not_make) {
    Arena *arena = arena_new(0);
    static const char *const bad[] = {
        "",
        "u-",
        "u-0",
        "u-07",
        "u-1000",
        "u-1x",
        "u1",
        "x-1",
        "u-1/2",
        "u--1",
        "U-1",
        "../u-1",
        "f-",
        "f-abc",
        "index.json",
        "u-1.damaged",
        "f-gc26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7ae",
        "F-2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7ae",
        "f-2C26B46B68FFC68FF99B453C1D30413413422D706483BFA0F98A5E886266E7AE",
        "f-2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7a",
        "f-2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7ae0",
        "f-2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7a/",
        "f:2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7ae",
        "f-2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7a`",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        CHECK(!hot_exit_name_ok(str_from_cstr(bad[i])));
        CHECK_EQ(hot_exit_untitled_id(str_from_cstr(bad[i])), 0);
    }
    CHECK(
        hot_exit_name_ok(S("f-2c26b46b68ffc68ff99b453c1d30413413422d706483bfa0f98a5e886266e7ae")));
    CHECK(
        hot_exit_name_ok(S("f-0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef")));
    // A name is read no further than its length.
    char *short_name = malloc(2);
    ASSERT(short_name);
    memcpy(short_name, "u-", 2);
    CHECK_EQ(hot_exit_untitled_id((Str){short_name, 2}), 0);
    free(short_name);
    // Nothing is written or read under a name that is not one of them.
    Str dir = temp_dir(arena);
    HotExitBackup b = {.text = S("x")};
    CHECK(!hot_exit_write(dir, S("../escaped"), &b));
    CHECK(!hot_exit_write(dir, S("notes"), &b));
    CHECK_EQ(hot_exit_read(arena, dir, S("notes"), &b), HOT_EXIT_MISSING);
    CHECK_STR(hot_exit_set_aside(arena, dir, S("notes")), S(""));
    Str *names;
    CHECK_EQ(hot_exit_list(arena, dir, &names), 0);
    remove_dir(dir);
    arena_free(arena);
}

TEST(hot_exit_encode_writes_a_header_line_then_the_text) {
    Arena *arena = arena_new(0);
    HotExitBackup b = {.path = S("/p/a \"b\".c"),
                       .text = S("one\ntwo\n"),
                       .language = S("c"),
                       .encoding = ENCODING_UTF16LE,
                       .bom = true,
                       .on_disk = true,
                       .disk_size = 12,
                       .disk_mtime_ns = 1700000000123456789};
    CHECK_STR(encoded(arena, &b),
              S("{\"wye_unsaved\":1,\"path\":\"/p/a \\\"b\\\".c\",\"on_disk\":true,"
                "\"disk_size\":\"12\",\"disk_mtime_ns\":\"1700000000123456789\","
                "\"language\":\"c\",\"encoding\":\"utf-16le\",\"bom\":true,\"bytes\":8}\n"
                "one\ntwo\n"));
    arena_free(arena);
}

TEST(hot_exit_decode_gives_back_what_was_encoded) {
    Arena *arena = arena_new(0);
    HotExitBackup b = {.path = S("/p/caf\xC3\xA9\nx.c"),
                       .text = S("h\xC3\xA9llo\n\nw\xF0\x9F\x99\x82rld"),
                       .language = S("rust"),
                       .encoding = ENCODING_WINDOWS_1251,
                       .on_disk = true,
                       .disk_size = UINT64_MAX,
                       .disk_mtime_ns = INT64_MAX};
    HotExitBackup got;
    CHECK(hot_exit_decode(arena, encoded(arena, &b), &got));
    CHECK_STR(got.path, b.path);
    CHECK_STR(got.text, b.text);
    CHECK_STR(got.language, b.language);
    CHECK_EQ(got.encoding, ENCODING_WINDOWS_1251);
    CHECK(!got.bom);
    CHECK(got.on_disk);
    CHECK(got.disk_size == UINT64_MAX);
    CHECK(got.disk_mtime_ns == INT64_MAX);

    // An untitled tab with nothing in it, of a file never on disk, from before 1970.
    HotExitBackup empty = {.disk_mtime_ns = -INT64_MAX};
    CHECK(hot_exit_decode(arena, encoded(arena, &empty), &got));
    CHECK_EQ(got.path.len, 0);
    CHECK_EQ(got.text.len, 0);
    CHECK_EQ(got.language.len, 0);
    CHECK_EQ(got.encoding, ENCODING_UTF8);
    CHECK(!got.on_disk);
    CHECK(got.disk_size == 0);
    CHECK(got.disk_mtime_ns == -INT64_MAX);
    arena_free(arena);
}

#define HEAD(path, rest) "{\"wye_unsaved\":1,\"path\":\"" path "\",\"on_disk\":true," rest "}\n"
#define SIZES "\"disk_size\":\"3\",\"disk_mtime_ns\":\"5\","
#define DISK SIZES "\"encoding\":\"utf-8\",\"bom\":false,"

TEST(hot_exit_decode_refuses_what_encode_does_not_write) {
    Arena *arena = arena_new(0);
    CHECK(decodes(arena, HEAD("/a", DISK "\"language\":\"\",\"bytes\":2") "hi"));
    CHECK(decodes(arena, HEAD("", DISK "\"language\":\"\",\"bytes\":0")));
    // No header line, or one that is not the object.
    CHECK(!decodes(arena, ""));
    CHECK(!decodes(arena, "hi"));
    CHECK(!decodes(arena, "{\"wye_unsaved\":1,\"path\":\"/a\",\"on_disk\":true," DISK
                          "\"language\":\"\",\"bytes\":0}"));
    CHECK(!decodes(arena, "\nhi"));
    CHECK(!decodes(arena, "[1]\nhi"));
    CHECK(!decodes(arena, "{\"wye_unsaved\":1,\n"));
    // Another version, or none.
    CHECK(!decodes(arena, "{\"wye_unsaved\":2,\"path\":\"/a\",\"on_disk\":true," DISK
                          "\"language\":\"\",\"bytes\":2}\nhi"));
    CHECK(!decodes(arena,
                   "{\"path\":\"/a\",\"on_disk\":true," DISK "\"language\":\"\",\"bytes\":2}\nhi"));
    // An encoding Wye does not have, none, or a byte order mark where there is no such thing.
    CHECK(decodes(arena, HEAD("/a", SIZES "\"encoding\":\"utf-16be\",\"bom\":true,"
                                          "\"language\":\"\",\"bytes\":2") "hi"));
    CHECK(decodes(arena, HEAD("/a", SIZES "\"encoding\":\"iso-8859-1\",\"bom\":false,"
                                          "\"language\":\"\",\"bytes\":2") "hi"));
    CHECK(!decodes(arena, HEAD("/a", SIZES "\"encoding\":\"ebcdic\",\"bom\":false,"
                                           "\"language\":\"\",\"bytes\":2") "hi"));
    CHECK(!decodes(arena, HEAD("/a", SIZES "\"encoding\":1,\"bom\":false,"
                                           "\"language\":\"\",\"bytes\":2") "hi"));
    CHECK(!decodes(arena, HEAD("/a", SIZES "\"bom\":false,\"language\":\"\",\"bytes\":2") "hi"));
    CHECK(!decodes(arena, HEAD("/a", SIZES "\"encoding\":\"utf-8\","
                                           "\"language\":\"\",\"bytes\":2") "hi"));
    CHECK(!decodes(arena, HEAD("/a", SIZES "\"encoding\":\"utf-8\",\"bom\":1,"
                                           "\"language\":\"\",\"bytes\":2") "hi"));
    CHECK(!decodes(arena, HEAD("/a", SIZES "\"encoding\":\"iso-8859-1\",\"bom\":true,"
                                           "\"language\":\"\",\"bytes\":2") "hi"));
    // A text shorter or longer than the header says, or not UTF-8.
    CHECK(!decodes(arena, HEAD("/a", DISK "\"language\":\"\",\"bytes\":3") "hi"));
    CHECK(!decodes(arena, HEAD("/a", DISK "\"language\":\"\",\"bytes\":1") "hi"));
    CHECK(!decodes(arena, HEAD("/a", DISK "\"language\":\"\",\"bytes\":2.5") "hi"));
    CHECK(!decodes(arena, HEAD("/a", DISK "\"language\":\"\",\"bytes\":\"2\"") "hi"));
    CHECK(!decodes(arena, HEAD("/a", DISK "\"language\":\"\"") "hi"));
    CHECK(!decodes(arena, HEAD("/a", DISK "\"language\":\"\",\"bytes\":2") "h\xFF"));
    // A path that is not absolute, or holds a NUL; a member of the wrong kind or missing.
    CHECK(!decodes(arena, HEAD("a", DISK "\"language\":\"\",\"bytes\":2") "hi"));
    CHECK(!decodes(arena, HEAD("/a\\u0000b", DISK "\"language\":\"\",\"bytes\":2") "hi"));
    CHECK(!decodes(arena, "{\"wye_unsaved\":1,\"path\":7,\"on_disk\":true," DISK
                          "\"language\":\"\",\"bytes\":2}\nhi"));
    CHECK(!decodes(arena, "{\"wye_unsaved\":1,\"on_disk\":true," DISK
                          "\"language\":\"\",\"bytes\":2}\nhi"));
    CHECK(!decodes(arena, "{\"wye_unsaved\":1,\"path\":\"/a\",\"on_disk\":1," DISK
                          "\"language\":\"\",\"bytes\":2}\nhi"));
    CHECK(!decodes(arena, "{\"wye_unsaved\":1,\"path\":\"/a\"," DISK
                          "\"language\":\"\",\"bytes\":2}\nhi"));
    CHECK(!decodes(arena, HEAD("/a", DISK "\"language\":3,\"bytes\":2") "hi"));
    CHECK(!decodes(arena, HEAD("/a", DISK "\"bytes\":2") "hi"));
    CHECK(!decodes(arena, HEAD("/a", DISK "\"language\":\"a\\u0000\",\"bytes\":2") "hi"));
    // A language's name is short.
    CHECK(decodes(arena,
                  HEAD("/a", DISK "\"language\":\""
                                  "123456789012345678901234567890123456789012345678901234567890123"
                                  "\",\"bytes\":2") "hi"));
    CHECK(!decodes(arena, HEAD("/a", DISK
                               "\"language\":\""
                               "1234567890123456789012345678901234567890123456789012345678901234"
                               "\",\"bytes\":2") "hi"));
    arena_free(arena);
}

#define SIZED(size, time)                                                                          \
    HEAD("/a", "\"disk_size\":" size ",\"disk_mtime_ns\":" time                                    \
               ",\"encoding\":\"utf-8\",\"bom\":false,\"language\":\"\",\"bytes\":2")              \
    "hi"

TEST(hot_exit_decode_reads_sizes_and_times_exactly_or_not_at_all) {
    Arena *arena = arena_new(0);
    HotExitBackup b;
    CHECK(hot_exit_decode(arena, S(SIZED("\"18446744073709551615\"", "\"-9223372036854775807\"")),
                          &b));
    CHECK(b.disk_size == UINT64_MAX);
    CHECK(b.disk_mtime_ns == -INT64_MAX);
    CHECK(hot_exit_decode(arena, S(SIZED("\"0\"", "\"9223372036854775807\"")), &b));
    CHECK(b.disk_size == 0);
    CHECK(b.disk_mtime_ns == INT64_MAX);
    CHECK(hot_exit_decode(arena, S(SIZED("\"109\"", "\"-90\"")), &b));
    CHECK(b.disk_size == 109);
    CHECK(b.disk_mtime_ns == -90);
    CHECK(hot_exit_decode(arena, S(SIZED("\"00000000000000000042\"", "\"0\"")), &b));
    CHECK(b.disk_size == 42);
    CHECK(!decodes(arena, SIZED("\"18446744073709551616\"", "\"5\"")));
    CHECK(!decodes(arena, SIZED("\"18446744073709551620\"", "\"5\"")));
    CHECK(!decodes(arena, SIZED("\"99999999999999999999\"", "\"5\"")));
    CHECK(!decodes(arena, SIZED("\"000000000000000000042\"", "\"5\"")));
    CHECK(!decodes(arena, SIZED("\"3\"", "\"9223372036854775808\"")));
    CHECK(!decodes(arena, SIZED("\"3\"", "\"-9223372036854775808\"")));
    CHECK(!decodes(arena, SIZED("\"\"", "\"5\"")));
    CHECK(!decodes(arena, SIZED("\"3\"", "\"\"")));
    CHECK(!decodes(arena, SIZED("\"3\"", "\"-\"")));
    CHECK(!decodes(arena, SIZED("\"-3\"", "\"5\"")));
    CHECK(!decodes(arena, SIZED("\"3 \"", "\"5\"")));
    CHECK(!decodes(arena, SIZED("\"3\"", "\"+5\"")));
    CHECK(!decodes(arena, SIZED("\"/\"", "\"5\"")));
    CHECK(!decodes(arena, SIZED("\":\"", "\"5\"")));
    CHECK(!decodes(arena, SIZED("3", "\"5\"")));
    CHECK(!decodes(arena, SIZED("\"3\"", "5")));
    arena_free(arena);
}

TEST(hot_exit_can_keep_texts_up_to_the_limit) {
    CHECK(hot_exit_can_keep(S("/p/a.c"), 0));
    CHECK(hot_exit_can_keep(S(""), 10));
    CHECK(hot_exit_can_keep(S("/p/a.c"), HOT_EXIT_MAX_BYTES));
    CHECK(!hot_exit_can_keep(S("/p/a.c"), (u64)HOT_EXIT_MAX_BYTES + 1));
    CHECK(!hot_exit_can_keep(S("/p/\xFF.c"), 10));
    CHECK(!hot_exit_can_keep(S("p/a.c"), 10));
    CHECK(!hot_exit_can_keep((Str){"/p/a\0b", 6}, 10));
    // A text longer than the limit is not read back either.
    Arena *arena = arena_new(0);
    usize len = (usize)HOT_EXIT_MAX_BYTES + 1;
    char *big = malloc(len);
    ASSERT(big);
    memset(big, 'a', len);
    HotExitBackup b = {.path = S("/p/a.c"), .text = {big, len}}, got;
    CHECK(!hot_exit_decode(arena, encoded(arena, &b), &got));
    b.text.len = len - 1;
    CHECK(hot_exit_decode(arena, encoded(arena, &b), &got));
    free(big);
    arena_free(arena);
}

TEST(hot_exit_write_then_read_and_remove) {
    Arena *arena = arena_new(0);
    Str dir = str_fmt(arena, "%.*s/sessions.unsaved", STR_ARG(temp_dir(arena)));
    Str name = hot_exit_file_name(arena, S("/p/a.c"));
    HotExitBackup b = {.path = S("/p/a.c"), .text = S("first\n"), .on_disk = true, .disk_size = 3};
    HotExitBackup got;
    CHECK_EQ(hot_exit_read(arena, dir, name, &got), HOT_EXIT_MISSING);
    CHECK(hot_exit_write(dir, name, &b)); // makes the folder
    CHECK_EQ(hot_exit_read(arena, dir, name, &got), HOT_EXIT_OK);
    CHECK_STR(got.text, S("first\n"));
    b.text = S("second, which is longer\n");
    CHECK(hot_exit_write(dir, name, &b));
    CHECK_EQ(hot_exit_read(arena, dir, name, &got), HOT_EXIT_OK);
    CHECK_STR(got.text, S("second, which is longer\n"));
    CHECK_STR(got.path, S("/p/a.c"));
    hot_exit_remove(dir, name);
    CHECK_EQ(hot_exit_read(arena, dir, name, &got), HOT_EXIT_MISSING);
    hot_exit_remove(dir, name); // gone already: nothing happens
    // A folder that cannot be made: nothing is written.
    CHECK(!hot_exit_write(S("/dev/null/unsaved"), name, &b));
    remove_dir(str_sub(dir, 0, dir.len - strlen("/sessions.unsaved")));
    arena_free(arena);
}

TEST(hot_exit_a_damaged_file_is_malformed_and_set_aside) {
    Arena *arena = arena_new(0);
    Str dir = temp_dir(arena);
    Str name = hot_exit_untitled_name(arena, 3);
    char *file = str_cstr(arena, str_fmt(arena, "%.*s/u-3", STR_ARG(dir)));
    HotExitBackup b = {.text = S("some text\n")}, got;
    CHECK(hot_exit_write(dir, name, &b));
    Str whole;
    CHECK(os_read_file(arena, file, &whole));
    // Cut short, as a disk that filled up would leave it.
    CHECK(os_write_file(file, str_sub(whole, 0, whole.len - 4)));
    CHECK_EQ(hot_exit_read(arena, dir, name, &got), HOT_EXIT_MALFORMED);
    CHECK(os_write_file(file, S("")));
    CHECK_EQ(hot_exit_read(arena, dir, name, &got), HOT_EXIT_MALFORMED);
    Str aside = hot_exit_set_aside(arena, dir, name);
    CHECK_STR(aside, str_fmt(arena, "%.*s/u-3.damaged", STR_ARG(dir)));
    CHECK(os_file_info(str_cstr(arena, aside)).exists);
    CHECK_EQ(hot_exit_read(arena, dir, name, &got), HOT_EXIT_MISSING);
    CHECK_STR(hot_exit_set_aside(arena, dir, name), S("")); // nothing to move any more
    // A folder where the file should be.
    CHECK(os_make_dir(file));
    CHECK_EQ(hot_exit_read(arena, dir, name, &got), HOT_EXIT_MALFORMED);
    remove_dir(dir);
    arena_free(arena);
}

// A kept text whose header line is padded with spaces to make the file `size` bytes long.
static bool write_padded(Arena *arena, const char *file, usize size) {
    Str head = str_fmt(arena,
                       "{\"wye_unsaved\":1,\"path\":\"\",\"on_disk\":false,\"disk_size\":\"0\","
                       "\"disk_mtime_ns\":\"0\",\"language\":\"\",\"encoding\":\"utf-8\","
                       "\"bom\":false,\"bytes\":%llu",
                       (unsigned long long)HOT_EXIT_MAX_BYTES);
    ASSERT(size >= head.len + 2 + HOT_EXIT_MAX_BYTES);
    char *data = malloc(size);
    ASSERT(data);
    usize text = size - HOT_EXIT_MAX_BYTES;
    memset(data, ' ', text);
    memcpy(data, head.ptr, head.len);
    data[text - 2] = '}';
    data[text - 1] = '\n';
    memset(data + text, 'a', HOT_EXIT_MAX_BYTES);
    bool ok = os_write_file(file, (Str){data, size});
    free(data);
    return ok;
}

TEST(hot_exit_read_refuses_a_file_far_longer_than_any_text) {
    Arena *arena = arena_new(0);
    Str dir = temp_dir(arena);
    char *file = str_cstr(arena, str_fmt(arena, "%.*s/u-1", STR_ARG(dir)));
    // The longest text under a header of a megabyte is read; one byte more and the file is
    // not read at all, though what it holds could be understood.
    HotExitBackup got;
    usize most = (usize)HOT_EXIT_MAX_BYTES + MB(1);
    CHECK(write_padded(arena, file, most));
    CHECK_EQ(hot_exit_read(arena, dir, S("u-1"), &got), HOT_EXIT_OK);
    CHECK_EQ(got.text.len, HOT_EXIT_MAX_BYTES);
    CHECK(write_padded(arena, file, most + 1));
    CHECK_EQ(hot_exit_read(arena, dir, S("u-1"), &got), HOT_EXIT_MALFORMED);
    remove_dir(dir);
    arena_free(arena);
}

TEST(hot_exit_list_names_untitled_tabs_first_in_order) {
    Arena *arena = arena_new(0);
    Str dir = temp_dir(arena);
    Str *names;
    CHECK_EQ(hot_exit_list(arena, str_fmt(arena, "%.*s/none", STR_ARG(dir)), &names), 0);
    CHECK(names == NULL);
    CHECK_EQ(hot_exit_list(arena, dir, &names), 0);
    HotExitBackup b = {.text = S("x")};
    Str fa = hot_exit_file_name(arena, S("/p/a.c")), fb = hot_exit_file_name(arena, S("/p/b.c"));
    CHECK(hot_exit_write(dir, fa, &b));
    CHECK(hot_exit_write(dir, S("u-10"), &b));
    CHECK(hot_exit_write(dir, fb, &b));
    CHECK(hot_exit_write(dir, S("u-9"), &b));
    CHECK(hot_exit_write(dir, S("u-2"), &b));
    static const char *const more[] = {"u-100", "u-31", "u-5", "u-999", "u-11", "u-1", "u-40"};
    for (usize i = 0; i < ARRAY_LEN(more); i++)
        CHECK(hot_exit_write(dir, str_from_cstr(more[i]), &b));
    // What is not a kept text is passed over.
    CHECK(os_write_file(str_cstr(arena, str_fmt(arena, "%.*s/u-4.damaged", STR_ARG(dir))), S("")));
    CHECK(os_write_file(str_cstr(arena, str_fmt(arena, "%.*s/notes.txt", STR_ARG(dir))), S("")));
    static const char *const order[] = {"u-1",  "u-2",  "u-5",  "u-9",   "u-10",
                                        "u-11", "u-31", "u-40", "u-100", "u-999"};
    u32 count = hot_exit_list(arena, dir, &names);
    CHECK_EQ(count, ARRAY_LEN(order) + 2);
    if (count == ARRAY_LEN(order) + 2) {
        for (usize i = 0; i < ARRAY_LEN(order); i++) CHECK_STR(names[i], str_from_cstr(order[i]));
        CHECK_STR(names[count - 2], str_cmp(fa, fb) < 0 ? fa : fb);
        CHECK_STR(names[count - 1], str_cmp(fa, fb) < 0 ? fb : fa);
    }
    remove_dir(dir);
    arena_free(arena);
}

TEST(hot_exit_free_id_is_the_first_not_in_use) {
    Arena *arena = arena_new(0);
    Str dir = temp_dir(arena);
    CHECK_EQ(hot_exit_free_id(dir, NULL, 0), 1);
    HotExitBackup b = {.text = S("x")};
    CHECK(hot_exit_write(dir, S("u-1"), &b));
    CHECK(hot_exit_write(dir, S("u-3"), &b));
    CHECK_EQ(hot_exit_free_id(dir, NULL, 0), 2);
    u32 taken[] = {2, 5};
    CHECK_EQ(hot_exit_free_id(dir, taken, 2), 4);
    CHECK_EQ(hot_exit_free_id(dir, taken, 1), 4);
    CHECK_EQ(hot_exit_free_id(dir, taken + 1, 1), 2);
    // Every number in use: none is given.
    u32 *all = malloc(HOT_EXIT_MAX_UNTITLED * sizeof(u32));
    ASSERT(all);
    for (u32 i = 0; i < HOT_EXIT_MAX_UNTITLED; i++) all[i] = i + 1;
    CHECK_EQ(hot_exit_free_id(dir, all, HOT_EXIT_MAX_UNTITLED), 0);
    CHECK_EQ(hot_exit_free_id(dir, all, HOT_EXIT_MAX_UNTITLED - 1), HOT_EXIT_MAX_UNTITLED);
    free(all);
    remove_dir(dir);
    arena_free(arena);
}

// --- writes made on the thread pool, published only by the main thread --------------------

static HotExitBackup backup_of_text(Str text) {
    return (HotExitBackup){.path = S("/p/a.txt"), .text = text, .encoding = ENCODING_UTF8};
}

static Str kept_text(Arena *arena, Str dir, Str name) {
    HotExitBackup b;
    return hot_exit_read(arena, dir, name, &b) == HOT_EXIT_OK ? b.text : S("(none)");
}

// A prepared write is not the kept text until it is published: the text kept before stays,
// and is what a reader sees.
TEST(hot_exit_prepared_write_replaces_nothing_until_published) {
    Arena *arena = arena_new(0);
    Str dir = temp_dir(arena), name = hot_exit_file_name(arena, S("/p/a.txt"));
    HotExitBackup old = backup_of_text(S("old")), new = backup_of_text(S("new"));
    CHECK(hot_exit_write(dir, name, &old));
    CHECK(hot_exit_prepare(dir, name, 7, &new));
    CHECK_STR(kept_text(arena, dir, name), S("old"));
    Str *names;
    CHECK_EQ(hot_exit_list(arena, dir, &names), 1); // the prepared file is not a kept text
    CHECK(hot_exit_publish(dir, name, 7));
    CHECK_STR(kept_text(arena, dir, name), S("new"));
    CHECK(!hot_exit_publish(dir, name, 7)); // published once
    remove_dir(dir);
    arena_free(arena);
}

// A write that ends late is discarded: it neither replaces nor removes the text kept since.
TEST(hot_exit_stale_job_cannot_replace_or_remove_newer_backup) {
    Arena *arena = arena_new(0);
    Str dir = temp_dir(arena), name = hot_exit_file_name(arena, S("/p/a.txt"));
    HotExitBackup stale = backup_of_text(S("stale")), newer = backup_of_text(S("newer"));
    CHECK(hot_exit_prepare(dir, name, 1, &stale));
    CHECK(hot_exit_prepare(dir, name, 2, &newer));
    CHECK(hot_exit_publish(dir, name, 2));
    hot_exit_discard(dir, name, 1);
    CHECK_STR(kept_text(arena, dir, name), S("newer"));
    Str *names;
    CHECK_EQ(hot_exit_list(arena, dir, &names), 1);
    remove_dir(dir);
    arena_free(arena);
}

// A write that fails leaves the text kept before as it was, and no file of its own.
TEST(hot_exit_failed_write_preserves_previous_backup) {
    Arena *arena = arena_new(0);
    Str dir = temp_dir(arena), name = hot_exit_file_name(arena, S("/p/a.txt"));
    HotExitBackup old = backup_of_text(S("old")), new = backup_of_text(S("new"));
    CHECK(hot_exit_write(dir, name, &old));
    char *cdir = str_cstr(arena, dir);
    char *file = str_cstr(arena, str_fmt(arena, "%.*s/%.*s", STR_ARG(dir), STR_ARG(name)));
    // No new file can be made in the folder, and the one that is there cannot be written into.
    CHECK_EQ(chmod(cdir, 0500), 0);
    CHECK_EQ(chmod(file, 0400), 0);
    bool root = geteuid() == 0; // root writes anyway: nothing to see then
    if (!root) {
        CHECK(!hot_exit_prepare(dir, name, 3, &new));
        CHECK(!hot_exit_write(dir, name, &new));
    }
    CHECK_EQ(chmod(cdir, 0700), 0);
    CHECK_EQ(chmod(file, 0600), 0);
    CHECK_STR(kept_text(arena, dir, name), S("old"));
    Str *names;
    CHECK_EQ(hot_exit_list(arena, dir, &names), 1);
    remove_dir(dir);
    arena_free(arena);
}

// Prepared writes a crash left behind go at the next start; kept texts stay.
TEST(hot_exit_prepare_and_publish_refuse_a_name_not_kept) {
    Arena *arena = arena_new(0);
    Str dir = temp_dir(arena);
    HotExitBackup b = backup_of_text(S("text"));
    CHECK(!hot_exit_prepare(dir, S("../escape"), 1, &b));
    CHECK(!hot_exit_prepare(dir, S("notes"), 1, &b));
    CHECK(!hot_exit_publish(dir, S("../escape"), 1));
    char *escaped = str_cstr(arena, str_fmt(arena, "%.*s/../escape.pending-1", STR_ARG(dir)));
    CHECK(!os_file_info(escaped).exists);
    remove_dir(dir);
    arena_free(arena);
}

TEST(hot_exit_clear_pending_removes_what_a_crash_left) {
    Arena *arena = arena_new(0);
    Str dir = temp_dir(arena), name = hot_exit_file_name(arena, S("/p/a.txt"));
    HotExitBackup kept = backup_of_text(S("kept")), left = backup_of_text(S("left"));
    CHECK(hot_exit_write(dir, name, &kept));
    CHECK(hot_exit_prepare(dir, name, 9, &left));
    CHECK(hot_exit_prepare(dir, hot_exit_untitled_name(arena, 2), 10, &left));
    // Not a file of hot exit's own: left alone.
    char *other = str_cstr(arena, str_fmt(arena, "%.*s/notes.pending", STR_ARG(dir)));
    CHECK(os_write_file(other, S("mine")));
    char *numbered = str_cstr(arena, str_fmt(arena, "%.*s/notes.pending-3", STR_ARG(dir)));
    CHECK(os_write_file(numbered, S("mine")));
    char *worded =
        str_cstr(arena, str_fmt(arena, "%.*s/%.*s.pending-x", STR_ARG(dir), STR_ARG(name)));
    CHECK(os_write_file(worded, S("mine")));
    hot_exit_clear_pending(dir);
    CHECK_STR(kept_text(arena, dir, name), S("kept"));
    CHECK(!hot_exit_publish(dir, name, 9));
    CHECK(!hot_exit_publish(dir, hot_exit_untitled_name(arena, 2), 10));
    CHECK(os_file_info(other).exists);
    CHECK(os_file_info(numbered).exists);
    CHECK(os_file_info(worded).exists);
    remove_dir(dir);
    arena_free(arena);
}
