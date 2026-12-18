#include "workspace/worktree.h"

#include "platform/os.h"
#include "workspace/git.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

Str worktree_slug(Arena *arena, Str title) {
    char *out = arena_push(arena, 41, 1);
    usize n = 0;
    bool dash = false;
    for (usize i = 0; i < title.len && n < 40; i++) {
        char c = title.ptr[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            if (dash && n) out[n++] = '-';
            if (n < 40) out[n++] = c;
            dash = false;
        } else {
            dash = true;
        }
    }
    while (n && out[n - 1] == '-') n--;
    if (!n) return S("thread");
    out[n] = 0;
    return (Str){out, n};
}

bool worktree_branch_valid(Str name) {
    if (!name.len || name.len > 200 || name.ptr[0] == '-' || name.ptr[0] == '.' ||
        name.ptr[0] == '/' || name.ptr[name.len - 1] == '/' || name.ptr[name.len - 1] == '.' ||
        str_ends_with(name, S(".lock")) || str_find(name, S("..")) != STR_NPOS ||
        str_find(name, S("//")) != STR_NPOS || str_find(name, S("@{")) != STR_NPOS ||
        str_find(name, S("/.")) != STR_NPOS || str_eq(name, S("@")))
        return false;
    for (usize i = 0; i < name.len; i++) {
        u8 c = (u8)name.ptr[i];
        if (c < 0x20 || c == 0x7f || c == ' ' || c == '~' || c == '^' || c == ':' || c == '?' ||
            c == '*' || c == '[' || c == '\\')
            return false;
    }
    return true;
}

static Str first_line(Str s) {
    usize nl = str_find_char(s, '\n');
    return str_trim(nl == STR_NPOS ? s : str_sub(s, 0, nl));
}

static Str said(Arena *arena, GitResult r) {
    Str why = first_line(r.err.len ? r.err : r.out);
    return why.len ? why : str_fmt(arena, "git ended with status %d", r.code);
}

bool worktree_repo_of(Arena *arena, const char *dir, Str *top, Str *branch, Str *error) {
    GitResult r = git_run(arena, dir, (const char *const[]){"rev-parse", "--show-toplevel", NULL});
    if (r.code != 0) {
        *error = said(arena, r);
        return false;
    }
    *top = first_line(r.out);
    r = git_run(arena, dir,
                (const char *const[]){"symbolic-ref", "--quiet", "--short", "HEAD", NULL});
    if (r.code == 0 && first_line(r.out).len) {
        *branch = first_line(r.out);
        return true;
    }
    // Detached: the commit itself.
    r = git_run(arena, dir, (const char *const[]){"rev-parse", "HEAD", NULL});
    if (r.code != 0) {
        *error = S("the repository has no commit yet");
        return false;
    }
    *branch = first_line(r.out);
    return true;
}

// Every folder above the path.
static void make_parents(const char *path) {
    char buf[2048];
    usize n = strlen(path);
    if (!n || n >= sizeof buf) return;
    memcpy(buf, path, n + 1);
    for (usize i = 1; i < n; i++)
        if (buf[i] == '/') {
            buf[i] = 0;
            os_make_dir(buf);
            buf[i] = '/';
        }
}

bool worktree_add(Arena *arena, const char *repo, const char *path, const char *branch,
                  const char *base, Str *error) {
    if (!worktree_branch_valid(str_from_cstr(branch))) {
        *error = str_fmt(arena, "\"%s\" is not a name git takes for a branch", branch);
        return false;
    }
    if (os_file_info(path).exists) {
        *error = str_fmt(arena, "%s is there already", path);
        return false;
    }
    make_parents(path);
    // "--" keeps a base that starts with a dash from being read as an option; the branch was
    // checked above.
    GitResult r = git_run(
        arena, repo,
        (const char *const[]){"worktree", "add", "--quiet", "-b", branch, "--", path, base, NULL});
    if (r.code != 0) {
        *error = said(arena, r);
        return false;
    }
    return true;
}

