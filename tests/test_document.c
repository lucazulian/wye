#include "test.h"

#include "base/pool.h"
#include "platform/os.h"
#include "platform/process.h"
#include "text/document.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static char *temp_path(Arena *a, const char *name) {
    const char *dir = getenv("TMPDIR");
    if (!dir || !*dir) dir = "/tmp";
    char *path = str_cstr(a, str_fmt(a, "%s/wye-test-%d-%s", dir, (int)getpid(), name));
    test_temp_path(path);
    return path;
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
    CHECK(test_temp_file(out));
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

// A descriptor with a number above `floor`, or -1 where the limit on descriptors is below it.
static int descriptor_above(int floor) {
    struct rlimit lim;
    if (getrlimit(RLIMIT_NOFILE, &lim) != 0) return -1;
    if (lim.rlim_cur != RLIM_INFINITY && lim.rlim_cur <= (rlim_t)floor + 1) return -1;
    return fcntl(0, F_DUPFD, floor);
}

TEST(process_close_inherited_closes_high_descriptors) {
    int low = dup(0);
    int high = descriptor_above(5000);
    CHECK(low > 2);
    CHECK(high >= 5000); // the machines the tests run on allow that many
    pid_t pid = fork();
    if (pid == 0) {
        process_close_inherited();
        bool closed = fcntl(low, F_GETFD) < 0 && (high < 0 || fcntl(high, F_GETFD) < 0);
        bool standard = fcntl(0, F_GETFD) >= 0 && fcntl(1, F_GETFD) >= 0 && fcntl(2, F_GETFD) >= 0;
        _exit(!closed ? 1 : !standard ? 2 : 0);
    }
    CHECK(pid > 0);
    int status = -1;
    CHECK_EQ(waitpid(pid, &status, 0), pid);
    CHECK(WIFEXITED(status));
    CHECK_EQ(WEXITSTATUS(status), 0);
    // Only the child's were closed.
    CHECK(fcntl(low, F_GETFD) >= 0);
    close(low);
    if (high >= 0) close(high);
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

// What reading a process's time can lose: Linux counts user and system time apart, each in
// ticks of 10 ms rounded down, so 40 ms busy is often read as 30.
#define TICKS_LOST_NS 20000000ull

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
    while (os_now_ns() - start < 5000000000ull && !(child_listed(child, &cpu, name, sizeof name) &&
                                                    cpu >= 4 * (60000000ull - TICKS_LOST_NS)))
        os_sleep_ms(10);
    CHECK(cpu >= 4 * (60000000ull - TICKS_LOST_NS)); // the time of all four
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
            busy_ms(60);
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
           !(child_listed(far, &cpu, name, sizeof name) && cpu >= 60000000ull - TICKS_LOST_NS))
        os_sleep_ms(10);
    CHECK(cpu >= 60000000ull - TICKS_LOST_NS);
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
    CHECK(test_temp_dir(dir) != NULL);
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

// A copy that fails leaves nothing where it was going: neither the file it had begun nor the
// folders and files it had already made.
TEST(os_copy_path_that_fails_leaves_nothing) {
    char dir[] = "/tmp/wye_copy_XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    char *src = str_cstr(a, str_fmt(a, "%s/src", dir));
    char *sub = str_cstr(a, str_fmt(a, "%s/src/a", dir));
    char *good = str_cstr(a, str_fmt(a, "%s/src/a/good.txt", dir));
    char *pipe = str_cstr(a, str_fmt(a, "%s/src/z-pipe", dir));
    CHECK(os_make_dir(src) && os_make_dir(sub));
    CHECK(os_write_file(good, S("good")));
    // Something that is not copied, among what is.
    CHECK(mkfifo(pipe, 0600) == 0);

    char *dst = str_cstr(a, str_fmt(a, "%s/dst", dir));
    CHECK(!os_copy_path(src, dst));
    CHECK_EQ(errno, EINVAL);
    CHECK(!os_file_info(dst).exists);
    // The folder copied from is as it was.
    Str got;
    CHECK(os_read_file(a, good, &got));
    CHECK_STR(got, S("good"));

    // Without what stopped it, the same copy is whole.
    CHECK(os_remove_file(pipe));
    CHECK(os_copy_path(src, dst));
    CHECK(os_read_file(a, str_cstr(a, str_fmt(a, "%s/dst/a/good.txt", dir)), &got));
    CHECK_STR(got, S("good"));

    // What was there before a copy that fails is not what the failure removes.
    char *taken = str_cstr(a, str_fmt(a, "%s/taken", dir));
    CHECK(os_write_file(taken, S("mine")));
    CHECK(!os_copy_path(src, taken));
    CHECK(os_read_file(a, taken, &got));
    CHECK_STR(got, S("mine"));
    scratch_end(scratch);
}

