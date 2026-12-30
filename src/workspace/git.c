#include "workspace/git.h"

#include "base/utf8.h"
#include "platform/os.h"
#include "workspace/config.h"
#include "platform/process.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

// Runs a program in dir and waits for it; what it wrote as errors is kept apart.
static GitResult run(Arena *arena, const char *dir, const char *const *argv) {
    char errors[] = "/tmp/wye-git-XXXXXX";
    int fd = mkstemp(errors);
    if (fd >= 0) close(fd);
    GitResult r = {.code = -1};
    Process *p = process_start((char *const *)argv, dir, fd >= 0 ? errors : NULL, NULL, NULL);
    if (p) {
        ByteBuf out = {0};
        while (channel_receive(process_channel(p), &out)) os_sleep_ms(1);
        r.code = process_stop(p, 10000);
        r.out = str_dup(arena, (Str){(char *)out.items, out.len});
        array_free(&out);
    }
    if (fd >= 0) {
        os_read_file(arena, errors, &r.err);
        r.err = str_trim(r.err);
        os_remove_file(errors);
    }
    if (!p && !r.err.len) r.err = S("git is not installed");
    return r;
}

// Cuts the next piece, up to a separator.
static Str cut(Str *s, char sep) {
    usize n = MIN(str_find_char(*s, sep), s->len);
    Str piece = str_sub(*s, 0, n);
    *s = str_sub(*s, n + 1, s->len);
    return piece;
}

// --- a repository that is not trusted ---------------------------------------------------

// The filters of .gitattributes: the commands a repository's configuration has git run on the
// files it reads, whatever git was asked for, a status among it.
#define FILTER_KEYS "^filter\\..*\\.(clean|smudge|process)$"

// The first command the configuration of dir's own repository has git run by itself, as
// "filter.x.clean in .git/config", or why that configuration cannot be read; empty when it
// names none. The person's own configuration is theirs to write, and so is a file in a folder
// they trusted: a worktree elsewhere has the configuration of its repository.
static Str unsafe_command(Arena *arena, const char *dir) {
    static const char *const list[] = {"git",           "config",     "--show-scope",
                                       "--show-origin", "--includes", "-z",
                                       "--get-regexp",  FILTER_KEYS,  NULL};
    GitResult r = run(arena, dir, list);
    // 1 says that no key is one of these, as it is where there is no repository.
    if (r.code > 1)
        return str_fmt(arena, "the configuration of the repository cannot be read: %.*s",
                       STR_ARG(r.err));
    // The scope, where it is written, then the key and its value on two lines, each ended by
    // a NUL.
    for (Str rest = r.out; rest.len;) {
        Str scope = cut(&rest, 0), origin = cut(&rest, 0), entry = cut(&rest, 0);
        if (!str_eq(scope, S("local")) && !str_eq(scope, S("worktree"))) continue;
        if (str_starts_with(origin, S("file:"))) origin = str_sub(origin, 5, origin.len);
        if (config_is_trusted(origin)) continue;
        Str key = cut(&entry, '\n');
        return str_fmt(arena, "%.*s in %.*s", STR_ARG(key), STR_ARG(origin));
    }
    return S("");
}

// Where git's command is among its arguments: after the "-c name=value" given before it.
static u32 command_at(const char *const *args) {
    u32 at = 0;
    while (args[at] && args[at + 1] && !strcmp(args[at], "-c")) at += 2;
    return at;
}

// Runs git after `before`, the words that come first on its command line (through NULL),
// unless the folder is not trusted and its repository has git run a command of its own.
static GitResult run_git(Arena *arena, const char *dir, const char *const *before,
                         const char *const *args) {
    bool trusted = config_is_trusted(str_from_cstr(dir));
    Str command = trusted ? S("") : unsafe_command(arena, dir);
    if (command.len)
        return (GitResult){
            .code = -1,
            .err = str_fmt(arena, "the folder is not trusted to run %.*s", STR_ARG(command)),
            .untrusted = true};
    u32 n = 0; // mutate: ignore (a list names a command at least)
    u32 lead = 0;
    while (args[n]) n++;
    while (before[lead]) lead++;
    u32 room = lead + n + 7; // mutate: ignore (a slot more is not seen)
    const char **argv = arena_alloc_n(arena, const char *, room);
    memcpy(argv, before, lead * sizeof *before);
    u32 k = lead;
    argv[k++] = "git";
    argv[k++] = "-c";
    argv[k++] = "core.fsmonitor=false";
    argv[k++] = "--no-optional-locks";
    argv[k++] = "--literal-pathspecs"; // "[id].tsx" is a name, not a pattern
    u32 at = command_at(args);
    for (u32 i = 0; i < n; i++) {
        argv[k++] = args[i];
        // A submodule is a repository with a configuration of its own, which a look inside it
        // would run the commands of: only the commit it is at is looked at.
        if (i == at && !trusted && (!strcmp(args[i], "status") || !strcmp(args[i], "diff")))
            argv[k++] = "--ignore-submodules=dirty";
    }
    argv[k] = NULL; // mutate: ignore (the arena's memory is zero already)
    return run(arena, dir, argv);
}