const char *worktree_unsafe(Arena *arena, const char *path, const char *base) {
    if (!os_file_info(path).is_dir) return NULL; // gone already: nothing to lose
    GitResult r =
        git_run(arena, path,
                (const char *const[]){"status", "--porcelain", "--untracked-files=normal", NULL});
    if (r.code != 0) return "git cannot tell what changed in it";
    if (str_trim(r.out).len) return "it has changes that are not committed";
    // Commits that are only here: neither on the base nor pushed. A base git would read as an
    // option ("--all" leaves no commit to count) cannot say so.
    if (!base || !base[0] || base[0] == '-')
        return "git cannot tell whether its commits are kept elsewhere";
    const char *range[] = {"rev-list", "--count", "HEAD", "--not", base, "--remotes", NULL};
    r = git_run(arena, path, range);
    if (r.code != 0) return "git cannot tell whether its commits are kept elsewhere";
    if (first_line(r.out).len && !str_eq(first_line(r.out), S("0")))
        return "its branch has commits that are neither on its base nor pushed";
    return NULL;
}

bool worktree_remove(Arena *arena, const char *repo, const char *path, Str *error) {
    GitResult r = git_run(arena, repo, (const char *const[]){"worktree", "remove", path, NULL});
    if (r.code != 0) {
        *error = said(arena, r);
        return false;
    }
    git_run(arena, repo, (const char *const[]){"worktree", "prune", NULL});
    return true;
}

u32 worktree_parse_links(Arena *arena, Str text, Str *out, u32 max) {
    u32 n = 0;
    for (usize at = 0; at < text.len && n < max;) {
        usize eol = at;
        while (eol < text.len && text.ptr[eol] != '\n') eol++;
        Str line = str_trim(str_sub(text, at, eol));
        at = eol + 1;
        usize hash = str_find_char(line, '#');
        if (hash != STR_NPOS) line = str_trim(str_sub(line, 0, hash));
        while (line.len && line.ptr[line.len - 1] == '/') line.len--;
        if (!line.len || line.ptr[0] == '/' || memchr(line.ptr, 0, line.len)) continue;
        // No part may be "..": a link must stay inside the repository.
        bool up = false;
        for (usize p = 0; p <= line.len && !up;) {
            usize slash = p;
            while (slash < line.len && line.ptr[slash] != '/') slash++;
            Str part = str_sub(line, p, slash);
            up = str_eq(part, S("..")) || str_eq(part, S("."));
            p = slash + 1;
        }
        if (!up) out[n++] = str_dup(arena, line);
    }
    return n;
}

u32 worktree_link(Arena *arena, const char *repo, const char *path, const Str *links, u32 count) {
    u32 made = 0;
    for (u32 i = 0; i < count; i++) {
        char *from = str_cstr(arena, str_fmt(arena, "%s/%.*s", repo, STR_ARG(links[i])));
        char *to = str_cstr(arena, str_fmt(arena, "%s/%.*s", path, STR_ARG(links[i])));
        if (!os_file_info(from).exists || os_file_info(to).exists) continue;
        make_parents(to);
        if (symlink(from, to) == 0) made++;
    }
    return made;
}

// A path written in one of git's files, read against the folder that file is in.
static bool git_file_path(Arena *arena, const char *file, Str prefix, const char *base, char *out) {
    Str text;
    if (!os_read_file(arena, file, &text) || text.len > 4096) return false;
    Str line = first_line(text);
    if (!str_starts_with(line, prefix)) return false;
    line = str_trim(str_sub(line, prefix.len, line.len));
    if (!line.len || memchr(line.ptr, 0, line.len)) return false;
    char *joined = line.ptr[0] == '/'
                       ? str_cstr(arena, line)
                       : str_cstr(arena, str_fmt(arena, "%s/%.*s", base, STR_ARG(line)));
    return realpath(joined, out) != NULL;
}

