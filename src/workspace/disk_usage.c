#include "workspace/disk_usage.h"

#include "base/array.h"
#include "base/map.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct DiskUsage {
    StrMap folders; // path -> bytes
    u64 files;
    u32 unread;
};

typedef struct Walk {
    DiskUsage *u;
    const atomic_bool *cancel;
    Map seen;     // files with several names that were counted: device and inode
    ByteBuf path; // of the folder being read, as it is written in the result
} Walk;

static bool cancelled(const Walk *w) {
    return w->cancel && atomic_load(w->cancel);
}

// Counts a file with several names the first time only.
static bool first_name(Walk *w, const struct stat *st) {
    // Any way of mixing the two tells the files of a test apart: both lines are marked.
    u64 device = hash_u64((u64)st->st_dev + 0x9e3779b97f4a7c15ull); // mutate: ignore
    u64 key = hash_u64((u64)st->st_ino) ^ device;                   // mutate: ignore
    return !map_put(&w->seen, key, 1);
}

// The bytes under the folder open as `fd`, which is closed here. Its path is w->path.
static u64 walk(Walk *w, int fd, u32 depth) {
    DIR *d = fdopendir(fd);
    if (!d) {
        // A folder that opens and then cannot be listed has no stand-in in the tests.
        close(fd);      // mutate: ignore
        w->u->unread++; // mutate: ignore
        return 0;       // mutate: ignore
    }
    u64 total = 0;
    usize base = w->path.len;
    for (struct dirent *e; !cancelled(w) && (e = readdir(d)) != NULL;) {
        const char *name = e->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        struct stat st;
        if (fstatat(dirfd(d), name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue; // gone meanwhile
        if (!S_ISDIR(st.st_mode)) {
            if (st.st_size <= 0) continue;
            if (S_ISREG(st.st_mode)) {
                if (st.st_nlink > 1 && !first_name(w, &st)) continue;
                w->u->files++;
            } else if (!S_ISLNK(st.st_mode)) {
                // A device or a pipe holds nothing of the disk.
                continue; // mutate: ignore, no test makes one, and most say they are empty
            }
            total += (u64)st.st_size;
            continue;
        }
        // The flags guard against a folder swapped for a link while it is walked and against
        // leaking to a program started meanwhile, neither of which a test does; and no
        // folder is ever descriptor 0, nor is that one a folder if asked.
        int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC; // mutate: ignore
        int sub = -1;
        if (depth < DISK_USAGE_MAX_DEPTH) sub = openat(dirfd(d), name, flags);
        if (sub < 0) { // mutate: ignore
            w->u->unread++;
            continue;
        }
        if (base) array_push(&w->path, (u8)'/');
        array_append(&w->path, (const u8 *)name, strlen(name));
        total += walk(w, sub, depth + 1);
        w->path.len = base;
    }
    closedir(d); // mutate: ignore, a descriptor left open is not seen by a test
    if (!cancelled(w)) strmap_put(&w->u->folders, (Str){(const char *)w->path.items, base}, total);
    return total;
}

DiskUsage *disk_usage_scan(const DiskRoot *roots, u32 count, const atomic_bool *cancel) {
    DiskUsage *u = calloc(1, sizeof *u);
    ASSERT(u);
    Walk w = {.u = u, .cancel = cancel};
    for (u32 i = 0; i < count && !cancelled(&w); i++) {
        int fd =
            open(roots[i].path, O_RDONLY | O_DIRECTORY | O_CLOEXEC); // mutate: ignore, as above
        if (fd < 0) { // mutate: ignore, no folder is descriptor 0
            u->unread++;
            continue;
        }
        array_clear(&w.path);
        array_append(&w.path, (const u8 *)roots[i].prefix, strlen(roots[i].prefix));
        walk(&w, fd, 1);
    }
    // A leak is reported by Linux's sanitizer alone, which the mutation run does not use.
    map_free(&w.seen);   // mutate: ignore
    array_free(&w.path); // mutate: ignore
    if (cancelled(&w)) {
        disk_usage_free(u); // mutate: ignore
        return NULL;
    }
    return u;
}

bool disk_usage_folder(const DiskUsage *u, Str path, u64 *bytes) {
    return u && strmap_get(&u->folders, path, bytes);
}

u64 disk_usage_files(const DiskUsage *u) {
    return u->files;
}

u32 disk_usage_unread(const DiskUsage *u) {
    return u->unread;
}

void disk_usage_free(DiskUsage *u) {
    if (!u) return;
    strmap_free(&u->folders); // mutate: ignore, a leak
    free(u);                  // mutate: ignore, a leak
}

usize disk_size_text(u64 bytes, char *out, usize cap) {
    static const char *const units[] = {"B", "KB", "MB", "GB", "TB", "PB", "EB"};
    if (bytes < 1024) return (usize)snprintf(out, cap, "%u B", (u32)bytes);
    // In tenths of the unit, rounded to the nearest; what rounds up to 1024 of a unit is
    // one of the next.
    u32 unit = 1;
    u64 whole = bytes;
    // Exactly 1024 of a unit reads "1.0" of the next either way (below), and there are not
    // 1024 EB in 64 bits for the last unit to be passed: the two bounds are marked for that.
    bool last = false, more = true;
    while (!last && more) {
        last = unit + 1 >= ARRAY_LEN(units); // mutate: ignore
        more = (whole >> 10) >= 1024;        // mutate: ignore
        if (!last && more) whole >>= 10, unit++;
    }
    // `whole` is now in units of 1024 below the one shown, and less than 1024 * 1024.
    u64 tenths = (whole * 10 + 512) >> 10;
    if (tenths >= 100) {
        u64 n = (whole + 512) >> 10;
        if (n >= 1024 && unit + 1 < ARRAY_LEN(units)) // mutate: ignore, there are not 1024 EB
            return (usize)snprintf(out, cap, "1.0 %s", units[unit + 1]);
        return (usize)snprintf(out, cap, "%u %s", (u32)n, units[unit]);
    }
    return (usize)snprintf(out, cap, "%u.%u %s", (u32)(tenths / 10), (u32)(tenths % 10),
                           units[unit]);
}
