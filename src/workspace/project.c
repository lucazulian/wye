#include "workspace/project.h"

#include "base/array.h"
#include "platform/os.h"
#include "workspace/ignore.h"

#include <dirent.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>

typedef struct DirItem {
    Str name;
    bool is_dir;
} DirItem;

typedef Array(DirItem) DirItems;
typedef Array(ProjectEntry) Entries;

typedef struct Scan {
    Arena *arena;
    const char *root;
    IgnoreSet *ignore;
    Entries entries;
    u32 files;
    bool truncated;
    u64 fingerprint;
} Scan;

static int fold(int c) {
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

static int item_cmp(const void *a_, const void *b_) {
    const DirItem *a = a_, *b = b_;
    if (a->is_dir != b->is_dir) return a->is_dir ? -1 : 1;
    usize n = MIN(a->name.len, b->name.len);
    for (usize i = 0; i < n; i++) {
        int x = fold((u8)a->name.ptr[i]), y = fold((u8)b->name.ptr[i]);
        if (x != y) return x - y;
    }
    if (a->name.len != b->name.len) return a->name.len < b->name.len ? -1 : 1;
    return str_cmp(a->name, b->name);
}

static void scan_dir(Scan *s, Str rel, u32 depth) {
    if (s->truncated || depth > 64) return;
    ArenaMark scratch = scratch_begin(s->arena);
    Str abs =
        rel.len ? str_fmt(scratch.arena, "%s/%.*s", s->root, STR_ARG(rel)) : str_from_cstr(s->root);
    DIR *dir = opendir(str_cstr(scratch.arena, abs));
    if (!dir) {
        scratch_end(scratch);
        return;
    }
    // This folder's own rules apply to everything below it.
    Str gitignore;
    if (os_read_file(
            scratch.arena,
            str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/.gitignore", STR_ARG(abs))),
            &gitignore))
        ignore_add(s->ignore, rel, gitignore);

    DirItems items = {0};
    for (struct dirent *e; (e = readdir(dir)) != NULL;) {
        Str name = str_from_cstr(e->d_name);
        if (str_eq(name, S(".")) || str_eq(name, S("..")) || str_eq(name, S(".git")) ||
            str_eq(name, S(".DS_Store")))
            continue;
        Str child =
            rel.len ? str_fmt(scratch.arena, "%.*s/%.*s", STR_ARG(rel), STR_ARG(name)) : name;
        struct stat st;
        char *child_abs =
            str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%.*s", s->root, STR_ARG(child)));
        // Symbolic links are listed but never followed: no cycles, no escapes.
        if (lstat(child_abs, &st) != 0) continue;
        bool is_dir = S_ISDIR(st.st_mode);
        if (!is_dir && !S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)) continue;
        if (ignore_match(s->ignore, child, is_dir)) continue;
        DirItem item = {str_dup(scratch.arena, name), is_dir};
        array_push(&items, item);
    }
    closedir(dir);
    if (items.len) qsort(items.items, items.len, sizeof(DirItem), item_cmp); // NULL when empty

    for (usize i = 0; i < items.len && !s->truncated; i++) {
        Str child = rel.len
                        ? str_fmt(s->arena, "%.*s/%.*s", STR_ARG(rel), STR_ARG(items.items[i].name))
                        : str_dup(s->arena, items.items[i].name);
        ProjectEntry entry = {child, str_sub(child, child.len - items.items[i].name.len, child.len),
                              depth, items.items[i].is_dir};
        array_push(&s->entries, entry);
        s->fingerprint = hash_u64(s->fingerprint ^ str_hash(child) ^ (entry.is_dir ? 1 : 0));
        if (!entry.is_dir) s->files++;
        if (s->entries.len >= PROJECT_MAX_ENTRIES) s->truncated = true;
        if (entry.is_dir) scan_dir(s, child, depth + 1);
    }
    array_free(&items);
    scratch_end(scratch);
}

ProjectSnapshot *project_scan(const char *root) {
    FileInfo info = os_file_info(root);
    if (!info.exists || !info.is_dir) return NULL;
    Arena *arena = arena_new(KB(256));
    ProjectSnapshot *snap = arena_alloc(arena, ProjectSnapshot);
    snap->arena = arena;
    snap->root = str_cstr(arena, str_from_cstr(root));
    Scan s = {.arena = arena, .root = snap->root, .ignore = ignore_new(), .fingerprint = 1};
    scan_dir(&s, S(""), 0);
    ignore_free(s.ignore);
    snap->count = (u32)s.entries.len;
    snap->entries = arena_alloc_n(arena, ProjectEntry, MAX(snap->count, 1));
    if (snap->count) memcpy(snap->entries, s.entries.items, snap->count * sizeof(ProjectEntry));
    array_free(&s.entries);
    snap->file_count = s.files;
    snap->truncated = s.truncated;
    snap->fingerprint = s.fingerprint;
    return snap;
}

void project_snapshot_free(ProjectSnapshot *snap) {
    if (snap) arena_free(snap->arena);
}

Str project_find_root(Arena *arena, const char *path) {
    char resolved[PATH_MAX];
    if (!realpath(path, resolved)) {
        // The file may not exist yet: resolve its folder instead.
        Str p = str_from_cstr(path);
        usize slash = STR_NPOS;
        for (usize i = 0; i < p.len; i++)
            if (p.ptr[i] == '/') slash = i;
        const char *dir = slash == STR_NPOS ? "." : str_cstr(arena, str_sub(p, 0, MAX(slash, 1)));
        if (!realpath(dir, resolved)) return str_dup(arena, S("."));
    }
    Str start = str_from_cstr(resolved);
    // A folder named explicitly is the project, even inside a larger repository.
    if (os_file_info(path).is_dir) return str_dup(arena, start);
    if (!os_file_info(resolved).is_dir) {
        usize slash = 0;
        for (usize i = 0; i < start.len; i++)
            if (start.ptr[i] == '/') slash = i;
        start = str_sub(start, 0, MAX(slash, 1));
    }
    Str dir = start;
    for (;;) {
        ArenaMark m = arena_mark(arena);
        char *git = str_cstr(arena, str_fmt(arena, "%.*s/.git", STR_ARG(dir)));
        bool found = os_file_info(git).exists;
        arena_reset_to(m);
        if (found) return str_dup(arena, dir);
        usize slash = 0;
        for (usize i = 0; i < dir.len; i++)
            if (dir.ptr[i] == '/') slash = i;
        if (slash == 0) break;
        dir = str_sub(dir, 0, slash);
    }
    return str_dup(arena, start);
}
