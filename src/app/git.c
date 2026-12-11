// Git in the editor: what changed beside the line numbers, staging by hunk,
// who wrote a line, the panel to commit from, branches, and the diff view.
#include "app/app.h"

#include "base/utf8.h"
#include "platform/os.h"
#include "workspace/git.h"
#include "workspace/tasks.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_DIFF_BYTES MB(4)
#define DIFF_CONTEXT 3
#define BLAME_REST_NS 400000000ull // the cursor rests this long before a note appears

// The last commit's and the index's text of a document, and how it differs.
struct GitDoc {
    Arena *arena;
    Str head, index;
    bool in_head, loaded, loading, again;
    bool index_crlf, index_bom, index_odd; // how the index has it; odd: not valid UTF-8
    GitHunks hunks;
    usize edits;      // the text the hunks are for
    usize seen_edits; // and the last text seen
    u64 edited_ns;
    bool comparing;
    u64 base; // counts the times head and index were read
    // Who wrote each line of the committed text.
    Arena *blame_arena;
    GitBlameLine *blame;
    u32 blame_count;
    bool blame_loading, blame_loaded;
};

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

static void refresh(App *app);

// Path of a document inside the repository; empty when it is not in it.
static Str repo_path(const App *app, const OpenDoc *od) {
    Str top = str_from_cstr(app->git.top), path = str_from_cstr(od->path ? od->path : "");
    if (!app->git.repo || !str_starts_with(path, top) || path.len <= top.len ||
        path.ptr[top.len] != '/')
        return S("");
    return str_sub(path, top.len + 1, path.len);
}

static Str first_line(Str s) {
    return str_sub(s, 0, MIN(str_find_char(s, '\n'), s.len));
}

// --- jobs -------------------------------------------------------------------------------

typedef struct GitJob {
    App *app;
    Arena *arena;
    char *dir;
    const char *done; // said when all went well; NULL for nothing
    const char *commands[6][16];
    u32 count;
    char *remove; // a file that was only needed for this
    GitResult result;
    void (*after)(App *app, struct GitJob *job);
    char *path; // what it is about: a document's absolute path
    Str rel;
    Str expected; // what the index has to hold for a change to fit
} GitJob;

static GitJob *job_new(App *app) {
    GitJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->arena = arena_new(0);
    j->dir = str_cstr(j->arena, str_from_cstr(app->git.repo ? app->git.top : app->root));
    return j;
}

static void job_free(GitJob *j) {
    if (j->arena) arena_free(j->arena);
    free(j->path);
    free(j);
}

static void command_done(void *arg) {
    GitJob *j = arg;
    App *app = j->app;
    app->git.busy = false;
    if (j->result.code != 0) {
        Str why = j->result.err.len ? j->result.err : str_trim(j->result.out);
        why = first_line(why);
        app_set_status(app, "git: %.*s", (int)MIN(why.len, 220), why.ptr);
    } else if (j->done) {
        app_set_status(app, "%s", j->done);
    }
    if (j->after && j->result.code == 0 && !app->git.closing) j->after(app, j);
    app->git.bases_stale = true;
    refresh(app);
    job_free(j);
}

static void command_work(void *arg) {
    GitJob *j = arg;
    for (u32 i = 0; i < j->count; i++) {
        j->result = git_run(j->arena, j->dir, j->commands[i]);
        if (j->result.code != 0) break;
    }
    if (j->remove) os_remove_file(j->remove);
    pool_post_main(j->app->pool, command_done, j);
}

// Commands that change the repository run one after the other.
static bool run(GitJob *j) {
    if (j->app->git.busy) {
        app_set_status(j->app, "git is still busy");
        if (j->remove) os_remove_file(j->remove); // written for a command that will not run
        job_free(j);
        return false;
    }
    j->app->git.busy = true;
    pool_submit_named(j->app->pool, "Git", command_work, j);
    return true;
}

static void add(GitJob *j, const char *a, const char *b, const char *c, const char *d,
                const char *e) {
    const char **cmd = j->commands[j->count++];
    const char *words[] = {a, b, c, d, e};
    for (int i = 0; i < 5 && words[i]; i++) cmd[i] = words[i];
}

// --- status -----------------------------------------------------------------------------

typedef struct StatusJob {
    App *app;
    char root[4096], top[4096], git_dir[4096];
    Arena *arena;
    GitStatus status;
    bool repo;
} StatusJob;

static void load_base(App *app, OpenDoc *od);

// Changes when the commit, the branch or the index do.
static i64 git_stamp(const App *app) {
    static const char *const files[] = {"HEAD", "index", "logs/HEAD"};
    i64 sum = 0;
    for (usize i = 0; i < ARRAY_LEN(files); i++) {
        char path[4200];
        snprintf(path, sizeof path, "%s/%s", app->git.git_dir, files[i]);
        FileInfo info = os_file_info(path);
        sum = (i64)((u64)sum * 31 + (u64)info.mtime_ns + info.size);
    }
    return sum;
}

static void status_done(void *arg) {
    StatusJob *j = arg;
    App *app = j->app;
    Git *g = &app->git;
    g->refreshing = false;
    g->checked = true;
    g->repo = j->repo;
    snprintf(g->top, sizeof g->top, "%s", j->top);
    snprintf(g->git_dir, sizeof g->git_dir, "%s", j->git_dir);
    // The documents are compared again only when the commit or the index moved.
    i64 stamp = git_stamp(app);
    bool moved = g->bases_stale || stamp != g->stamp;
    g->stamp = stamp;
    g->bases_stale = false;
    if (g->arena) arena_free(g->arena);
    g->arena = j->arena;
    g->status = j->status;
    if (g->selected >= g->status.count) g->selected = g->status.count ? g->status.count - 1 : 0;
    g->generation++;
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i]->git && (moved || !app->docs.items[i]->git->loaded))
            load_base(app, app->docs.items[i]);
    app->dirty = true;
    free(j);
    if (g->refresh_again) refresh(app);
}

static void status_work(void *arg) {
    StatusJob *j = arg;
    u64 started = tel_now();
    j->arena = arena_new(0);
    GitResult top =
        git_run(j->arena, j->root, (const char *[]){"rev-parse", "--show-toplevel", NULL});
    Str path = first_line(top.out);
    j->repo = top.code == 0 && path.len && path.len < sizeof j->top;
    if (j->repo) {
        memcpy(j->top, path.ptr, path.len);
        GitResult dir =
            git_run(j->arena, j->root, (const char *[]){"rev-parse", "--absolute-git-dir", NULL});
        snprintf(j->git_dir, sizeof j->git_dir, "%.*s", STR_ARG(first_line(dir.out)));
        GitResult r = git_run(j->arena, j->top,
                              (const char *[]){"status", "--porcelain=v2", "--branch", "-z",
                                               "--untracked-files=all", NULL});
        if (r.code == 0) git_parse_status(r.out, j->arena, &j->status);
        tel_record_since(TEL_GIT, "status", started);
        tel_gauge(TEL_GIT, "changed files", j->status.count);
    }
    pool_post_main(j->app->pool, status_done, j);
}

static void refresh(App *app) {
    Git *g = &app->git;
    if (app->no_project || g->closing) return;
    g->refresh_again = g->refreshing;
    if (g->refreshing) return;
    g->refreshing = true;
    StatusJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    snprintf(j->root, sizeof j->root, "%s", app->root);
    pool_submit_named(app->pool, "Git", status_work, j);
}

void git_refresh(App *app) {
    app->git.refresh_due_ns = app->now_ns + 150000000ull; // a burst of changes counts once
}

// --- what changed in a document -----------------------------------------------------------

typedef struct BaseJob {
    GitJob *j;
    Str head, index;
    bool in_head, crlf, bom, odd;
} BaseJob;

static void base_done(App *app, BaseJob *b) {
    GitJob *j = b->j;
    Str head = b->head, index = b->index;
    bool in_head = b->in_head;
    OpenDoc *od = app_find_doc(app, j->path);
    if (!od || !od->git) return;
    GitDoc *d = od->git;
    bool new_commit = !str_eq(head, d->head) || in_head != d->in_head;
    if (d->arena) arena_free(d->arena);
    d->arena = j->arena;
    j->arena = NULL;
    d->head = head;
    d->index = index;
    d->in_head = in_head;
    d->index_crlf = b->crlf;
    d->index_bom = b->bom;
    d->index_odd = b->odd;
    static u64 reads; // a document opened again must not take an old answer
    d->base = ++reads;
    d->loaded = true;
    d->loading = false;
    d->edits = (usize)-1;
    if (new_commit) {
        d->blame_loaded = false;
        app->git.blame_anew = true;
    }
    if (d->again) {
        d->again = false;
        load_base(app, od);
    }
    app->dirty = true;
}

static void base_posted(void *arg) {
    BaseJob *b = arg;
    base_done(b->j->app, b);
    job_free(b->j);
    free(b);
}

static Str readable(Arena *arena, Str s) {
    if (str_starts_with(s, S("\xEF\xBB\xBF"))) s = str_sub(s, 3, s.len);
    if (!utf8_valid(s)) s = utf8_sanitize(arena, s);
    return text_normalize_newlines(arena, s);
}

