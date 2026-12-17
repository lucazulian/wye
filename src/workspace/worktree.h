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

#define WORKTREE_HEAD_MAX 4096 // bytes of a HEAD file that is read

// What a worktree's HEAD file says is checked out: "ref: refs/heads/NAME" gives NAME, a commit
// (40 or 64 hex digits) its first 7 digits. False for anything else, *branch left alone.
bool worktree_head_branch(Str head, Str *branch);

// The git folder every worktree of the repository at `top` shares: its .git folder, or where a
// worktree's .git file and commondir lead, as realpath gives it. Reads files, runs no git.
bool worktree_common_dir(Arena *arena, const char *top, Str *common);

// The worktree of the repository whose shared git folder is `common` (worktree_common_dir) that
// holds `path`, a file or a folder that need not exist: its top folder, as realpath gives it,
// and what is checked out there (worktree_head_branch). Looks for .git from `path` up, and
// reads files without running git. False when the nearest .git is a folder (the repository's
// own top, or another repository) or does not lead to a worktree of this repository (another
// repository's, a submodule's), and when there is none.
bool worktree_containing(Arena *arena, const char *path, const char *common, Str *top, Str *branch);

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

// What a command confined to a worktree may write of the repository's git data so that it can
// commit on the worktree's branch, and what it may not even then:
//   open:   the repository's objects, the worktree's own git folder (its index and HEAD), the
//           branch's ref, its lock and its log;
//   sealed: the files of the worktree's git folder that say where the repository is and how
//           git is configured there (commondir, gitdir, config.worktree), which would let a
//           later git run code of the command's choosing.
// The hooks and the configuration of the repository stay closed, being in neither. Reads the
// worktree's .git file and its commondir, without running git; false when `path` is not a
// worktree of a repository (its git folder not under the repository's worktrees/), or the
// branch is not one git takes. The paths are absolute, in arena; open has 6, sealed 3. The last
// WORKTREE_GIT_OPEN_FILES of open are files in the repository's git folder itself, which a
// sandbox that opens folders must leave out: the lock git takes on packed-refs during a commit
// (packed-refs itself stays closed, so the lock can never replace it).
#define WORKTREE_GIT_OPEN 6
#define WORKTREE_GIT_OPEN_FILES 1
#define WORKTREE_GIT_SEALED 3
bool worktree_git_paths(Arena *arena, const char *path, Str branch, char *open[WORKTREE_GIT_OPEN],
                        char *sealed[WORKTREE_GIT_SEALED]);

// The work of a thread, taken to its project: what an agent left in its worktree is committed
// there, then its branch is merged into the branch the repository's top has checked out. Git
// runs these without hooks and without a file system monitor, which would run code the agent
// could have written (a core.hooksPath inside the project, a hook the merge brings).

// Commits every change in the worktree (new files too, ignored ones not) with `message`.
// *made is false when there was nothing to commit. False, with why, when the worktree's .git
// file does not lead to a worktree of a repository, or git fails.
bool worktree_commit_all(Arena *arena, const char *path, Str message, bool *made, Str *error);
// Merges `branch` into what `top` has checked out: a merge commit, or with `squash` the changes
// staged and not committed. False, with why, when git refuses (changes in the way, a branch
// that is not one) or the merge stopped on conflicts (*conflicts true; they are left for the
// person to resolve).
bool worktree_merge(Arena *arena, const char *top, Str branch, bool squash, bool *conflicts,
                    Str *error);
// The URL of the repository's `origin` remote as written in its configuration (before any
// url.*.insteadOf); false when there is none.
bool worktree_origin(Arena *arena, const char *top, Str *url);

// The lines of a .agents/linked file: paths relative to the repository's top, one per line,
// "#" starting a comment. Absolute paths, paths with a "." or ".." part and empty lines are left
// out. Returns how many were kept (at most `max`), in arena.
u32 worktree_parse_links(Arena *arena, Str text, Str *out, u32 max);

// Makes each path that exists in `repo` a symbolic link in `path` to the repository's own
// file (an .env, a folder of downloaded models), unless something is there already. Returns
// how many links were made.
u32 worktree_link(Arena *arena, const char *repo, const char *path, const Str *links, u32 count);

#endif
