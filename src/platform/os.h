// platform/os: the headless half of the platform layer (clock, files).
// Usable from tests and, later, from the collaboration server.
#ifndef WYE_OS_H
#define WYE_OS_H

#include "base/arena.h"
#include "base/base.h"
#include "base/keys.h"
#include "base/str.h"

// The system this is built for. Outside src/platform nothing asks the compiler's own macros:
// code asks `if (OS_MACOS)`, so that both branches are compiled on every system, and only a
// table of constants that differs chooses with `#if OS_MACOS`.
#ifdef __APPLE__
#define OS_MACOS 1
#define OS_LIBRARY_SUFFIX ".dylib"
#else
#define OS_MACOS 0
#define OS_LIBRARY_SUFFIX ".so"
#endif
// The modifier a keymap writes as "cmd": Command on macOS, Control elsewhere.
#define OS_CMD_MOD (OS_MACOS ? MOD_SUPER : MOD_CTRL)

// Monotonic clock.
u64 os_now_ns(void);
void os_sleep_ms(u32 ms);
// Wall clock: milliseconds since 1970, as the system's clock says (it can go back).
i64 os_wall_ms(void);
u32 os_cpu_count(void);

typedef struct FileInfo {
    bool exists;
    bool is_dir;
    u64 size;
    i64 mtime_ns;
} FileInfo;

FileInfo os_file_info(const char *path);
// Reads a whole file into the arena. Returns false on error (see errno).
bool os_read_file(Arena *arena, const char *path, Str *out);
// The same, `chunk` bytes at a time (0: all at once), calling progress(user, done, total) after
// each chunk; a progress that returns false stops the read, which then fails with ECANCELED.
// `total` is the size the file had when it was opened.
typedef bool (*ReadProgress)(void *user, u64 done, u64 total);
bool os_read_file_chunked(Arena *arena, const char *path, Str *out, usize chunk,
                          ReadProgress progress, void *user);
// Writes to a temporary file next to `path`, then renames it over the target,
// so readers never see a half-written file. Keeps the target's permissions.
bool os_write_file(const char *path, Str data);
bool os_remove_file(const char *path);
// Whether Alt with a key types a character of its own (Option on macOS), so that it cannot
// also be a terminal's Meta.
bool os_alt_types_text(void);
// Whether `path` is a folder of this user alone: a real folder, not a link, owned by the user,
// closed to everybody else. With `make` it is made when missing, and the user's own is closed
// to the others. For what is kept under a /tmp that everybody can write to.
bool os_private_dir(const char *path, bool make);
// Bytes nobody can guess, from the operating system's generator. Aborts when there is none.
void os_random(void *out, usize len);
// The folders fonts are installed in, the person's before the system's. Returns how many.
#define OS_FONT_DIRS 8
u32 os_font_dirs(char dirs[OS_FONT_DIRS][512]);
// The folders removable volumes are mounted in (a board's bootloader shows as one). Returns how
// many.
#define OS_VOLUME_DIRS 4
u32 os_volume_dirs(char dirs[OS_VOLUME_DIRS][512]);
// Makes an empty private file; path ends in "XXXXXX", which is replaced.
bool os_temp_file(char *path);
// True also when it is there already.
bool os_make_dir(const char *path);
// Copies a file, or a folder with everything in it, to a path where nothing is yet. Symbolic
// links are copied as links. False when `to` exists, when it is inside `from`, or on an error
// (see errno); a folder may then be left half copied.
bool os_copy_path(const char *from, const char *to);
// A path in `dir` for `name` where nothing is: the name itself when it is free and `copy` is
// false, otherwise "name copy.ext", "name copy 2.ext"...
Str os_copy_name(Arena *arena, Str dir, Str name, bool copy);

// What this process uses, not counting the programs it started.
typedef struct OsUsage {
    u64 memory; // bytes: the footprint Activity Monitor shows on macOS, resident elsewhere
    u64 cpu_ns; // processor time used so far, all threads, user and system
} OsUsage;
bool os_process_usage(OsUsage *out);

// The bytes malloc gave a block, at least what was asked: to count what a library allocates.
usize os_alloc_size(const void *p);

// The processor time this thread has used so far, user and system.
u64 os_thread_cpu_ns(void);

// The programs this process started, as a person would name them. A name given here wins over
// the program's own ("Claude Agent" rather than "node"), and a process named here is counted
// even when it is not this one's child: a server started apart, to outlive a window. A name
// goes when its process has ended, or with os_child_forget. Safe from any thread.
void os_child_named(int pid, const char *name);
void os_child_forget(int pid);

typedef struct OsChildUsage {
    int pid;
    char name[48];
    u64 cpu_ns; // used so far by the process and by every process it started in turn
    u64 memory; // bytes they hold now: their footprints on macOS, resident elsewhere
} OsChildUsage;
// The children of this process and the processes named above, up to cap. Returns how many.
u32 os_children_usage(OsChildUsage *out, u32 cap);

// The system and processor this program was built for, as what is published per platform is
// named: "macos-arm64", "macos-x86_64", "linux-x86_64", "linux-arm64"; "other" for the rest.
const char *os_platform(void);

#endif