// The rule every save follows: a file that changed on disk since the document read or wrote
// it is not written over.
TEST(document_save_if_unchanged_keeps_a_change_on_disk) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "unchanged.txt");
    CHECK(os_write_file(path, S("one\n")));
    Document *doc = doc_open(1, path);
    CHECK(doc != NULL);
    if (!doc) return;
    Str disk;

    buf_edit(doc->buf, 0, 0, S("x"));
    CHECK_EQ(doc_save_if_unchanged(doc), DOC_SAVED);
    CHECK(!doc_is_dirty(doc));
    CHECK(os_read_file(a, path, &disk));
    CHECK_STR(disk, S("xone\n"));

    // Someone else rewrites the file while the document has changes of its own.
    buf_edit(doc->buf, 0, 0, S("y"));
    CHECK(os_write_file(path, S("written elsewhere\n")));
    CHECK_EQ(doc_save_if_unchanged(doc), DOC_SAVE_CHANGED_ON_DISK);
    CHECK(doc_is_dirty(doc));
    CHECK(os_read_file(a, path, &disk));
    CHECK_STR(disk, S("written elsewhere\n"));
    CHECK_EQ(doc_disk_state(doc), DISK_MODIFIED); // and it is still told as changed

    // Once the file as it is now was accepted, the save writes over it.
    doc_accept_disk(doc);
    CHECK_EQ(doc_save_if_unchanged(doc), DOC_SAVED);
    CHECK(os_read_file(a, path, &disk));
    CHECK_STR(disk, S("yxone\n"));

    // A file that was removed is written again: nothing is lost by that.
    buf_edit(doc->buf, 0, 0, S("z"));
    CHECK(os_remove_file(path));
    CHECK_EQ(doc_save_if_unchanged(doc), DOC_SAVED);
    CHECK(os_read_file(a, path, &disk));
    CHECK_STR(disk, S("zyxone\n"));

    // A write that fails says so, with why in errno, and the file stays.
    doc_set_encoding(doc, ENCODING_ISO_8859_1, false);
    buf_edit(doc->buf, 0, 0, S("\xE2\x82\xAC"));
    errno = 0;
    CHECK_EQ(doc_save_if_unchanged(doc), DOC_SAVE_FAILED);
    CHECK_EQ(errno, EILSEQ);
    CHECK(doc_is_dirty(doc));
    CHECK(os_read_file(a, path, &disk));
    CHECK_STR(disk, S("zyxone\n"));

    doc_free(doc);
    os_remove_file(path);
    arena_free(a);
}

// A folder is made with the folders above it that are missing; one that is there is fine.
TEST(os_make_dirs_makes_the_folders_above) {
    char dir[] = "/tmp/wye_dirs_XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    char *one = str_cstr(a, str_fmt(a, "%s/one", dir));
    char *two = str_cstr(a, str_fmt(a, "%s/one/two", dir));
    char *three = str_cstr(a, str_fmt(a, "%s/one/two/three", dir));
    CHECK(os_make_dirs(three));
    CHECK(os_file_info(three).is_dir);
    CHECK(os_make_dirs(three)); // again: it is there
    CHECK(os_make_dirs(one));
    // Not through a file.
    char *file = str_cstr(a, str_fmt(a, "%s/one/file", dir));
    CHECK(os_write_file(file, S("x")));
    CHECK(!os_make_dirs(str_cstr(a, str_fmt(a, "%s/below/it", file))));
    CHECK(!os_make_dirs(file));
    CHECK(os_remove_file(file));
    CHECK(rmdir(three) == 0 && rmdir(two) == 0 && rmdir(one) == 0 && rmdir(dir) == 0);
    scratch_end(scratch);
}

