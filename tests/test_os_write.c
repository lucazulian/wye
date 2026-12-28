// os_write_file: the file is replaced whole or not at all, its permissions are kept, and every
// failure says why and leaves nothing behind. The failures a test cannot cause on a real disk
// (a full disk, a write that makes no progress, fsync or close failing) are made by replacing
// one call of the write (OsWriteCalls).
#include "test.h"

#include "platform/os.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static char *fresh_dir(Arena *a) {
    char dir[] = "/tmp/wye_os_write_XXXXXX";
    ASSERT(mkdtemp(dir) != NULL);
    return str_cstr(a, str_from_cstr(dir));
}

static u32 entries(const char *dir) {
    DIR *d = opendir(dir);
    u32 n = 0;
    for (struct dirent *e; d && (e = readdir(d)) != NULL;)
        n += strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0;
    if (d) closedir(d);
    return n;
}

static int mode_of(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 ? (int)(st.st_mode & 07777) : -1;
}

static void remove_tree(const char *dir) {
    char command[256];
    snprintf(command, sizeof command, "rm -rf '%s'", dir);
    ASSERT(system(command) == 0);
}

static Str contents(Arena *a, const char *path) {
    Str data;
    return os_read_file(a, path, &data) ? data : S("(missing)");
}

// --- the calls that fail ---------------------------------------------------------------------

// How a replaced call behaves this time: the call that fails, with which errno, after how many
// calls that succeed, how many times (0: every time after); and the most a write takes at once.
typedef struct Fault {
    const char *call;
    int error, after, times;
    usize write_max;
    int calls;
} Fault;
static Fault g_fault;

static bool fails_now(const char *call) {
    if (!g_fault.call || strcmp(g_fault.call, call) != 0) return false;
    int n = g_fault.calls++;
    return n >= g_fault.after && (!g_fault.times || n < g_fault.after + g_fault.times);
}

static int fault_create(const char *path, int mode) {
    if (fails_now("create")) {
        errno = g_fault.error;
        return -1;
    }
    return os_write_calls.create(path, mode);
}
static long fault_write(int fd, const void *data, usize len) {
    if (fails_now("write")) {
        errno = g_fault.error;
        return g_fault.error ? -1 : 0;
    }
    return os_write_calls.write(fd, data, g_fault.write_max ? MIN(len, g_fault.write_max) : len);
}
static int fault_fchmod(int fd, int mode) {
    if (fails_now("fchmod")) {
        errno = g_fault.error;
        return -1;
    }
    return os_write_calls.fchmod(fd, mode);
}
static int fault_fsync(int fd) {
    if (fails_now("fsync")) {
        errno = g_fault.error;
        return -1;
    }
    return os_write_calls.fsync(fd);
}
static int fault_close(int fd) {
    int r = os_write_calls.close(fd); // closed in any case, as close does
    if (fails_now("close")) {
        errno = g_fault.error;
        return -1;
    }
    return r;
}
static int fault_rename(const char *from, const char *to) {
    if (fails_now("rename")) {
        errno = g_fault.error;
        return -1;
    }
    return os_write_calls.rename(from, to);
}

static const OsWriteCalls k_faulty = {fault_create, fault_write, fault_fchmod,
                                      fault_fsync,  fault_close, fault_rename};

static bool write_with(const char *path, Str data, Fault fault) {
    g_fault = fault;
    bool ok = os_write_file_with(path, data, &k_faulty);
    int error = errno;
    g_fault = (Fault){0};
    errno = error;
    return ok;
}

// A failure of `call` with `error`: false, errno kept, the old file whole, nothing left over.
static void check_failure(const char *call, int error) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    CHECK(os_write_file(path, S("original\n")));
    // Private, so that the new file must be given its mode: a failing fchmod is seen.
    CHECK_EQ(chmod(path, 0600), 0);
    errno = 0;
    CHECK(!write_with(path, S("a new text, longer than the old\n"),
                      (Fault){.call = call, .error = error}));
    CHECK_EQ(errno, error);
    CHECK_STR(contents(a, path), S("original\n"));
    CHECK_EQ(mode_of(path), 0600);
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}

