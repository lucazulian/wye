#include "workspace/storage.h"

#include "base/arena.h"
#include "base/array.h"
#include "platform/os.h"
#include "workspace/disk_usage.h"
#include "workspace/local_history.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

// The entries of a folder that may go: those whose name starts with `prefix`, or is `name`.
typedef struct Place {
    StorageKind kind;
    bool in_data; // in the data folder; else in the configuration folder
    const char *folder, *prefix, *name;
} Place;

static const Place k_places[] = {
    {STORAGE_RECENT, false, "", NULL, "recent.json"},
    {STORAGE_LOGS, false, "/logs", "", NULL},
    {STORAGE_LOGS, true, "/diagnostics", "crash-", NULL},
    {STORAGE_LOGS, true, "/diagnostics", "hang-", NULL},
    {STORAGE_HISTORY, true, "/history", "", NULL},
    {STORAGE_DOWNLOADS, true, "/servers", "", NULL},
    // Beside these are choices the person made (state.json, choices.json), which stay.
    {STORAGE_DOWNLOADS, true, "/predict", "llama-", NULL},
    {STORAGE_DOWNLOADS, true, "/predict/models", "", NULL},
    {STORAGE_DOWNLOADS, true, "/voice", "whisper-", NULL},
    {STORAGE_DOWNLOADS, true, "/voice/models", "", NULL},
};

// A download that stopped growing this long ago was given up.
#define DOWNLOAD_IDLE_NS 60000000000ll

static Str place_dir(Arena *arena, const StorageDirs *dirs, const Place *p) {
    return str_fmt(arena, "%.*s%s", STR_ARG(p->in_data ? dirs->data : dirs->config), p->folder);
}

// The entries of a place, as paths. Lock files are left out: one removed while a process waits
// for it would let two hold it at once.
static u32 place_entries(Arena *arena, Str dir, const Place *p, char ***out) {
    Array(char *) paths = {0};
    DIR *d = opendir(str_cstr(arena, dir));
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        Str name = str_from_cstr(e->d_name);
        if (str_eq(name, S(".")) || str_eq(name, S(".."))) continue;
        bool named = p->name ? str_eq(name, str_from_cstr(p->name))
                             : str_starts_with(name, str_from_cstr(p->prefix));
        if (!named || str_ends_with(name, S(".lock"))) continue;
        array_push(&paths, str_cstr(arena, str_fmt(arena, "%.*s/%s", STR_ARG(dir), e->d_name)));
    }
    if (d) closedir(d);
    u32 count = (u32)paths.len;
    *out = arena_alloc_n(arena, char *, count + 1); // mutate: ignore, one is spare
    for (u32 i = 0; i < count; i++) (*out)[i] = paths.items[i];
    array_free(&paths); // mutate: ignore, a leak
    return count;
}

static u64 path_bytes(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return 0; // mutate: ignore, gone meanwhile
    if (!S_ISDIR(st.st_mode)) return (u64)st.st_size;
    DiskRoot root = {path, ""};
    DiskUsage *usage = disk_usage_scan(&root, 1, NULL);
    u64 bytes = 0; // mutate: ignore, kept only for a folder gone meanwhile
    disk_usage_folder(usage, S(""), &bytes);
    disk_usage_free(usage); // mutate: ignore, a leak
    return bytes;
}

void storage_measure(const StorageDirs *dirs, u64 bytes[STORAGE_KINDS]) {
    memset(bytes, 0, STORAGE_KINDS * sizeof *bytes);
    ArenaMark scratch = scratch_begin(NULL);
    for (usize i = 0; i < ARRAY_LEN(k_places); i++) {
        const Place *p = &k_places[i];
        char **paths;
        u32 count = place_entries(scratch.arena, place_dir(scratch.arena, dirs, p), p, &paths);
        // One path too many would be the spare one, which weighs nothing.
        for (u32 k = 0; k < count; k++) // mutate: ignore
            bytes[p->kind] += path_bytes(paths[k]);
    }
    scratch_end(scratch); // mutate: ignore, memory kept
}

static bool lock_held(const char *path) {
    // No test has a lock that goes between its listing and here, one that fails for another
    // reason than being held, or a descriptor 0.
    int fd = open(path, O_RDONLY | O_CLOEXEC);                             // mutate: ignore
    if (fd < 0) return false;                                              // mutate: ignore
    bool held = flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK; // mutate: ignore
    close(fd);                                                             // mutate: ignore
    return held;
}

// Whether a download into this folder holds one of its locks.
static bool folder_locked(Arena *arena, Str dir) {
    DIR *d = opendir(str_cstr(arena, dir));
    bool held = false;
    for (struct dirent *e; d && !held && (e = readdir(d)) != NULL;)
        if (str_ends_with(str_from_cstr(e->d_name), S(".lock")))
            held = lock_held(str_cstr(arena, str_fmt(arena, "%.*s/%s", STR_ARG(dir), e->d_name)));
    if (d) closedir(d);
    return held;
}

// Whether an install of a language server is under way in its folder: it unpacks in
// ".tmp-<process>", which it removes at its end (language/install.c).
static bool being_installed(const char *path) {
    DIR *d = opendir(path);
    bool busy = false;
    for (struct dirent *e; d && !busy && (e = readdir(d)) != NULL;) {
        if (strncmp(e->d_name, ".tmp-", 5) != 0) continue;
        long pid = strtol(e->d_name + 5, NULL, 10);
        busy = pid > 0 && kill((pid_t)pid, 0) == 0;
    }
    if (d) closedir(d);
    return busy;
}

static bool download_in_use(const char *path) {
    if (str_ends_with(str_from_cstr(path), S(".part")) &&
        // A test cannot tell one nanosecond, nor one part in a million, from the next.
        os_wall_ms() * 1000000 - os_file_info(path).mtime_ns < DOWNLOAD_IDLE_NS) // mutate: ignore
        return true;
    return being_installed(path) || os_path_running(path);
}

void storage_clean(const StorageDirs *dirs, u32 kinds, StorageCleaned *out) {
    *out = (StorageCleaned){0};
    ArenaMark scratch = scratch_begin(NULL);
    for (usize i = 0; i < ARRAY_LEN(k_places); i++) {
        const Place *p = &k_places[i];
        if (!(kinds & (1u << p->kind))) continue;
        Str dir = place_dir(scratch.arena, dirs, p);
        char **paths;
        u32 count = place_entries(scratch.arena, dir, p, &paths);
        bool downloads = p->kind == STORAGE_DOWNLOADS;
        bool locked = downloads && folder_locked(scratch.arena, dir);
        for (u32 k = 0; k < count; k++) {
            u64 bytes = path_bytes(paths[k]);
            if (locked || (downloads && download_in_use(paths[k]))) {
                out->in_use += bytes;
                continue;
            }
            // The history is removed under its own lock, against a revision recorded meanwhile.
            bool history = p->kind == STORAGE_HISTORY; // mutate: ignore, a race
            bool gone = history ? lhist_forget(str_from_cstr(paths[k])) : os_remove_tree(paths[k]);
            if (gone)
                out->removed += bytes;
            else
                out->failed++;
        }
    }
    scratch_end(scratch); // mutate: ignore, memory kept
}

bool storage_over(u64 bytes, f32 limit_mb) {
    return limit_mb > 0 && (f64)bytes > (f64)limit_mb * (f64)MB(1);
}
