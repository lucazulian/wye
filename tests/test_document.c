#include "test.h"

#include "platform/os.h"
#include "platform/process.h"
#include "text/document.h"

#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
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

// Busy for ms milliseconds of processor time, as near as a loop can tell.
static void busy_ms(u64 ms) {
    volatile u64 x = 0;
    u64 start = os_thread_cpu_ns();
    while (os_thread_cpu_ns() - start < ms * 1000000ull) x += start;
}

TEST(os_thread_cpu) {
    u64 before = os_thread_cpu_ns();
    busy_ms(20);
    CHECK(os_thread_cpu_ns() - before >= 20000000ull);
}

// The pid of a process now, from os_children_usage, with its processor time and name.
static bool child_listed(pid_t pid, u64 *cpu, char *name, usize cap) {
    OsChildUsage kids[32];
    u32 n = os_children_usage(kids, ARRAY_LEN(kids));
    for (u32 i = 0; i < n; i++) {
        if (kids[i].pid != pid) continue;
        *cpu = kids[i].cpu_ns;
        snprintf(name, cap, "%s", kids[i].name);
        return true;
    }
    return false;
}

// The memory os_children_usage gives a process now, 0 when it is not listed.
static u64 child_memory(pid_t pid) {
    OsChildUsage kids[32];
    u32 n = os_children_usage(kids, ARRAY_LEN(kids));
    for (u32 i = 0; i < n; i++)
        if (kids[i].pid == pid) return kids[i].memory;
    return 0;
}

// A test's child: it lets go of the output, so a test that crashes does not leave the runner
// waiting on it, and it ends by itself if nothing kills it.
static void test_child(void) {
    int null = open("/dev/null", O_WRONLY);
    if (null >= 0) {
        dup2(null, 1);
        dup2(null, 2);
        close(null);
    }
    alarm(30);
}

// The processes this one started, each with what it started in turn; and one started apart,
// counted once it is named. Each test process leads a group of its own, which is killed whole.
TEST(os_children_usage) {
    // Under the lock, as the platform forks: a child that does not exec keeps every descriptor
    // open at that moment, and another test's half-made pipe must not be one of them.
    process_lock();
    pid_t child = fork();
    process_unlock();
    if (child == 0) {
        setpgid(0, 0);
        test_child();
        // Two children of its own, one of which starts one more: four processes, each busy for
        // a while and filling 24 MB, then waiting to be killed.
        fork();
        fork();
        busy_ms(60);
        // Written through volatile, so an optimising compiler keeps it.
        volatile char *held = malloc(24u << 20);
        for (u32 i = 0; held && i < 24u << 20; i += 4096) held[i] = 1;
        pause();
        _exit(0);
    }
    setpgid(child, child);
    u64 cpu = 0;
    char name[64] = "";
    u64 start = os_now_ns();
    while (os_now_ns() - start < 5000000000ull &&
           !(child_listed(child, &cpu, name, sizeof name) && cpu >= 240000000ull))
        os_sleep_ms(10);
    CHECK(cpu >= 240000000ull); // the time of all four
    // And no more than four processes can have used since they started.
    CHECK(cpu <= 4 * (os_now_ns() - start) + 100000000ull);
    CHECK(name[0] != 0); // the program's own name until one is given
    // Their memory, the four together.
    u64 memory = 0;
    start = os_now_ns();
    while (os_now_ns() - start < 5000000000ull && (memory = child_memory(child)) < (96ull << 20))
        os_sleep_ms(10);
    CHECK(memory >= 96ull << 20);
    CHECK(memory < 1ull << 40); // what four test processes can hold
    os_child_named(child, "Busy child");
    CHECK(child_listed(child, &cpu, name, sizeof name));
    CHECK_STR(str_from_cstr(name), S("Busy child"));
    kill(-child, SIGKILL);
    waitpid(child, NULL, 0);
    CHECK(!child_listed(child, &cpu, name, sizeof name));

    // Apart: started through a process that has ended, as servers are that outlive a window.
    int fds[2];
    CHECK(pipe(fds) == 0);
    process_lock();
    pid_t mid = fork();
    process_unlock();
    if (mid == 0) {
        setpgid(0, 0);
        test_child();
        pid_t far = fork();
        if (far == 0) {
            busy_ms(40);
            pause();
            _exit(0);
        }
        ssize_t w = write(fds[1], &far, sizeof far);
        _exit(w == sizeof far ? 0 : 1);
    }
    waitpid(mid, NULL, 0);
    pid_t far = 0;
    CHECK(read(fds[0], &far, sizeof far) == sizeof far);
    close(fds[0]);
    close(fds[1]);
    CHECK(far > 0);
    if (far <= 0) return;
    os_sleep_ms(50);
    CHECK(!child_listed(far, &cpu, name, sizeof name)); // not this one's
    os_child_named(far, "Apart");
    cpu = 0;
    start = os_now_ns();
    while (os_now_ns() - start < 5000000000ull &&
           !(child_listed(far, &cpu, name, sizeof name) && cpu >= 40000000ull))
        os_sleep_ms(10);
    CHECK(cpu >= 40000000ull);
    CHECK_STR(str_from_cstr(name), S("Apart"));
    kill(far, SIGKILL);
    // Once it has gone, it is dropped.
    start = os_now_ns();
    while (os_now_ns() - start < 5000000000ull && child_listed(far, &cpu, name, sizeof name))
        os_sleep_ms(10);
    CHECK(!child_listed(far, &cpu, name, sizeof name));
}

