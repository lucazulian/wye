// os_write_file: the file is replaced whole or not at all, its permissions are kept, and every
// failure says why and leaves nothing behind. Symbolic links are followed and stay; a file
// with hard links is written into and keeps them. The failures a test cannot cause on a real disk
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
    ASSERT(test_temp_dir(dir) != NULL);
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
static int fault_chgrp(int fd, unsigned group) {
    if (fails_now("chgrp")) {
        errno = g_fault.error;
        return -1;
    }
    return os_write_calls.chgrp(fd, group);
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

static int fault_open(const char *path) {
    if (fails_now("open")) {
        errno = g_fault.error;
        return -1;
    }
    return os_write_calls.open(path);
}

static const OsWriteCalls k_faulty = {fault_create, fault_write, fault_fchmod, fault_chgrp,
                                      fault_fsync,  fault_close, fault_rename, fault_open};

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

// --- symbolic links --------------------------------------------------------------------------

static bool is_link(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
}

TEST(os_write_through_a_symbolic_link_keeps_the_link) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *target = str_cstr(a, str_fmt(a, "%s/real.json", dir));
    char *link = str_cstr(a, str_fmt(a, "%s/settings.json", dir));
    CHECK(os_write_file(target, S("old\n")));
    CHECK_EQ(chmod(target, 0640), 0);
    CHECK_EQ(symlink(target, link), 0);
    CHECK(os_write_file(link, S("new\n")));
    CHECK(is_link(link));
    CHECK_STR(contents(a, target), S("new\n"));
    CHECK_EQ(mode_of(target), 0640);
    CHECK_EQ(entries(dir), 2);
    remove_tree(dir);
    arena_free(a);
}

// A relative target is read from the link's folder, and links to links are followed.
TEST(os_write_follows_relative_links_and_chains) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *sub = str_cstr(a, str_fmt(a, "%s/dotfiles", dir));
    CHECK_EQ(mkdir(sub, 0700), 0);
    char *target = str_cstr(a, str_fmt(a, "%s/real", sub));
    char *middle = str_cstr(a, str_fmt(a, "%s/middle", sub));
    char *first = str_cstr(a, str_fmt(a, "%s/first", dir));
    CHECK(os_write_file(target, S("old\n")));
    CHECK_EQ(symlink("real", middle), 0);
    CHECK_EQ(symlink("dotfiles/middle", first), 0);
    CHECK(os_write_file(first, S("new\n")));
    CHECK(is_link(first));
    CHECK(is_link(middle));
    CHECK_STR(contents(a, target), S("new\n"));
    CHECK_EQ(entries(dir), 2);
    CHECK_EQ(entries(sub), 2);
    remove_tree(dir);
    arena_free(a);
}

// A link to a file not made yet makes it, and the link then names it.
TEST(os_write_through_a_dangling_link_makes_its_file) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *target = str_cstr(a, str_fmt(a, "%s/later", dir));
    char *link = str_cstr(a, str_fmt(a, "%s/link", dir));
    CHECK_EQ(symlink("later", link), 0);
    CHECK(os_write_file(link, S("made\n")));
    CHECK(is_link(link));
    CHECK_STR(contents(a, target), S("made\n"));
    remove_tree(dir);
    arena_free(a);
}

TEST(os_write_through_a_loop_of_links_fails_and_makes_nothing) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *one = str_cstr(a, str_fmt(a, "%s/one", dir));
    char *two = str_cstr(a, str_fmt(a, "%s/two", dir));
    CHECK_EQ(symlink("two", one), 0);
    CHECK_EQ(symlink("one", two), 0);
    errno = 0;
    CHECK(!os_write_file(one, S("x")));
    CHECK_EQ(errno, ELOOP);
    CHECK(is_link(one));
    CHECK(is_link(two));
    CHECK_EQ(entries(dir), 2);
    remove_tree(dir);
    arena_free(a);
}

