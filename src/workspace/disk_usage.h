// workspace/disk_usage: how much of the disk the folders of a project take.
//
// A walk adds up the lengths of the files under each folder, hidden and ignored ones
// included: a folder weighs what is in it, whatever the file tree shows of it. It runs on
// the thread pool and gives back an immutable result; the UI only ever holds finished ones.
// Lengths are those of the files' contents, as `ls -l` gives them, not the blocks they
// occupy. A symbolic link counts as itself and is not followed, and a file with several
// names (hard links) is counted once, under the first name met.
#ifndef WYE_DISK_USAGE_H
#define WYE_DISK_USAGE_H

#include "base/base.h"
#include "base/str.h"

#include <stdatomic.h>

// Folders nested deeper than this are not entered, and count as not read.
#define DISK_USAGE_MAX_DEPTH 256

// A folder to walk, and what its paths start with in the result: "" for the project's own
// folder, the name of a folder added to the project for that one.
typedef struct DiskRoot {
    const char *path;   // absolute
    const char *prefix; // without a '/' at its end
} DiskRoot;

typedef struct DiskUsage DiskUsage;

// Blocking. A root that cannot be read weighs nothing. `cancel` may be NULL; once it is
// true the walk stops and NULL is returned.
DiskUsage *disk_usage_scan(const DiskRoot *roots, u32 count, const atomic_bool *cancel);
// The bytes under a folder, by its path in the result: a root's prefix, or the prefix, a
// '/' and the path below the root ("src/app"; "name/src" in an added folder). False for a
// path that is not a folder that was walked.
bool disk_usage_folder(const DiskUsage *u, Str path, u64 *bytes);
// How many files were counted, and how many folders could not be read or were too deep:
// when that is not 0 the sizes are less than what is there.
u64 disk_usage_files(const DiskUsage *u);
u32 disk_usage_unread(const DiskUsage *u);
void disk_usage_free(DiskUsage *u);

// A size as a person reads it, in units of 1024: "0 B", "999 B", "1.5 KB", "12 KB",
// "340 MB", "1.2 GB", up to "EB". Bytes are exact; above them there is one decimal below
// ten of a unit and none from ten on, rounded to the nearest, and what would read as 1024
// of a unit is "1.0" of the next. Returns the length written, which fits in 16 bytes.
usize disk_size_text(u64 bytes, char *out, usize cap);

#endif