TEST(os_write_disk_full) {
    check_failure("write", ENOSPC);
}
TEST(os_write_io_error) {
    check_failure("write", EIO);
}
TEST(os_write_fchmod_failure) {
    check_failure("fchmod", EPERM);
}
TEST(os_write_fsync_failure) {
    check_failure("fsync", EIO);
}
TEST(os_write_close_failure) {
    check_failure("close", EIO);
}
TEST(os_write_rename_failure) {
    check_failure("rename", EXDEV);
}
TEST(os_write_temporary_file_cannot_be_made) {
    check_failure("create", ENOSPC);
}

// A write that stops after a part fails then: the old file is whole.
TEST(os_write_failure_after_a_partial_write_preserves_original) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    CHECK(os_write_file(path, S("original\n")));
    CHECK(!write_with(path, S("0123456789abcdef"),
                      (Fault){.call = "write", .error = ENOSPC, .after = 2, .write_max = 3}));
    CHECK_EQ(errno, ENOSPC);
    CHECK_STR(contents(a, path), S("original\n"));
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}

TEST(os_write_partial_writes_are_continued) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    CHECK(write_with(path, S("written three bytes at a time\n"), (Fault){.write_max = 3}));
    CHECK_STR(contents(a, path), S("written three bytes at a time\n"));
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}

TEST(os_write_interrupted_write_is_tried_again) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    CHECK(write_with(
        path, S("after two signals\n"),
        (Fault){.call = "write", .error = EINTR, .after = 1, .times = 2, .write_max = 5}));
    CHECK_STR(contents(a, path), S("after two signals\n"));
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}

// A write that returns 0 without an error makes no progress: it fails with EIO instead of
// trying for ever.
TEST(os_write_zero_progress) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    CHECK(os_write_file(path, S("original\n")));
    CHECK(!write_with(path, S("never written"), (Fault){.call = "write", .error = 0}));
    CHECK_EQ(errno, EIO);
    CHECK_STR(contents(a, path), S("original\n"));
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}

TEST(os_write_to_a_folder_fails_and_makes_nothing) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *sub = str_cstr(a, str_fmt(a, "%s/sub", dir));
    CHECK_EQ(mkdir(sub, 0700), 0);
    errno = 0;
    CHECK(!os_write_file(sub, S("x")));
    CHECK_EQ(errno, EISDIR);
    CHECK_EQ(entries(dir), 1);
    char *missing = str_cstr(a, str_fmt(a, "%s/no/file.txt", dir));
    CHECK(!os_write_file(missing, S("x")));
    CHECK_EQ(errno, ENOENT);
    remove_tree(dir);
    arena_free(a);
}

// --- permissions -----------------------------------------------------------------------------

// The mode a new file gets under `mask`, written by a child process so that the umask of this
// one is never changed.
static int new_file_mode(const char *path, mode_t mask) {
    pid_t pid = fork();
    if (pid == 0) {
        umask(mask);
        _exit(os_write_file(path, S("new\n")) ? 0 : 1);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? mode_of(path) : -1;
}

TEST(os_write_new_file_respects_umask) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/new.txt", dir));
    CHECK_EQ(new_file_mode(path, 022), 0644);
    os_remove_file(path);
    CHECK_EQ(new_file_mode(path, 077), 0600);
    os_remove_file(path);
    CHECK_EQ(new_file_mode(path, 002), 0664);
    remove_tree(dir);
    arena_free(a);
}

static void check_mode_kept(int mode) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file", dir));
    CHECK(os_write_file(path, S("one\n")));
    CHECK_EQ(chmod(path, (mode_t)mode), 0);
    CHECK(os_write_file(path, S("two\n")));
    CHECK_EQ(mode_of(path), mode);
    CHECK_STR(contents(a, path), S("two\n"));
    remove_tree(dir);
    arena_free(a);
}

TEST(os_write_preserves_existing_permissions) {
    check_mode_kept(0640);
    check_mode_kept(0444);
}
TEST(os_write_preserves_executable_bit) {
    check_mode_kept(0755);
}
TEST(os_write_private_file_remains_private) {
    check_mode_kept(0600);
}

// A system that cannot change permissions does not fail a file that has the ones wanted.
TEST(os_write_fchmod_failure_with_the_mode_already_right) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file", dir));
    CHECK(os_write_file(path, S("one\n")));
    struct stat st;
    CHECK_EQ(stat(path, &st), 0);
    // A new file in this process gets 0666 less this umask: the same mode as the old one.
    CHECK(write_with(path, S("two\n"), (Fault){.call = "fchmod", .error = EPERM}));
    CHECK_STR(contents(a, path), S("two\n"));
    CHECK_EQ(mode_of(path), (int)(st.st_mode & 07777));
    remove_tree(dir);
    arena_free(a);
}

