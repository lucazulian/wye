// workspace/local_history: a history of the project's files, kept by the editor apart from git.
//
// A revision is the bytes of a file at one moment (saved, changed on disk, opened), with the
// time and a label. Contents are stored once, named by their SHA-256; each file has an index of
// its revisions; labels that mark a moment of the whole project (a test run, a change an agent
// made, one put by hand) are in a list of their own. Everything of a project is in one folder:
//
//   <data>/history/<hash of the project's root>/
//       blobs/<first two hex digits>/<sha256>   the contents
//       files/<hash of the path>                "wye-history 1", "path <relative path>", then
//                                               "<time ms> <sha256> <size> <label>" per revision
//       labels                                  "<time ms> <label>" per label
//       undo/<hash of the path>                 undo kept across restarts (text/undo_file)
//
// Times are milliseconds of the wall clock, given by the caller. Every file is read back as
// hostile input: a line that does not parse is left out, a path that would leave the project is
// refused, a blob whose hash is not its name is not returned. Writing and pruning hold a lock,
// so they may run on the thread pool while the main thread reads.
//
//   Str dir = lhist_dir(arena, config_data_dir(arena), root);
//   lhist_record(dir, S("src/a.c"), bytes, now_ms, S("Saved"));
//   LhistEntry *list;
//   u32 n = lhist_list(arena, dir, S("src/a.c"), &list);   // newest first, labels included
//   Str old;
//   lhist_read(arena, dir, list[1].sha, &old);
#ifndef WYE_LOCAL_HISTORY_H
#define WYE_LOCAL_HISTORY_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

// Files bigger than this are not recorded.
#define LHIST_MAX_FILE_BYTES MB(8)
// Labels are cut to this many bytes, at a character.
#define LHIST_LABEL_MAX 120

typedef struct LhistEntry {
    i64 time_ms;
    char sha[65]; // the contents; "" for a label of the project
    u64 size;     // bytes of the contents, as the index says
    Str label;
} LhistEntry;

// What is kept for a project, and the limits pruning applies.
typedef struct LhistLimits {
    i64 max_age_ms; // revisions, labels and kept undo older than this go
    u64 max_bytes;  // then the oldest revisions go until the contents take at most this
} LhistLimits;

Str lhist_dir(Arena *arena, Str data_dir, Str project_root);
// Where the undo of the file at `rel` is kept.
Str lhist_undo_path(Arena *arena, Str dir, Str rel);

// Records `content` as a revision of the file at `rel` (relative to the project, '/'
// separated), unless it is what the file's last revision holds already, or it is bigger than
// LHIST_MAX_FILE_BYTES. True when a revision was added.
bool lhist_record(Str dir, Str rel, Str content, i64 time_ms, Str label);
// Marks a moment of the whole project. False when the label is empty or cannot be written.
bool lhist_label(Str dir, Str label, i64 time_ms);

// The revisions of the file and the project's labels since its first revision, newest first.
u32 lhist_list(Arena *arena, Str dir, Str rel, LhistEntry **out);
// The contents of a revision; false when they are missing or not what their name says.
bool lhist_read(Arena *arena, Str dir, const char *sha, Str *out);

typedef struct LhistDeleted {
    Str rel;
    i64 time_ms;  // of its last revision
    char sha[65]; // the contents of its last revision
    u64 size;
} LhistDeleted;
// Files with a revision that are no longer in the project folder `root`, newest first.
u32 lhist_deleted(Arena *arena, Str dir, Str root, LhistDeleted **out);

typedef struct LhistPruned {
    u32 revisions; // revisions and labels dropped
    u32 files;     // blobs and kept undo removed
} LhistPruned;
// Applies the limits as of now_ms: drops what is older than max_age_ms, then the oldest
// revisions until the contents take at most max_bytes, then removes the blobs nothing names.
void lhist_prune(Str dir, i64 now_ms, const LhistLimits *limits, LhistPruned *out);
// Forgets the whole history of a project, kept undo included. False when a part of it could not
// be removed.
bool lhist_forget(Str dir);
// Bytes the contents take now.
u64 lhist_size(Str dir);

// The difference between two texts as a unified diff with `context` lines around each change,
// headed by the two names; empty when they are the same.
Str lhist_diff_text(Arena *arena, Str old_text, Str new_text, Str old_name, Str new_name,
                    u32 context);

// Parsers of the files above, exposed for tests and the fuzz target.
typedef struct LhistIndex {
    Str path;
    LhistEntry *items;
    u32 count;
} LhistIndex;
// False when the header or the path is wrong; lines that do not parse are left out.
bool lhist_parse_index(Arena *arena, Str text, LhistIndex *out);
u32 lhist_parse_labels(Arena *arena, Str text, LhistEntry **out);
// A path of the project as an index may name it: relative, '/' separated, no "." or ".."
// component, no control characters, valid UTF-8.
bool lhist_path_ok(Str rel);
// The label as it is kept: control characters as spaces, trimmed, cut to LHIST_LABEL_MAX.
Str lhist_clean_label(Arena *arena, Str label);

#endif