TEST(os_write_through_a_link_to_a_folder_fails) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *sub = str_cstr(a, str_fmt(a, "%s/sub", dir));
    char *link = str_cstr(a, str_fmt(a, "%s/link", dir));
    CHECK_EQ(mkdir(sub, 0700), 0);
    CHECK_EQ(symlink("sub", link), 0);
    errno = 0;
    CHECK(!os_write_file(link, S("x")));
    CHECK_EQ(errno, EISDIR);
    CHECK(is_link(link));
    CHECK_EQ(entries(sub), 0);
    remove_tree(dir);
    arena_free(a);
}

// A failure behind a link leaves the target as it was, and the link.
TEST(os_write_failure_through_a_link_keeps_both) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *target = str_cstr(a, str_fmt(a, "%s/real", dir));
    char *link = str_cstr(a, str_fmt(a, "%s/link", dir));
    CHECK(os_write_file(target, S("old\n")));
    CHECK_EQ(symlink("real", link), 0);
    CHECK(!write_with(link, S("new\n"), (Fault){.call = "rename", .error = EIO}));
    CHECK_EQ(errno, EIO);
    CHECK(is_link(link));
    CHECK_STR(contents(a, target), S("old\n"));
    CHECK_EQ(entries(dir), 2);
    remove_tree(dir);
    arena_free(a);
}

// --- hard links ------------------------------------------------------------------------------

static ino_t inode_of(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 ? st.st_ino : 0;
}

typedef struct Linked {
    char *dir, *path, *other;
} Linked;

// A file "file" with the text "old" and a second name "other".
static Linked linked_file(Arena *a, int mode) {
    Linked l = {.dir = fresh_dir(a)};
    l.path = str_cstr(a, str_fmt(a, "%s/file", l.dir));
    l.other = str_cstr(a, str_fmt(a, "%s/other", l.dir));
    ASSERT(os_write_file(l.path, S("old, with more bytes than the new\n")));
    ASSERT(chmod(l.path, (mode_t)mode) == 0);
    ASSERT(link(l.path, l.other) == 0);
    return l;
}

TEST(os_write_of_a_hard_linked_file_writes_both_names) {
    Arena *a = arena_new(0);
    Linked l = linked_file(a, 0754);
    ino_t inode = inode_of(l.path);
    CHECK(os_write_file(l.path, S("new\n")));
    CHECK_EQ(inode_of(l.path), inode);
    CHECK_STR(contents(a, l.path), S("new\n"));
    CHECK_STR(contents(a, l.other), S("new\n"));
    CHECK_EQ(mode_of(l.path), 0754);
    CHECK_EQ(entries(l.dir), 2);
    remove_tree(l.dir);
    arena_free(a);
}

// The old bytes are kept beside the file, privately, while the new ones are written.
static int g_copy_mode = -1;
static char g_copy_text[128];
static int open_after_looking(const char *path) {
    char dir[256];
    snprintf(dir, sizeof dir, "%.*s", (int)(strrchr(path, '/') - path), path);
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        if (!strstr(e->d_name, ".wye-")) continue;
        char copy[512];
        snprintf(copy, sizeof copy, "%s/%s", dir, e->d_name);
        g_copy_mode = mode_of(copy);
        FILE *f = fopen(copy, "rb");
        usize n = f ? fread(g_copy_text, 1, sizeof g_copy_text - 1, f) : 0;
        g_copy_text[n] = 0;
        if (f) fclose(f);
    }
    if (d) closedir(d);
    return os_write_calls.open(path);
}

TEST(os_write_of_a_hard_linked_file_keeps_a_private_copy_meanwhile) {
    Arena *a = arena_new(0);
    Linked l = linked_file(a, 0644);
    g_copy_mode = -1;
    g_copy_text[0] = 0;
    OsWriteCalls calls = os_write_calls;
    calls.open = open_after_looking;
    CHECK(os_write_file_with(l.path, S("new\n"), &calls));
    CHECK_EQ(g_copy_mode, 0600);
    CHECK_STR(str_from_cstr(g_copy_text), S("old, with more bytes than the new\n"));
    CHECK_EQ(entries(l.dir), 2);
    remove_tree(l.dir);
    arena_free(a);
}