GitResult git_run(Arena *arena, const char *dir, const char *const *args) {
    static const char *const none[] = {NULL};
    return run_git(arena, dir, none, args);
}

GitResult git_run_remote(Arena *arena, const char *dir, const char *const *args) {
    // git asks nothing on a terminal; ssh, which would open the terminal itself, is given a
    // program to ask that answers nothing, unless the person has set one of their own.
    static const char *const quiet[] = {"env", "GIT_TERMINAL_PROMPT=0", "SSH_ASKPASS=false",
                                        "SSH_ASKPASS_REQUIRE=force", NULL};
    static const char *const asks[] = {"env", "GIT_TERMINAL_PROMPT=0", NULL};
    return run_git(arena, dir, getenv("SSH_ASKPASS") ? asks : quiet, args);
}

// --- status -----------------------------------------------------------------------------

static u32 number(Str s) {
    u32 n = 0;
    for (usize i = 0; i < s.len && i < 9; i++)
        if (s.ptr[i] >= '0' && s.ptr[i] <= '9') n = n * 10 + (u32)(s.ptr[i] - '0');
    return n;
}

void git_parse_status(Str text, Arena *arena, GitStatus *out) {
    memset(out, 0, sizeof *out);
    u32 records = 0;
    for (usize i = 0; i < text.len; i++) records += text.ptr[i] == 0;
    out->files = arena_alloc_n(arena, GitFile, records + 1);
    while (text.len) {
        Str rec = cut(&text, 0);
        if (str_starts_with(rec, S("# branch.oid "))) {
            out->head = str_sub(rec, 13, rec.len);
            if (str_eq(out->head, S("(initial)"))) out->head = S("");
        } else if (str_starts_with(rec, S("# branch.head "))) {
            out->branch = str_sub(rec, 14, rec.len);
        } else if (str_starts_with(rec, S("# branch.ab "))) {
            Str rest = str_sub(rec, 12, rec.len);
            out->ahead = number(cut(&rest, ' '));
            out->behind = number(rest);
            out->upstream = true;
        } else if (rec.len > 2 && rec.ptr[0] != '#' && rec.ptr[1] == ' ') {
            char kind = rec.ptr[0];
            rec = str_sub(rec, 2, rec.len);
            GitFile f = {.index = '.', .work = '.'};
            if (kind == '?') {
                f.untracked = true;
            } else if (kind == '1' || kind == '2' || kind == 'u') {
                Str xy = cut(&rec, ' ');
                if (xy.len == 2) f.index = xy.ptr[0], f.work = xy.ptr[1];
                f.conflict = kind == 'u';
                for (int k = kind == '1' ? 6 : kind == '2' ? 7 : 8; k > 0; k--) cut(&rec, ' ');
                if (kind == '2') f.from = cut(&text, 0);
            } else {
                continue;
            }
            f.path = rec;
            if (f.path.len) out->files[out->count++] = f;
        }
    }
}

// --- blame --------------------------------------------------------------------------------

