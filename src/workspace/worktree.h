// workspace/worktree: a git worktree of its own for an agent thread, so that several agents can
// work on one repository at once without seeing each other's files.
//
// A worktree is made on a new branch from a chosen base, in a folder Wye manages (under
// config_data_dir), and is removed only when nothing in it would be lost: no change that is not
// committed, no commit that is neither on its base nor pushed. Its branch stays.
//
// Everything here runs git and blocks: call it from the thread pool. Headless.
#ifndef WYE_WORKSPACE_WORKTREE_H
#define WYE_WORKSPACE_WORKTREE_H

#include "base/arena.h"
#include "base/str.h"

#define WORKTREE_LINKS_MAX 64 // lines of .agents/linked that are followed

// A name for a folder and a branch from a thread's title: lower-case letters, digits and
// dashes, at most 40 bytes, "thread" when nothing is left.
Str worktree_slug(Arena *arena, Str title);

// Whether a name is one git takes as a branch (git check-ref-format --branch), checked
// without running git: no "..", no control characters, spaces or ~^:?*[\, no leading dash or
// dot, no trailing slash, dot or ".lock".
bool worktree_branch_valid(Str name);

// The top folder of the repository that holds `dir`, and the branch checked out there (the
// commit when none is). False when `dir` is not in a git repository.
bool worktree_repo_of(Arena *arena, const char *dir, Str *top, Str *branch, Str *error);

// git worktree add -b BRANCH PATH BASE, in the repository `repo`. The folders above PATH are made.
bool worktree_add(Arena *arena, const char *repo, const char *path, const char *branch,
                  const char *base, Str *error);

// Why the worktree cannot be removed without losing work, or NULL when it can: changes not
// committed (untracked files that are not ignored count), or commits on its branch that are
// neither on `base` nor on its upstream.
const char *worktree_unsafe(Arena *arena, const char *path, const char *base);

// git worktree remove PATH (never forced: git also refuses a worktree with changes), then
// git worktree prune. The branch is kept.
bool worktree_remove(Arena *arena, const char *repo, const char *path, Str *error);

// The lines of a .agents/linked file: paths relative to the repository's top, one per line,
// "#" starting a comment. Absolute paths, paths with a "." or ".." part and empty lines are left
// out. Returns how many were kept (at most `max`), in arena.
u32 worktree_parse_links(Arena *arena, Str text, Str *out, u32 max);

// Makes each path that exists in `repo` a symbolic link in `path` to the repository's own
// file (an .env, a folder of downloaded models), unless something is there already. Returns
// how many links were made.
u32 worktree_link(Arena *arena, const char *repo, const char *path, const Str *links, u32 count);

#endif