TEST(os_copy_name_is_free) {
    char dir[] = "/tmp/wye_name_XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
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
    CHECK(test_temp_dir(base) != NULL);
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

// --- loading on the thread pool ---------------------------------------------------

// Runs a load to its end and moves it into a document made for it.
static Document *load_in_background(ThreadPool *pool, const char *path, usize chunk,
                                    DocLoadState *state) {
    FileInfo info = os_file_info(path);
    Document *doc = doc_new_loading(1, path, info.size, info.mtime_ns);
    DocLoad *load = doc_load_new(path, chunk, ENCODING_FALLBACK_DEFAULT);
    doc_load_start(load, pool);
    pool_wait_idle(pool);
    pool_run_main(pool);
    *state = doc_load_poll(load, NULL, NULL);
    if (*state == DOC_LOAD_DONE) CHECK(doc_load_finish(load, doc));
    CHECK(!doc_load_finish(load, doc)); // only once
    doc_load_free(load);
    return doc;
}

TEST(document_load_background_matches_open) {
    Arena *a = arena_new(0);
    ThreadPool *pool = pool_new(2);
    char *path = temp_path(a, "bg.txt");
    CHECK(os_write_file(path, S("\xEF\xBB\xBFone\r\ntwo\xFF\r\nthree")));
    Document *want = doc_open(1, path);
    DocLoadState state;
    Document *got = load_in_background(pool, path, 3, &state);
    CHECK_EQ(state, DOC_LOAD_DONE);
    CHECK_STR(rope_to_str(buf_text(got->buf), a), rope_to_str(buf_text(want->buf), a));
    CHECK(got->has_bom && got->lossy);
    CHECK_EQ(got->line_ending, LINE_ENDING_CRLF);
    CHECK(!doc_is_dirty(got));
    CHECK_EQ(doc_disk_state(got), DISK_UNCHANGED);
    // The text arrived as one insertion, which is not an edit to undo.
    CHECK_EQ(buf_text_edit_count(got->buf), 1);
    CHECK(!buf_can_undo(got->buf));
    CHECK_STR(buf_base_text(got->buf), rope_to_str(buf_text(want->buf), a));
    // Edits, undo and saving work as on a document opened at once.
    buf_edit(got->buf, 0, 3, S("ONE"));
    CHECK(doc_is_dirty(got));
    CHECK(doc_save(got, NULL));
    Str data;
    CHECK(os_read_file(a, path, &data));
    CHECK_STR(data, S("\xEF\xBB\xBFONE\r\ntwo\xEF\xBF\xBD\r\nthree"));
    buf_undo(got->buf);
    CHECK_STR(rope_to_str(buf_text(got->buf), a), S("one\ntwo\xEF\xBF\xBD\nthree"));
    // A change on disk is seen, and reloaded, as for any document.
    CHECK(os_write_file(path, S("elsewhere\n")));
    CHECK_EQ(doc_disk_state(got), DISK_MODIFIED);
    CHECK(doc_reload(got));
    CHECK_STR(rope_to_str(buf_text(got->buf), a), S("elsewhere\n"));
    doc_free(got);
    doc_free(want);
    os_remove_file(path);
    pool_free(pool);
    arena_free(a);
}

TEST(document_load_background_progress_and_failure) {
    Arena *a = arena_new(0);
    ThreadPool *pool = pool_new(1);
    char *path = temp_path(a, "bg-missing.txt");
    os_remove_file(path);
    DocLoad *load = doc_load_new(path, 0, ENCODING_FALLBACK_DEFAULT);
    u64 done = 1, total = 1;
    CHECK_EQ(doc_load_poll(load, &done, &total), DOC_LOAD_WAITING);
    CHECK_EQ(doc_load_error(load), 0);
    CHECK_EQ(done, 0);
    CHECK_EQ(total, 0);
    doc_load_start(load, pool);
    pool_wait_idle(pool);
    CHECK_EQ(doc_load_poll(load, NULL, NULL), DOC_LOAD_FAILED);
    CHECK_EQ(doc_load_error(load), ENOENT);
    Document *doc = doc_new_loading(1, path, 0, 0);
    CHECK(!doc_load_finish(load, doc));
    CHECK_EQ(buf_len(doc->buf), 0);
    doc_load_free(load);
    doc_free(doc);

    // Progress counts the bytes read, out of the size of the file.
    char *big = temp_path(a, "bg-big.txt");
    char *text = malloc(100000);
    for (u32 i = 0; i < 100000; i++) text[i] = i % 50 == 49 ? '\n' : (char)('a' + i % 26);
    CHECK(os_write_file(big, (Str){text, 100000}));
    load = doc_load_new(big, 4096, ENCODING_FALLBACK_DEFAULT);
    doc_load_start(load, pool);
    CHECK(doc_load_poll(load, NULL, NULL) != DOC_LOAD_WAITING);
    doc_load_start(load, pool); // started once only
    pool_wait_idle(pool);
    CHECK_EQ(doc_load_poll(load, &done, &total), DOC_LOAD_DONE);
    CHECK_EQ(done, 100000);
    CHECK_EQ(total, 100000);
    CHECK_EQ(doc_load_error(load), 0);
    doc = doc_new_loading(1, big, 100000, os_file_info(big).mtime_ns);
    // Not taken for changed on disk while it loads.
    CHECK(doc->on_disk);
    CHECK_EQ(doc_disk_state(doc), DISK_UNCHANGED);
    CHECK(doc_load_finish(load, doc));
    CHECK_EQ(buf_len(doc->buf), 100000);
    CHECK_EQ(rope_line_count(buf_text(doc->buf)), 2001);
    doc_load_free(load);
    doc_free(doc);
    free(text);
    os_remove_file(big);
    pool_free(pool);
    arena_free(a);
}

// A load let go of before it starts, while it reads or once done, ends without a leak or a
// use after free (ASan and TSan watch both).
TEST(document_load_background_cancelled) {
    Arena *a = arena_new(0);
    ThreadPool *pool = pool_new(2);
    char *path = temp_path(a, "bg-cancel.txt");
    usize len = MB(4);
    char *text = malloc(len);
    for (usize i = 0; i < len; i++) text[i] = i % 64 == 63 ? '\n' : 'x';
    CHECK(os_write_file(path, (Str){text, len}));
    free(text);
    for (u32 i = 0; i < 20; i++) {
        DocLoad *load = doc_load_new(path, 1024 * (i + 1), ENCODING_FALLBACK_DEFAULT);
        if (i % 4 != 3) doc_load_start(load, pool);
        if (i % 2) os_sleep_ms(1);
        doc_load_free(load);
    }
    pool_wait_idle(pool);
    pool_run_main(pool);
    // A document made for the load and dropped before it ends is no different.
    Document *doc = doc_new_loading(1, path, len, 0);
    DocLoad *load = doc_load_new(path, 0, ENCODING_FALLBACK_DEFAULT);
    doc_load_start(load, pool);
    doc_free(doc);
    doc_load_free(load);
    pool_free(pool); // with completions perhaps still pending
    doc_load_free(NULL);
    os_remove_file(path);
    arena_free(a);
}

// A document that was written to while it loaded still gets the text, as one edit.
TEST(document_load_background_after_edit) {
    Arena *a = arena_new(0);
    ThreadPool *pool = pool_new(1);
    char *path = temp_path(a, "bg-edited.txt");
    CHECK(os_write_file(path, S("from disk\n")));
    Document *doc = doc_new_loading(1, path, 10, 0);
    doc->on_disk = false; // nothing known of the disk: all of it comes from the load
    doc->disk_size = 0;
    buf_edit(doc->buf, 0, 0, S("typed"));
    DocLoad *load = doc_load_new(path, 0, ENCODING_FALLBACK_DEFAULT);
    doc_load_start(load, pool);
    pool_wait_idle(pool);
    CHECK(doc_load_finish(load, doc));
    CHECK_STR(rope_to_str(buf_text(doc->buf), a), S("from disk\n"));
    CHECK(!doc_is_dirty(doc));
    // What is on disk is the load's, not what the document was made with.
    CHECK_EQ(doc_disk_state(doc), DISK_UNCHANGED);
    CHECK_EQ(doc->disk_size, 10);
    doc_load_free(load);
    doc_free(doc);
    os_remove_file(path);
    pool_free(pool);
    arena_free(a);
}

static u32 g_chunks;
static u64 g_last_done;
static bool count_chunks(void *user, u64 done, u64 total) {
    CHECK_EQ(total, 100000);
    CHECK(done > g_last_done);
    g_last_done = done;
    return ++g_chunks < *(u32 *)user;
}

TEST(os_read_file_chunked_progress_and_stop) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "chunks.txt");
    char *text = malloc(100000);
    memset(text, 'x', 100000);
    CHECK(os_write_file(path, (Str){text, 100000}));
    Str got;
    u32 stop_at = 1000;
    g_chunks = 0, g_last_done = 0;
    CHECK(os_read_file_chunked(a, path, &got, 4096, count_chunks, &stop_at));
    CHECK_EQ(got.len, 100000);
    CHECK_EQ(g_chunks, 25); // 24 of 4096 bytes, then the 1696 left
    CHECK_EQ(g_last_done, 100000);
    // A progress that says no stops the read: it fails, and gives the arena back.
    usize used = arena_used(a);
    stop_at = 3;
    g_chunks = 0, g_last_done = 0;
    errno = 0;
    CHECK(!os_read_file_chunked(a, path, &got, 4096, count_chunks, &stop_at));
    CHECK_EQ(errno, ECANCELED);
    CHECK_EQ(g_chunks, 3);
    CHECK_EQ(arena_used(a), used);
    free(text);
    os_remove_file(path);
    arena_free(a);
}