static void base_work(void *arg) {
    BaseJob *b = arg;
    Arena *a = b->j->arena;
    const char *head = str_cstr(a, str_fmt(a, "HEAD:%.*s", STR_ARG(b->j->rel)));
    const char *index = str_cstr(a, str_fmt(a, ":%.*s", STR_ARG(b->j->rel)));
    GitResult h = git_run(a, b->j->dir, (const char *[]){"cat-file", "blob", head, NULL});
    GitResult i = git_run(a, b->j->dir, (const char *[]){"cat-file", "blob", index, NULL});
    b->in_head = h.code == 0;
    b->bom = str_starts_with(i.out, S("\xEF\xBB\xBF"));
    b->crlf = text_detect_line_ending(i.out) == LINE_ENDING_CRLF;
    b->odd = !utf8_valid(i.out);
    b->head = h.code == 0 ? readable(a, h.out) : S("");
    b->index = i.code == 0 ? readable(a, i.out) : S("");
    pool_post_main(b->j->app->pool, base_posted, b);
}

static void load_base(App *app, OpenDoc *od) {
    Str rel = repo_path(app, od);
    GitDoc *d = od->git;
    if (app->git.closing) return;
    if (d->loading) {
        d->again = true;
        return;
    }
    if (!rel.len) {
        d->loaded = false;
        array_clear(&d->hunks);
        return;
    }
    d->loading = true;
    BaseJob *b = calloc(1, sizeof *b);
    ASSERT(b);
    b->j = job_new(app);
    b->j->path = strdup(od->path);
    b->j->rel = str_dup(b->j->arena, rel);
    pool_submit_named(app->pool, "Git", base_work, b);
}

static void watch_doc(App *app, OpenDoc *od) {
    if (od->git || !od->path || od->title || preview_is_image(od->path)) return;
    od->git = calloc(1, sizeof *od->git);
    ASSERT(od->git);
    od->git->edits = (usize)-1;
    load_base(app, od);
}

void git_doc_free(OpenDoc *od) {
    GitDoc *d = od->git;
    if (!d) return;
    if (d->arena) arena_free(d->arena);
    if (d->blame_arena) arena_free(d->blame_arena);
    array_free(&d->hunks);
    free(d);
    od->git = NULL;
}

// Comparing a big file takes longer than a frame: it happens on the pool.
typedef struct HunksJob {
    GitJob *j;
    Str head, index;
    Rope text;
    usize edits;
    u64 base;
    GitHunks hunks;
} HunksJob;

static void hunks_posted(void *arg) {
    HunksJob *h = arg;
    App *app = h->j->app;
    OpenDoc *od = app_find_doc(app, h->j->path);
    GitDoc *d = od ? od->git : NULL;
    if (d) d->comparing = false;
    if (d && d->loaded && d->base == h->base && buf_text_edit_count(od->doc->buf) == h->edits) {
        array_free(&d->hunks);
        d->hunks = h->hunks;
        d->edits = h->edits;
        app->dirty = true;
    } else {
        array_free(&h->hunks);
    }
    rope_free(&h->text);
    job_free(h->j);
    free(h);
}

static void hunks_work(void *arg) {
    HunksJob *h = arg;
    git_hunks(h->head, h->index, rope_to_str(&h->text, h->j->arena), &h->hunks);
    pool_post_main(h->j->app->pool, hunks_posted, h);
}

static void update_hunks(App *app, OpenDoc *od, bool now) {
    GitDoc *d = od->git;
    usize edits = buf_text_edit_count(od->doc->buf);
    if (!d->loaded || d->edits == edits) return;
    if (d->seen_edits != edits) {
        d->seen_edits = edits;
        d->edited_ns = app->now_ns;
    }
    u32 len = buf_len(od->doc->buf);
    if (!now && len > KB(64) && len <= MAX_DIFF_BYTES && (d->in_head || d->index.len)) {
        // Big files wait for a pause in typing.
        if (d->comparing || (d->edits != (usize)-1 && app->now_ns - d->edited_ns < 200000000ull))
            return;
        d->comparing = true;
        HunksJob *h = calloc(1, sizeof *h);
        ASSERT(h);
        h->j = job_new(app);
        h->j->path = strdup(od->path);
        h->head = str_dup(h->j->arena, d->head);
        h->index = str_dup(h->j->arena, d->index);
        h->text = rope_clone(buf_text(od->doc->buf));
        h->edits = edits;
        h->base = d->base;
        pool_submit_named(app->pool, "Git", hunks_work, h);
        return;
    }
    // Files git does not know yet have nothing to compare with.
    array_clear(&d->hunks);
    d->edits = edits;
    if (buf_len(od->doc->buf) > MAX_DIFF_BYTES || (!d->in_head && !d->index.len)) return;
    ArenaMark scratch = scratch_begin(NULL);
    git_hunks(d->head, d->index, rope_to_str(buf_text(od->doc->buf), scratch.arena), &d->hunks);
    scratch_end(scratch);
    app->dirty = true;
}

const GitHunk *git_hunks_of(const OpenDoc *od, usize *count) {
    const GitDoc *d = od ? od->git : NULL;
    *count = d ? d->hunks.len : 0;
    return d ? d->hunks.items : NULL;
}

GitMark git_mark_at(const OpenDoc *od, u32 row) {
    const GitDoc *d = od ? od->git : NULL;
    GitMark m = {0};
    for (usize i = 0; d && i < d->hunks.len; i++) {
        GitHunk h = d->hunks.items[i];
        if (h.row > row) break;
        if (h.count ? row < h.row + h.count : row == h.row)
            m = (GitMark){h.count == 0  ? GIT_REMOVED
                          : h.old_count ? GIT_CHANGED
                                        : GIT_ADDED,
                          h.staged};
    }
    return m;
}

// The byte where a line starts, counting from the one at `from`.
static usize skip_lines(Str s, usize from, u32 lines) {
    for (; lines && from < s.len; lines--) {
        usize n = str_find_char(str_sub(s, from, s.len), '\n');
        from = n >= s.len - from ? s.len : from + n + 1;
    }
    return from;
}

bool git_peek(const OpenDoc *od, u32 row, GitPeek *out) {
    const GitDoc *d = od ? od->git : NULL;
    if (!d || !d->loaded) return false;
    *out = (GitPeek){.waiting = d->edits != buf_text_edit_count(od->doc->buf)};
    for (usize i = 0; i < d->hunks.len; i++) {
        GitHunk h = d->hunks.items[i];
        if (row < h.row || row >= h.row + MAX(h.count, 1)) continue;
        out->hunk = h;
        usize start = skip_lines(d->head, 0, h.old_row);
        out->old = str_sub(d->head, start, skip_lines(d->head, start, h.old_count));
        return true;
    }
    return out->waiting;
}

// Opens the change that holds a row, or closes it when it is the open one.
static bool peek_toggle(Tab *t, u32 row) {
    EditorView *view = &t->view;
    const Buffer *buf = t->od->doc->buf;
    GitPeek p;
    if (!git_peek(t->od, row, &p) || p.waiting) return false;
    u32 at = rope_line_start(buf_text(buf), p.hunk.row);
    bool same = view->peek && buf_anchor_offset(buf, view->peek_at) == at;
    view->peek = view->peek_reveal = !same;
    view->peek_at = buf_anchor_at(buf, at, BIAS_LEFT);
    return true;
}

bool git_peek_click(App *app, Tab *t, f32 x, f32 y) {
    EditorView *view = &t->view;
    if (t->od->multi || !t->od->git || !rect_contains(view->area, x, y)) return false;
    const Buffer *buf = t->od->doc->buf;
    bool in_gap;
    f64 at = (f64)(y - view->area.y) + view->scroll_y;
    u32 drow = eview_row_at(view, at, &in_gap);
    if (in_gap) {
        for (int i = 0; i < 3; i++) {
            if (!rect_contains(view->peek_buttons[i], x, y)) continue;
            GitPeek p;
            u32 start = buf_anchor_offset(buf, view->peek_at);
            u32 row = rope_offset_to_point(buf_text(buf), start).row;
            if (i == 2) {
                view->peek = false;
            } else if (git_peek(t->od, row, &p) && !p.waiting) {
                editor_set_cursor(t->ed, start);
                app_run_action(app, i == 1          ? "git-revert-hunk"
                                    : p.hunk.staged ? "git-unstage-hunk"
                                                    : "git-stage-hunk");
            }
        }
        app->dirty = true;
        return true;
    }
    if (x > view->area.x + px(app, 14)) return false;
    u32 offset = dmap_point_to_offset(editor_display(t->ed), (DisplayPoint){drow, 0});
    u32 row = rope_offset_to_point(buf_text(buf), offset).row;
    // Where lines were removed the mark is between two rows.
    if (git_mark_at(t->od, row).kind == GIT_SAME) {
        if (at - eview_row_y(view, drow) < view->line_h * 0.6 ||
            git_mark_at(t->od, row + 1).kind != GIT_REMOVED)
            return false;
        row++;
    }
    app->dirty = true;
    return peek_toggle(t, row);
}

