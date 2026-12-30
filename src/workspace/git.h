// workspace/git: talking to the git command, and reading what it says.
//
// Everything here blocks and belongs on the thread pool. Commands that only
// look take no locks, so they never get in the way of a git running elsewhere,
// and do not start the file monitor a repository may have configured.
//
// A repository's own configuration can have git run commands on the files it reads, whatever
// git was asked: the filters of .gitattributes. Where neither the folder nor the file that
// names such a command is trusted (config_is_trusted), git is not run at all, and submodules,
// which have configurations of their own, are not looked into.
#ifndef WYE_GIT_H
#define WYE_GIT_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"
#include "text/diff.h"

typedef struct GitResult {
    int code;
    Str out, err;
    // Not run: the folder is not trusted to run a command the repository's configuration
    // names, which `err` says.
    bool untrusted;
} GitResult;

// Runs git in dir; the arguments end with NULL. Paths are taken as they are: no wildcards.
GitResult git_run(Arena *arena, const char *dir, const char *const *args);
// The same for a command that talks to a remote (fetch, pull, push), where nobody can answer
// a question: git and ssh fail and say why, in place of asking for a name, a password or a
// passphrase on a terminal. A program set to ask in a window (SSH_ASKPASS, GIT_ASKPASS) still
// does.
GitResult git_run_remote(Arena *arena, const char *dir, const char *const *args);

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

// A line's cell in the blame column of the gutter, GIT_BLAME_COLUMNS wide: the author, cut to
// fit and padded, and how long ago in a few characters ("now", "40m", "5h", "12d", "3mo",
// "2y"), right-aligned: "Ada Lovelace  3mo". now and the line's time are seconds since 1970; a
// time in the future is "now". out holds at least GIT_BLAME_BYTES.
#define GIT_BLAME_COLUMNS 17
#define GIT_BLAME_BYTES (GIT_BLAME_COLUMNS * 4 + 1)
void git_blame_label(const GitBlameLine *line, i64 now, char *out, usize cap);

// How long ago a line was written, as the bars of the blame column color it. The limits are
// fixed rather than relative to the file: in a file nobody touches, no line looks recent.
typedef enum GitAge {
    GIT_AGE_DAY,   // less than a day, or in the future
    GIT_AGE_WEEK,  // less than 7 days
    GIT_AGE_MONTH, // less than 30 days
    GIT_AGE_YEAR,  // less than 365 days
    GIT_AGE_OLDER,
} GitAge;
GitAge git_age(i64 time, i64 now);

// A local branch, as "git for-each-ref --format=" GIT_BRANCH_FORMAT " refs/heads" lists it:
// one per line, its fields separated by NUL.
#define GIT_BRANCH_FORMAT                                                                          \
    "%(HEAD)%00%(refname:short)%00%(authorname)%00%(committerdate:relative)%00%(contents:subject)"
typedef struct GitBranch {
    Str name, author, when, subject; // when: "19 hours ago", as git says it
    bool head;                       // the branch checked out
} GitBranch;
// Lines without exactly the five fields, or without a name, are skipped.
u32 git_parse_branches(Str text, Arena *arena, GitBranch **out);

// A stash, as "git stash list --format=" GIT_STASH_FORMAT " lists it.
#define GIT_STASH_FORMAT "%gd%x00%cr%x00%gs"
typedef struct GitStash {
    Str name, when, subject; // name: "stash@{0}"; subject: "WIP on main: 56dd797 First"
} GitStash;
// Lines without exactly the three fields, or with a name that is not stash@{N}, are skipped.
u32 git_parse_stashes(Str text, Arena *arena, GitStash **out);

// A commit, as "git log --format=" GIT_LOG_FORMAT lists it: one per line, its fields separated
// by NUL.
#define GIT_LOG_FORMAT "%H%x00%P%x00%an%x00%at%x00%D%x00%s"
typedef struct GitCommit {
    Str hash;     // in full, hexadecimal: 40 digits, or 64 in a SHA-256 repository
    Str *parents; // the first is the one the branch came from
    u32 parent_count;
    Str author;
    i64 time; // seconds since 1970
    Str refs; // "HEAD -> main, origin/main, tag: v1", or empty
    Str subject;
} GitCommit;
// Lines without exactly the six fields, or whose hashes or time are not what git writes, are
// skipped.
u32 git_parse_log(Str text, Arena *arena, GitCommit **out);

