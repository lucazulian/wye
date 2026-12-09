#include "test.h"

#include "platform/os.h"
#include "platform/process.h"
#include "text/document.h"

#include <stdlib.h>
#include <unistd.h>

static char *temp_path(Arena *a, const char *name) {
    const char *dir = getenv("TMPDIR");
    if (!dir || !*dir) dir = "/tmp";
    return str_cstr(a, str_fmt(a, "%s/wye-test-%d-%s", dir, (int)getpid(), name));
}

TEST(text_newline_helpers) {
    Arena *a = arena_new(0);
    CHECK_EQ(text_detect_line_ending(S("a\r\nb\n")), LINE_ENDING_CRLF);
    CHECK_EQ(text_detect_line_ending(S("a\nb\r\n")), LINE_ENDING_LF);
    CHECK_EQ(text_detect_line_ending(S("no newline")), LINE_ENDING_LF);
    CHECK_STR(text_normalize_newlines(a, S("a\r\nb\rc\n\r\n")), S("a\nb\nc\n\n"));
    CHECK_STR(text_normalize_newlines(a, S("plain\n")), S("plain\n"));
    arena_free(a);
}

TEST(process_spawn_detached) {
    char out[] = "/tmp/wye-detached-XXXXXX";
    CHECK(os_temp_file(out));
    os_remove_file(out);
    char script[200];
    snprintf(script, sizeof script, "pwd > %s.tmp && mv %s.tmp %s", out, out, out);
    char *argv[] = {"/bin/sh", "-c", script, NULL};
    CHECK(process_spawn_detached(argv, "/"));
    Arena *a = arena_new(0);
    Str text = {0};
    for (int i = 0; i < 200 && !os_read_file(a, out, &text); i++) os_sleep_ms(10);
    CHECK_STR(text, S("/\n"));
    os_remove_file(out);
    char *missing[] = {"/nonexistent/program", NULL};
    CHECK(!process_spawn_detached(missing, NULL));
    char *self = process_self(a);
    CHECK(self && self[0] == '/' && os_file_info(self).exists);
    arena_free(a);
}

TEST(os_process_usage) {
    OsUsage before, after;
    CHECK(os_process_usage(&before));
    CHECK(before.memory > MB(1)); // a running test program uses more than that
    // Some work, so the processor time moves.
    volatile u64 x = 0;
    u64 start = os_now_ns();
    while (os_now_ns() - start < 30000000ull) x += start;
    CHECK(os_process_usage(&after));
    CHECK(after.cpu_ns > before.cpu_ns);
}

TEST(os_file_roundtrip) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "os.txt");
    CHECK(!os_file_info(path).exists);
    CHECK(os_write_file(path, S("first")));
    CHECK(os_write_file(path, S("second version")));
    FileInfo info = os_file_info(path);
    CHECK(info.exists && !info.is_dir);
    CHECK_EQ(info.size, 14);
    Str data;
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, S("second version"));
    CHECK(os_remove_file(path));
    CHECK(!os_read_file(a, path, &data));
    CHECK(os_file_info("/").is_dir);
    arena_free(a);
}

TEST(document_load_edit_save) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "doc.txt");
    // BOM, CRLF line endings and an invalid byte.
    CHECK(os_write_file(path, S("\xEF\xBB\xBFone\r\ntwo\xFF\r\n")));
    Document *doc = doc_open(1, path);
    CHECK(doc != NULL);
    if (!doc) return;
    CHECK(doc->has_bom && doc->lossy);
    CHECK_EQ(doc->line_ending, LINE_ENDING_CRLF);
    CHECK_STR(rope_to_str(buf_text(doc->buf), a), S("one\ntwo\xEF\xBF\xBD\n"));
    CHECK(!doc_is_dirty(doc));
    CHECK_EQ(doc_disk_state(doc), DISK_UNCHANGED);

    buf_edit(doc->buf, 0, 3, S("ONE"));
    CHECK(doc_is_dirty(doc));
    CHECK(doc_save(doc, NULL));
    CHECK(!doc_is_dirty(doc));
    Str data;
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, S("\xEF\xBB\xBFONE\r\ntwo\xEF\xBF\xBD\r\n"));

    // Someone else rewrites the file.
    CHECK(os_write_file(path, S("changed elsewhere\n")));
    CHECK_EQ(doc_disk_state(doc), DISK_MODIFIED);
    CHECK(doc_reload(doc));
    CHECK_EQ(doc_disk_state(doc), DISK_UNCHANGED);
    CHECK_EQ(doc->line_ending, LINE_ENDING_LF);
    CHECK(!doc->has_bom && !doc_is_dirty(doc));
    CHECK_STR(rope_to_str(buf_text(doc->buf), a), S("changed elsewhere\n"));
    buf_undo(doc->buf); // the reload is one undoable step
    CHECK_STR(rope_to_str(buf_text(doc->buf), a), S("ONE\ntwo\xEF\xBF\xBD\n"));

    CHECK(os_remove_file(path));
    CHECK_EQ(doc_disk_state(doc), DISK_DELETED);
    doc_free(doc);

    // A new document, saved for the first time.
    Document *fresh = doc_new(1);
    CHECK(!doc_is_dirty(fresh));
    buf_edit(fresh->buf, 0, 0, S("brand new\n"));
    CHECK(doc_is_dirty(fresh));
    CHECK(!doc_save(fresh, NULL)); // no path yet
    CHECK(doc_save(fresh, path));
    CHECK(!doc_is_dirty(fresh));
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, S("brand new\n"));
    doc_free(fresh);
    os_remove_file(path);
    CHECK(doc_open(1, path) == NULL);
    arena_free(a);
}