u32 git_parse_blame(Str text, Arena *arena, GitBlameLine **out) {
    u32 lines = 0, n = 0;
    for (usize i = 0; i < text.len; i++)
        lines += text.ptr[i] == '\t' && (i == 0 || text.ptr[i - 1] == '\n');
    *out = arena_alloc_n(arena, GitBlameLine, lines + 1);
    // A commit is described the first time it comes up.
    Array(GitBlameLine) known = {0};
    GitBlameLine *cur = NULL;
    while (text.len) {
        Str line = cut(&text, '\n');
        if (line.len && line.ptr[0] == '\t') {
            if (cur && n < lines) (*out)[n++] = *cur;
            cur = NULL;
            continue;
        }
        Str rest = line, word = cut(&rest, ' ');
        if (!cur && word.len >= 40) {
            usize i = 0;
            while (i < known.len && !str_eq(known.items[i].commit, word)) i++;
            if (i == known.len) {
                GitBlameLine fresh = {.commit = word};
                array_push(&known, fresh);
            }
            cur = &known.items[i];
        } else if (cur && str_eq(word, S("author"))) {
            cur->author = rest;
        } else if (cur && str_eq(word, S("author-time"))) {
            cur->time = strtoll(str_cstr(arena, rest), NULL, 10);
        } else if (cur && str_eq(word, S("summary"))) {
            cur->summary = rest;
        }
    }
    array_free(&known);
    return n;
}

// --- branches and stashes ------------------------------------------------------------------

// Splits a line into exactly `n` fields separated by NUL; false when it has another count.
static bool nul_fields(Str line, Str *out, u32 n) {
    for (u32 i = 0; i < n; i++) {
        usize at = MIN(str_find_char(line, 0), line.len);
        if (i + 1 < n && at == line.len) return false;
        if (i + 1 == n && at != line.len) return false;
        out[i] = str_sub(line, 0, at);
        line = str_sub(line, at + 1, line.len);
    }
    return true;
}

static u32 count_lines(Str text) {
    u32 n = 1;
    for (usize i = 0; i < text.len; i++) n += text.ptr[i] == '\n';
    return n;
}

void git_blame_label(const GitBlameLine *line, i64 now, char *out, usize cap) {
    if (cap < GIT_BLAME_BYTES) {
        if (cap) out[0] = 0;
        return;
    }
    char age[16];
    i64 s = MAX(now - line->time, 0); // mutate: ignore (a time ahead is "now" either way)
    if (s < 60)
        snprintf(age, sizeof age, "now");
    else if (s < 3600)
        snprintf(age, sizeof age, "%lldm", (long long)(s / 60));
    else if (s < 86400)
        snprintf(age, sizeof age, "%lldh", (long long)(s / 3600));
    else if (s < 30 * 86400)
        snprintf(age, sizeof age, "%lldd", (long long)(s / 86400));
    else if (s < 365 * 86400)
        snprintf(age, sizeof age, "%lldmo", (long long)(s / (30 * 86400)));
    else
        snprintf(age, sizeof age, "%lldy", (long long)MIN(s / (365 * 86400), 999));
    // The author takes the columns the age and one space leave: whole characters only, and
    // none that would break the column (a tab, a control character). At most four bytes a
    // column, so GIT_BLAME_BYTES always holds the cell.
    u32 room = GIT_BLAME_COLUMNS - 1 - (u32)strlen(age), used = 0;
    usize n = 0;
    Str a = str_trim(line->author);
    while (used < room && a.len) {
        u32 cp;
        bool valid;
        u32 len = utf8_decode((const u8 *)a.ptr, a.len, &cp, &valid);
        if (!len) break;
        if (valid && cp >= 0x20 && cp != 0x7f) {
            memcpy(out + n, a.ptr, len);
            n += len;
            used++;
        }
        a = str_sub(a, len, a.len);
    }
    for (; used < room + 1; used++) out[n++] = ' ';
    memcpy(out + n, age, strlen(age) + 1);
}

GitAge git_age(i64 time, i64 now) {
    static const i64 k_days[] = {
        [GIT_AGE_DAY] = 1, [GIT_AGE_WEEK] = 7, [GIT_AGE_MONTH] = 30, [GIT_AGE_YEAR] = 365};
    u32 age = GIT_AGE_DAY;
    while (age < GIT_AGE_OLDER && now - time >= k_days[age] * 86400) age++;
    return (GitAge)age;
}

u32 git_parse_branches(Str text, Arena *arena, GitBranch **out) {
    *out = arena_alloc_n(arena, GitBranch, count_lines(text));
    u32 n = 0;
    while (text.len) {
        Str f[5];
        if (!nul_fields(cut(&text, '\n'), f, 5) || !f[1].len) continue;
        (*out)[n++] = (GitBranch){.head = str_eq(f[0], S("*")),
                                  .name = f[1],
                                  .author = f[2],
                                  .when = f[3],
                                  .subject = f[4]};
    }
    return n;
}