// A write into the file that fails once: the old bytes are written back, under both names,
// and the copy is gone.
static void check_rewrite_failure(const char *call, int after) {
    Arena *a = arena_new(0);
    Linked l = linked_file(a, 0644);
    errno = 0;
    CHECK(!write_with(l.path, S("new, cut short by a failure\n"),
                      (Fault){.call = call, .error = ENOSPC, .after = after, .times = 1}));
    CHECK_EQ(errno, ENOSPC);
    CHECK_STR(contents(a, l.path), S("old, with more bytes than the new\n"));
    CHECK_STR(contents(a, l.other), S("old, with more bytes than the new\n"));
    CHECK_EQ(entries(l.dir), 2);
    remove_tree(l.dir);
    arena_free(a);
}

TEST(os_write_into_a_file_that_fails_puts_the_old_bytes_back) {
    check_rewrite_failure("open", 0);
    check_rewrite_failure("write", 1); // the first write is the copy's
    check_rewrite_failure("fsync", 1);
    check_rewrite_failure("close", 1);
}

// The copy cannot be made: the file is not touched.
TEST(os_write_into_a_file_without_room_for_its_copy_changes_nothing) {
    Arena *a = arena_new(0);
    Linked l = linked_file(a, 0644);
    CHECK(!write_with(l.path, S("new\n"), (Fault){.call = "create", .error = ENOSPC}));
    CHECK_EQ(errno, ENOSPC);
    CHECK_STR(contents(a, l.path), S("old, with more bytes than the new\n"));
    CHECK_EQ(entries(l.dir), 2);
    CHECK(!write_with(l.path, S("new\n"), (Fault){.call = "write", .error = EIO}));
    CHECK_EQ(errno, EIO);
    CHECK_STR(contents(a, l.path), S("old, with more bytes than the new\n"));
    CHECK_EQ(entries(l.dir), 2);
    remove_tree(l.dir);
    arena_free(a);
}

// The old bytes cannot be written back either: the copy stays beside the file, with them.
TEST(os_write_into_a_file_that_cannot_be_restored_leaves_the_copy) {
    Arena *a = arena_new(0);
    Linked l = linked_file(a, 0644);
    CHECK(!write_with(l.path, S("new\n"), (Fault){.call = "open", .error = EACCES}));
    CHECK_EQ(errno, EACCES);
    CHECK_EQ(entries(l.dir), 3);
    DIR *d = opendir(l.dir);
    Str copy = S("(none)");
    for (struct dirent *e; d && (e = readdir(d)) != NULL;)
        if (strstr(e->d_name, ".wye-"))
            copy = contents(a, str_cstr(a, str_fmt(a, "%s/%s", l.dir, e->d_name)));
    if (d) closedir(d);
    CHECK_STR(copy, S("old, with more bytes than the new\n"));
    remove_tree(l.dir);
    arena_free(a);
}

// "f" and links "l1" -> "f", "l2" -> "l1"... up to "lN"; the name of the last.
static char *chain_of_links(Arena *a, const char *dir, int n) {
    CHECK(os_write_file(str_cstr(a, str_fmt(a, "%s/f", dir)), S("old\n")));
    for (int i = 1; i <= n; i++) {
        char *to = i == 1 ? "f" : str_cstr(a, str_fmt(a, "l%d", i - 1));
        CHECK_EQ(symlink(to, str_cstr(a, str_fmt(a, "%s/l%d", dir, i))), 0);
    }
    return str_cstr(a, str_fmt(a, "%s/l%d", dir, n));
}

// As many links as the system follows, and not one more.
TEST(os_write_follows_forty_links_and_no_more) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    CHECK(os_write_file(chain_of_links(a, dir, 40), S("new\n")));
    CHECK_STR(contents(a, str_cstr(a, str_fmt(a, "%s/f", dir))), S("new\n"));
    remove_tree(dir);
    dir = fresh_dir(a);
    char *last = chain_of_links(a, dir, 41);
    errno = 0;
    CHECK(!os_write_file(last, S("new\n")));
    CHECK_EQ(errno, ELOOP);
    CHECK_STR(contents(a, str_cstr(a, str_fmt(a, "%s/f", dir))), S("old\n"));
    CHECK_EQ(entries(dir), 42);
    remove_tree(dir);
    arena_free(a);
}

