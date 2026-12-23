// workspace/project: the files of a project folder.
//
// A scan walks the folder, leaving out what the exclusions exclude and what
// .gitignore rules hide unless the inclusions bring it back, and produces an
// immutable snapshot. Scans run on the thread pool; the UI only ever holds
// finished snapshots.
#ifndef WYE_PROJECT_H
#define WYE_PROJECT_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

#define PROJECT_MAX_ENTRIES 400000

// What a scan leaves out unless told otherwise: version control folders and
// files the system or other tools put everywhere. The "file_scan_exclusions"
// setting replaces it. Patterns are in .gitignore syntax, one per line.
#define PROJECT_DEFAULT_EXCLUSIONS                                                                 \
    "**/.git\n**/.svn\n**/.hg\n**/.jj\n**/.sl\n**/.repo\n**/CVS\n**/.DS_Store\n**/Thumbs.db\n"     \
    "**/.classpath\n**/.settings\n"

typedef struct ProjectEntry {
    Str path; // relative to the root, '/' separated
    Str name; // last component
    u32 depth;
    bool is_dir;
    u16 mount; // 0: the project folder; k: mounts[k - 1], a folder added to the project
} ProjectEntry;

// A folder added to the project: it shows as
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

// Blocking. Returns NULL when root cannot be read. Leaves out
// PROJECT_DEFAULT_EXCLUSIONS.
ProjectSnapshot *project_scan(const char *root);
// The same, with folders added to the project after the root's own entries.
// A folder that cannot be read is left out. exclusions are .gitignore lines,
// matched against paths relative to each folder; unlike .gitignore rules,
// nothing can bring back what they leave out. inclusions, in the same syntax,
// bring back what .gitignore files hide, but not what exclusions leave out. A
// folder a .gitignore hides is entered only when it is included itself, and
// each path in it is then judged on its own.
ProjectSnapshot *project_scan_folders(const char *root, char *const *folders, u32 count,
                                      Str exclusions, Str inclusions);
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

// A place in a file as compilers and stack traces write it, "path:line" or "path:line:col",
// split into the path and the numbers, from 1 (0 when absent). A colon still waiting for its
// number is cut as well, so the path goes on matching while the number is typed. Text with
// no such end, or with nothing before it, is returned whole, with both numbers 0.
Str project_split_location(Str text, u32 *line, u32 *col);

#endif