static bool stash_name(Str s) {
    if (!str_starts_with(s, S("stash@{")) || s.len < 9 || s.ptr[s.len - 1] != '}') return false;
    for (usize i = 7; i + 1 < s.len; i++)
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
    return true;
}

u32 git_parse_stashes(Str text, Arena *arena, GitStash **out) {
    *out = arena_alloc_n(arena, GitStash, count_lines(text));
    u32 n = 0;
    while (text.len) {
        Str f[3];
        if (!nul_fields(cut(&text, '\n'), f, 3) || !stash_name(f[0])) continue;
        (*out)[n++] = (GitStash){.name = f[0], .when = f[1], .subject = f[2]};
    }
    return n;
}

bool git_log_filter(Str query, Arena *arena, const char **option, const char **path) {
    static const struct {
        const char *prefix, *flag;
    } k_kinds[] = {{"author:", "--author="}, {"code:", "-S"}, {"path:", NULL}};
    *option = *path = NULL;
    query = str_trim(query);
    for (usize i = 0; i < ARRAY_LEN(k_kinds); i++) {
        Str prefix = str_from_cstr(k_kinds[i].prefix);
        if (!str_starts_with(query, prefix)) continue;
        Str rest = str_trim(str_sub(query, prefix.len, query.len));
        if (!rest.len) return false;
        if (k_kinds[i].flag)
            *option = str_cstr(arena, str_fmt(arena, "%s%.*s", k_kinds[i].flag, STR_ARG(rest)));
        else
            *path = str_cstr(arena, rest);
        return true;
    }
    if (!query.len) return false;
    *option = str_cstr(arena, str_fmt(arena, "--grep=%.*s", STR_ARG(query)));
    return true;
}

// --- pull, push and the message ------------------------------------------------------------

const char *git_pull_command(u8 mode) {
    if (mode == GIT_PULL_REBASE) return "git pull --rebase";
    if (mode == GIT_PULL_MERGE) return "git pull --no-rebase";
    return "git pull --ff-only";
}

const char *git_push_command(bool has_upstream, bool force) {
    if (force)
        return has_upstream ? "git push --force-with-lease"
                            : "git push --force-with-lease -u origin HEAD";
    return has_upstream ? "git push" : "git push -u origin HEAD";
}

void git_message_prompt(Str diff, Str subjects, usize budget, Arena *arena, Str *system,
                        Str *user) {
    *system = S("You write the message of a git commit from its changes. Answer with only the "
                "message, no code fence, no quotes and no other text. The first line is a subject "
                "of at most 72 characters, in the imperative, in the style of the recent subjects "
                "given. When the change needs explaining, a blank line follows and then a short "
                "body in plain sentences, wrapped at 72 columns, saying what changed and why. Do "
                "not describe what the diff does not show, and do not name who wrote it.");
    bool cut = diff.len > budget;
    if (cut) {
        diff.len = budget;
        while (diff.len && diff.ptr[diff.len - 1] != '\n') diff.len--;
    }
    subjects = str_trim(subjects);
    *user = str_fmt(arena, "%s%.*s%sStaged changes:\n```diff\n%.*s%s```\n%s",
                    subjects.len ? "Recent subjects:\n" : "", STR_ARG(subjects),
                    subjects.len ? "\n\n" : "", STR_ARG(diff),
                    diff.len && diff.ptr[diff.len - 1] != '\n' ? "\n" : "",
                    cut ? "(the rest of the diff is not shown: over the size limit)\n" : "");
}

static Str trim_end(Str s) {
    while (s.len &&
           (s.ptr[s.len - 1] == ' ' || s.ptr[s.len - 1] == '\t' || s.ptr[s.len - 1] == '\r'))
        s.len--;
    return s;
}

static bool is_fence(Str line) {
    return str_starts_with(str_trim(line), S("```"));
}

