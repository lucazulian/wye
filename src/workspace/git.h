// workspace/git: talking to the git command, and reading what it says.
//
// Everything here blocks and belongs on the thread pool. Commands that only
// look take no locks, so they never get in the way of a git running elsewhere,
// and do not start the file monitor a repository may have configured.
#ifndef WYE_GIT_H
#define WYE_GIT_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"
#include "text/diff.h"

typedef struct GitResult {
    int code;
    Str out, err;
} GitResult;

// Runs git in dir; the arguments end with NULL. Paths are taken as they are: no wildcards.
GitResult git_run(Arena *arena, const char *dir, const char *const *args);

typedef struct GitFile {
    Str path;         // relative to the top of the repository
    Str from;         // the name it had, when it was renamed
    char index, work; // as in "git status --short": M A D R C U, '.' for unchanged
    bool untracked, conflict;
} GitFile;

typedef struct GitStatus {
    Str head;   // commit, empty before the first one
    Str branch; // "(detached)" when there is none
    u32 ahead, behind;
    bool upstream;
    GitFile *files;
    u32 count;
} GitStatus;

// Output of "git status --porcelain=v2 --branch -z".
void git_parse_status(Str text, Arena *arena, GitStatus *out);

typedef struct GitBlameLine {
    Str commit, author, summary;
    i64 time;
} GitBlameLine;
// Output of "git blame --porcelain": one entry per line of the file.
u32 git_parse_blame(Str text, Arena *arena, GitBlameLine **out);

// A change between the last commit and the text being edited.
typedef struct GitHunk {
    u32 row, count;         // lines in the text
    u32 old_row, old_count; // lines in the commit
    bool staged;
} GitHunk;
typedef Array(GitHunk) GitHunks;

void git_hunks(Str head, Str index, Str text, GitHunks *out);
// What the index has to become to hold this hunk, or to hold it no more.
Str git_stage_hunk(Arena *arena, Str head, Str index, Str text, GitHunk hunk, bool stage);

#endif