// The hunk at the cursor, in the document the cursor is really in.
static GitHunk *hunk_at_cursor(App *app, OpenDoc **out) {
    Tab *t = app_text_tab(app);
    u32 at;
    OpenDoc *od = t ? multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at) : NULL;
    if (!od || !od->git) return NULL;
    update_hunks(app, od, true);
    u32 row = rope_offset_to_point(buf_text(od->doc->buf), at).row;
    *out = od;
    for (usize i = 0; i < od->git->hunks.len; i++) {
        GitHunk *h = &od->git->hunks.items[i];
        if (row >= h->row && row < h->row + MAX(h->count, 1)) return h;
    }
    return NULL;
}

bool git_hunk_here(App *app) {
    OpenDoc *od;
    return hunk_at_cursor(app, &od) != NULL;
}

static void stage_work(void *arg) {
    GitJob *j = arg;
    Arena *a = j->arena;
    // Keep the file's mode; write the new content; point the index at it.
    const char *rel = str_cstr(a, j->rel);
    GitResult ls = git_run(a, j->dir, (const char *[]){"ls-files", "-s", "--", rel, NULL});
    // Content that git encrypts or keeps elsewhere must go through its filter.
    GitResult attr =
        git_run(a, j->dir, (const char *[]){"check-attr", "-z", "filter", "--", rel, NULL});
    const char *entry = str_cstr(a, str_fmt(a, ":%s", rel));
    GitResult now = git_run(a, j->dir, (const char *[]){"cat-file", "blob", entry, NULL});
    const char *why = NULL;
    if (attr.code != 0 || !str_ends_with(attr.out, S("filter\0unspecified\0")))
        why = "this file has a git filter: stage it whole, from the panel";
    else if (!str_eq(readable(a, now.code == 0 ? now.out : S("")), j->expected))
        why = "the index changed meanwhile: try again";
    if (why) {
        j->result = (GitResult){.code = 1, .err = str_from_cstr(why)};
        os_remove_file(j->remove);
        pool_post_main(j->app->pool, command_done, j);
        return;
    }
    Str mode = ls.out.len > 6 ? str_sub(ls.out, 0, 6) : S("100644");
    j->result =
        git_run(a, j->dir, (const char *[]){"hash-object", "-w", "--no-filters", j->remove, NULL});
    if (j->result.code == 0) {
        Str info = str_fmt(a, "%.*s,%.*s,%s", STR_ARG(mode), STR_ARG(str_trim(j->result.out)), rel);
        j->result = git_run(
            a, j->dir,
            (const char *[]){"update-index", "--add", "--cacheinfo", str_cstr(a, info), NULL});
    }
    os_remove_file(j->remove);
    pool_post_main(j->app->pool, command_done, j);
}

static void stage_text(App *app, OpenDoc *od, GitJob *j, Str next, const char *done);

static void stage_hunk(App *app, bool stage) {
    OpenDoc *od = NULL;
    GitHunk *h = hunk_at_cursor(app, &od);
    if (!h) {
        app_set_status(app, "no change here");
        return;
    }
    if (od->doc->lossy || od->git->index_odd) {
        app_set_status(app, "this file is not UTF-8: stage it whole, from the panel");
        return;
    }
    GitJob *j = job_new(app);
    GitDoc *d = od->git;
    Str text = rope_to_str(buf_text(od->doc->buf), j->arena);
    stage_text(app, od, j, git_stage_hunk(j->arena, d->head, d->index, text, *h, stage),
               stage ? "staged" : "unstaged");
}

// The changed lines of the selection, the cursor's line when nothing is selected.
static void stage_lines(App *app) {
    Tab *t = app_text_tab(app);
    if (!t) return;
    SelRange sel = editor_primary(t->ed);
    u32 from, to;
    OpenDoc *od = multi_source_at(app, t, sel.start, &from);
    // A selection that ends at the start of a line does not hold that line.
    u32 end = sel.end > sel.start ? sel.end - 1 : sel.end;
    OpenDoc *last = multi_source_at(app, t, end, &to);
    if (!od || od != last || !od->git || !od->git->loaded) {
        app_set_status(app, "no change here");
        return;
    }
    if (od->doc->lossy || od->git->index_odd) {
        app_set_status(app, "this file is not UTF-8: stage it whole, from the panel");
        return;
    }
    const Rope *rope = buf_text(od->doc->buf);
    u32 first = rope_offset_to_point(rope, from).row, upto = rope_offset_to_point(rope, to).row;
    GitJob *j = job_new(app);
    GitDoc *d = od->git;
    Str text = rope_to_str(rope, j->arena);
    Str next = git_stage_lines(j->arena, d->index, text, first, MAX(first, upto));
    if (str_eq(next, d->index)) {
        app_set_status(app, "no unstaged change in the selected lines");
        job_free(j);
        return;
    }
    u32 lines = MAX(first, upto) - first + 1;
    stage_text(app, od, j, next, lines == 1 ? "staged the line" : "staged the lines");
}

// Gives git the new content of a file's index entry.
static void stage_text(App *app, OpenDoc *od, GitJob *j, Str next, const char *done) {
    GitDoc *d = od->git;
    // With the line endings and the byte order mark the index has.
    ByteBuf out = {0};
    j->expected = str_dup(j->arena, d->index);
    bool is_new = !d->index.len;
    if (is_new ? od->doc->has_bom : d->index_bom) array_append(&out, (const u8 *)"\xEF\xBB\xBF", 3);
    for (usize i = 0; i < next.len; i++) {
        if (next.ptr[i] == '\n' && d->index_crlf) array_push(&out, '\r');
        array_push(&out, (u8)next.ptr[i]);
    }
    char tmp[] = "/tmp/wye-stage-XXXXXX";
    bool made = os_temp_file(tmp);
    j->remove = str_cstr(j->arena, str_from_cstr(tmp));
    j->rel = str_dup(j->arena, repo_path(app, od));
    bool ok = made && os_write_file(tmp, (Str){(char *)out.items, out.len});
    array_free(&out);
    if (!ok) {
        app_set_status(app, "cannot write to /tmp");
        job_free(j);
        return;
    }
    j->done = done;
    app->git.busy = true;
    pool_submit_named(app->pool, "Git", stage_work, j);
}

static void revert_hunk(App *app) {
    OpenDoc *od = NULL;
    GitHunk *h = hunk_at_cursor(app, &od);
    if (!h) {
        app_set_status(app, "no change here");
        return;
    }
    Rope head = rope_from_str(od->git->head);
    const Rope *now = buf_text(od->doc->buf);
    u32 a = rope_line_start(&head, h->old_row),
        b = rope_line_start(&head, h->old_row + h->old_count);
    Replacement r = {rope_line_start(now, h->row), rope_line_start(now, h->row + h->count),
                     str_sub(od->git->head, a, b)};
    app_edit_doc(app, od, &r, 1);
    rope_free(&head);
    app_set_status(app, "reverted; Cmd+Z brings the change back");
}

static void next_hunk(App *app, bool backward) {
    Tab *t = app_text_tab(app);
    if (!t || t->od->multi || !t->od->git || !t->od->git->hunks.len) {
        app_set_status(app, "no changes in this file");
        return;
    }
    const GitHunks *h = &t->od->git->hunks;
    const Rope *rope = buf_text(t->od->doc->buf);
    u32 row = rope_offset_to_point(rope, sel_head(editor_primary(t->ed))).row;
    u32 target = backward ? array_last(h).row : h->items[0].row;
    for (usize i = 0; i < h->len; i++) {
        u32 r = h->items[i].row;
        if (!backward && r > row) {
            target = r;
            break;
        }
        if (backward && r < row) target = r;
    }
    editor_set_cursor(t->ed, rope_line_start(rope, target));
}

// --- blame --------------------------------------------------------------------------------

static void blame_posted(void *arg) {
    GitJob *j = arg;
    OpenDoc *od = app_find_doc(j->app, j->path);
    if (od && od->git) {
        GitDoc *d = od->git;
        if (d->blame_arena) arena_free(d->blame_arena);
        d->blame_arena = j->arena;
        d->blame_count = git_parse_blame(j->result.out, j->arena, &d->blame);
        j->arena = NULL;
        d->blame_loading = false;
        d->blame_loaded = true;
        j->app->dirty = true;
    }
    job_free(j);
}

static void blame_work(void *arg) {
    GitJob *j = arg;
    j->result = git_run(j->arena, j->dir,
                        (const char *[]){"blame", "--porcelain", "--no-textconv", "HEAD", "--",
                                         str_cstr(j->arena, j->rel), NULL});
    pool_post_main(j->app->pool, blame_posted, j);
}

static void ago(i64 t, char *out, usize cap) {
    i64 s = MAX((i64)time(NULL) - t, 0);
    static const struct {
        i64 seconds;
        const char *name;
    } units[] = {{31536000, "year"}, {2592000, "month"}, {604800, "week"},
                 {86400, "day"},     {3600, "hour"},     {60, "minute"}};
    for (usize i = 0; i < ARRAY_LEN(units); i++) {
        i64 n = s / units[i].seconds;
        if (!n) continue;
        snprintf(out, cap, "%lld %s%s ago", (long long)n, units[i].name, n == 1 ? "" : "s");
        return;
    }
    snprintf(out, cap, "just now");
}

