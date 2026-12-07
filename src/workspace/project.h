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
} ProjectEntry;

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
} ProjectSnapshot;

// Blocking. Returns NULL when root cannot be read.
ProjectSnapshot *project_scan(const char *root);
void project_snapshot_free(ProjectSnapshot *snap);

// The project a path belongs to: the path itself when it is a folder,
// otherwise the folder holding the nearest .git above the file, or failing
// that the file's own folder. Returns an arena string, absolute.
Str project_find_root(Arena *arena, const char *path);

#endif