TEST(os_copy_path_file_and_folder) {
    char dir[] = "/tmp/wye_copy_XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    char *src = str_cstr(a, str_fmt(a, "%s/src", dir));
    char *sub = str_cstr(a, str_fmt(a, "%s/src/sub", dir));
    char *f1 = str_cstr(a, str_fmt(a, "%s/src/one.txt", dir));
    char *f2 = str_cstr(a, str_fmt(a, "%s/src/sub/two.txt", dir));
    CHECK(os_make_dir(src) && os_make_dir(sub));
    CHECK(os_write_file(f1, S("one")) && os_write_file(f2, S("two\n")));

    // A file.
    char *copy = str_cstr(a, str_fmt(a, "%s/one copy.txt", dir));
    CHECK(os_copy_path(f1, copy));
    Str got;
    CHECK(os_read_file(a, copy, &got));
    CHECK_STR(got, S("one"));
    // Nothing is written over.
    CHECK(!os_copy_path(f2, copy));
    CHECK(os_read_file(a, copy, &got));
    CHECK_STR(got, S("one"));

    // A folder, with what is in it.
    char *dst = str_cstr(a, str_fmt(a, "%s/dst", dir));
    CHECK(os_copy_path(src, dst));
    CHECK(os_read_file(a, str_cstr(a, str_fmt(a, "%s/dst/sub/two.txt", dir)), &got));
    CHECK_STR(got, S("two\n"));
    CHECK(os_read_file(a, str_cstr(a, str_fmt(a, "%s/dst/one.txt", dir)), &got));

    // Not into itself: that would never end.
    CHECK(!os_copy_path(src, str_cstr(a, str_fmt(a, "%s/src/sub/again", dir))));
    CHECK(!os_file_info(str_cstr(a, str_fmt(a, "%s/src/sub/again", dir))).exists);
    // What is not there is not copied.
    CHECK(!os_copy_path(str_cstr(a, str_fmt(a, "%s/nothing", dir)),
                        str_cstr(a, str_fmt(a, "%s/nothing2", dir))));
    scratch_end(scratch);
}

TEST(os_copy_name_is_free) {
    char dir[] = "/tmp/wye_name_XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str d = str_from_cstr(dir);
    // A free name is kept unless a copy is asked for.
    CHECK_STR(os_copy_name(a, d, S("main.c"), false), str_fmt(a, "%s/main.c", dir));
    CHECK_STR(os_copy_name(a, d, S("main.c"), true), str_fmt(a, "%s/main copy.c", dir));
    CHECK(os_write_file(str_cstr(a, str_fmt(a, "%s/main.c", dir)), S("x")));
    CHECK_STR(os_copy_name(a, d, S("main.c"), false), str_fmt(a, "%s/main copy.c", dir));
    CHECK(os_write_file(str_cstr(a, str_fmt(a, "%s/main copy.c", dir)), S("x")));
    CHECK_STR(os_copy_name(a, d, S("main.c"), true), str_fmt(a, "%s/main copy 2.c", dir));
    // No extension, a name that is all extension, several dots.
    CHECK_STR(os_copy_name(a, d, S("Makefile"), true), str_fmt(a, "%s/Makefile copy", dir));
    CHECK_STR(os_copy_name(a, d, S(".gitignore"), true), str_fmt(a, "%s/.gitignore copy", dir));
    CHECK_STR(os_copy_name(a, d, S("a.tar.gz"), true), str_fmt(a, "%s/a.tar copy.gz", dir));
    scratch_end(scratch);
}