static void blame_tick(App *app) {
    static Tab *last;
    static u32 last_row;
    static usize last_edits;
    static u64 since;
    Tab *t = app_text_tab(app);
    if ((last && last != t) || app->git.blame_anew) since = 0;
    app->git.blame_anew = false;
    if (!t || t->od->multi || !t->od->git || !app->settings.inline_blame) {
        if (t) t->view.note[0] = 0;
        last = t;
        return;
    }
    GitDoc *d = t->od->git;
    u32 row = rope_offset_to_point(buf_text(t->od->doc->buf), sel_head(editor_primary(t->ed))).row;
    usize edits = buf_text_edit_count(t->od->doc->buf);
    if (t != last || row != last_row || edits != last_edits || !since) {
        last_edits = edits;
        last = t;
        last_row = row;
        since = app->now_ns;
        t->view.note[0] = 0;
    }
    if (app->now_ns - since < BLAME_REST_NS || !d->loaded || !d->in_head || t->view.note[0] ||
        d->edits != edits)
        return;
    if (!d->blame_loaded) {
        if (d->blame_loading) return;
        d->blame_loading = true;
        GitJob *j = job_new(app);
        j->path = strdup(t->od->path);
        j->rel = str_dup(j->arena, repo_path(app, t->od));
        pool_submit_named(app->pool, "Git", blame_work, j);
        return;
    }
    // The committed line this one was, if it was one.
    i64 old = row;
    for (usize i = 0; i < d->hunks.len && d->hunks.items[i].row <= row; i++) {
        GitHunk h = d->hunks.items[i];
        if (h.count && row < h.row + h.count) {
            snprintf(t->view.note, sizeof t->view.note, "not committed yet");
            t->view.note_row = row;
            return;
        }
        old += (i64)h.old_count - (i64)h.count;
    }
    if (old < 0 || old >= (i64)d->blame_count) return;
    GitBlameLine b = d->blame[old];
    char when[48];
    ago(b.time, when, sizeof when);
    snprintf(t->view.note, sizeof t->view.note, "%.*s, %s, %.*s", (int)MIN(b.author.len, 40),
             b.author.ptr, when, (int)MIN(b.summary.len, 100), b.summary.ptr);
    while (*t->view.note && !utf8_valid(str_from_cstr(t->view.note)))
        t->view.note[strlen(t->view.note) - 1] = 0;
    t->view.note_row = row;
    app->dirty = true;
}

// --- the diff view ------------------------------------------------------------------------

u32 git_add_changes(MultiBuffer *m, OpenDoc *od, Str old, const GitHunk *hunks, usize count,
                    u32 rows) {
    Buffer *b = od->doc->buf;
    Rope head = rope_from_str(old);
    ExcerptGap gap = GAP_FILE;
    u32 shown = 0; // rows before this one are done
    for (usize k = 0; k < count; k++) {
        GitHunk h = hunks[k];
        u32 from = MAX(h.row > DIFF_CONTEXT ? h.row - DIFF_CONTEXT : 0, shown);
        if (k && from == shown) gap = GAP_JOINED;
        if (h.row > from) {
            multi_add(m, b, od, from, h.row - 1, gap, EXCERPT_TEXT);
            gap = GAP_JOINED;
        }
        if (h.old_count) {
            u32 x = rope_line_start(&head, h.old_row),
                y = rope_line_end(&head, h.old_row + h.old_count - 1);
            multi_add_deleted(m, b, od, h.row, str_sub(old, x, y), gap);
            gap = GAP_JOINED;
        }
        if (h.count) {
            multi_add(m, b, od, h.row, h.row + h.count - 1, gap, EXCERPT_ADDED);
            gap = GAP_JOINED;
        }
        u32 next = k + 1 < count ? hunks[k + 1].row : rows;
        u32 to = MIN(h.row + h.count + DIFF_CONTEXT, next);
        if (to > h.row + h.count) multi_add(m, b, od, h.row + h.count, to - 1, gap, EXCERPT_TEXT);
        shown = to;
        gap = GAP_PART;
    }
    rope_free(&head);
    return (u32)count;
}

// The project diff is the review against the last commit.
static void open_diff(App *app, Str path) {
    if (!app->git.repo) {
        app_set_status(app, "this folder is not in a git repository");
        return;
    }
    review_open(app, "head", path);
}

// --- the panel ----------------------------------------------------------------------------

static bool is_staged(GitFile f) {
    return !f.untracked && !f.conflict && f.index != '.';
}
static bool is_partly(GitFile f) {
    return is_staged(f) && f.work != '.';
}

static void need_message(App *app) {
    Git *g = &app->git;
    if (g->message) return;
    g->message_buf = buf_new(1, S(""));
    g->message = editor_new(g->message_buf);
    eview_init(&g->message_view, g->message);
    g->message_view.plain = g->message_view.wrap = true;
}

// Git stages what is on disk: save first what is only in the editor.
static void save_before(App *app, const char *path) {
    OpenDoc *od = app_find_doc(app, path);
    if (od && doc_is_dirty(od->doc) && doc_disk_state(od->doc) != DISK_MODIFIED)
        app_save_now(app, od);
}

static void toggle_file(App *app, u32 index) {
    Git *g = &app->git;
    if (index >= g->status.count) return;
    GitFile f = g->status.files[index];
    GitJob *j = job_new(app);
    char *path = str_cstr(j->arena, f.path);
    if (is_staged(f) && !is_partly(f)) {
        add(j, "reset", "-q", "--", path, f.from.len ? str_cstr(j->arena, f.from) : NULL);
    } else {
        save_before(app, str_cstr(j->arena, str_fmt(j->arena, "%s/%s", g->top, path)));
        add(j, "add", "-A", "--", path, NULL);
    }
    run(j);
}

static void stage_all(App *app, bool stage) {
    GitJob *j = job_new(app);
    for (u32 i = 0; stage && i < app->git.status.count; i++)
        save_before(app, str_cstr(j->arena, str_fmt(j->arena, "%s/%.*s", app->git.top,
                                                    STR_ARG(app->git.status.files[i].path))));
    if (stage)
        add(j, "add", "-A", NULL, NULL, NULL);
    else
        add(j, "reset", "-q", NULL, NULL, NULL);
    run(j);
}

static void committed(App *app, GitJob *j) {
    editor_select_all(app->git.message);
    editor_insert(app->git.message, S(""));
    // "[main 1a2b3c4] Subject"
    Str line = first_line(j->result.out);
    app_set_status(app, "committed %.*s", (int)MIN(line.len, 200), line.ptr);
}

// A commit of what is staged, or with amend, the last commit made again with it: with the
// message written, or the one it had when none is.
static void commit(App *app, bool amend) {
    Git *g = &app->git;
    need_message(app);
    u32 staged = 0;
    for (u32 i = 0; i < g->status.count; i++) staged += is_staged(g->status.files[i]);
    GitJob *j = job_new(app);
    Str message = str_trim(rope_to_str(buf_text(g->message_buf), j->arena));
    char tmp[] = "/tmp/wye-commit-XXXXXX";
    if (amend && !g->status.head.len) {
        app_set_status(app, "there is no commit to amend yet");
        job_free(j);
        return;
    }
    if (!amend && (!staged || !message.len)) {
        app_set_status(app, staged ? "write a message first" : "nothing is staged");
        job_free(j);
        return;
    }
    if (amend && !message.len) {
        add(j, "commit", "--amend", "--no-edit", NULL, NULL);
    } else {
        if (!os_temp_file(tmp) || !os_write_file(tmp, message)) {
            app_set_status(app, "cannot write to /tmp");
            job_free(j);
            return;
        }
        j->remove = str_cstr(j->arena, str_from_cstr(tmp));
        add(j, "commit", amend ? "--amend" : "-F", amend ? "-F" : j->remove,
            amend ? j->remove : NULL, NULL);
    }
    j->after = committed;
    if (run(j)) app_set_status(app, amend ? "amending..." : "committing...");
}

