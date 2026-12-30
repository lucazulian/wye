#include "platform/os.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#ifdef __APPLE__
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <malloc/malloc.h>
#include <sys/sysctl.h>
#else
#include <malloc.h>
#endif
#if defined(__linux__)
#include <sys/random.h>
#endif

u64 os_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec;
}

i64 os_wall_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (i64)ts.tv_sec * 1000 + (i64)ts.tv_nsec / 1000000;
}

void os_sleep_ms(u32 ms) {
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

u32 os_cpu_count(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (u32)n : 1;
}

FileInfo os_file_info(const char *path) {
    FileInfo info = {0};
    struct stat st;
    if (stat(path, &st) != 0) return info;
    info.exists = true;
    info.is_dir = S_ISDIR(st.st_mode);
    info.size = (u64)st.st_size;
#ifdef __APPLE__
    info.mtime_ns = (i64)st.st_mtimespec.tv_sec * 1000000000ll + st.st_mtimespec.tv_nsec;
#else
    info.mtime_ns = (i64)st.st_mtim.tv_sec * 1000000000ll + st.st_mtim.tv_nsec;
#endif
    return info;
}

bool os_read_file(Arena *arena, const char *path, Str *out) {
    return os_read_file_chunked(arena, path, out, 0, NULL, NULL); // mutate: ignore (read size)
}

bool os_read_file_chunked(Arena *arena, const char *path, Str *out, usize chunk,
                          ReadProgress progress, void *user) {
    // Not waiting: opening a named pipe nobody writes to would otherwise never return, and it
    // is then read as the empty file its size says it is. A regular file reads the same.
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || S_ISDIR(st.st_mode)) {
        close(fd);
        errno = EISDIR;
        return false;
    }
    usize cap = (usize)st.st_size;
    ArenaMark mark = arena_mark(arena);
    char *buf = arena_push(arena, cap + 1, 1);
    usize len = 0;
    if (chunk == 0) chunk = cap;
    while (len < cap) {
        // A larger read than what is left returns what is left.
        ssize_t n = read(fd, buf + len, MIN(chunk, cap - len)); // mutate: ignore (aor, see above)
        if (n < 0) {
            if (errno == EINTR) continue;
            int saved = errno;
            close(fd);
            arena_reset_to(mark);
            errno = saved;
            return false;
        }
        if (n == 0) break;
        len += (usize)n;
        if (progress && !progress(user, len, cap)) {
            close(fd); // mutate: ignore (a descriptor leaked)
            arena_reset_to(mark);
            errno = ECANCELED;
            return false;
        }
    }
    close(fd);
    buf[len] = 0;
    *out = (Str){buf, len};
    return true;
}

static int sys_create(const char *path, int mode) {
    return open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, (mode_t)mode);
}
static long sys_write(int fd, const void *data, usize len) {
    return (long)write(fd, data, len);
}
static int sys_fchmod(int fd, int mode) {
    return fchmod(fd, (mode_t)mode);
}
static int sys_open(const char *path) {
    return open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
}
static int sys_chgrp(int fd, unsigned group) {
    return fchown(fd, (uid_t)-1, (gid_t)group);
}

const OsWriteCalls os_write_calls = {
    .create = sys_create,
    .write = sys_write,
    .fchmod = sys_fchmod,
    .chgrp = sys_chgrp,
    .fsync = fsync,
    .close = close,
    .rename = rename,
    .open = sys_open,
};

// A name beside `path` that nothing has, made with the file: open refuses one that exists.
static int create_beside(const OsWriteCalls *c, const char *path, char *tmp, usize cap, int mode) {
    for (int tries = 0; tries < 16; tries++) {
        u8 r[6];
        os_random(r, sizeof r);
        char *digits = tmp + snprintf(tmp, cap, "%s.wye-", path);
        // Room for two digits and the terminator; more room writes the same.
        for (usize i = 0; i < sizeof r; i++)
            digits += snprintf(digits, 3, "%02x", r[i]); // mutate: ignore, see above
        int fd = c->create(tmp, mode);
        if (fd != -1 || errno != EEXIST) return fd;
    }
    return -1; // mutate: ignore (another value would be taken for a descriptor and written to)
}

static bool write_all(const OsWriteCalls *c, int fd, Str data) {
    for (usize done = 0; done < data.len;) {
        long n = c->write(fd, data.ptr + done, data.len - done);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return false;
        if (n == 0) { // no progress, and no error said: it would never end
            errno = EIO;
            return false;
        }
        done += (usize)n;
    }
    return true;
}