// A link named without a folder, from the current one, to a file of one letter.
TEST(os_write_through_a_link_named_in_the_current_folder) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    CHECK(os_write_file(str_cstr(a, str_fmt(a, "%s/r", dir)), S("old\n")));
    CHECK_EQ(symlink("r", str_cstr(a, str_fmt(a, "%s/link", dir))), 0);
    pid_t pid = fork(); // the current folder of this process is left alone
    if (pid == 0) _exit(chdir(dir) == 0 && os_write_file("link", S("new\n")) ? 0 : 1);
    int status = 0;
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK_STR(contents(a, str_cstr(a, str_fmt(a, "%s/r", dir))), S("new\n"));
    CHECK(is_link(str_cstr(a, str_fmt(a, "%s/link", dir))));
    remove_tree(dir);
    arena_free(a);
}

// The error said is the failure's, also when a close that works changes errno: for the copy,
// and for the file written into.
static int g_fsyncs, g_fsync_fails;
static int nth_fsync_fails(int fd) {
    if (++g_fsyncs == g_fsync_fails) {
        errno = EIO;
        return -1;
    }
    return os_write_calls.fsync(fd);
}

TEST(os_write_into_a_file_says_the_failure_not_what_close_left) {
    for (int fails = 1; fails <= 2; fails++) { // the copy's fsync, then the file's
        Arena *a = arena_new(0);
        Linked l = linked_file(a, 0644);
        g_fsyncs = 0;
        g_fsync_fails = fails;
        OsWriteCalls calls = os_write_calls;
        calls.fsync = nth_fsync_fails;
        calls.close = close_sets_errno;
        errno = 0;
        CHECK(!os_write_file_with(l.path, S("new\n"), &calls));
        CHECK_EQ(errno, EIO);
        CHECK_STR(contents(a, l.path), S("old, with more bytes than the new\n"));
        CHECK_EQ(entries(l.dir), 2);
        remove_tree(l.dir);
        arena_free(a);
    }
}

// --- a folder that takes no new file ---------------------------------------------------------

static int create_refused(const char *path, int mode) {
    UNUSED(path);
    UNUSED(mode);
    errno = EACCES;
    return -1;
}

// A file that can be written, in a folder that refuses a new file beside it (create fails with
// EACCES every time): the file itself is written, and stays the file it was.
TEST(os_write_in_a_folder_that_takes_no_new_file_writes_into_the_file) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    CHECK(os_write_file(path, S("old, with more bytes than the new\n")));
    CHECK_EQ(chmod(path, 0640), 0);
    ino_t inode = inode_of(path);
    CHECK(write_with(path, S("new\n"), (Fault){.call = "create", .error = EACCES}));
    CHECK_STR(contents(a, path), S("new\n"));
    CHECK_EQ(inode_of(path), inode);
    CHECK_EQ(mode_of(path), 0640);
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}

// The same on a real folder closed to new files. Not for the administrator, to whom no folder
// is closed.
TEST(os_write_in_a_read_only_folder_writes_into_the_file) {
    if (geteuid() == 0) return;
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    CHECK(os_write_file(path, S("old\n")));
    CHECK_EQ(chmod(dir, 0555), 0);
    CHECK(os_write_file(path, S("new\n")));
    CHECK_STR(contents(a, path), S("new\n"));
    // A file that is not there cannot be made, and the failure says why.
    char *missing = str_cstr(a, str_fmt(a, "%s/missing.txt", dir));
    errno = 0;
    CHECK(!os_write_file(missing, S("new\n")));
    CHECK_EQ(errno, EACCES);
    CHECK_EQ(chmod(dir, 0755), 0);
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}

// Only a folder that refuses the file: a disk with no room for it fails the write.
TEST(os_write_in_a_folder_with_no_room_does_not_write_into_the_file) {
    check_failure("create", EROFS);
    check_failure("create", EPERM);
}

