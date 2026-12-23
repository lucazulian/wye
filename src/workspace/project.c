#include "workspace/project.h"

#include "base/array.h"
#include "platform/os.h"
#include "workspace/ignore.h"

#include <ctype.h>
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
    const char *root; // of the folder being walked
    Str prefix;       // put in front of its paths: a mount's name
    u32 base_depth;
    u16 mount;
    IgnoreSet *ignore;
    const IgnoreSet *exclude; // the exclusions, kept apart so no .gitignore can undo them
    const IgnoreSet *include; // the inclusions: shown even when a .gitignore hides them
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
        if (str_eq(name, S(".")) || str_eq(name, S(".."))) continue;
        Str child =
            rel.len ? str_fmt(scratch.arena, "%.*s/%.*s", STR_ARG(rel), STR_ARG(name)) : name;
        struct stat st;
        char *child_abs =
            str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%.*s", s->root, STR_ARG(child)));
        // Symbolic links are listed but never followed: no cycles, no escapes.
        if (lstat(child_abs, &st) != 0) continue;
        bool is_dir = S_ISDIR(st.st_mode);
        if (!is_dir && !S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)) continue;
        if (ignore_match(s->exclude, child, is_dir)) continue;
        if (ignore_match(s->ignore, child, is_dir) && !ignore_match(s->include, child, is_dir))
            continue;
        DirItem item = {str_dup(scratch.arena, name), is_dir};
        array_push(&items, item);
    }
    closedir(dir);
    if (items.len) qsort(items.items, items.len, sizeof(DirItem), item_cmp); // NULL when empty

    for (usize i = 0; i < items.len && !s->truncated; i++) {
        Str child = rel.len
                        ? str_fmt(s->arena, "%.*s/%.*s", STR_ARG(rel), STR_ARG(items.items[i].name))
                        : str_dup(s->arena, items.items[i].name);
        Str shown = s->prefix.len
                        ? str_fmt(s->arena, "%.*s/%.*s", STR_ARG(s->prefix), STR_ARG(child))
                        : child;
        ProjectEntry entry = {shown, str_sub(shown, shown.len - items.items[i].name.len, shown.len),
                              depth + s->base_depth, items.items[i].is_dir, s->mount};
        array_push(&s->entries, entry);
        s->fingerprint = hash_u64(s->fingerprint ^ str_hash(shown) ^ (entry.is_dir ? 1 : 0));
        if (!entry.is_dir) s->files++;
        if (s->entries.len >= PROJECT_MAX_ENTRIES) s->truncated = true;
        if (entry.is_dir) scan_dir(s, child, depth + 1);
    }
    array_free(&items);
    scratch_end(scratch);
}

ProjectSnapshot *project_scan(const char *root) {
    return project_scan_folders(root, NULL, 0, S(PROJECT_DEFAULT_EXCLUSIONS), S(""));
}

static Str last_component(Str path) {
    while (path.len > 1 && path.ptr[path.len - 1] == '/') path.len--;
    usize slash = STR_NPOS;
    for (usize i = 0; i < path.len; i++)
        if (path.ptr[i] == '/') slash = i;
    return slash == STR_NPOS ? path : str_sub(path, slash + 1, path.len);
}