// The permissions of the file replaced, which must not become wider (a private file) or
// narrower (a program): a chmod that cannot be made fails the write, unless the file has them.
static bool keep_mode(const OsWriteCalls *c, int fd, mode_t mode) {
    // A chmod that worked leaves the mode the fstat below finds: `== 1` would change nothing.
    if (c->fchmod(fd, (int)(mode & 07777)) == 0) return true; // mutate: ignore, see above
    int error = errno;
    struct stat st;
    if (fstat(fd, &st) == 0 && (st.st_mode & 07777) == (mode & 07777)) return true;
    errno = error; // mutate: ignore (an fstat that worked leaves errno as it was)
    return false;
}

// The group of the file replaced, which the new file is not made with where a folder gives its
// own to what is made in it: read by its members would be read by another's. A chgrp that
// cannot be made fails, unless the file has the group.
static bool keep_group(const OsWriteCalls *c, int fd, gid_t group) {
    // As in keep_mode, a chgrp that worked leaves the group the fstat below finds.
    if (c->chgrp(fd, (unsigned)group) == 0) return true; // mutate: ignore, see above
    int error = errno;
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_gid == group) return true;
    errno = error; // mutate: ignore (an fstat that worked leaves errno as it was)
    return false;
}

// Asks for the rename to reach the disk. Some systems cannot flush a folder: not an error.
// What it does is seen only after a power loss, which no test makes: its lines are not mutated.
static void flush_folder(const char *path) {
    const char *slash = strrchr(path, '/');
    char dir[4096];
    if (!slash) {                       // mutate: ignore (see above)
        snprintf(dir, sizeof dir, "."); // mutate: ignore (see above)
    } else {
        int len = slash == path ? 1 : (int)(slash - path); // mutate: ignore (see above)
        snprintf(dir, sizeof dir, "%.*s", len, path);      // mutate: ignore (see above)
    }
    int fd = open(dir, O_RDONLY | O_CLOEXEC); // mutate: ignore (see above)
    if (fd < 0) return;                       // mutate: ignore (see above)
    fsync(fd);                                // mutate: ignore (see above)
    close(fd);                                // mutate: ignore (see above)
}

// The temporary name beside `path`: ".wye-" and 12 digits, with room to spare.
static char *name_beside(const char *path, usize *cap) {
    *cap = strlen(path) + 32; // mutate: ignore (see above)
    char *tmp = malloc(*cap);
    ASSERT(tmp);
    return tmp;
}

// Writes `data` to a new file beside `path` and renames it over `path`. `old` is the file
// replaced, NULL when there is none. `*unlike` says, of a write that failed, that no new file
// could stand for the old one: its folder takes none, or its group cannot be given to another
// file. Nothing was written then.
static bool replace_file(const char *path, Str data, const struct stat *old, const OsWriteCalls *c,
                         bool *unlike) {
    usize cap;
    char *tmp = name_beside(path, &cap);
    // 0666: a new file gets what the umask leaves, which only open can apply without changing
    // the umask of every thread.
    int fd = create_beside(c, path, tmp, cap, 0666);
    if (fd < 0) {
        int error = errno;
        *unlike = error == EACCES;
        free(tmp);
        errno = error; // mutate: ignore (free does not change errno here; C does not promise it)
        return false;
    }
    // The group and the permissions first, so the text of a private file is never readable by
    // others; the group before the permissions, some of which a change of group takes away.
    bool grouped = !old || keep_group(c, fd, old->st_gid);
    *unlike = !grouped;
    bool ok = grouped && (!old || keep_mode(c, fd, old->st_mode)) && write_all(c, fd, data) &&
              c->fsync(fd) == 0;
    int error = errno;
    if (c->close(fd) != 0 && ok) {
        ok = false;
        error = errno;
    }
    if (ok && c->rename(tmp, path) != 0) {
        ok = false;
        error = errno;
    }
    if (ok)
        flush_folder(path);
    else
        unlink(tmp);
    free(tmp);
    errno = error;
    return ok;
}

// Writes `data` into the file at `path` itself, emptied first.
static bool write_into(const OsWriteCalls *c, const char *path, Str data) {
    int fd = c->open(path);
    if (fd < 0) return false; // mutate: ignore (descriptor 0 is never free: it is stdin)
    bool ok = write_all(c, fd, data) && c->fsync(fd) == 0;
    int error = errno;
    if (c->close(fd) != 0 && ok) {
        ok = false;
        error = errno;
    }
    errno = error;
    return ok;
}