// What a search of the log gives "git log", from what the person typed: "author:NAME" the
// commits by someone, "path:FILE" those that touched a file or a folder, "code:TEXT" those
// that added or removed TEXT, and anything else the commits whose message holds it. One of
// the two is set: *option, a word for before the revisions, to go with --fixed-strings and
// --regexp-ignore-case ("--grep=TEXT", "--author=NAME", "-STEXT"), or *path, for after "--".
// False for a search with nothing to look for.
bool git_log_filter(Str query, Arena *arena, const char **option, const char **path);

// The branches and tags of a commit, as "git log --decorate=full" writes them in %D:
// "HEAD -> refs/heads/main, refs/remotes/origin/main, tag: refs/tags/v1". Without
// --decorate=full the names are short, and kept as they are, as GIT_REF_OTHER.
typedef enum GitRefKind {
    GIT_REF_HEAD,   // "HEAD", detached
    GIT_REF_BRANCH, // refs/heads/
    GIT_REF_REMOTE, // refs/remotes/
    GIT_REF_TAG,    // "tag: refs/tags/"
    GIT_REF_OTHER,  // anything else, as written
} GitRefKind;
typedef struct GitRef {
    GitRefKind kind;
    Str name;         // without its refs/... prefix: "main", "origin/main", "v1"
    bool checked_out; // a branch that came after "HEAD -> "
} GitRef;
// Empty entries are skipped.
u32 git_parse_refs(Str refs, Arena *arena, GitRef **out);

// The graph of a log, one row per commit, drawn in columns ("lanes"): a lane holds the line of
// one branch down to the commit it waits for. Each cell says where its lines go, so a row is
// drawn from the cells alone, and the lines of two rows meet: a cell with GRAPH_DOWN has a
// cell with GRAPH_UP below it, and one with GRAPH_RIGHT a cell with GRAPH_LEFT on its right.
enum {
    GRAPH_UP = 1,
    GRAPH_DOWN = 2,
    GRAPH_LEFT = 4,
    GRAPH_RIGHT = 8,
    GRAPH_NODE = 16,  // the commit of the row
    GRAPH_MERGE = 32, // with the node: a commit with more than one parent
};
#define GIT_GRAPH_MAX_LANES 64 // branches past this many are not drawn
typedef struct GitGraphRow {
    u32 column, width; // the node's lane, and the lanes drawn
    u8 *cells;         // width of them
} GitGraphRow;
// Commits come newest first, as git log writes them; a parent missing from the list keeps its
// lane open to the end.
void git_log_graph(const GitCommit *commits, u32 count, Arena *arena, GitGraphRow *out);
// A row drawn with box-drawing characters, two columns per lane: "│ ● ─╮".
Str git_graph_text(const GitGraphRow *row, Arena *arena);

// The words after "git" for Pull and Push, as the terminal is given them. Pull: with the
// "git.pull" setting, which says what happens when the branch and its upstream have both moved.
const char *git_pull_command(u8 mode); // a GitPull of workspace/config.h
// has_upstream: the branch already follows one; else it is pushed to origin under its own name,
// and follows that from then on. force: over what the remote has, but only when the remote is
// still where the last fetch saw it (--force-with-lease), never a plain --force.
const char *git_push_command(bool has_upstream, bool force);

// A commit message asked of a model: the instructions, and the message with the staged
// changes (git diff --cached) and the subjects of the last commits (one per line), whose
// style the answer follows. A diff longer than budget bytes is cut at the end of a line and
// said to be cut.
void git_message_prompt(Str diff, Str subjects, usize budget, Arena *arena, Str *system, Str *user);
// The message in a model's answer: without a code fence around it, without quotes around a
// single line, without spaces at the end of its lines, without blank lines at either end, and
// with exactly one blank line after the subject when more follows. Empty when nothing is left.
Str git_message_clean(Str answer, Arena *arena);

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
// What the index has to become to hold the changes of the text's lines first..last (rows of
// the text), and only those. Within a change, the n-th line of the text replaces the n-th line
// of the index; lines the index has beyond the text's are removed when the selection holds the
// change's last line, or the place of a removal.
Str git_stage_lines(Arena *arena, Str index, Str text, u32 first, u32 last);
// What the index has to become to hold no more the staged changes of the text's lines
// first..last (rows of the text): there it goes back to what the commit has, and elsewhere
// it stays. The rows are found in the index through what the text changed since; a line the
// text added is in no row of the index.
Str git_unstage_lines(Arena *arena, Str head, Str index, Str text, u32 first, u32 last);

#endif