void git_panel_draw(App *app, RectF area) {
    Git *g = &app->git;
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->ui_fonts);
    f32 pad = px(app, 10), rh = m.line_height + px(app, 4);
    need_message(app);
    if (!g->repo) {
        draw_text(r, app->ui_fonts, g->checked ? S("not a git repository") : S("..."), area.x + pad,
                  area.y + m.baseline, g_theme.dim, area.x, area.x + area.w);
        return;
    }
    // The message and its button at the bottom, the files above.
    f32 button_h = m.line_height + px(app, 10), box_h = MIN(px(app, 110), area.h * 0.4f);
    g->button = (RectF){area.x + pad, area.y + area.h - button_h - pad, area.w - 2 * pad, button_h};
    g->box = (RectF){area.x + pad, g->button.y - box_h - px(app, 6), area.w - 2 * pad, box_h};
    g->list = (RectF){area.x, area.y, area.w, g->box.y - area.y - px(app, 6)};
    g->row_h = rh;
    f64 max = MAX((f64)g->status.count * rh - g->list.h, 0);
    if (app->focus == FOCUS_GIT) {
        f64 y = (f64)g->selected * rh;
        if (y < g->scroll) g->scroll = y;
        if (y + rh > g->scroll + g->list.h) g->scroll = y + rh - g->list.h;
    }
    g->scroll = CLAMP(g->scroll, 0, max);
    gfx_clip(r, &g->list);
    u32 staged = 0;
    for (u32 i = 0; i < g->status.count; i++) {
        GitFile f = g->status.files[i];
        staged += is_staged(f);
        f32 y = g->list.y + (f32)i * rh - (f32)floor(g->scroll);
        if (y + rh < g->list.y || y > g->list.y + g->list.h) continue;
        if (i == g->selected && app->focus == FOCUS_GIT)
            gfx_rect(r, (RectF){area.x, y, area.w, rh}, g_theme.selection);
        f32 side = px(app, 11), bx = area.x + pad, by = y + roundf((rh - side) * 0.5f);
        bool on = is_staged(f);
        gfx_rect_styled(r, (RectF){bx, by, side, side},
                        on && !is_partly(f) ? g_theme.accent : g_theme.background, px(app, 2),
                        MAX(1, px(app, 1)), on ? g_theme.accent : g_theme.inlay);
        if (is_partly(f))
            gfx_rect(r, (RectF){bx + px(app, 3), by + px(app, 5), px(app, 5), px(app, 2)},
                     g_theme.accent);
        char what = f.untracked ? '?' : f.conflict ? '!' : f.work != '.' ? f.work : f.index;
        Color c = what == '!'   ? g_theme.bad
                  : what == 'D' ? g_theme.git_deleted
                  : what == 'M' ? g_theme.git_modified
                                : g_theme.git_added;
        f32 x = bx + side + px(app, 8), base = y + px(app, 2) + m.baseline;
        draw_text(r, app->ui_fonts, (Str){&what, 1}, x, base, c, area.x, area.x + area.w);
        x += m.space_width * 2;
        // The name first: the folders are the less interesting part.
        usize slash = f.path.len;
        while (slash > 0 && f.path.ptr[slash - 1] != '/') slash--;
        x = draw_text(r, app->ui_fonts, str_sub(f.path, slash, f.path.len), x, base, g_theme.text,
                      area.x, area.x + area.w - pad);
        draw_text(r, app->ui_fonts, str_sub(f.path, 0, slash), x + m.space_width, base, g_theme.dim,
                  area.x, area.x + area.w - pad);
    }
    scrollbar_draw(app, g, g->list, g->scroll, max, 0, 0);
    gfx_clip(r, NULL);
    if (!g->status.count)
        draw_text(r, app->ui_fonts, S("nothing to commit"), area.x + pad, area.y + m.baseline,
                  g_theme.dim, area.x, area.x + area.w);
    bool typing = app->focus == FOCUS_COMMIT;
    gfx_rect_styled(r, g->box, g_theme.background, px(app, 4), MAX(1, px(app, 1)),
                    typing ? g_theme.cursor : g_theme.panel_border);
    RectF inner = {g->box.x + px(app, 2), g->box.y + px(app, 4), g->box.w - px(app, 4),
                   g->box.h - px(app, 8)};
    eview_update(&g->message_view, 1, m, inner, app->scale, app->now_ns);
    g->message_view.focused = typing;
    eview_draw(&g->message_view, r, app->fonts, app->scale, app->now_ns);
    if (!buf_len(g->message_buf))
        draw_text(r, app->ui_fonts, S("Commit message"), inner.x + px(app, 10),
                  inner.y + m.baseline, g_theme.dim, inner.x, inner.x + inner.w);
    char label[96];
    snprintf(label, sizeof label, "Commit %u file%s to %.*s", staged, staged == 1 ? "" : "s",
             (int)MIN(g->status.branch.len, 40), g->status.branch.ptr);
    gfx_rect_styled(r, g->button, staged ? g_theme.selection : g_theme.bracket, px(app, 4), 0,
                    g_theme.bracket);
    f32 w = text_width(app->ui_fonts, str_from_cstr(label));
    draw_text(r, app->ui_fonts, str_from_cstr(label),
              MAX(roundf(g->button.x + (g->button.w - w) * 0.5f), g->button.x),
              g->button.y + px(app, 5) + m.baseline, staged ? g_theme.text : g_theme.dim,
              g->button.x, g->button.x + g->button.w);
}

void git_panel_click(App *app, f32 x, f32 y, u32 clicks) {
    Git *g = &app->git;
    if (!g->repo) return;
    if (rect_contains(g->button, x, y)) {
        commit(app, false);
    } else if (rect_contains(g->box, x, y)) {
        app->focus = FOCUS_COMMIT;
        eview_mouse_down(&g->message_view, x, y, clicks, false, false);
        eview_mouse_up(&g->message_view);
    } else if (rect_contains(g->list, x, y)) {
        u32 row = (u32)(((f64)(y - g->list.y) + g->scroll) / g->row_h);
        app->focus = FOCUS_GIT;
        if (row >= g->status.count) return;
        g->selected = row;
        if (x < g->list.x + px(app, 28))
            toggle_file(app, row);
        else
            open_diff(app, g->status.files[row].path);
    }
}

Color git_tree_color(App *app, Str path, bool is_dir, Color normal) {
    const Git *g = &app->git;
    Str top = str_from_cstr(g->top), root = str_from_cstr(app->root);
    if (!g->repo || !str_starts_with(root, top)) return normal;
    Str prefix = root.len > top.len ? str_sub(root, top.len + 1, root.len) : S("");
    for (u32 i = 0; i < g->status.count; i++) {
        GitFile f = g->status.files[i];
        Str rel = f.path;
        if (prefix.len) {
            if (!str_starts_with(rel, prefix) || rel.len <= prefix.len) continue;
            rel = str_sub(rel, prefix.len + 1, rel.len);
        }
        bool hit =
            is_dir ? str_starts_with(rel, path) && rel.len > path.len && rel.ptr[path.len] == '/'
                   : str_eq(rel, path);
        if (hit)
            return f.conflict                      ? g_theme.bad
                   : f.untracked || f.index == 'A' ? g_theme.git_added
                                                   : g_theme.git_modified;
    }
    return normal;
}

static void in_terminal(App *app, const char *label, const char *command);

void git_run_change(App *app, const char *const *args, const char *done) {
    GitJob *j = job_new(app);
    u32 n = 0;
    for (; args[n] && n + 1 < ARRAY_LEN(j->commands[0]); n++)
        j->commands[0][n] = str_cstr(j->arena, str_from_cstr(args[n]));
    j->count = 1;
    j->done = done;
    run(j);
}

void git_show_history(App *app, Str rel) {
    ArenaMark scratch = scratch_begin(NULL);
    Str cmd =
        str_fmt(scratch.arena, "git --literal-pathspecs log --stat --decorate%s%.*s",
                rel.len ? " -- " : "", STR_ARG(rel.len ? tasks_quote(scratch.arena, rel) : S("")));
    in_terminal(app, "git log", str_cstr(scratch.arena, cmd));
    scratch_end(scratch);
}

// --- branches -------------------------------------------------------------------------------

static void switch_answer(App *app, const PickItem *item, Str text) {
    text = str_trim(text);
    GitJob *j = job_new(app);
    if (item->label[0])
        add(j, "switch", str_cstr(j->arena, str_from_cstr(item->label)), NULL, NULL, NULL);
    else if (text.len)
        add(j, "switch", "-c", str_cstr(j->arena, text), NULL, NULL);
    j->done = item->label[0] ? "switched branch" : "created a branch";
    if (j->count)
        run(j);
    else
        job_free(j);
}

// Applies a stash, and keeps it: dropping one is for the terminal, where it can be seen.
static void stash_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (!item->icon) return;
    GitJob *j = job_new(app);
    Str name = str_fmt(j->arena, "stash@{%u}", item->ref);
    add(j, "stash", "apply", str_cstr(j->arena, name), NULL, NULL);
    j->done = "applied the stash";
    run(j);
}

enum { TAB_BRANCHES, TAB_STASHES };
static const char *const k_branch_tabs[] = {"Branches", "Stashes"};

static void branch_tab(App *app, u32 tab);

// The picker is still the branch picker, on this tab: a list that comes back late is dropped.
static bool on_branch_tab(App *app, u32 tab) {
    return app->picker.open && app->picker.on_tab == branch_tab && app->picker.tab == tab;
}

// "a • b • c", leaving out the empty parts.
static void join_dots(char *out, usize cap, const Str *parts, u32 n) {
    usize len = 0;
    out[0] = 0;
    for (u32 i = 0; i < n && len < cap; i++) {
        if (!parts[i].len) continue;
        int k = snprintf(out + len, cap - len, "%s%.*s", len ? " \xe2\x80\xa2 " : "",
                         (int)MIN(parts[i].len, 400), parts[i].ptr);
        if (k < 0) break;
        len += (usize)k;
    }
}

static void list_ready(App *app) {
    Picker *p = &app->picker;
    p->seen_edits = (usize)-1; // filters the new list with what is typed
    app->dirty = true;
}

