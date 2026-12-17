// What git and a model say, on arbitrary bytes: the parsers of status, blame, branches,
// stashes, a log and its graph, name-status, numstat, a stored review, a guide, the conflict
// markers of a merge, the todo list of a rebase and a worktree's HEAD never read past their
// input, and what they return stays inside it; a store that loads writes out to one that loads
// again the same, and so does a todo list, whatever is moved in it.
#include "base/arena.h"
#include "base/array.h"
#include "workspace/conflict.h"
#include "workspace/git.h"
#include "workspace/rebase.h"
#include "workspace/review.h"
#include "workspace/worktree.h"

#include <string.h>

static bool inside(Str whole, Str part) {
    return !part.len || (part.ptr >= whole.ptr && part.ptr + part.len <= whole.ptr + whole.len);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (!size) return 0;
    Arena *a = arena_new(0);
    Str in = {(const char *)data + 1, size - 1};
    switch (data[0] % 10) {
    case 0: {
        GitStatus s;
        git_parse_status(in, a, &s);
        for (u32 i = 0; i < s.count; i++) {
            ASSERT(s.files[i].path.len && inside(in, s.files[i].path));
            ASSERT(inside(in, s.files[i].from));
        }
        break;
    }
    case 1: {
        GitBlameLine *lines;
        u32 n = git_parse_blame(in, a, &lines);
        for (u32 i = 0; i < n; i++) ASSERT(inside(in, lines[i].author));
        break;
    }
    case 2: {
        ReviewFile *files;
        u32 n = review_parse_name_status(in, a, &files);
        for (u32 i = 0; i < n; i++) {
            ASSERT(files[i].path.len && files[i].status >= 'A' && files[i].status <= 'Z');
            ASSERT((files[i].status == 'R' || files[i].status == 'C') == (files[i].from.len > 0));
        }
        // The same bytes as numstat, over what was parsed.
        review_apply_numstat(in, files, n);
        break;
    }
    case 3: {
        ReviewStore s, t;
        review_store_init(&s);
        review_store_init(&t);
        if (review_store_load(&s, in)) {
            ByteBuf out = {0};
            review_store_write(&s, &out);
            ASSERT(review_store_load(&t, (Str){(const char *)out.items, out.len}));
            ASSERT(t.reviewed.len == s.reviewed.len && t.comments.len == s.comments.len);
            ASSERT(t.guide.step_count == s.guide.step_count);
            for (usize i = 0; i < s.comments.len; i++) {
                ASSERT(str_eq(s.comments.items[i].text, t.comments.items[i].text));
                ASSERT(s.comments.items[i].first <= s.comments.items[i].last);
            }
            array_free(&out);
        } else {
            ASSERT(!s.reviewed.len && !s.comments.len && !s.guide.step_count);
        }
        review_store_free(&s);
        review_store_free(&t);
        break;
    }
    case 4: {
        ReviewGuideHunk h[5];
        for (u32 i = 0; i < 5; i++) {
            h[i] = (ReviewGuideHunk){.path = i < 3 ? S("src/a.c") : S("b.c"), .new_start = i};
            review_hunk_key(h[i].path, S(""), (Str){(const char *)&i, sizeof i}, h[i].key);
        }
        ReviewGuide g;
        Str error;
        if (review_parse_guide(in, h, 5, a, &g, &error)) {
            // Every change is in exactly one step.
            u32 seen[5] = {0};
            for (u32 s = 0; s < g.step_count; s++) {
                ASSERT(g.steps[s].title.len && g.steps[s].hunk_count);
                for (u32 k = 0; k < g.steps[s].hunk_count; k++)
                    for (u32 i = 0; i < 5; i++)
                        seen[i] += !memcmp(g.steps[s].hunks[k], h[i].key, 33);
            }
            for (u32 i = 0; i < 5; i++) ASSERT(seen[i] == 1);
        }
        break;
    }
    case 5: {
        GitBranch *b;
        u32 n = git_parse_branches(in, a, &b);
        for (u32 i = 0; i < n; i++) {
            ASSERT(b[i].name.len && inside(in, b[i].name) && inside(in, b[i].subject));
            ASSERT(!memchr(b[i].subject.ptr ? b[i].subject.ptr : "", '\n', b[i].subject.len));
        }
        GitStash *s;
        n = git_parse_stashes(in, a, &s);
        for (u32 i = 0; i < n; i++)
            ASSERT(str_starts_with(s[i].name, S("stash@{")) && inside(in, s[i].subject));
        // A log, and its graph: every row has its node inside the lanes drawn.
        GitCommit *c;
        n = git_parse_log(in, a, &c);
        GitGraphRow *rows = arena_alloc_n(a, GitGraphRow, n + 1);
        git_log_graph(c, n, a, rows);
        for (u32 i = 0; i < n; i++) {
            ASSERT((c[i].hash.len == 40 || c[i].hash.len == 64) && inside(in, c[i].subject));
            for (u32 k = 0; k < c[i].parent_count; k++) ASSERT(inside(in, c[i].parents[k]));
            ASSERT(rows[i].column < rows[i].width && rows[i].width <= GIT_GRAPH_MAX_LANES);
            ASSERT(rows[i].cells[rows[i].column] & GRAPH_NODE);
            git_graph_text(&rows[i], a);
            GitRef *refs;
            u32 m = git_parse_refs(c[i].refs, a, &refs);
            for (u32 k = 0; k < m; k++) ASSERT(refs[k].name.len && inside(in, refs[k].name));
        }
        break;
    }
    case 6: {
        ConflictRegions r = {0};
        conflict_parse(in, &r);
        u32 end = 0;
        for (usize i = 0; i < r.len; i++) {
            const ConflictRegion *c = &r.items[i];
            ASSERT(c->whole.start >= end && c->whole.end <= in.len);
            ASSERT(c->ours.start <= c->ours.end && c->theirs.start <= c->theirs.end);
            ASSERT(c->ours.end <= c->theirs.start && c->theirs.end < c->whole.end);
            ASSERT(c->theirs_label.end <= c->whole.end && c->ours_label.end <= c->ours.start);
            for (int k = 0; k < 4; k++) {
                Str with = conflict_resolve(in, c, (ConflictChoice)k, a);
                ASSERT(with.len < c->whole.end - c->whole.start);
            }
            ASSERT(conflict_index_at(r.items, (u32)r.len, c->whole.start) == (i32)i);
            end = c->whole.end;
        }
        array_free(&r);
        break;
    }
    case 7: {
        RebaseTodo todo = {0}, again = {0};
        bool read = rebase_parse(in, &todo);
        ASSERT(read || !todo.len);
        for (usize i = 0; i < todo.len; i++) {
            const RebaseEntry *e = &todo.items[i];
            ASSERT(e->text.len + e->hash.len && inside(in, e->text) && inside(in, e->hash));
            ASSERT(inside(in, e->subject) && (e->action == REBASE_OTHER) == !e->hash.len);
        }
        // The first bytes of the todo are also what is done to it.
        for (usize i = 0; i + 2 < in.len && i < 24 && todo.len; i += 3) {
            u32 from = (u8)in.ptr[i] % todo.len, to = (u8)in.ptr[i + 1] % todo.len;
            bool commit = todo.items[from].action != REBASE_OTHER;
            ASSERT(rebase_move(&todo, from, to) == commit);
            RebaseAction action = (RebaseAction)((u8)in.ptr[i + 2] % 6);
            ASSERT(rebase_set_action(&todo, commit ? to : from, action) == commit);
        }
        u32 index = 0;
        RebaseProblem problem = rebase_validate(&todo, &index);
        ASSERT(problem == REBASE_NOTHING_TO_DO || index < todo.len);
        ASSERT((problem == REBASE_OK) == !rebase_problem_text(problem).len);
        Str text = rebase_serialize(&todo, a);
        ASSERT(rebase_parse(text, &again) && again.len == todo.len);
        for (usize i = 0; i < todo.len; i++) {
            ASSERT(again.items[i].action == todo.items[i].action);
            ASSERT(str_eq(again.items[i].hash, todo.items[i].hash));
            ASSERT(str_eq(again.items[i].subject, todo.items[i].subject));
            ASSERT(str_eq(again.items[i].text, todo.items[i].text));
        }
        array_free(&todo);
        array_free(&again);
        break;
    }
    case 8: {
        ReviewBase b;
        if (review_base_parse(in, &b)) {
            char spec[512];
            review_base_spec(&b, spec, sizeof spec);
            ReviewBase again;
            ASSERT(review_base_parse(str_from_cstr(spec), &again));
            ASSERT(again.kind == b.kind && !strcmp(again.a, b.a) && !strcmp(again.b, b.b));
            ASSERT(b.a[0] != '-' && (!b.b[0] || b.b[0] != '-'));
        }
        break;
    }
    default: {
        // What a HEAD file names is a branch git takes, or the start of a commit.
        Str branch = S("");
        if (worktree_head_branch(in, &branch)) {
            ASSERT(inside(in, branch) && branch.len);
            ASSERT(worktree_branch_valid(branch) || branch.len == 7);
        } else {
            ASSERT(!branch.len);
        }
        break;
    }
    }
    arena_free(a);
    return 0;
}