// --- the temporary file ----------------------------------------------------------------------

TEST(os_write_create_refuses_a_name_that_exists) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/taken", dir));
    CHECK(os_write_file(path, S("mine\n")));
    errno = 0;
    CHECK_EQ(os_write_calls.create(path, 0600), -1);
    CHECK_EQ(errno, EEXIST);
    CHECK_STR(contents(a, path), S("mine\n"));
    remove_tree(dir);
    arena_free(a);
}

// Names refused as taken before one is given, and the names asked for.
typedef struct Taken {
    int refuse, tried;
    char names[20][256];
} Taken;
static Taken g_taken;

static int taken_create(const char *path, int mode) {
    if (g_taken.tried < 20)
        snprintf(g_taken.names[g_taken.tried], sizeof g_taken.names[0], "%s", path);
    if (g_taken.tried++ < g_taken.refuse) {
        errno = EEXIST;
        return -1;
    }
    return os_write_calls.create(path, mode);
}

static bool write_with_names_taken(const char *path, Str data, int refuse) {
    g_taken = (Taken){.refuse = refuse};
    OsWriteCalls calls = os_write_calls;
    calls.create = taken_create;
    return os_write_file_with(path, data, &calls);
}

// A name beside the file, ".wye-" and twelve hexadecimal digits.
static bool beside(const char *name, const char *path) {
    usize n = strlen(path);
    if (strncmp(name, path, n) != 0 || strncmp(name + n, ".wye-", 5) != 0) return false;
    const char *digits = name + n + 5;
    if (strlen(digits) != 12) return false;
    for (const char *p = digits; *p; p++)
        if (!strchr("0123456789abcdef", *p)) return false;
    return true;
}

TEST(os_write_tries_other_names_while_they_are_taken) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file", dir));
    CHECK(write_with_names_taken(path, S("written\n"), 15));
    CHECK_EQ(g_taken.tried, 16);
    for (int i = 0; i < 16; i++) {
        CHECK(beside(g_taken.names[i], path));
        for (int j = 0; j < i; j++) CHECK(strcmp(g_taken.names[i], g_taken.names[j]) != 0);
    }
    CHECK_STR(contents(a, path), S("written\n"));
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}

TEST(os_write_gives_up_after_sixteen_names_taken) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file", dir));
    CHECK(os_write_file(path, S("original\n")));
    errno = 0;
    CHECK(!write_with_names_taken(path, S("lost\n"), 1000));
    CHECK_EQ(errno, EEXIST);
    CHECK_EQ(g_taken.tried, 16);
    CHECK_STR(contents(a, path), S("original\n"));
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}

// --- what errno says -------------------------------------------------------------------------

// A write that takes nothing and says no error, with an EINTR left over from before: it fails
// rather than trying again for ever.
static long write_nothing_after_eintr(int fd, const void *data, usize len) {
    UNUSED(fd);
    UNUSED(data);
    UNUSED(len);
    errno = EINTR;
    return 0;
}

TEST(os_write_zero_progress_with_a_stale_eintr_fails) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file", dir));
    CHECK(os_write_file(path, S("original\n")));
    OsWriteCalls calls = os_write_calls;
    calls.write = write_nothing_after_eintr;
    errno = 0;
    CHECK(!os_write_file_with(path, S("new\n"), &calls));
    CHECK_EQ(errno, EIO);
    CHECK_STR(contents(a, path), S("original\n"));
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}

// A call that succeeds may still change errno: the error said is the failure's.
static int fsync_fails(int fd) {
    UNUSED(fd);
    errno = EIO;
    return -1;
}
static int close_sets_errno(int fd) {
    int r = os_write_calls.close(fd);
    errno = EBADF;
    return r;
}

TEST(os_write_error_survives_a_close_that_sets_errno) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file", dir));
    CHECK(os_write_file(path, S("original\n")));
    OsWriteCalls calls = os_write_calls;
    calls.fsync = fsync_fails;
    calls.close = close_sets_errno;
    errno = 0;
    CHECK(!os_write_file_with(path, S("new\n"), &calls));
    CHECK_EQ(errno, EIO);
    CHECK_STR(contents(a, path), S("original\n"));
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}