static void branches_ready(App *app, GitJob *j) {
    Picker *p = &app->picker;
    if (!p->open || p->on_tab != branch_tab) {
        picker_open_list(app, "Switch or type to create a branch\xe2\x80\xa6", switch_answer);
        p->two_lines = true;
        p->tab_count = ARRAY_LEN(k_branch_tabs);
        for (u32 i = 0; i < p->tab_count; i++) p->tabs[i] = k_branch_tabs[i];
        p->on_tab = branch_tab;
        p->anchor = app->title_branch;
    } else if (p->tab != TAB_BRANCHES) {
        return;
    }
    snprintf(p->title, sizeof p->title, "Switch or type to create a branch\xe2\x80\xa6");
    snprintf(p->header, sizeof p->header, "Local Branches");
    snprintf(p->create_hint, sizeof p->create_hint, "Create branch");
    p->accept = switch_answer;
    p->free_text = true;
    p->preselect = 0;
    array_clear(&p->all);
    GitBranch *b;
    u32 n = git_parse_branches(j->result.out, j->arena, &b);
    // The branch checked out first, then the others from the most recently committed.
    for (u32 pass = 0; pass < 2; pass++)
        for (u32 i = 0; i < n; i++) {
            if (b[i].head != (pass == 0)) continue;
            PickItem item = {.ref = (u32)p->all.len,
                             .icon = (u8)((b[i].head ? UI_CHECK : UI_BRANCH) + 1)};
            snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(b[i].name.len, 300),
                     b[i].name.ptr);
            Str parts[] = {b[i].author, b[i].when, b[i].subject};
            join_dots(item.sub, sizeof item.sub, parts, ARRAY_LEN(parts));
            array_push(&p->all, item);
        }
    list_ready(app);
}

static void stashes_ready(App *app, GitJob *j) {
    Picker *p = &app->picker;
    if (!on_branch_tab(app, TAB_STASHES)) return;
    snprintf(p->title, sizeof p->title, "Select a stash\xe2\x80\xa6");
    snprintf(p->header, sizeof p->header, "Stashes");
    p->create_hint[0] = 0;
    p->accept = stash_answer;
    p->free_text = false;
    p->preselect = 0;
    array_clear(&p->all);
    GitStash *s;
    u32 n = git_parse_stashes(j->result.out, j->arena, &s);
    for (u32 i = 0; i < n; i++) {
        // stash@{N}: the number is what apply is given back.
        u32 number =
            (u32)strtoul(str_cstr(j->arena, str_sub(s[i].name, 7, s[i].name.len - 1)), NULL, 10);
        PickItem item = {.ref = number, .icon = UI_STASH + 1};
        snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(s[i].subject.len, 300),
                 s[i].subject.ptr);
        Str parts[] = {s[i].name, s[i].when};
        join_dots(item.sub, sizeof item.sub, parts, ARRAY_LEN(parts));
        array_push(&p->all, item);
    }
    list_ready(app);
}

static void load_branches(App *app) {
    GitJob *j = job_new(app);
    add(j, "for-each-ref", "--sort=-committerdate", "--format=" GIT_BRANCH_FORMAT, "refs/heads",
        NULL);
    j->after = branches_ready;
    run(j);
}

static void branch_tab(App *app, u32 tab) {
    // What was listed goes at once, so a slow git never shows one tab's rows under another.
    array_clear(&app->picker.all);
    list_ready(app);
    if (tab == TAB_BRANCHES) {
        load_branches(app);
        return;
    }
    GitJob *j = job_new(app);
    add(j, "stash", "list", "--format=" GIT_STASH_FORMAT, NULL, NULL);
    j->after = stashes_ready;
    run(j);
}

static void pick_branch(App *app) {
    load_branches(app);
}

// --- stashes -------------------------------------------------------------------------------

// Git stashes what is on disk: what is only in the editor is saved first, so it goes too.
static u32 save_all_in_repo(App *app) {
    Str top = str_from_cstr(app->git.top);
    u32 saved = 0;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        Str path = str_from_cstr(od->path ? od->path : "");
        if (path.len <= top.len || !str_starts_with(path, top) || path.ptr[top.len] != '/')
            continue;
        saved += doc_is_dirty(od->doc);
        save_before(app, od->path);
    }
    return saved;
}

// After a command that rewrote files of the work tree: the open ones that are not being edited
// show what is on disk now, without waiting for the watcher.
static void reload_repo_docs(App *app, GitJob *j) {
    UNUSED(j);
    Str top = str_from_cstr(app->git.top);
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        Str path = str_from_cstr(od->path ? od->path : "");
        if (od->multi || !path.len || doc_is_dirty(od->doc) || path.len <= top.len ||
            !str_starts_with(path, top) || path.ptr[top.len] != '/')
            continue;
        if (doc_disk_state(od->doc) == DISK_MODIFIED && doc_reload(od->doc)) od->conflict = false;
    }
}

static void stash_changes(App *app) {
    if (!app->git.status.head.len) {
        app_set_status(app, "there is no commit yet to stash against");
        return;
    }
    if (!save_all_in_repo(app) && !app->git.status.count) {
        app_set_status(app, "nothing to stash");
        return;
    }
    GitJob *j = job_new(app);
    add(j, "stash", "push", "--include-untracked", NULL, NULL);
    j->done = "stashed the changes";
    j->after = reload_repo_docs;
    run(j);
}

static void stash_run(App *app, const char *verb, u32 number) {
    GitJob *j = job_new(app);
    if (strcmp(verb, "drop") != 0) save_all_in_repo(app);
    add(j, "stash", verb, str_cstr(j->arena, str_fmt(j->arena, "stash@{%u}", number)), NULL, NULL);
    j->done = !strcmp(verb, "pop")     ? "applied and dropped the stash"
              : !strcmp(verb, "apply") ? "applied the stash"
                                       : "dropped the stash";
    j->after = reload_repo_docs;
    run(j);
}

static void drop_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 1) stash_run(app, "drop", app->git.stash_chosen);
}

static void stash_list_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (!item->icon) return;
    Git *g = &app->git;
    if (g->stash_mode != GIT_STASH_DROP) {
        stash_run(app, g->stash_mode == GIT_STASH_POP ? "pop" : "apply", item->ref);
        return;
    }
    static const char *const choices[] = {"Cancel", "Drop the stash"};
    g->stash_chosen = item->ref;
    char title[200];
    snprintf(title, sizeof title, "Drop stash@{%u}? Its changes are lost.", item->ref);
    app_ask(app, title, choices, 2, drop_answer);
}

static void stash_list_ready(App *app, GitJob *j) {
    GitStash *s;
    u32 n = git_parse_stashes(j->result.out, j->arena, &s);
    if (!n) {
        app_set_status(app, "there are no stashes");
        return;
    }
    u32 mode = app->git.stash_mode;
    picker_open_list(app,
                     mode == GIT_STASH_POP     ? "Pop a stash\xe2\x80\xa6"
                     : mode == GIT_STASH_APPLY ? "Apply a stash\xe2\x80\xa6"
                                               : "Drop a stash\xe2\x80\xa6",
                     stash_list_answer);
    array_clear(&app->picker.all); // what an earlier list left
    Picker *p = &app->picker;
    p->two_lines = true;
    for (u32 i = 0; i < n; i++) {
        u32 number =
            (u32)strtoul(str_cstr(j->arena, str_sub(s[i].name, 7, s[i].name.len - 1)), NULL, 10);
        PickItem item = {.ref = number, .icon = UI_STASH + 1};
        snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(s[i].subject.len, 300),
                 s[i].subject.ptr);
        Str parts[] = {s[i].name, s[i].when};
        join_dots(item.sub, sizeof item.sub, parts, ARRAY_LEN(parts));
        array_push(&p->all, item);
    }
    list_ready(app);
}

static void list_stashes(App *app, u32 mode) {
    app->git.stash_mode = mode;
    GitJob *j = job_new(app);
    add(j, "stash", "list", "--format=" GIT_STASH_FORMAT, NULL, NULL);
    j->after = stash_list_ready;
    run(j);
}

// --- merges, rebases and the like under way ---------------------------------------------------

// What git is in the middle of, from the files it keeps while it is: "merge", "rebase",
// "cherry-pick", "revert", or NULL.
static const char *under_way(const App *app) {
    static const struct {
        const char *file, *verb;
    } k_states[] = {{"rebase-merge", "rebase"},
                    {"rebase-apply", "rebase"},
                    {"MERGE_HEAD", "merge"},
                    {"CHERRY_PICK_HEAD", "cherry-pick"},
                    {"REVERT_HEAD", "revert"}};
    if (!app->git.repo) return NULL;
    for (usize i = 0; i < ARRAY_LEN(k_states); i++) {
        char path[4300];
        snprintf(path, sizeof path, "%s/%s", app->git.git_dir, k_states[i].file);
        if (os_file_info(path).exists) return k_states[i].verb;
    }
    return NULL;
}

static void mark_resolved(App *app) {
    Tab *t = app_text_tab(app);
    OpenDoc *od = t && !t->od->multi ? t->od : NULL;
    Str rel = od ? repo_path(app, od) : S("");
    if (!rel.len) {
        app_set_status(app, "open a file of the repository first");
        return;
    }
    u32 left = conflict_count(app);
    if (left) {
        app_set_status(app, "%u conflict%s left in this file", left, left == 1 ? "" : "s");
        return;
    }
    save_before(app, od->path);
    GitJob *j = job_new(app);
    add(j, "add", "--", str_cstr(j->arena, rel), NULL, NULL);
    j->done = "marked resolved";
    run(j);
}