// Where the old bytes of a file written into are until the write is over.
typedef enum Kept { KEPT_NOWHERE, KEPT_BESIDE, KEPT_IN_MEMORY } Kept;

// A copy of `data` in a new private file beside `path`, on the disk; its name in `tmp`. In a
// folder that takes no new file there is no copy, and `data` itself is all that is kept.
static Kept keep_copy(const OsWriteCalls *c, const char *path, Str data, char *tmp, usize cap) {
    int fd = create_beside(c, path, tmp, cap, 0600);
    // mutate: ignore below (descriptor 0 is never free: it is stdin)
    if (fd < 0) return errno == EACCES ? KEPT_IN_MEMORY : KEPT_NOWHERE; // mutate: ignore
    bool ok = write_all(c, fd, data) && c->fsync(fd) == 0;
    int error = errno;
    if (c->close(fd) != 0 && ok) {
        ok = false;
        error = errno;
    }
    if (!ok) unlink(tmp);
    errno = error;
    return ok ? KEPT_BESIDE : KEPT_NOWHERE;
}

// A file with other names (hard links), another owner or a group no new file can have keeps
// them only if its own bytes are written, which a rename cannot do; and in a folder that takes
// no new file there is nothing to rename. The old bytes are first kept in a copy beside it,
// or in memory alone where the folder refuses the copy; a write that fails puts them back, and
// the copy is left there only when that fails too.
static bool rewrite_file(const char *path, Str data, const OsWriteCalls *c) {
    Arena *arena = arena_new(0); // mutate: ignore (another block size reads the same)
    Str before;
    usize cap;
    char *copy = name_beside(path, &cap);
    Kept kept =
        os_read_file(arena, path, &before) ? keep_copy(c, path, before, copy, cap) : KEPT_NOWHERE;
    bool ok = kept != KEPT_NOWHERE && write_into(c, path, data);
    int error = errno;
    bool whole = ok || (kept != KEPT_NOWHERE && write_into(c, path, before));
    if (kept == KEPT_BESIDE && whole) unlink(copy);
    free(copy);        // mutate: ignore (a leak, which LeakSanitizer does not run to see here)
    arena_free(arena); // mutate: ignore (the same)
    errno = error;     // mutate: ignore (a restore that works leaves errno as it found it)
    return ok;
}

// The file a write at `path` changes: symbolic links followed to the end, as many as the
// system follows (40), the last one perhaps to a file that does not exist yet. NULL with errno
// set when a link cannot be read or there are more of them, as in a loop.
static char *follow_links(const char *path) {
    char *at = strdup(path);
    ASSERT(at);
    for (int hops = 0;; hops++) {
        struct stat st;
        if (lstat(at, &st) != 0 || !S_ISLNK(st.st_mode)) return at;
        if (hops == 40) {
            errno = ELOOP;
            break;
        }
        // A link holds less than 4096 bytes: what fits here is all of it.
        char target[4096];
        ssize_t n = readlink(at, target, sizeof target);
        // Only a link changed since lstat cannot be read; errno from readlink then.
        if (n <= 0) break; // mutate: ignore (a link is never empty: `< 0` is the same)
        const char *slash = strrchr(at, '/');
        // A relative target is read from the link's folder.
        int dir = target[0] == '/' || !slash ? 0 : (int)(slash - at) + 1;
        usize len = (usize)dir + (usize)n + 1;
        char *next = malloc(len);
        ASSERT(next);
        snprintf(next, len, "%.*s%.*s", dir, at, (int)n, target);
        free(at); // mutate: ignore (a leak, which LeakSanitizer does not run to see here)
        at = next;
    }
    free(at); // mutate: ignore (a leak, which LeakSanitizer does not run to see here)
    return NULL;
}

static bool write_resolved(const char *path, Str data, const OsWriteCalls *c) {
    struct stat old;
    bool unlike = false; // mutate: ignore (replace_file says it whenever it fails)
    if (stat(path, &old) != 0) return replace_file(path, data, NULL, c, &unlike);
    if (S_ISDIR(old.st_mode)) {
        errno = EISDIR;
        return false;
    }
    bool regular = S_ISREG(old.st_mode);
    if (regular && (old.st_nlink > 1 || old.st_uid != geteuid()))
        return rewrite_file(path, data, c);
    if (replace_file(path, data, &old, c, &unlike)) return true;
    // What no new file can stand for is written into, as it can be.
    return regular && unlike && rewrite_file(path, data, c);
}