// Nothing is beside the file to put back: when the write into it fails, the bytes read before
// are written again from memory.
TEST(os_write_into_a_file_without_a_copy_puts_the_old_bytes_back) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    CHECK(os_write_file(path, S("original\n")));
    OsWriteCalls calls = k_faulty;
    calls.create = create_refused;
    g_fault = (Fault){.call = "write", .error = ENOSPC, .times = 1};
    errno = 0;
    CHECK(!os_write_file_with(path, S("new, cut short by a failure\n"), &calls));
    CHECK_EQ(errno, ENOSPC);
    g_fault = (Fault){0};
    CHECK_STR(contents(a, path), S("original\n"));
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}

// A file with two names there is written into as anywhere, without the copy beside it.
TEST(os_write_of_a_hard_linked_file_in_a_folder_that_takes_no_new_file) {
    Arena *a = arena_new(0);
    Linked l = linked_file(a, 0644);
    CHECK(write_with(l.path, S("new\n"), (Fault){.call = "create", .error = EACCES}));
    CHECK_STR(contents(a, l.path), S("new\n"));
    CHECK_STR(contents(a, l.other), S("new\n"));
    CHECK_EQ(entries(l.dir), 2);
    remove_tree(l.dir);
    arena_free(a);
}

// --- the group -------------------------------------------------------------------------------

static u32 group_of(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 ? (u32)st.st_gid : UINT32_MAX;
}

// Gives the file a group that a new file made beside it would not have, and returns it; false
// where this user has no such group to give.
static bool give_another_group(const char *path, u32 *out) {
    gid_t groups[64];
    int count = getgroups((int)ARRAY_LEN(groups), groups);
    u32 made_with = group_of(path);
    for (int i = -1; i < count; i++) {
        gid_t group = i < 0 ? getegid() : groups[i];
        if ((u32)group == made_with || chown(path, (uid_t)-1, group) != 0) continue;
        *out = (u32)group;
        return true;
    }
    return false;
}

// The new file is given the group of the one it replaces, not the one its folder gives.
TEST(os_write_keeps_the_group) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    CHECK(os_write_file(path, S("old\n")));
    u32 group;
    if (give_another_group(path, &group)) {
        ino_t inode = inode_of(path);
        CHECK(os_write_file(path, S("new\n")));
        CHECK_STR(contents(a, path), S("new\n"));
        CHECK_EQ(group_of(path), group);
        CHECK(inode_of(path) != inode); // replaced, not written into
        CHECK_EQ(entries(dir), 1);
    }
    remove_tree(dir);
    arena_free(a);
}

// A group that cannot be given to the new file: the old one is written into, and keeps it.
TEST(os_write_of_a_file_whose_group_cannot_be_given_writes_into_it) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    CHECK(os_write_file(path, S("old, with more bytes than the new\n")));
    u32 group;
    if (give_another_group(path, &group)) {
        ino_t inode = inode_of(path);
        CHECK(write_with(path, S("new\n"), (Fault){.call = "chgrp", .error = EPERM}));
        CHECK_STR(contents(a, path), S("new\n"));
        CHECK_EQ(group_of(path), group);
        CHECK_EQ(inode_of(path), inode);
        CHECK_EQ(entries(dir), 1);
    }
    remove_tree(dir);
    arena_free(a);
}

// A change of group that is refused and changes nothing (the new file has the group already)
// is no failure: the file is replaced.
TEST(os_write_with_a_refused_change_to_the_same_group_replaces_the_file) {
    Arena *a = arena_new(0);
    char *dir = fresh_dir(a);
    char *path = str_cstr(a, str_fmt(a, "%s/file.txt", dir));
    CHECK(os_write_file(path, S("old\n")));
    ino_t inode = inode_of(path);
    CHECK(write_with(path, S("new\n"), (Fault){.call = "chgrp", .error = EPERM}));
    CHECK_STR(contents(a, path), S("new\n"));
    CHECK(inode_of(path) != inode);
    CHECK_EQ(entries(dir), 1);
    remove_tree(dir);
    arena_free(a);
}