// Reloading needs a file to read: without a path, or with the file gone, nothing changes.
TEST(document_reload_without_a_file_fails) {
    Arena *a = arena_new(0);
    Document *doc = doc_new(1);
    buf_edit(doc->buf, 0, 0, S("kept"));
    CHECK(!doc_reload(doc));
    char path[64];
    snprintf(path, sizeof path, "/tmp/wye-reload-%d.txt", (int)getpid());
    test_temp_path(path);
    CHECK(os_write_file(path, S("on disk\n")));
    Document *gone = doc_open(1, path);
    CHECK(gone != NULL);
    if (gone) {
        os_remove_file(path);
        CHECK(!doc_reload(gone));
        CHECK_STR(rope_to_str(buf_text(gone->buf), a), S("on disk\n"));
        doc_free(gone);
    }
    CHECK_STR(rope_to_str(buf_text(doc->buf), a), S("kept"));
    doc_free(doc);
    arena_free(a);
}

// --- saving under another name: nothing about the document changes until the file is written

// What a failed save must leave as it was.
typedef struct DocIdentity {
    char path[512];
    bool dirty, on_disk;
    u64 disk_size;
    i64 disk_mtime_ns;
    DiskState disk;
} DocIdentity;

static DocIdentity identity_of(const Document *doc) {
    DocIdentity id = {.dirty = doc_is_dirty(doc),
                      .on_disk = doc->on_disk,
                      .disk_size = doc->disk_size,
                      .disk_mtime_ns = doc->disk_mtime_ns,
                      .disk = doc_disk_state(doc)};
    snprintf(id.path, sizeof id.path, "%s", doc->path ? doc->path : "");
    return id;
}