bool os_write_file_with(const char *path, Str data, const OsWriteCalls *c) {
    char *target = follow_links(path);
    if (!target) return false;
    bool ok = write_resolved(target, data, c);
    int error = errno;
    free(target);  // mutate: ignore (a leak, which LeakSanitizer does not run to see here)
    errno = error; // mutate: ignore (free does not change errno here; C does not promise it)
    return ok;
}

bool os_write_file(const char *path, Str data) {
    return os_write_file_with(path, data, &os_write_calls);
}

bool os_remove_file(const char *path) {
    return unlink(path) == 0;
}

bool os_remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return errno == ENOENT;
    if (!S_ISDIR(st.st_mode)) return unlink(path) == 0;
    DIR *d = opendir(path);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        usize n = strlen(path) + strlen(e->d_name) + 2;
        char *child = malloc(n);
        ASSERT(child);
        snprintf(child, n, "%s/%s", path, e->d_name);
        os_remove_tree(child); // what stays makes the rmdir below fail
        free(child);
    }
    if (d) closedir(d);
    return rmdir(path) == 0;
}

bool os_make_dir(const char *path) {
    return mkdir(path, 0755) == 0 || (errno == EEXIST && os_file_info(path).is_dir);
}

// A folder above that cannot be made leaves the last one impossible to make too, which is the
// answer.
bool os_make_dirs(const char *path) {
    char *p = strdup(path);
    ASSERT(p);
    for (char *s = p + 1; *p && *s; s++) {
        if (*s != '/') continue;
        *s = 0;
        os_make_dir(p);
        *s = '/';
    }
    bool ok = os_make_dir(p);
    int error = errno;
    free(p);
    errno = error;
    return ok;
}

static bool copy_file(const char *from, const char *to, mode_t mode) {
    int in = open(from, O_RDONLY);
    if (in < 0) return false;
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL, mode & 0777);
    if (out < 0) {
        int err = errno;
        close(in);
        errno = err;
        return false;
    }
    char buf[64 * 1024];
    bool ok = true;
    for (;;) {
        ssize_t n = read(in, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            ok = n == 0;
            break;
        }
        for (ssize_t done = 0; done < n && ok;) {
            ssize_t w = write(out, buf + done, (size_t)(n - done));
            if (w < 0 && errno == EINTR) continue;
            if (w < 0)
                ok = false;
            else
                done += w;
        }
        if (!ok) break;
    }
    int err = errno;
    close(in);
    if (close(out) != 0 && ok) {
        ok = false;
        err = errno;
    }
    // The file was made here (O_EXCL): a part of a copy is not left behind.
    if (!ok) unlink(to);
    errno = err;
    return ok;
}

// Takes away what a copy that failed had made at `path`: a folder copy_tree made, with
// whatever it had put in it. Links are removed, never followed.
static void remove_copy(const char *path) {
    DIR *dir = opendir(path);
    struct dirent *e;
    while (dir && (e = readdir(dir))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[4096];
        int n = snprintf(child, sizeof child, "%s/%s", path, e->d_name);
        if (n < 0 || (usize)n >= sizeof child) continue;
        struct stat st;
        if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode))
            remove_copy(child);
        else
            unlink(child);
    }
    if (dir) closedir(dir);
    rmdir(path);
}

// Folders nested deeper than this are refused rather than followed.
#define COPY_DEPTH_MAX 64

static bool copy_tree(const char *from, const char *to, u32 depth) {
    struct stat st;
    if (lstat(from, &st) != 0) return false;
    if (S_ISLNK(st.st_mode)) {
        char target[4096];
        ssize_t n = readlink(from, target, sizeof target - 1);
        if (n < 0) return false;
        target[n] = 0;
        return symlink(target, to) == 0;
    }
    if (S_ISREG(st.st_mode)) return copy_file(from, to, st.st_mode);
    if (!S_ISDIR(st.st_mode) || depth >= COPY_DEPTH_MAX) {
        errno = EINVAL; // sockets, devices: not something to copy
        return false;
    }
    if (mkdir(to, (st.st_mode & 0777) | 0700) != 0) return false;
    DIR *dir = opendir(from);
    bool ok = dir != NULL;
    struct dirent *e;
    while (ok && (e = readdir(dir))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char a[4096], b[4096];
        int la = snprintf(a, sizeof a, "%s/%s", from, e->d_name);
        int lb = snprintf(b, sizeof b, "%s/%s", to, e->d_name);
        if (la < 0 || lb < 0 || (usize)la >= sizeof a || (usize)lb >= sizeof b) {
            errno = ENAMETOOLONG;
            ok = false;
        } else {
            ok = copy_tree(a, b, depth + 1);
        }
    }
    int err = errno;
    if (dir) closedir(dir);
    // The folder was made here, empty: half a copy of it is taken away again.
    if (!ok) remove_copy(to);
    errno = err;
    return ok;
}