Str git_message_clean(Str answer, Arena *arena) {
    answer = str_trim(answer);
    // A fence around the whole answer: its first and last lines go.
    usize eol = str_find_char(answer, '\n');
    if (eol != STR_NPOS && is_fence(str_sub(answer, 0, eol))) {
        // The last line starts after a line break: there is one, at eol.
        usize last = answer.len;
        while (answer.ptr[last - 1] != '\n') last--;
        if (is_fence(str_sub(answer, last, answer.len)))
            answer = str_trim(str_sub(answer, eol, last));
    }
    if (answer.len >= 2 && str_find_char(answer, '\n') == STR_NPOS) {
        char q = answer.ptr[0];
        if ((q == '"' || q == '\'' || q == '`') && answer.ptr[answer.len - 1] == q)
            answer = str_trim(str_sub(answer, 1, answer.len - 1));
    }
    // At most one line is added: the blank one after the subject.
    char *out = arena_push(arena, answer.len + 2, 1); // mutate: ignore (only room)
    usize n = 0;
    u32 lines = 0;
    bool blank = false; // mutate: ignore (before the first line it changes nothing)
    while (answer.len) {
        Str line = trim_end(cut(&answer, '\n'));
        if (!line.len) {
            blank = true;
            continue;
        }
        if (lines) out[n++] = '\n';
        if (lines && (blank || lines == 1)) out[n++] = '\n';
        memcpy(out + n, line.ptr, line.len);
        n += line.len;
        lines++;
        blank = false;
    }
    return (Str){out, n};
}

// --- hunks --------------------------------------------------------------------------------

// Two ranges of lines that overlap or meet; an empty one lies between lines.
static bool meet(u32 a, u32 an, u32 b, u32 bn) {
    if (an && bn) return a < b + bn && b < a + an;
    return a <= b + bn && b <= a + an;
}

void git_hunks(Str head, Str index, Str text, GitHunks *out) {
    DiffHunks all = {0}, unstaged = {0};
    diff_lines(head, text, &all);
    diff_lines(index, text, &unstaged);
    for (usize i = 0; i < all.len; i++) {
        DiffHunk h = all.items[i];
        GitHunk g = {h.new_start, h.new_count, h.old_start, h.old_count, true};
        for (usize k = 0; k < unstaged.len; k++)
            if (meet(g.row, g.count, unstaged.items[k].new_start, unstaged.items[k].new_count))
                g.staged = false;
        array_push(out, g);
    }
    array_free(&all);
    array_free(&unstaged);
}

typedef Array(Str) Lines;

// Lines with their newlines.
static void split_lines(Str s, Lines *out) {
    while (s.len) {
        usize n = MIN(str_find_char(s, '\n') + 1, s.len);
        if (str_find_char(s, '\n') == STR_NPOS) n = s.len;
        array_push(out, str_sub(s, 0, n));
        s = str_sub(s, n, s.len);
    }
}

Str git_stage_hunk(Arena *arena, Str head, Str index, Str text, GitHunk hunk, bool stage) {
    // Staging brings lines of the text into the index, unstaging lines of the
    // commit: either way, the parts of a diff that belong to the hunk.
    Str from = stage ? text : head;
    DiffHunks diff = {0};
    diff_lines(index, from, &diff);
    u32 at = stage ? hunk.row : hunk.old_row, count = stage ? hunk.count : hunk.old_count;
    Lines old = {0}, now = {0};
    split_lines(index, &old);
    split_lines(from, &now);
    ByteBuf out = {0};
    usize row = 0;
    for (usize i = 0; i <= diff.len; i++) {
        DiffHunk h = i < diff.len ? diff.items[i] : (DiffHunk){(u32)old.len, 0, 0, 0};
        for (; row < h.old_start && row < old.len; row++)
            array_append(&out, (const u8 *)old.items[row].ptr, old.items[row].len);
        bool take = i < diff.len && meet(at, count, h.new_start, h.new_count);
        const Lines *src = take ? &now : &old;
        u32 a = take ? h.new_start : h.old_start, n = take ? h.new_count : h.old_count;
        for (u32 k = a; i < diff.len && k < a + n && k < src->len; k++) {
            Str l = src->items[k];
            if (out.len && array_last(&out) != '\n') array_push(&out, '\n');
            array_append(&out, (const u8 *)l.ptr, l.len);
        }
        row = h.old_start + h.old_count;
    }
    Str result = str_dup(arena, (Str){(char *)out.items, out.len});
    array_free(&out);
    array_free(&old);
    array_free(&now);
    array_free(&diff);
    return result;
}

// --- log and its graph ----------------------------------------------------------------------

