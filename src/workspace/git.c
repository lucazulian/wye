#include "workspace/git.h"

#include "platform/os.h"
#include "platform/process.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

GitResult git_run(Arena *arena, const char *dir, const char *const *args) {
    u32 n = 0;
    while (args[n]) n++;
    const char **argv = arena_alloc_n(arena, const char *, n + 6);
    argv[0] = "git";
    argv[1] = "-c";
    argv[2] = "core.fsmonitor=false";
    argv[3] = "--no-optional-locks";
    argv[4] = "--literal-pathspecs"; // "[id].tsx" is a name, not a pattern
    memcpy(argv + 5, args, n * sizeof *args);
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

// --- status -----------------------------------------------------------------------------

// Cuts the next piece, up to a separator.
static Str cut(Str *s, char sep) {
    usize n = MIN(str_find_char(*s, sep), s->len);
    Str piece = str_sub(*s, 0, n);
    *s = str_sub(*s, n + 1, s->len);
    return piece;
}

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