static void abort_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    const char *verb = under_way(app);
    if (item->ref != 1 || !verb) return;
    GitJob *j = job_new(app);
    add(j, verb, "--abort", NULL, NULL, NULL);
    j->done = "aborted";
    j->after = reload_repo_docs;
    run(j);
}

static void go_on_or_abort(App *app, bool abort) {
    const char *verb = under_way(app);
    if (!verb) {
        app_set_status(app, "no merge, rebase, cherry-pick or revert is under way");
        return;
    }
    if (abort) {
        static const char *const choices[] = {"Cancel", "Abort"};
        char title[160];
        snprintf(title, sizeof title, "Abort the %s? The changes it made are given up.", verb);
        app_ask(app, title, choices, 2, abort_answer);
        return;
    }
    save_all_in_repo(app);
    // In a terminal: hooks may print, and a rebase may stop again. The message is git's own.
    static char *const env[] = {"GIT_EDITOR=true", NULL};
    char command[80], label[40];
    snprintf(command, sizeof command, "git %s --continue", verb);
    snprintf(label, sizeof label, "git %s", verb);
    terminal_run(app, label, str_from_cstr(command), app->git.top, env);
}

// --- the log --------------------------------------------------------------------------------

#define LOG_MAX_COMMITS "3000"

bool git_is_log(App *app, const OpenDoc *od) {
    return od && od == app->git.log_doc;
}

static bool refuse_log_edit(void *user, u32 start, u32 end, Str text) {
    UNUSED(start);
    UNUSED(end);
    UNUSED(text);
    app_set_status(user, "the log is read-only: Enter shows the commit of the line");
    return false;
}

// The log's text and its colors, written together: each piece in the style it is drawn in.
typedef Array(LspToken) LogTokens;
typedef struct LogText {
    ByteBuf text;
    LogTokens tokens;
} LogText;

static void log_put(LogText *t, Str s, u8 style) {
    if (!s.len) return;
    if (style != SYN_none) {
        u32 start = (u32)t->text.len, end = start + (u32)s.len;
        // A piece that goes on in the same style lengthens the last token.
        if (t->tokens.len && array_last(&t->tokens).end == start &&
            array_last(&t->tokens).style == style)
            t->tokens.items[t->tokens.len - 1].end = end;
        else
            array_push(&t->tokens, ((LspToken){start, end, style}));
    }
    array_append(&t->text, (const u8 *)s.ptr, s.len);
}

// Each lane of the graph in a color of its own, as "git log --graph" draws them.
static const u8 k_lane_styles[] = {SYN_keyword, SYN_string, SYN_function, SYN_type,
                                   SYN_number,  SYN_tag,    SYN_constant, SYN_property};

static void log_graph(LogText *t, const GitGraphRow *row, Arena *arena) {
    // The text has the box of each lane, then a space or the line to the next.
    Str graph = git_graph_text(row, arena);
    usize at = 0;
    for (u32 i = 0; i < row->width && at < graph.len; i++) {
        usize end = at;
        for (u32 k = 0; k < 2 && end < graph.len; k++) {
            u32 cp;
            bool valid;
            end += utf8_decode((const u8 *)graph.ptr + end, graph.len - end, &cp, &valid);
        }
        log_put(t, str_sub(graph, at, MIN(end, graph.len)),
                k_lane_styles[i % ARRAY_LEN(k_lane_styles)]);
        at = end;
    }
}

static void log_refs(LogText *t, Str refs, Arena *arena) {
    GitRef *r;
    u32 n = git_parse_refs(refs, arena, &r);
    if (!n) return;
    log_put(t, S("("), SYN_punctuation);
    for (u32 i = 0; i < n; i++) {
        if (i) log_put(t, S(", "), SYN_punctuation);
        if (r[i].checked_out) {
            log_put(t, S("HEAD"), SYN_keyword);
            log_put(t, S(" -> "), SYN_punctuation);
        }
        switch (r[i].kind) {
        case GIT_REF_HEAD:
            log_put(t, r[i].name, SYN_keyword);
            break;
        case GIT_REF_REMOTE:
            log_put(t, r[i].name, SYN_string);
            break;
        case GIT_REF_TAG:
            log_put(t, S("tag: "), SYN_constant);
            log_put(t, r[i].name, SYN_constant);
            break;
        case GIT_REF_BRANCH:
        case GIT_REF_OTHER:
            log_put(t, r[i].name, SYN_function);
            break;
        }
    }
    log_put(t, S(") "), SYN_punctuation);
}

static void log_ready(App *app, GitJob *j) {
    Git *g = &app->git;
    GitCommit *c;
    u32 n = git_parse_log(j->result.out, j->arena, &c);
    GitGraphRow *rows = arena_alloc_n(j->arena, GitGraphRow, n + 1);
    git_log_graph(c, n, j->arena, rows);
    if (g->log_arena) arena_free(g->log_arena);
    g->log_arena = arena_new(0);
    g->log_hashes = arena_alloc_n(g->log_arena, Str, n + 1);
    g->log_count = n;
    // The graph, the short hash, the branches and tags, the subject, the author and the day.
    u32 graph_w = 0;
    for (u32 i = 0; i < n; i++) graph_w = MAX(graph_w, rows[i].width);
    LogText lt = {0};
    for (u32 i = 0; i < n; i++) {
        g->log_hashes[i] = str_dup(g->log_arena, c[i].hash);
        log_graph(&lt, &rows[i], j->arena);
        char day[32] = "";
        time_t when = (time_t)c[i].time;
        struct tm tm;
        if (localtime_r(&when, &tm)) strftime(day, sizeof day, "%Y-%m-%d", &tm);
        log_put(&lt, str_fmt(j->arena, "%*s  ", (int)((graph_w - rows[i].width) * 2), ""),
                SYN_none);
        log_put(&lt, str_sub(c[i].hash, 0, MIN(c[i].hash.len, 7)), SYN_number);
        log_put(&lt, S("  "), SYN_none);
        log_refs(&lt, c[i].refs, j->arena);
        log_put(&lt, c[i].subject, SYN_none);
        log_put(&lt, S("  "), SYN_none);
        log_put(&lt, str_fmt(j->arena, "\xe2\x80\x94 %.*s, %s", STR_ARG(c[i].author), day),
                SYN_comment);
        log_put(&lt, S("\n"), SYN_none);
    }
    ByteBuf text = lt.text;
    Str all = {(const char *)text.items, text.len};
    if (!n) all = S("no commits\n");
    OpenDoc *od = g->log_doc;
    if (od) {
        buf_set_edit_filter(od->doc->buf, NULL, NULL);
        Replacement rep = {0, buf_len(od->doc->buf), all};
        app_edit_doc(app, od, &rep, 1);
    } else {
        od = g->log_doc = app_add_revision(app, all, "Git Log", "log.txt");
    }
    buf_set_edit_filter(od->doc->buf, refuse_log_edit, app);
    array_free(&text);
    // The colors, as a language server's would be: the tokens of the text just set.
    if (od->token_arena) arena_free(od->token_arena);
    od->token_arena = arena_new(0);
    od->token_count = (u32)lt.tokens.len;
    od->tokens = arena_alloc_n(od->token_arena, LspToken, lt.tokens.len + 1);
    if (lt.tokens.len) memcpy(od->tokens, lt.tokens.items, lt.tokens.len * sizeof(LspToken));
    od->token_edits = buf_text_edit_count(od->doc->buf);
    array_free(&lt.tokens);
    app_show_doc(app, od);
    Tab *t = app_text_tab(app);
    if (t && t->od == od) editor_set_cursor(t->ed, 0);
    app->focus = FOCUS_EDITOR;
    app_set_status(app, "%u commit%s; Enter shows the commit of the line", n, n == 1 ? "" : "s");
}

static void open_log(App *app) {
    if (!app->git.status.head.len) {
        app_set_status(app, "there are no commits yet");
        return;
    }
    GitJob *j = job_new(app);
    // Full names tell a branch from a remote one, whatever their names.
    const char *const args[] = {"log",
                                "--topo-order",
                                "--decorate=full",
                                "-n",
                                LOG_MAX_COMMITS,
                                "--format=" GIT_LOG_FORMAT,
                                "--branches",
                                "--remotes",
                                "--tags",
                                "HEAD",
                                NULL};
    for (u32 i = 0; args[i]; i++) j->commands[0][i] = args[i];
    j->count = 1;
    j->after = log_ready;
    run(j);
}

// The commit of the cursor's line in the log; empty when the log is not the tab.
static Str log_commit(App *app) {
    Tab *t = app_text_tab(app);
    if (!t || !git_is_log(app, t->od)) return S("");
    u32 row = rope_offset_to_point(buf_text(t->od->doc->buf), sel_head(editor_primary(t->ed))).row;
    return row < app->git.log_count ? app->git.log_hashes[row] : S("");
}