static void check_same_identity(const DocIdentity *a, const DocIdentity *b) {
    CHECK_STR(str_from_cstr(a->path), str_from_cstr(b->path));
    CHECK_EQ(a->dirty, b->dirty);
    CHECK_EQ(a->on_disk, b->on_disk);
    CHECK_EQ(a->disk_size, b->disk_size);
    CHECK_EQ(a->disk_mtime_ns, b->disk_mtime_ns);
    CHECK_EQ(a->disk, b->disk);
}

// Destinations that cannot be written: a folder that does not exist, a folder itself.
static const char *unwritable(Arena *a, u32 which) {
    if (which == 0) return temp_path(a, "no-such-folder/file.txt");
    char *dir = temp_path(a, "a-folder");
    mkdir(dir, 0700);
    return dir;
}

TEST(document_save_of_an_untitled_document_says_it_has_no_file) {
    Document *doc = doc_new(1);
    buf_edit(doc->buf, 0, 0, S("text"));
    errno = 0;
    CHECK(!doc_save(doc, NULL));
    CHECK_EQ(errno, ENOENT);
    CHECK(doc->path == NULL);
    CHECK(doc_is_dirty(doc));
    doc_free(doc);
}

TEST(document_save_as_failed_preserves_path) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "saveas-path.txt");
    CHECK(os_write_file(path, S("original\n")));
    for (u32 which = 0; which < 2; which++) {
        Document *doc = doc_open(1, path);
        CHECK(doc != NULL);
        if (!doc) break;
        buf_edit(doc->buf, 0, 0, S("edited "));
        DocIdentity before = identity_of(doc);
        errno = 0;
        CHECK(!doc_save(doc, unwritable(a, which)));
        CHECK(errno != 0);
        DocIdentity after = identity_of(doc);
        check_same_identity(&before, &after);
        doc_free(doc);
    }
    rmdir(temp_path(a, "a-folder"));
    os_remove_file(path);
    arena_free(a);
}