// A worktree's own git folder, from the .git file at its top, and the folder it shares with
// the repository, when the first is one name directly under the second's worktrees/.
static bool linked_git_dirs(Arena *arena, const char *dir, char *gitdir, char *common) {
    ArenaMark scratch = scratch_begin(arena);
    bool ok = git_file_path(scratch.arena,
                            str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/.git", dir)),
                            S("gitdir:"), dir, gitdir) &&
              git_file_path(scratch.arena,
                            str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/commondir", gitdir)),
                            S(""), gitdir, common);
    if (ok) {
        Str g = str_from_cstr(gitdir), under = str_fmt(scratch.arena, "%s/worktrees/", common);
        // realpath never ends a folder with "/", so g is never `under` itself.
        ok = str_starts_with(g, under) && g.len > under.len && // mutate: ignore
             str_find_char(str_sub(g, under.len, g.len), '/') == STR_NPOS;
    }
    scratch_end(scratch);
    return ok;
}

bool worktree_git_paths(Arena *arena, const char *path, Str branch, char *open[WORKTREE_GIT_OPEN],
                        char *sealed[WORKTREE_GIT_SEALED]) {
    if (!worktree_branch_valid(branch)) return false;
    char gitdir[PATH_MAX], common[PATH_MAX];
    if (!linked_git_dirs(arena, path, gitdir, common)) return false;
    open[0] = str_cstr(arena, str_fmt(arena, "%s/objects", common));
    open[1] = str_cstr(arena, str_from_cstr(gitdir));
    open[2] = str_cstr(arena, str_fmt(arena, "%s/refs/heads/%.*s", common, STR_ARG(branch)));
    open[3] = str_cstr(arena, str_fmt(arena, "%s/refs/heads/%.*s.lock", common, STR_ARG(branch)));
    open[4] = str_cstr(arena, str_fmt(arena, "%s/logs/refs/heads/%.*s", common, STR_ARG(branch)));
    open[5] = str_cstr(arena, str_fmt(arena, "%s/packed-refs.lock", common));
    sealed[0] = str_cstr(arena, str_fmt(arena, "%s/commondir", gitdir));
    sealed[1] = str_cstr(arena, str_fmt(arena, "%s/gitdir", gitdir));
    sealed[2] = str_cstr(arena, str_fmt(arena, "%s/config.worktree", gitdir));
    return true;
}