static void log_act(App *app, int what) {
    Str hash = log_commit(app);
    if (!hash.len) {
        app_set_status(app, "put the cursor on a commit of the Git Log");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    if (what == GIT_LOG_SHOW) {
        review_open(app, str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s^!", STR_ARG(hash))),
                    S(""));
    } else if (what == GIT_LOG_COPY_HASH) {
        clipboard_set(hash);
        app_set_status(app, "copied %.*s", STR_ARG(hash));
    } else {
        GitJob *j = job_new(app);
        add(j, "cherry-pick", str_cstr(j->arena, hash), NULL, NULL, NULL);
        j->done = "cherry-picked the commit";
        j->after = reload_repo_docs;
        run(j);
    }
    scratch_end(scratch);
}

bool git_enabled(App *app, const char *action) {
    if (!app->git.repo) return false;
    if (!strcmp(action, "git-continue") || !strcmp(action, "git-abort")) return under_way(app);
    if (!strncmp(action, "git-log-", 8)) return log_commit(app).len > 0;
    if (!strcmp(action, "git-amend") || !strcmp(action, "git-log") || !strcmp(action, "git-stash"))
        return app->git.status.head.len > 0;
    if (!strcmp(action, "git-mark-resolved")) {
        Tab *t = app_text_tab(app);
        return t && !t->od->multi && repo_path(app, t->od).len && !conflict_count(app);
    }
    return true;
}

// --- actions --------------------------------------------------------------------------------

static void restored(App *app, GitJob *j) {
    OpenDoc *od = app_find_doc(app, j->path);
    if (od) predict_not_typing(app, od);
    if (od && doc_reload(od->doc)) od->conflict = false;
}

static void restore_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref != 1) return;
    GitJob *j = job_new(app);
    add(j, "checkout", "HEAD", "--", str_cstr(j->arena, str_from_cstr(app->git.restore)), NULL);
    j->done = "restored";
    j->after = restored;
    j->path =
        strdup(str_cstr(j->arena, str_fmt(j->arena, "%s/%s", app->git.top, app->git.restore)));
    run(j);
}

static void in_terminal(App *app, const char *label, const char *command) {
    terminal_run(app, label, str_from_cstr(command), app->git.top, NULL);
}

void act_git(App *app, int what, int b) {
    UNUSED(b);
    Git *g = &app->git;
    if (what == GIT_PANEL) {
        need_message(app);
        bool here = app_side_shown(app, SIDE_GIT) &&
                    (app->focus == FOCUS_GIT || app->focus == FOCUS_COMMIT);
        // Again: back to the files when they share the dock, else the dock hides.
        if (!here)
            app_show_side(app, SIDE_GIT);
        else if (app_side_dock(app, SIDE_FILES) == app_side_dock(app, SIDE_GIT))
            app_show_side(app, SIDE_FILES);
        else
            app_hide_side(app, SIDE_GIT);
        app->focus = here ? FOCUS_EDITOR : FOCUS_GIT;
        refresh(app);
        return;
    }
    if (!g->repo) {
        app_set_status(app, "this folder is not in a git repository");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str abs = S(""), rel = S("");
    bool is_dir = false, is_root = false;
    if (files_target(app, scratch.arena, &abs, &is_dir, &is_root) && abs.len > strlen(g->top) + 1)
        rel = str_sub(abs, strlen(g->top) + 1, abs.len);
    switch (what) {
    case GIT_UP:
    case GIT_DOWN:
        if (g->status.count)
            g->selected = (u32)CLAMP((i64)g->selected + (what == GIT_UP ? -1 : 1), 0,
                                     (i64)g->status.count - 1);
        break;
    case GIT_TOGGLE:
        toggle_file(app, g->selected);
        break;
    case GIT_OPEN:
        if (g->selected < g->status.count) open_diff(app, g->status.files[g->selected].path);
        break;
    case GIT_MESSAGE:
        app->focus = app->focus == FOCUS_COMMIT ? FOCUS_GIT : FOCUS_COMMIT;
        break;
    case GIT_STAGE_ALL:
    case GIT_UNSTAGE_ALL:
        stage_all(app, what == GIT_STAGE_ALL);
        break;
    case GIT_COMMIT:
    case GIT_AMEND:
        commit(app, what == GIT_AMEND);
        break;
    case GIT_DIFF:
        open_diff(app, S(""));
        break;
    case GIT_STAGE_HUNK:
    case GIT_UNSTAGE_HUNK:
    case GIT_STAGE_LINES:
        g->wanted = what;
        break;
    case GIT_REVERT_HUNK:
        revert_hunk(app);
        break;
    case GIT_SHOW_HUNK: {
        Tab *t = app_text_tab(app);
        if (!t || t->od->multi) break; // excerpts show both sides already
        OpenDoc *od;
        GitHunk *h = hunk_at_cursor(app, &od);
        if (!h || !peek_toggle(t, h->row)) app_set_status(app, "no change here");
        break;
    }
    case GIT_NEXT_HUNK:
    case GIT_PREVIOUS_HUNK:
        next_hunk(app, what == GIT_PREVIOUS_HUNK);
        break;
    case GIT_BRANCH:
        pick_branch(app);
        break;
    case GIT_PUSH: // in a terminal: they may ask for a password
        in_terminal(app, "git push", g->status.upstream ? "git push" : "git push -u origin HEAD");
        break;
    case GIT_PULL:
        in_terminal(app, "git pull", "git pull --ff-only");
        break;
    case GIT_FETCH:
        in_terminal(app, "git fetch", "git fetch --all --prune");
        break;
    case GIT_HISTORY: {
        Str cmd = str_fmt(scratch.arena, "git --literal-pathspecs log --stat --decorate%s%.*s",
                          rel.len ? " -- " : "",
                          STR_ARG(rel.len ? tasks_quote(scratch.arena, rel) : S("")));
        in_terminal(app, "git log", str_cstr(scratch.arena, cmd));
        break;
    }
    case GIT_STASH:
        stash_changes(app);
        break;
    case GIT_STASH_POP:
    case GIT_STASH_APPLY:
    case GIT_STASH_DROP:
        list_stashes(app, (u32)what);
        break;
    case GIT_MARK_RESOLVED:
        mark_resolved(app);
        break;
    case GIT_CONTINUE:
    case GIT_ABORT:
        go_on_or_abort(app, what == GIT_ABORT);
        break;
    case GIT_LOG:
        open_log(app);
        break;
    case GIT_LOG_SHOW:
    case GIT_LOG_CHERRY_PICK:
    case GIT_LOG_COPY_HASH:
        log_act(app, what);
        break;
    case GIT_RESTORE: {
        static const char *const choices[] = {"Cancel", "Discard the changes"};
        if (!rel.len || is_dir) break;
        snprintf(g->restore, sizeof g->restore, "%.*s", STR_ARG(rel));
        char title[160];
        snprintf(title, sizeof title, "Put %.*s back as last committed?", (int)MIN(rel.len, 110),
                 rel.ptr);
        app_ask(app, title, choices, 2, restore_answer);
        break;
    }
    case GIT_IGNORE: {
        char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/.gitignore", g->top));
        OpenDoc *od = app_find_doc(app, path);
        Str old = S("");
        if (!rel.len || (od && doc_is_dirty(od->doc))) {
            app_set_status(app, rel.len ? "save .gitignore first" : "select a file first");
            break;
        }
        os_read_file(scratch.arena, path, &old);
        bool eol = !old.len || old.ptr[old.len - 1] == '\n';
        os_write_file(path, str_fmt(scratch.arena, "%.*s%s/%.*s%s\n", STR_ARG(old), eol ? "" : "\n",
                                    STR_ARG(rel), is_dir ? "/" : ""));
        app_set_status(app, "added /%.*s to .gitignore", STR_ARG(rel));
        app_rescan(app);
        refresh(app);
        break;
    }
    default:
        break;
    }
    scratch_end(scratch);
}

void git_tick(App *app) {
    Git *g = &app->git;
    if (!g->checked && !g->refreshing) refresh(app);
    if (g->refresh_due_ns && app->now_ns > g->refresh_due_ns) {
        g->refresh_due_ns = 0;
        refresh(app);
    }
    if (!g->repo) return;
    // A commit or an "add" in a terminal touches nothing but git's own files.
    if (app->now_ns > g->next_stamp_ns && !g->refreshing) {
        g->next_stamp_ns = app->now_ns + 1000000000ull;
        if (git_stamp(app) != g->stamp) refresh(app);
    }
    if (g->wanted && !g->busy && !g->refreshing && !g->refresh_due_ns) {
        OpenDoc *here = NULL;
        hunk_at_cursor(app, &here);
        if (!here || !here->git->loading) {
            int wanted = g->wanted;
            g->wanted = 0;
            if (wanted == GIT_STAGE_LINES)
                stage_lines(app);
            else
                stage_hunk(app, wanted == GIT_STAGE_HUNK);
        }
    }
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->views && !od->git) watch_doc(app, od);
        if (od->git) update_hunks(app, od, false);
    }
    blame_tick(app);
}

void git_closing(App *app) {
    app->git.closing = true;
}

void git_shutdown(App *app) {
    Git *g = &app->git;
    if (g->arena) arena_free(g->arena);
    if (g->log_arena) arena_free(g->log_arena);
    editor_free(g->message);
    buf_free(g->message_buf);
}