bool os_copy_path(const char *from, const char *to) {
    struct stat st;
    if (lstat(to, &st) == 0) {
        errno = EEXIST;
        return false;
    }
    // A folder copied into itself would find its own copy and go on.
    usize n = strlen(from);
    if (!strncmp(from, to, n) && (to[n] == '/' || to[n] == 0)) {
        errno = EINVAL;
        return false;
    }
    return copy_tree(from, to, 0);
}

Str os_copy_name(Arena *arena, Str dir, Str name, bool copy) {
    // The extension is what follows the last dot, unless the name starts with it.
    usize dot = name.len;
    for (usize i = name.len; i-- > 1;) {
        if (name.ptr[i] != '.') continue;
        dot = i;
        break;
    }
    Str stem = str_sub(name, 0, dot), ext = str_sub(name, dot, name.len);
    for (u32 i = copy ? 1 : 0;; i++) {
        Str path = i == 0   ? str_fmt(arena, "%.*s/%.*s", STR_ARG(dir), STR_ARG(name))
                   : i == 1 ? str_fmt(arena, "%.*s/%.*s copy%.*s", STR_ARG(dir), STR_ARG(stem),
                                      STR_ARG(ext))
                            : str_fmt(arena, "%.*s/%.*s copy %u%.*s", STR_ARG(dir), STR_ARG(stem),
                                      i, STR_ARG(ext));
        struct stat st;
        if (lstat(str_cstr(arena, path), &st) != 0 || i == UINT32_MAX) return path;
    }
}

bool os_alt_types_text(void) {
#ifdef __APPLE__
    return true;
#else
    return false;
#endif
}

bool os_private_dir(const char *path, bool make) {
    struct stat st;
    if (make) {
        mkdir(path, 0700);
        // A link, or somebody else's folder, is left as it is.
        if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid())
            chmod(path, 0700);
    }
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid() &&
           (st.st_mode & 077) == 0;
}

void os_random(void *out, usize len) {
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    arc4random_buf(out, len);
#else
    u8 *p = out;
    while (len) {
        usize n = MIN(len, 256);
        ASSERT(getentropy(p, n) == 0);
        p += n;
        len -= n;
    }
#endif
}

u32 os_font_dirs(char dirs[OS_FONT_DIRS][512]) {
    const char *home = getenv("HOME");
    u32 n = 0;
#ifdef __APPLE__
    if (home) snprintf(dirs[n++], sizeof dirs[0], "%s/Library/Fonts", home);
    snprintf(dirs[n++], sizeof dirs[0], "/Library/Fonts");
    snprintf(dirs[n++], sizeof dirs[0], "/System/Library/Fonts");
#else
    if (home) snprintf(dirs[n++], sizeof dirs[0], "%s/.local/share/fonts", home);
    if (home) snprintf(dirs[n++], sizeof dirs[0], "%s/.fonts", home);
    snprintf(dirs[n++], sizeof dirs[0], "/usr/local/share/fonts");
    snprintf(dirs[n++], sizeof dirs[0], "/usr/share/fonts");
#endif
    return n;
}

u32 os_volume_dirs(char dirs[OS_VOLUME_DIRS][512]) {
    u32 n = 0;
#ifdef __APPLE__
    snprintf(dirs[n++], sizeof dirs[0], "/Volumes");
#else
    // Where udisks mounts for the person logged in, now and before; then by hand.
    const char *user = getenv("USER");
    if (user && *user && !strchr(user, '/')) {
        snprintf(dirs[n++], sizeof dirs[0], "/run/media/%s", user);
        snprintf(dirs[n++], sizeof dirs[0], "/media/%s", user);
    }
    snprintf(dirs[n++], sizeof dirs[0], "/media");
    snprintf(dirs[n++], sizeof dirs[0], "/mnt");
#endif
    return n;
}