// A named pipe nobody writes to is read as an empty file, not waited on for ever: a project
// may hold one, and the scan and the search read what they find.
TEST(os_read_file_does_not_wait_on_a_pipe) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "os.fifo");
    unlink(path);
    CHECK_EQ(mkfifo(path, 0600), 0);
    Str data = S("x");
    CHECK(os_read_file(a, path, &data));
    CHECK_EQ(data.len, 0);
    unlink(path);
    arena_free(a);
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

TEST(os_alloc_size) {
    CHECK_EQ(os_alloc_size(NULL), 0);
    void *p = malloc(1000);
    CHECK(os_alloc_size(p) >= 1000);
    free(p);
}

TEST(document_is_not_dirty_after_a_cursor_moves) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "cursor.txt");
    CHECK(os_write_file(path, S("one\ntwo\n")));
    Document *doc = doc_open(1, path);
    CHECK(doc != NULL);
    if (doc) {
        // A shared buffer sends where its cursors are: that is not a change of the file.
        Selection sel = {0};
        sel.start = sel.end = buf_anchor_at(doc->buf, 2, BIAS_LEFT);
        buf_set_selections(doc->buf, &sel, 1);
        CHECK(!doc_is_dirty(doc));
        buf_edit(doc->buf, 0, 0, S("x"));
        CHECK(doc_is_dirty(doc));
        doc_free(doc);
    }
    remove(path);
    arena_free(a);
}

TEST(os_private_dir_is_the_users_alone) {
    char base[] = "/tmp/wye_private_XXXXXX";
    CHECK(mkdtemp(base) != NULL);
    char dir[64], link[64];
    snprintf(dir, sizeof dir, "%s/mine", base);
    snprintf(link, sizeof link, "%s/link", base);
    CHECK(!os_private_dir(dir, false)); // not there
    CHECK(os_private_dir(dir, true));
    struct stat st;
    CHECK(stat(dir, &st) == 0 && (st.st_mode & 0777) == 0700);
    chmod(dir, 0755);
    CHECK(!os_private_dir(dir, false)); // others can look
    CHECK(os_private_dir(dir, true));   // put right
    CHECK_EQ(symlink(dir, link), 0);
    CHECK(!os_private_dir(link, true)); // a link, wherever it goes
    unlink(link);
    rmdir(dir);
    rmdir(base);
}
