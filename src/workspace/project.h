// workspace/project: the files of a project folder.
//
// A scan walks the folder, leaving out what .gitignore rules exclude, and
// produces an immutable snapshot. Scans run on the thread pool; the UI only
// ever holds finished snapshots.
#ifndef WYE_PROJECT_H
#define WYE_PROJECT_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

#define PROJECT_MAX_ENTRIES 400000

typedef struct ProjectEntry {
    Str path; // relative to the root, '/' separated
    Str name; // last component
    u32 depth;
    bool is_dir;
    u16 mount; // 0: the project folder; k: mounts[k - 1], a folder added to the project
} ProjectEntry;

// A folder added to the project, as Zed's "Add Folder to Project": it shows as
// a top-level folder of that name, and its entries' paths start with "name/".
typedef struct ProjectMount {
    char *name; // unique among the project folder's top level and the other mounts
    char *path; // absolute
} ProjectMount;

typedef struct ProjectSnapshot {
    Arena *arena;
    char *root; // absolute path
    // In tree order: a folder is followed by its contents, folders before
    // files, each group sorted by name ignoring case.
    ProjectEntry *entries;
    u32 count;
    u32 file_count;
    bool truncated;  // stopped at PROJECT_MAX_ENTRIES
    u64 fingerprint; // changes when the set of paths changes
    ProjectMount *mounts;
    u32 mount_count;
} ProjectSnapshot;

// Blocking. Returns NULL when root cannot be read.
ProjectSnapshot *project_scan(const char *root);
// The same, with folders added to the project after the root's own entries.
// A folder that cannot be read is left out.
ProjectSnapshot *project_scan_folders(const char *root, char *const *folders, u32 count);
// The absolute path of a project path ("src/a.c", or "name/b.c" in a mount).
// snap may be NULL: then the path is taken from root.
Str project_abs_path(const ProjectSnapshot *snap, const char *root, Arena *arena, Str path);
// The project path of an absolute path, or the path itself outside every folder.
Str project_rel_path(const ProjectSnapshot *snap, const char *root, Arena *arena, Str abs);
void project_snapshot_free(ProjectSnapshot *snap);

// The project a path belongs to: the path itself when it is a folder,
// otherwise the folder holding the nearest .git above the file, or failing
// that the file's own folder. Returns an arena string, absolute.
Str project_find_root(Arena *arena, const char *path);

#endif