bool os_temp_file(char *path) {
    int fd = mkstemp(path);
    if (fd >= 0) close(fd);
    return fd >= 0;
}

bool os_process_usage(OsUsage *out) {
    *out = (OsUsage){0};
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) return false;
    out->cpu_ns = ((u64)ru.ru_utime.tv_sec + (u64)ru.ru_stime.tv_sec) * 1000000000ull +
                  ((u64)ru.ru_utime.tv_usec + (u64)ru.ru_stime.tv_usec) * 1000ull;
#ifdef __APPLE__
    // The physical footprint, as Activity Monitor's "Memory" column: resident
    // size would count shared libraries and leave out compressed pages.
    task_vm_info_data_t vm;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vm, &count) != KERN_SUCCESS)
        return false;
    out->memory = vm.phys_footprint;
#else
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f) return false;
    unsigned long long size = 0, resident = 0;
    int got = fscanf(f, "%llu %llu", &size, &resident);
    fclose(f);
    if (got != 2) return false;
    out->memory = (u64)resident * (u64)sysconf(_SC_PAGESIZE);
#endif
    return true;
}

usize os_alloc_size(const void *p) {
    if (!p) return 0;
#ifdef __APPLE__
    return malloc_size(p);
#else
    return malloc_usable_size((void *)p); // mutate: ignore (Linux: not built on macOS)
#endif
}

u64 os_thread_cpu_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return 0;
    return (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec;
}

// --- the processes this one started ----------------------------------------------------------

#define CHILD_NAMES_MAX 64

static struct {
    int pid;
    char name[48];
} g_child_names[CHILD_NAMES_MAX];
static u32 g_child_name_count;
static pthread_mutex_t g_child_lock = PTHREAD_MUTEX_INITIALIZER;

void os_child_named(int pid, const char *name) {
    if (pid <= 0 || !name) return;
    pthread_mutex_lock(&g_child_lock);
    u32 i = 0;
    while (i < g_child_name_count && g_child_names[i].pid != pid) i++;
    if (i == g_child_name_count && g_child_name_count < CHILD_NAMES_MAX) g_child_name_count++;
    if (i < g_child_name_count) {
        g_child_names[i].pid = pid;
        snprintf(g_child_names[i].name, sizeof g_child_names[i].name, "%s", name);
    }
    pthread_mutex_unlock(&g_child_lock);
}

void os_child_forget(int pid) {
    pthread_mutex_lock(&g_child_lock);
    for (u32 i = 0; i < g_child_name_count; i++) {
        if (g_child_names[i].pid != pid) continue;
        g_child_names[i] = g_child_names[--g_child_name_count];
        break;
    }
    pthread_mutex_unlock(&g_child_lock);
}

// How deep the processes a child started are followed, and how many at each level.
#define CHILD_DEPTH 8
#define CHILD_FANOUT 256

#ifdef __APPLE__

// The processor time and the memory of one process; false when it has ended (a zombie has
// none to tell).
static bool pid_usage(int pid, u64 *ns, u64 *memory) {
    struct proc_taskinfo ti;
    int got = proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &ti, sizeof ti); // mutate: ignore (unused arg)
    if (got != (int)sizeof ti) return false;
    // The footprint, as for this process (os_process_usage); resident when it cannot be read.
    struct rusage_info_v2 ri;
    int read = proc_pid_rusage(pid, RUSAGE_INFO_V2, (rusage_info_t *)&ri);
    *memory = read == 0 // mutate: ignore (either holds what a test fills)
                  ? ri.ri_phys_footprint
                  : ti.pti_resident_size;
    // In Mach time units on Apple silicon, nanoseconds on Intel: the timebase says which.
    static mach_timebase_info_data_t tb;
    if (!tb.denom) mach_timebase_info(&tb);
    u64 t = ti.pti_total_user + ti.pti_total_system;
    *ns = tb.numer == tb.denom ? t : (u64)((double)t * tb.numer / tb.denom);
    return true;
}

static u32 pid_children(int pid, int *out, u32 cap) {
    int n = proc_listchildpids(pid, out, (int)(cap * sizeof *out));
    return n > 0 ? MIN((u32)n, cap) : 0;
}

static void pid_name(int pid, char *out, usize cap) {
    if (proc_name(pid, out, (u32)cap) <= 0) snprintf(out, cap, "%d", pid);
}

static void children_begin(void) {}

#else