TEST(document_save_as_failed_preserves_dirty_state_and_saved_version) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "saveas-dirty.txt");
    CHECK(os_write_file(path, S("original\n")));
    Document *doc = doc_open(1, path);
    CHECK(doc != NULL);
    if (doc) {
        buf_edit(doc->buf, 0, 0, S("edited "));
        Version saved = version_clone(&doc->saved_version);
        CHECK(!doc_save(doc, unwritable(a, 0)));
        CHECK(doc_is_dirty(doc));
        CHECK(version_eq(&saved, &doc->saved_version));
        version_free(&saved);
        doc_free(doc);
    }
    os_remove_file(path);
    arena_free(a);
}

TEST(document_save_as_failed_preserves_original_file) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "saveas-original.txt");
    CHECK(os_write_file(path, S("original\n")));
    Document *doc = doc_open(1, path);
    CHECK(doc != NULL);
    if (doc) {
        buf_edit(doc->buf, 0, 0, S("edited "));
        CHECK(!doc_save(doc, unwritable(a, 0)));
        Str data;
        CHECK(os_read_file(a, path, &data));
        CHECK_STR(data, S("original\n"));
        doc_free(doc);
    }
    os_remove_file(path);
    arena_free(a);
}

TEST(document_save_as_failed_then_save_writes_original) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "saveas-then-save.txt");
    CHECK(os_write_file(path, S("original\n")));
    Document *doc = doc_open(1, path);
    CHECK(doc != NULL);
    if (doc) {
        buf_edit(doc->buf, 0, 0, S("edited "));
        CHECK(!doc_save(doc, unwritable(a, 0)));
        CHECK(doc_save(doc, NULL));
        Str data;
        CHECK(os_read_file(a, path, &data));
        CHECK_STR(data, S("edited original\n"));
        CHECK(!doc_is_dirty(doc));
        CHECK_EQ(doc_disk_state(doc), DISK_UNCHANGED);
        doc_free(doc);
    }
    os_remove_file(path);
    arena_free(a);
}

TEST(document_save_as_failed_untitled_remains_untitled) {
    Arena *a = arena_new(0);
    Document *doc = doc_new(1);
    buf_edit(doc->buf, 0, 0, S("draft\n"));
    CHECK(!doc_save(doc, unwritable(a, 0)));
    CHECK(doc->path == NULL);
    CHECK(!doc->on_disk);
    CHECK(doc_is_dirty(doc));
    CHECK(!doc_save(doc, NULL)); // still no name to save under
    doc_free(doc);
    arena_free(a);
}