bool worktree_head_branch(Str head, Str *branch) {
    Str line = first_line(head);
    if (str_starts_with(line, S("ref:"))) {
        Str ref = str_trim(str_sub(line, 4, line.len));
        if (!str_starts_with(ref, S("refs/heads/"))) return false;
        Str name = str_sub(ref, 11, ref.len);
        if (!worktree_branch_valid(name)) return false;
        *branch = name;
        return true;
    }
    if (line.len != 40 && line.len != 64) return false;
    for (usize i = 0; i < line.len; i++) {
        char c = line.ptr[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    *branch = str_sub(line, 0, 7);
    return true;
}

bool worktree_common_dir(Arena *arena, const char *top, Str *common) {
    char gitdir[PATH_MAX], shared[PATH_MAX];
    char *dot_git = str_cstr(arena, str_fmt(arena, "%s/.git", top));
    if (os_file_info(dot_git).is_dir) {
        // A folder that is there and that realpath cannot resolve is a race with its removal.
        if (!realpath(dot_git, shared)) return false; // mutate: ignore
    } else if (!linked_git_dirs(arena, top, gitdir, shared)) {
        return false;
    }
    *common = str_dup(arena, str_from_cstr(shared));
    return true;
}

bool worktree_containing(Arena *arena, const char *path, const char *common, Str *top,
                         Str *branch) {
    usize len = strlen(path);
    if (path[0] != '/' || len >= PATH_MAX) return false;
    if (!common[0]) return false; // mutate: ignore: no worktree's common folder is "" anyway
    char dir[PATH_MAX];
    memcpy(dir, path, len + 1);
    ArenaMark scratch = scratch_begin(arena);
    bool found = false;
    // Up from the path itself to the root, a folder at a time: the nearest .git decides.
    for (;;) {
        FileInfo info =
            os_file_info(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/.git", dir)));
        if (info.exists) {
            char gitdir[PATH_MAX], shared[PATH_MAX], real[PATH_MAX];
            Str head, name;
            found = !info.is_dir && linked_git_dirs(scratch.arena, dir, gitdir, shared) &&
                    !strcmp(shared, common) &&
                    os_read_file(scratch.arena,
                                 str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/HEAD", gitdir)),
                                 &head) &&
                    head.len <= WORKTREE_HEAD_MAX && worktree_head_branch(head, &name) &&
                    realpath(dir, real) != NULL;
            if (found) {
                *top = str_dup(arena, str_from_cstr(real));
                *branch = str_dup(arena, name);
            }
            break;
        }
        char *slash = strrchr(dir, '/');
        if (slash != dir) {
            *slash = 0;
        } else if (dir[1]) {
            dir[1] = 0; // the root, last
        } else {
            break;
        }
    }
    scratch_end(scratch); // mutate: ignore: only the scratch arena would grow
    return found;
}

// git with its hooks and file system monitor turned off, for what Wye does on a thread's work.
static GitResult git_plain(Arena *arena, const char *dir, const char *const *args) {
    const char *argv[24] = {"-c", "core.hooksPath=/dev/null", "-c", "core.fsmonitor=false"};
    u32 n = 4;
    for (u32 i = 0; args[i] && n + 1 < ARRAY_LEN(argv); i++) argv[n++] = args[i];
    argv[n] = NULL;
    return git_run(arena, dir, argv);
}

bool worktree_commit_all(Arena *arena, const char *path, Str message, bool *made, Str *error) {
    *made = false;
    char *open[WORKTREE_GIT_OPEN], *sealed[WORKTREE_GIT_SEALED];
    // Its .git file has to lead where a worktree's does: an agent could have rewritten it.
    if (!worktree_git_paths(arena, path, S("x"), open, sealed)) {
        *error = S("its .git file does not lead to a worktree of the repository");
        return false;
    }
    GitResult r = git_plain(arena, path, (const char *const[]){"add", "--all", NULL});
    if (r.code != 0) {
        *error = said(arena, r);
        return false;
    }
    r = git_plain(arena, path, (const char *const[]){"diff", "--cached", "--quiet", NULL});
    if (r.code == 0) return true; // nothing to commit
    char *msg = str_cstr(arena, message.len ? message : S("Work of an agent thread"));
    r = git_plain(arena, path,
                  (const char *const[]){"commit", "--quiet", "--no-verify", "-m", msg, NULL});
    if (r.code != 0) {
        *error = said(arena, r);
        return false;
    }
    *made = true;
    return true;
}

bool worktree_merge(Arena *arena, const char *top, Str branch, bool squash, bool *conflicts,
                    Str *error) {
    *conflicts = false;
    if (!worktree_branch_valid(branch)) {
        *error = str_fmt(arena, "\"%.*s\" is not a branch", STR_ARG(branch));
        return false;
    }
    char *b = str_cstr(arena, branch);
    GitResult r = squash
                      ? git_plain(arena, top, (const char *const[]){"merge", "--squash", b, NULL})
                      : git_plain(arena, top,
                                  (const char *const[]){"merge", "--no-ff", "--no-edit", b, NULL});
    if (r.code == 0) return true;
    GitResult u =
        git_run(arena, top, (const char *const[]){"diff", "--name-only", "--diff-filter=U", NULL});
    *conflicts = u.code == 0 && str_trim(u.out).len > 0;
    *error = *conflicts ? S("the merge stopped on conflicts: resolve them, then commit")
                        : said(arena, r);
    return false;
}

bool worktree_origin(Arena *arena, const char *top, Str *url) {
    // As written, before any url.*.insteadOf: the name the hosting service knows.
    GitResult r =
        git_run(arena, top, (const char *const[]){"config", "--get", "remote.origin.url", NULL});
    *url = first_line(r.out);
    return r.code == 0 && url->len > 0;
}