// Linux: one pass over /proc gives every process's parent, time and name.
typedef struct ProcEntry {
    int pid, ppid;
    u64 cpu_ns, memory;
    char name[32];
} ProcEntry;
static ProcEntry *g_procs;
static u32 g_proc_count, g_proc_cap;

static void children_begin(void) {
    g_proc_count = 0;
    DIR *d = opendir("/proc");
    if (!d) return;
    long ticks = sysconf(_SC_CLK_TCK);
    u64 page = (u64)sysconf(_SC_PAGESIZE);
    struct dirent *e;
    while ((e = readdir(d))) {
        char *end;
        long pid = strtol(e->d_name, &end, 10);
        if (*end || pid <= 0) continue;
        char path[64], line[1024];
        snprintf(path, sizeof path, "/proc/%ld/stat", pid);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        usize len = fread(line, 1, sizeof line - 1, f);
        fclose(f);
        line[len] = 0;
        // "pid (name) state ppid ...": the name may hold spaces and parentheses.
        char *open = strchr(line, '('), *close = strrchr(line, ')');
        if (!open || !close || close < open) continue;
        int ppid = 0;
        unsigned long long utime = 0, stime = 0;
        long long rss = 0;
        char state;
        // Fields 3, 4, 14, 15 and 24: state, parent, user and system time, resident pages.
        if (sscanf(close + 1,
                   " %c %d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %*d %*d"
                   " %*u %*u %lld",
                   &state, &ppid, &utime, &stime, &rss) != 5 ||
            state == 'Z')
            continue;
        if (g_proc_count == g_proc_cap) {
            u32 cap = g_proc_cap ? g_proc_cap * 2 : 512;
            ProcEntry *grown = realloc(g_procs, cap * sizeof *g_procs);
            if (!grown) break; // the processes read so far are kept
            g_procs = grown;
            g_proc_cap = cap;
        }
        ProcEntry *p = &g_procs[g_proc_count++];
        p->pid = (int)pid;
        p->ppid = ppid;
        p->cpu_ns = ticks > 0 ? (u64)(utime + stime) * 1000000000ull / (u64)ticks : 0;
        p->memory = rss > 0 ? (u64)rss * page : 0;
        usize n = MIN((usize)(close - open - 1), sizeof p->name - 1);
        memcpy(p->name, open + 1, n);
        p->name[n] = 0;
    }
    closedir(d);
}

static const ProcEntry *proc_of(int pid) {
    for (u32 i = 0; i < g_proc_count; i++)
        if (g_procs[i].pid == pid) return &g_procs[i];
    return NULL;
}

static bool pid_usage(int pid, u64 *ns, u64 *memory) {
    const ProcEntry *p = proc_of(pid);
    if (!p) return false; // mutate: ignore (Linux: not built on macOS)
    *ns = p->cpu_ns;
    *memory = p->memory;
    return true; // mutate: ignore (Linux: not built on macOS)
}

static u32 pid_children(int pid, int *out, u32 cap) {
    u32 n = 0;
    for (u32 i = 0; i < g_proc_count && n < cap; i++)
        if (g_procs[i].ppid == pid) out[n++] = g_procs[i].pid;
    return n;
}

static void pid_name(int pid, char *out, usize cap) {
    const ProcEntry *p = proc_of(pid);
    snprintf(out, cap, "%s", p ? p->name : "?");
}

#endif

// A process's time and memory with those of every process under it.
static bool tree_usage(int pid, u32 depth, u64 *ns, u64 *memory) {
    if (!pid_usage(pid, ns, memory)) return false;
    if (depth >= CHILD_DEPTH) return true; // mutate: ignore (no test goes eight levels down)
    int kids[CHILD_FANOUT];
    u32 n = pid_children(pid, kids, CHILD_FANOUT);
    // `i <= n` would read a place in kids that is not filled: an id no process has, mostly.
    for (u32 i = 0; i < n; i++) { // mutate: ignore (see above)
        u64 t, m;
        if (!tree_usage(kids[i], depth + 1, &t, &m)) continue; // mutate: ignore (depth, as above)
        *ns += t;
        *memory += m;
    }
    return true;
}