TEST(document_save_as_failed_encoding_preserves_identity) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "saveas-latin1.txt");
    char *other = temp_path(a, "saveas-latin1-other.txt");
    CHECK(os_write_file(path, S("caf\xe9\n")));
    Document *doc = doc_open_as(1, path, ENCODING_ISO_8859_1);
    CHECK(doc != NULL);
    if (doc) {
        CHECK_EQ(doc->encoding, ENCODING_ISO_8859_1);
        buf_edit(doc->buf, 0, 0, S("\xe2\x82\xac ")); // a euro sign Latin-1 has no byte for
        DocIdentity before = identity_of(doc);
        errno = 0;
        CHECK(!doc_save(doc, other));
        CHECK_EQ(errno, EILSEQ);
        DocIdentity after = identity_of(doc);
        check_same_identity(&before, &after);
        CHECK(!os_file_info(other).exists);
        Str data;
        CHECK(os_read_file(a, path, &data));
        CHECK_STR(data, S("caf\xe9\n"));
        doc_free(doc);
    }
    os_remove_file(path);
    arena_free(a);
}

TEST(document_save_as_success_updates_identity_once) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "saveas-from.txt");
    char *other = temp_path(a, "saveas-to.txt");
    os_remove_file(other);
    CHECK(os_write_file(path, S("original\n")));
    Document *doc = doc_open(1, path);
    CHECK(doc != NULL);
    if (doc) {
        buf_edit(doc->buf, 0, 0, S("edited "));
        CHECK(doc_save(doc, other));
        CHECK_STR(str_from_cstr(doc->path), str_from_cstr(other));
        CHECK(!doc_is_dirty(doc));
        CHECK(doc->on_disk);
        CHECK_EQ(doc->disk_size, 16);
        CHECK_EQ(doc_disk_state(doc), DISK_UNCHANGED);
        Str data;
        CHECK(os_read_file(a, other, &data));
        CHECK_STR(data, S("edited original\n"));
        CHECK(os_read_file(a, path, &data));
        CHECK_STR(data, S("original\n")); // the old file is left as it was
        // Saving again goes to the new name.
        buf_edit(doc->buf, 0, 0, S("again "));
        CHECK(doc_save(doc, NULL));
        CHECK(os_read_file(a, other, &data));
        CHECK_STR(data, S("again edited original\n"));
        doc_free(doc);
    }
    os_remove_file(path);
    os_remove_file(other);
    arena_free(a);
}

// A change on disk the person agreed to write over is no longer one; the next change is.
TEST(document_accept_disk_takes_the_file_as_it_is) {
    Arena *a = arena_new(0);
    char *path = temp_path(a, "accept.txt");
    CHECK(os_write_file(path, S("original\n")));
    Document *doc = doc_open(1, path);
    CHECK(doc != NULL);
    if (doc) {
        buf_edit(doc->buf, 0, 0, S("mine "));
        CHECK(os_write_file(path, S("changed outside\n")));
        CHECK_EQ(doc_disk_state(doc), DISK_MODIFIED);
        doc_accept_disk(doc);
        CHECK_EQ(doc_disk_state(doc), DISK_UNCHANGED);
        CHECK(doc_is_dirty(doc)); // the text was not saved
        CHECK(os_write_file(path, S("changed again, and longer\n")));
        CHECK_EQ(doc_disk_state(doc), DISK_MODIFIED);
        // A file deleted and accepted is one the save makes again.
        os_remove_file(path);
        doc_accept_disk(doc);
        CHECK_EQ(doc_disk_state(doc), DISK_UNCHANGED);
        CHECK(!doc->on_disk);
        CHECK(doc_save(doc, NULL));
        Str data;
        CHECK(os_read_file(a, path, &data));
        CHECK_STR(data, S("mine original\n"));
        doc_free(doc);
    }
    Document *untitled = doc_new(1);
    doc_accept_disk(untitled); // nothing to look at
    CHECK(!untitled->on_disk);
    doc_free(untitled);
    os_remove_file(path);
    arena_free(a);
}