ProjectSnapshot *project_scan_folders(const char *root, char *const *folders, u32 count,
                                      Str exclusions, Str inclusions) {
    FileInfo info = os_file_info(root);
    if (!info.exists || !info.is_dir) return NULL;
    Arena *arena = arena_new(KB(256));
    ProjectSnapshot *snap = arena_alloc(arena, ProjectSnapshot);
    snap->arena = arena;
    snap->root = str_cstr(arena, str_from_cstr(root));
    IgnoreSet *exclude = ignore_new();
    ignore_add(exclude, S(""), exclusions);
    IgnoreSet *include = ignore_new();
    ignore_add(include, S(""), inclusions);
    Scan s = {.arena = arena,
              .root = snap->root,
              .ignore = ignore_new(),
              .exclude = exclude,
              .include = include,
              .fingerprint = 1};
    scan_dir(&s, S(""), 0);
    ignore_free(s.ignore);
    usize own = s.entries.len;
    // The added folders, each under a name of its own.
    snap->mounts = arena_alloc_n(arena, ProjectMount, MAX(count, 1));
    for (u32 k = 0; k < count && !s.truncated; k++) {
        FileInfo f = os_file_info(folders[k]);
        if (!f.exists || !f.is_dir) continue;
        Str base = last_component(str_from_cstr(folders[k]));
        Str name = base;
        for (u32 n = 2;; n++) {
            bool taken = false;
            for (usize i = 0; i < s.entries.len && !taken; i++)
                taken = s.entries.items[i].depth == 0 && str_eq(s.entries.items[i].path, name);
            if (!taken) break;
            name = str_fmt(arena, "%.*s %u", STR_ARG(base), n);
        }
        ProjectMount *m = &snap->mounts[snap->mount_count++];
        m->name = str_cstr(arena, name);
        m->path = str_cstr(arena, str_from_cstr(folders[k]));
        Str path = str_from_cstr(m->name);
        ProjectEntry top = {path, path, 0, true, (u16)snap->mount_count};
        array_push(&s.entries, top);
        s.fingerprint = hash_u64(s.fingerprint ^ str_hash(path) ^ 3);
        s.root = m->path;
        s.prefix = path;
        s.base_depth = 1;
        s.mount = (u16)snap->mount_count;
        s.ignore = ignore_new();
        scan_dir(&s, S(""), 0);
        ignore_free(s.ignore);
    }
    ignore_free(exclude);
    ignore_free(include);
    // With folders added, the project's own folder is a top-level row too:
    // an entry with an empty path, and everything of it one level down.
    if (snap->mount_count) {
        for (usize i = 0; i < own; i++) s.entries.items[i].depth++;
        Str name = str_dup(arena, last_component(str_from_cstr(snap->root)));
        ProjectEntry top = {S(""), name, 0, true, 0};
        array_push(&s.entries, top);
        memmove(s.entries.items + 1, s.entries.items, (s.entries.len - 1) * sizeof top);
        s.entries.items[0] = top;
    }
    snap->count = (u32)s.entries.len;
    snap->entries = arena_alloc_n(arena, ProjectEntry, MAX(snap->count, 1));
    if (snap->count) memcpy(snap->entries, s.entries.items, snap->count * sizeof(ProjectEntry));
    array_free(&s.entries);
    snap->file_count = s.files;
    snap->truncated = s.truncated;
    snap->fingerprint = s.fingerprint;
    return snap;
}

Str project_abs_path(const ProjectSnapshot *snap, const char *root, Arena *arena, Str path) {
    if (path.len && path.ptr[0] == '/') return str_dup(arena, path);
    for (u32 k = 0; snap && k < snap->mount_count; k++) {
        Str name = str_from_cstr(snap->mounts[k].name);
        if (!str_starts_with(path, name) || (path.len > name.len && path.ptr[name.len] != '/'))
            continue;
        return str_fmt(arena, "%s%.*s", snap->mounts[k].path,
                       STR_ARG(str_sub(path, name.len, path.len)));
    }
    return path.len ? str_fmt(arena, "%s/%.*s", root, STR_ARG(path))
                    : str_dup(arena, str_from_cstr(root));
}

static bool under(Str abs, Str folder) {
    return str_starts_with(abs, folder) && abs.len > folder.len && abs.ptr[folder.len] == '/';
}

Str project_rel_path(const ProjectSnapshot *snap, const char *root, Arena *arena, Str abs) {
    Str r = str_from_cstr(root ? root : "");
    if (r.len && under(abs, r)) return str_dup(arena, str_sub(abs, r.len + 1, abs.len));
    for (u32 k = 0; snap && k < snap->mount_count; k++) {
        Str m = str_from_cstr(snap->mounts[k].path);
        if (under(abs, m))
            return str_fmt(arena, "%s/%.*s", snap->mounts[k].name,
                           STR_ARG(str_sub(abs, m.len + 1, abs.len)));
        if (str_eq(abs, m)) return str_dup(arena, str_from_cstr(snap->mounts[k].name));
    }
    return str_dup(arena, abs);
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

// The number after the last colon of text, if all that follows it is digits; text loses it.
static bool cut_number(Str *text, u32 *number) {
    usize i = text->len;
    while (i > 0 && isdigit((u8)text->ptr[i - 1])) i--; // mutate: ignore (i > 1: same result)
    if (i == 0 || text->ptr[i - 1] != ':' || text->len - i > 9) return false;
    u32 n = 0;
    for (usize k = i; k < text->len; k++) n = n * 10 + (u32)(text->ptr[k] - '0');
    *number = n;
    text->len = i - 1;
    return true;
}

Str project_split_location(Str text, u32 *line, u32 *col) {
    *line = *col = 0;
    Str path = text;
    u32 last, first;
    if (!cut_number(&path, &last)) return text;
    if (cut_number(&path, &first)) {
        *line = first;
        *col = last;
    } else {
        *line = last;
    }
    if (!path.len) {
        *line = *col = 0;
        return text;
    }
    return path;
}