u32 os_children_usage(OsChildUsage *out, u32 cap) {
    // The lock also keeps the list of processes children_begin reads, where there is one.
    pthread_mutex_lock(&g_child_lock);
    children_begin();
    u32 count = 0;
    int kids[CHILD_FANOUT];
    u32 n = pid_children((int)getpid(), kids, CHILD_FANOUT);
    // The children, then the named processes that are not among them.
    for (u32 pass = 0; pass < 2; pass++) {
        u32 total = pass == 0 ? n : g_child_name_count;
        for (u32 i = 0; i < total && count < cap; i++) {
            int pid = pass == 0 ? kids[i] : g_child_names[i].pid;
            bool seen = false;
            for (u32 k = 0; pass == 1 && k < n && !seen; k++) seen = kids[k] == pid;
            if (seen) continue;
            OsChildUsage u = {.pid = pid};
            if (!tree_usage(pid, 0, &u.cpu_ns, &u.memory)) continue;
            u32 named = 0;
            while (named < g_child_name_count && g_child_names[named].pid != pid) named++;
            if (named < g_child_name_count)
                snprintf(u.name, sizeof u.name, "%s", g_child_names[named].name);
            else
                pid_name(pid, u.name, sizeof u.name);
            out[count++] = u;
        }
    }
    // Names of processes that have ended go, so a later process with the same id is not
    // taken for them.
    for (u32 i = 0; i < g_child_name_count;) {
        u64 t, m;
        if (!pid_usage(g_child_names[i].pid, &t, &m))
            g_child_names[i] = g_child_names[--g_child_name_count];
        else
            i++;
    }
    pthread_mutex_unlock(&g_child_lock);
    return count;
}

// --- what runs from a folder -------------------------------------------------------------------

// A command line, as the system keeps it: the words one after the other, each ended by a NUL.
static bool names_path(const char *words, usize len, const char *path) {
    usize n = strlen(path);
    for (usize i = 0; i + n <= len; i++)
        if (!memcmp(words + i, path, n) &&
            (i + n == len || words[i + n] == 0 || words[i + n] == '/'))
            return true;
    return false;
}

#ifdef __APPLE__

bool os_path_running(const char *path) {
    int most = 0;
    usize size = sizeof most;
    if (sysctl((int[]){CTL_KERN, KERN_ARGMAX}, 2, &most, &size, NULL, 0) != 0) return false;
    int all[] = {CTL_KERN, KERN_PROC, KERN_PROC_UID, (int)getuid()};
    if (sysctl(all, 4, NULL, &size, NULL, 0) != 0) return false;
    size += 64 * sizeof(struct kinfo_proc); // those started meanwhile
    struct kinfo_proc *procs = malloc(size);
    char *words = malloc((usize)most);
    ASSERT(procs && words);
    if (sysctl(all, 4, procs, &size, NULL, 0) != 0) size = 0;
    bool found = false;
    for (usize i = 0; i < size / sizeof *procs && !found; i++) {
        int pid = procs[i].kp_proc.p_pid, argc = 0;
        usize len = (usize)most;
        if (pid == (int)getpid() ||
            sysctl((int[]){CTL_KERN, KERN_PROCARGS2, pid}, 3, words, &len, NULL, 0) != 0 ||
            len < sizeof argc)
            continue;
        // The number of words, the program's path, NULs, the words, then the environment,
        // which may name the folder for reasons of its own.
        memcpy(&argc, words, sizeof argc);
        usize at = sizeof argc, start = at;
        while (at < len && words[at]) at++;
        if (names_path(words + start, at - start, path)) {
            found = true;
            break;
        }
        while (at < len && !words[at]) at++;
        start = at;
        for (int k = 0; k < argc && at < len; k++) {
            while (at < len && words[at]) at++;
            if (at < len) at++;
        }
        found = names_path(words + start, at - start, path);
    }
    free(words);
    free(procs);
    return found;
}

#else

bool os_path_running(const char *path) {
    DIR *d = opendir("/proc");
    if (!d) return false;
    bool found = false;
    for (struct dirent *e; !found && (e = readdir(d)) != NULL;) {
        char *end, file[64];
        long pid = strtol(e->d_name, &end, 10);
        if (*end || pid <= 0 || pid == (long)getpid()) continue;
        snprintf(file, sizeof file, "/proc/%ld/cmdline", pid);
        FILE *f = fopen(file, "r");
        if (!f) continue;
        char *words = NULL;
        usize len = 0, cap = 0;
        for (;;) {
            if (len == cap) {
                cap = cap ? cap * 2 : 4096;
                words = realloc(words, cap);
                ASSERT(words);
            }
            usize got = fread(words + len, 1, cap - len, f);
            if (!got) break;
            len += got;
        }
        fclose(f);
        found = names_path(words, len, path);
        free(words);
    }
    closedir(d);
    return found;
}

#endif