static bool full_hash(Str s) {
    if (s.len != 40 && s.len != 64) return false;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

u32 git_parse_log(Str text, Arena *arena, GitCommit **out) {
    *out = arena_alloc_n(arena, GitCommit, count_lines(text));
    u32 n = 0;
    while (text.len) {
        Str f[6];
        if (!nul_fields(cut(&text, '\n'), f, 6) || !full_hash(f[0])) continue;
        // The time: digits only, and few enough to fit.
        if (!f[3].len || f[3].len > 15) continue;
        i64 time = 0;
        bool digits = true;
        for (usize i = 0; i < f[3].len && digits; i++) {
            digits = f[3].ptr[i] >= '0' && f[3].ptr[i] <= '9';
            time = time * 10 + (f[3].ptr[i] - '0');
        }
        if (!digits) continue;
        // A count too small would write past it into the arena, which ASan does not see.
        u32 words = f[1].len ? 1 : 0; // mutate: ignore, see above
        for (usize i = 0; i < f[1].len; i++) words += f[1].ptr[i] == ' '; // mutate: ignore
        Str *parents = arena_alloc_n(arena, Str, words + 1);              // mutate: ignore
        u32 count = 0;
        bool good = true;
        for (Str rest = f[1]; rest.len && good;) {
            Str p = cut(&rest, ' ');
            good = full_hash(p);
            parents[count++] = p;
        }
        if (!good) continue;
        (*out)[n++] = (GitCommit){.hash = f[0],
                                  .parents = parents,
                                  .parent_count = count,
                                  .author = f[2],
                                  .time = time,
                                  .refs = f[4],
                                  .subject = f[5]};
    }
    return n;
}

u32 git_parse_refs(Str refs, Arena *arena, GitRef **out) {
    // One more than the commas; mutants that count more only allocate more.
    u32 cap = 1;
    for (usize i = 0; i < refs.len; i++) cap += refs.ptr[i] == ','; // mutate: ignore
    *out = arena_alloc_n(arena, GitRef, cap);
    u32 n = 0;
    while (refs.len) {
        Str s = str_trim(cut(&refs, ','));
        GitRef r = {.kind = GIT_REF_OTHER};
        if (str_starts_with(s, S("HEAD ->"))) {
            r.checked_out = true;
            s = str_trim(str_sub(s, 7, s.len));
        }
        if (str_starts_with(s, S("tag: "))) {
            r.kind = GIT_REF_TAG;
            s = str_sub(s, 5, s.len);
            if (str_starts_with(s, S("refs/tags/"))) s = str_sub(s, 10, s.len);
        } else if (str_eq(s, S("HEAD")) && !r.checked_out) {
            r.kind = GIT_REF_HEAD;
        } else if (str_starts_with(s, S("refs/heads/"))) {
            r.kind = GIT_REF_BRANCH;
            s = str_sub(s, 11, s.len);
        } else if (str_starts_with(s, S("refs/remotes/"))) {
            r.kind = GIT_REF_REMOTE;
            s = str_sub(s, 13, s.len);
        }
        if (!s.len) continue;
        r.name = s;
        (*out)[n++] = r;
    }
    return n;
}

static i32 lane_of(const Str *lanes, u32 width, Str hash) {
    for (u32 i = 0; i < width; i++)
        if (lanes[i].len && str_eq(lanes[i], hash)) return (i32)i;
    return -1;
}

// A free lane, the leftmost; -1 when there are already as many as are drawn.
static i32 free_lane(Str *lanes, u32 *width) {
    for (u32 i = 0; i < *width; i++)
        if (!lanes[i].len) return (i32)i;
    if (*width == GIT_GRAPH_MAX_LANES) return -1;
    return (i32)(*width)++;
}

// A line along the row from the node's cell to another, both ends included.
static void join(u8 *cells, u32 from, u32 to, u8 end) {
    if (from == to) return;
    u32 lo = MIN(from, to), hi = MAX(from, to);
    cells[lo] |= GRAPH_RIGHT;
    cells[hi] |= GRAPH_LEFT;
    for (u32 i = lo + 1; i < hi; i++) cells[i] |= GRAPH_LEFT | GRAPH_RIGHT;
    cells[to] |= end;
}

void git_log_graph(const GitCommit *commits, u32 count, Arena *arena, GitGraphRow *out) {
    // What each lane waits for: the hash of a commit further down, or empty.
    Str lanes[GIT_GRAPH_MAX_LANES] = {0};
    u32 width = 0; // mutate: ignore (an empty lane more changes nothing drawn)
    for (u32 r = 0; r < count; r++) {
        const GitCommit *c = &commits[r];
        u8 cells[GIT_GRAPH_MAX_LANES] = {0};
        bool before[GIT_GRAPH_MAX_LANES] = {0};
        for (u32 i = 0; i < width; i++) before[i] = lanes[i].len > 0;
        i32 col = lane_of(lanes, width, c->hash);
        bool awaited = col >= 0;
        if (col < 0) col = free_lane(lanes, &width);
        if (col < 0) {
            // No room: the commit is drawn in the last lane, which goes on as it was.
            col = GIT_GRAPH_MAX_LANES - 1;
        }
        u32 node = (u32)col;
        // Other lanes waiting for this commit end in it.
        // Lane 0, or the node's own, waiting for it is the node: nothing to end there.
        for (u32 i = 0; i < width; i++) { // mutate: ignore, see above
            if (i == node || !lanes[i].len || !str_eq(lanes[i], c->hash))
                continue; // mutate: ignore
            cells[i] |= GRAPH_UP;
            join(cells, node, i, 0); // mutate: ignore (GRAPH_UP is set already)
            lanes[i] = (Str){0};
        }
        cells[node] |=
            GRAPH_NODE | (awaited ? GRAPH_UP : 0) | (c->parent_count > 1 ? GRAPH_MERGE : 0);
        bool took = awaited || !before[node]; // not when there was no room
        if (took) lanes[node] = c->parent_count ? c->parents[0] : (Str){0};
        if (took && c->parent_count) cells[node] |= GRAPH_DOWN;
        // The other parents: a lane already waiting for one, or a new one.
        for (u32 p = 1; p < c->parent_count; p++) {
            i32 k = lane_of(lanes, width, c->parents[p]);
            if (k == (i32)node) continue;
            if (k >= 0) {
                join(cells, node, (u32)k, 0);
                continue;
            }
            k = free_lane(lanes, &width);
            if (k < 0) continue;
            lanes[k] = c->parents[p];
            join(cells, node, (u32)k, GRAPH_DOWN);
        }
        // Lanes that go on past this row, joined from the node or not.
        for (u32 i = 0; i < width; i++)
            if (i != node && before[i] && lanes[i].len && !(cells[i] & GRAPH_UP))
                cells[i] |= GRAPH_UP | GRAPH_DOWN;
        while (width && !lanes[width - 1].len) width--;
        u32 drawn = 0; // mutate: ignore (the node's cell is never empty)
        for (u32 i = 0; i < GIT_GRAPH_MAX_LANES; i++)
            if (cells[i]) drawn = i + 1;
        out[r].column = node;
        out[r].width = drawn;
        out[r].cells = arena_alloc_n(arena, u8, drawn + 1); // mutate: ignore (arena, as above)
        memcpy(out[r].cells, cells, drawn);
    }
}

Str git_graph_text(const GitGraphRow *row, Arena *arena) {
    // Indexed by GRAPH_UP | GRAPH_DOWN | GRAPH_LEFT | GRAPH_RIGHT, in that order of bits: a
    // cell with lines up and left is "╯", one with all four "┼".
    static const char *const k_box[16] = {" ", "│", "│", "│", "─", "╯", "╮", "┤",
                                          "─", "╰", "╭", "├", "─", "┴", "┬", "┼"};
    ByteBuf b = {0};
    for (u32 i = 0; i < row->width; i++) {
        u8 c = row->cells[i];
        const char *s = c & GRAPH_NODE ? (c & GRAPH_MERGE ? "◎" : "●") : k_box[c & 15];
        array_append(&b, (const u8 *)s, strlen(s));
        const char *gap = (c & GRAPH_RIGHT) ? "─" : " ";
        if (i + 1 < row->width) array_append(&b, (const u8 *)gap, strlen(gap));
    }
    Str s = str_dup(arena, (Str){(char *)b.items, b.len});
    array_free(&b);
    return s;
}

// --- staging lines --------------------------------------------------------------------------

Str git_stage_lines(Arena *arena, Str index, Str text, u32 first, u32 last) {
    DiffHunks diff = {0};
    diff_lines(index, text, &diff);
    Lines old = {0}, now = {0};
    split_lines(index, &old);
    split_lines(text, &now);
    ByteBuf out = {0};
    usize row = 0;
    for (usize i = 0; i <= diff.len; i++) {
        // After the last change, the rest of the index; only old_start is read.
        DiffHunk h =
            i < diff.len ? diff.items[i] : (DiffHunk){(u32)old.len, 0, 0, 0}; // mutate: ignore
        for (; row < h.old_start && row < old.len; row++) { // mutate: ignore (a guard)
            if (out.len && array_last(&out) != '\n') array_push(&out, '\n');
            array_append(&out, (const u8 *)old.items[row].ptr, old.items[row].len);
        }
        if (i == diff.len) break;
        row = h.old_start + h.old_count;
        // The removed lines beyond the text's go with the change's last line, or with the line
        // that follows a removal, where its mark is.
        u32 end = h.new_count ? h.new_start + h.new_count - 1 : h.new_start;
        bool tail = first <= end && end <= last;
        // One turn more finds neither line, and is skipped.
        for (u32 k = 0; k < MAX(h.old_count, h.new_count); k++) { // mutate: ignore
            u32 at = h.new_start + k;
            bool chosen = k < h.new_count && at >= first && at <= last; // mutate: ignore
            Str l;
            // The diff's rows are inside both texts: the bounds below only guard against it.
            if (chosen)
                l = at < now.len ? now.items[at] : S(""); // mutate: ignore
            else if (k < h.old_count && (k < h.new_count || !tail))
                l = h.old_start + k < old.len ? old.items[h.old_start + k]
                                              : S(""); // mutate: ignore
            else
                continue;
            if (out.len && array_last(&out) != '\n') array_push(&out, '\n');
            array_append(&out, (const u8 *)l.ptr, l.len);
        }
    }
    // The lines compare without the newline at the end of the file: it goes with the last line,
    // and with the place after it, where a removal at the end is marked.
    if (now.len && first <= now.len && now.len - 1 <= last && last >= first && out.len) {
        bool want = text.ptr[text.len - 1] == '\n', has = array_last(&out) == '\n';
        if (want && !has) array_push(&out, '\n');
        if (!want && has) out.len--;
    }
    Str result = str_dup(arena, (Str){(char *)out.items, out.len});
    array_free(&out);
    array_free(&old);
    array_free(&now);
    array_free(&diff);
    return result;
}

// The row of the old text that a row of the new one came from. Inside a change the n-th new
// line is the n-th old one; a line with none before it is the row after the old ones when
// `up`, and the last of them (which may be the row before the change, or -1) otherwise.
static i64 row_before(const DiffHunks *diff, u32 row, bool up) {
    i64 shift = 0; // new rows minus old rows, before `row`
    for (usize i = 0; i < diff->len; i++) {
        DiffHunk h = diff->items[i];
        if (row < h.new_start) break;
        if (row < h.new_start + h.new_count) {
            u32 k = row - h.new_start;
            if (k < h.old_count) return (i64)h.old_start + k;
            return (i64)h.old_start + h.old_count - (up ? 0 : 1);
        }
        shift += (i64)h.new_count - (i64)h.old_count;
    }
    return (i64)row - shift;
}

Str git_unstage_lines(Arena *arena, Str head, Str index, Str text, u32 first, u32 last) {
    DiffHunks diff = {0};
    diff_lines(index, text, &diff);
    i64 from = row_before(&diff, first, true), to = row_before(&diff, last, false);
    array_free(&diff); // mutate: ignore (a leak, which no test on macOS sees)
    if (last < first || to < from) return index; // mutate: ignore (else the index is remade)
    // The commit's text, with what the index changed before those rows and after them.
    Str before = from > 0 ? git_stage_lines(arena, head, index, 0, (u32)from - 1) : head;
    // Past the index's last line there is nothing more to keep: the newline at its end goes
    // with that line.
    i64 lines = index.len && index.ptr[index.len - 1] != '\n';
    for (usize i = 0; i < index.len; i++) lines += index.ptr[i] == '\n';
    if (to + 1 >= lines) return before;
    return git_stage_lines(arena, before, index, (u32)to + 1, UINT32_MAX);
}
