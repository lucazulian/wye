// Git in the editor: what changed beside the line numbers, staging by hunk,
// who wrote a line, the panel to commit from, branches, and the diff view.
#include "app/app.h"

#include "ai/provider.h"

#include "base/utf8.h"
#include "platform/os.h"
#include "workspace/git.h"
#include "workspace/tasks.h"

#include <errno.h>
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

static void refresh(App *app);

const char *git_folder(const App *app) {
    return app->git.root[0] ? app->git.root : app->root;
}

bool git_on_project(const App *app) {
    return !app->git.root[0] || !strcmp(app->git.root, app->root);
}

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
    bool always; // after is called when git failed too: it may have changed files all the same
    char *path;  // what it is about: a document's absolute path
    Str rel;
    Str expected; // what the index has to hold for a change to fit
} GitJob;

static GitJob *job_new(App *app) {
    GitJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->arena = arena_new(0);
    j->dir = str_cstr(j->arena, str_from_cstr(app->git.repo ? app->git.top : git_folder(app)));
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
    if (j->after && (j->result.code == 0 || j->always) && !app->git.closing) j->after(app, j);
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
    char refused[sizeof((Git *)0)->refused];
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
    if (strcmp(j->root, git_folder(app))) {
        // Asked about a folder git no longer follows.
        arena_free(j->arena);
        free(j);
        refresh(app);
        return;
    }
    g->checked = true;
    g->repo = j->repo;
    // Said when it starts, and again only for another reason.
    if (j->refused[0] && strcmp(j->refused, g->refused) != 0)
        app_set_status(app, "git is not run here: %s", j->refused);
    snprintf(g->refused, sizeof g->refused, "%s", j->refused);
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
    if (top.untrusted) snprintf(j->refused, sizeof j->refused, "%.*s", STR_ARG(top.err));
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
    snprintf(j->root, sizeof j->root, "%s", git_folder(app));
    pool_submit_named(app->pool, "Git", status_work, j);
}

void git_refresh(App *app) {
    app->git.refresh_due_ns = app->now_ns + 150000000ull; // a burst of changes counts once
}

static void trust_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 1) app_trust(app, str_from_cstr(git_folder(app)));
}

bool git_ask_trust(App *app) {
    if (!app->git.refused[0]) return false;
    char title[sizeof app->git.refused + 80];
    // The question first: a long name is cut where the title ends.
    snprintf(title, sizeof title, "Trust this repository's authors? Git is not run here: %s",
             app->git.refused);
    // "Not now" comes first: an Enter meant for the editor must not say yes.
    static const char *const choices[] = {"Not now", "Trust this folder"};
    app_ask(app, title, choices, 2, trust_answer);
    return true;
}

// --- what changed in a document -----------------------------------------------------------

typedef struct BaseJob {
    GitJob *j;
    Str head, index;
    bool in_head, crlf, bom, odd;
    // How the document reads its file, so that what git has is read the same way.
    Encoding encoding, fallback;
    bool encoding_chosen;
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

static Str base_text(const BaseJob *b, Str raw) {
    if (b->encoding_chosen) return doc_decode_as(b->j->arena, raw, b->encoding);
    return doc_decode(b->j->arena, raw, b->fallback);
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
    b->head = h.code == 0 ? base_text(b, h.out) : S("");
    b->index = i.code == 0 ? base_text(b, i.out) : S("");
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
    b->encoding = od->doc->encoding;
    b->encoding_chosen = od->doc->encoding_chosen;
    b->fallback = od->doc->fallback;
    pool_submit_named(app->pool, "Git", base_work, b);
}

static void watch_doc(App *app, OpenDoc *od) {
    if (od->git || !od->path || od->title || preview_is_binary(od->path)) return;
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

// The button of the change opened in the pane under a point: 0 stage or unstage, 1 revert,
// 2 close; -1 for none.
static int peek_button_at(App *app, f32 x, f32 y, RectF *rect) {
    Pane *p = app_pane_at(app, x, y);
    Tab *t = p && p->tabs.len ? p->tabs.items[p->active] : NULL;
    if (!t || t->kind != TAB_TEXT || !t->view.peek) return -1;
    for (int i = 0; i < 3; i++) {
        if (!rect_contains(t->view.peek_buttons[i], x, y)) continue;
        *rect = t->view.peek_buttons[i];
        return i;
    }
    return -1;
}

bool git_peek_hover(App *app, f32 x, f32 y) {
    RectF hot = {0};
    peek_button_at(app, x, y, &hot);
    if (!memcmp(&hot, &app->win->peek_hot, sizeof hot)) return false;
    app->win->peek_hot = hot;
    return true;
}

const char *git_peek_hovered(App *app) {
    static const char *const names[] = {"stage", "revert", "close"};
    RectF rect;
    int i = peek_button_at(app, app->assist.mouse_x, app->assist.mouse_y, &rect);
    return i < 0 ? "" : names[i];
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
    if (od->doc->lossy || od->doc->encoding != ENCODING_UTF8 || od->git->index_odd) {
        app_set_status(app, "this file is not UTF-8: stage it whole, from the panel");
        return;
    }
    GitJob *j = job_new(app);
    GitDoc *d = od->git;
    Str text = rope_to_str(buf_text(od->doc->buf), j->arena);
    stage_text(app, od, j, git_stage_hunk(j->arena, d->head, d->index, text, *h, stage),
               stage ? "staged" : "unstaged");
}

// The changed lines of the selection, the cursor's line when nothing is selected: into the
// index, or their staged changes out of it.
static void stage_lines(App *app, bool stage) {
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
    if (od->doc->lossy || od->doc->encoding != ENCODING_UTF8 || od->git->index_odd) {
        app_set_status(app, "this file is not UTF-8: stage it whole, from the panel");
        return;
    }
    const Rope *rope = buf_text(od->doc->buf);
    u32 first = rope_offset_to_point(rope, from).row, upto = rope_offset_to_point(rope, to).row;
    GitJob *j = job_new(app);
    GitDoc *d = od->git;
    Str text = rope_to_str(rope, j->arena);
    Str next = stage
                   ? git_stage_lines(j->arena, d->index, text, first, MAX(first, upto))
                   : git_unstage_lines(j->arena, d->head, d->index, text, first, MAX(first, upto));
    if (str_eq(next, d->index)) {
        app_set_status(app, stage ? "no unstaged change in the selected lines"
                                  : "no staged change in the selected lines");
        job_free(j);
        return;
    }
    u32 lines = MAX(first, upto) - first + 1;
    if (stage)
        stage_text(app, od, j, next, lines == 1 ? "staged the line" : "staged the lines");
    else
        stage_text(app, od, j, next, lines == 1 ? "unstaged the line" : "unstaged the lines");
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

static void load_blame(App *app, OpenDoc *od) {
    GitDoc *d = od->git;
    if (d->blame_loading || d->blame_loaded) return;
    d->blame_loading = true;
    GitJob *j = job_new(app);
    j->path = strdup(od->path);
    j->rel = str_dup(j->arena, repo_path(app, od));
    pool_submit_named(app->pool, "Git", blame_work, j);
}

// The committed line a row of the text was: -1 for a row not committed yet, -2 when it is not
// known (no blame yet, or the text moved on since the changes were worked out).
static i64 blame_row(const OpenDoc *od, u32 row) {
    const GitDoc *d = od->git;
    if (!d || !d->loaded || !d->in_head || !d->blame_loaded ||
        d->edits != buf_text_edit_count(od->doc->buf))
        return -2;
    i64 old = row;
    for (usize i = 0; i < d->hunks.len && d->hunks.items[i].row <= row; i++) {
        GitHunk h = d->hunks.items[i];
        if (h.count && row < h.row + h.count) return -1;
        old += (i64)h.old_count - (i64)h.count;
    }
    return old >= 0 && old < (i64)d->blame_count ? old : -2;
}

bool git_blame_shown(const OpenDoc *od) {
    return od && !od->multi && od->git && od->git->blame_loaded && od->git->in_head;
}

bool git_blame_cell(const OpenDoc *od, u32 row, char *out, usize cap) {
    i64 old = blame_row(od, row);
    if (old == -2) return false;
    i64 above = row ? blame_row(od, row - 1) : -2;
    if (old == -1) {
        if (above == -1) return false;
        snprintf(out, cap, "not committed");
        return true;
    }
    const GitDoc *d = od->git;
    if (above >= 0 && str_eq(d->blame[above].commit, d->blame[old].commit)) return false;
    git_blame_label(&d->blame[old], (i64)time(NULL), out, cap);
    return out[0] != 0;
}

bool git_blame_age(const OpenDoc *od, u32 row, GitAge *out) {
    i64 old = blame_row(od, row);
    if (old == -2) return false;
    *out = old == -1 ? GIT_AGE_DAY : git_age(od->git->blame[old].time, (i64)time(NULL));
    return true;
}

// The commit that last changed a row, opened as a review of that commit alone.
static void show_line_commit(App *app, Tab *t, u32 row) {
    if (!t || t->od->multi || !t->od->git) {
        app_set_status(app, "put the cursor on a line of a committed file");
        return;
    }
    i64 old = blame_row(t->od, row);
    if (old == -1) {
        app_set_status(app, "this line is not committed yet");
    } else if (old == -2) {
        load_blame(app, t->od);
        app_set_status(app, t->od->git->in_head ? "who wrote the lines is being read: try again"
                                                : "this file is not committed yet");
    } else {
        ArenaMark scratch = scratch_begin(NULL);
        Str commit = t->od->git->blame[old].commit;
        review_open(app, str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s^!", STR_ARG(commit))),
                    S(""));
        scratch_end(scratch);
    }
}

bool git_blame_click(App *app, Tab *t, f32 x, f32 y) {
    EditorView *v = &t->view;
    if (v->blame_w <= 0 || x < v->area.x + v->gutter_w - v->blame_w ||
        x >= v->area.x + v->gutter_w || y < v->area.y || y >= v->area.y + v->area.h)
        return false;
    u32 offset = eview_hit(v, x, y);
    show_line_commit(app, t, rope_offset_to_point(buf_text(t->od->doc->buf), offset).row);
    return true;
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
    Tab *t = app_text_tab(app);
    if ((app->git.blame_tab && app->git.blame_tab != t) || app->git.blame_anew)
        app->git.blame_since = 0;
    app->git.blame_anew = false;
    if (!t || t->od->multi || !t->od->git || !app->settings.inline_blame) {
        if (t) t->view.note[0] = 0;
        app->git.blame_tab = t;
        return;
    }
    GitDoc *d = t->od->git;
    u32 row = rope_offset_to_point(buf_text(t->od->doc->buf), sel_head(editor_primary(t->ed))).row;
    usize edits = buf_text_edit_count(t->od->doc->buf);
    if (t != app->git.blame_tab || row != app->git.blame_row || edits != app->git.blame_edits ||
        !app->git.blame_since) {
        app->git.blame_edits = edits;
        app->git.blame_tab = t;
        app->git.blame_row = row;
        app->git.blame_since = app->now_ns;
        t->view.note[0] = 0;
    }
    if (app->now_ns - app->git.blame_since < BLAME_REST_NS || !d->loaded || !d->in_head ||
        t->view.note[0] || d->edits != edits)
        return;
    if (!d->blame_loaded) {
        load_blame(app, t->od);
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
    eview_init(app, &g->message_view, g->message);
    g->message_view.plain = g->message_view.wrap = true;
}

// Git sees only the disk. An edit that has never been saved is absent from git status too.
static bool save_all_in_repo(App *app, bool *wrote) {
    if (wrote) *wrote = false;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!repo_path(app, od).len || !app_needs_saving(od)) continue;
        if (!app_save_now(app, od)) return false;
        if (wrote) *wrote = true;
    }
    return true;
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
        const char *abs = str_cstr(j->arena, str_fmt(j->arena, "%s/%s", g->top, path));
        OpenDoc *od = app_find_doc(app, abs);
        if (od && app_needs_saving(od) && !app_save_now(app, od)) {
            job_free(j);
            return;
        }
        add(j, "add", "-A", "--", path, NULL);
    }
    run(j);
}

static void stage_all(App *app, bool stage) {
    if (stage && !save_all_in_repo(app, NULL)) return;
    GitJob *j = job_new(app);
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
    const char **cmd = j->commands[0];
    u32 n = 0;
    cmd[n++] = "commit";
    // Signed-off-by, with the name and address git is set up with; an amend adds it once.
    if (app->settings.git.sign_off) cmd[n++] = "-s";
    if (amend) cmd[n++] = "--amend";
    j->count = 1;
    if (amend && !message.len) {
        cmd[n++] = "--no-edit";
    } else {
        if (!os_temp_file(tmp) || !os_write_file(tmp, message)) {
            app_set_status(app, "cannot write to /tmp");
            job_free(j);
            return;
        }
        j->remove = str_cstr(j->arena, str_from_cstr(tmp));
        cmd[n++] = "-F";
        cmd[n++] = j->remove;
    }
    j->after = committed;
    if (run(j)) app_set_status(app, amend ? "amending..." : "committing...");
}

// --- the message, asked of the model ---------------------------------------------------------

#define MESSAGE_DIFF_BUDGET KB(60)

typedef struct MessageJob {
    App *app;
    Arena *arena;
    char *dir;
    bool has_head, ok;
    Str diff, subjects, error;
} MessageJob;

static void wake(void *user) {
    platform_wake();
}

static void message_posted(void *arg) {
    MessageJob *m = arg;
    App *app = m->app;
    Git *g = &app->git;
    g->message_asking = false;
    const AiConfig *config = agent_config(app);
    if (g->closing) {
    } else if (!m->ok) {
        Str why = first_line(m->error);
        app_set_status(app, "git: %.*s", (int)MIN(why.len, 220), why.ptr);
    } else if (!str_trim(m->diff).len) {
        app_set_status(app, "nothing is staged: the message is written from the staged changes");
    } else if (!config || !ai_config_usable(config)) {
        app_set_status(app, "no model is set up (\"ai\" settings)");
    } else {
        Str system, user;
        git_message_prompt(m->diff, m->subjects, MESSAGE_DIFF_BUDGET, m->arena, &system, &user);
        AiConversation conv = {0};
        AiMessage *msg = ai_add_message(&conv, false);
        ai_add_block(msg, AI_TEXT, user, S(""), S(""), false);
        AiRequest req = {.config = config,
                         .model = config->model,
                         .system = system,
                         .conversation = &conv,
                         .max_tokens = 1024};
        if (g->message_call) model_call_free(g->message_call);
        g->message_call = model_call_start(&req, wake, app);
        ai_conversation_free(&conv);
        app_set_status(app, "writing the commit message...");
    }
    app->dirty = true;
    arena_free(m->arena);
    free(m);
}

static void message_work(void *arg) {
    MessageJob *m = arg;
    const char *const diff[] = {"diff",          "--cached",      "--no-color",
                                "--no-ext-diff", "--no-textconv", NULL};
    const char *const log[] = {"log", "-n", "10", "--format=%s", NULL};
    GitResult r = git_run(m->arena, m->dir, diff);
    m->ok = r.code == 0;
    m->diff = r.out;
    m->error = r.err.len ? r.err : str_trim(r.out);
    if (m->ok && m->has_head) {
        r = git_run(m->arena, m->dir, log);
        if (r.code == 0) m->subjects = r.out; // the style is a help, not a need
    }
    pool_post_main(m->app->pool, message_posted, m);
}

// Asks the model for a message for what is staged. Only on request, and only with
// "git.commit_message_ai": the staged changes leave the machine.
static void generate_message(App *app) {
    Git *g = &app->git;
    need_message(app);
    const AiConfig *config = agent_config(app);
    u32 staged = 0;
    for (u32 i = 0; i < g->status.count; i++) staged += is_staged(g->status.files[i]);
    if (!app->settings.git.commit_message_ai) {
        app_set_status(app, "\"git.commit_message_ai\" is off: no model is asked for a message");
    } else if (!config || !ai_config_usable(config)) {
        app_set_status(app, "no model is set up (\"ai\" settings)");
    } else if (!staged) {
        app_set_status(app, "nothing is staged: the message is written from the staged changes");
    } else if (g->message_asking || g->message_call) {
        app_set_status(app, "the message is being written");
    } else {
        MessageJob *m = calloc(1, sizeof *m);
        ASSERT(m);
        m->app = app;
        m->arena = arena_new(0);
        m->dir = str_cstr(m->arena, str_from_cstr(g->top));
        m->has_head = g->status.head.len > 0;
        g->message_asking = true;
        pool_submit_named(app->pool, "Git", message_work, m);
        app_set_status(app, "writing the commit message...");
    }
}

static void message_answer(App *app) {
    Git *g = &app->git;
    ModelStream *st = model_call_stream(g->message_call);
    const char *error = model_call_error(g->message_call);
    ArenaMark scratch = scratch_begin(NULL);
    if (error) {
        app_set_status(app, "no commit message: %s", error);
    } else {
        ByteBuf out = {0};
        for (usize i = 0; i < st->message.blocks.len; i++) {
            const AiBlock *b = &st->message.blocks.items[i];
            if (b->kind == AI_TEXT) array_append(&out, b->text, strlen(b->text));
        }
        Str message = git_message_clean((Str){(const char *)out.items, out.len}, scratch.arena);
        if (!message.len) {
            app_set_status(app, "no commit message: the model's answer was empty");
        } else {
            // Over what was there, as one edit: undo brings it back.
            editor_select_all(g->message);
            editor_insert(g->message, message);
            if (app_side_shown(app, SIDE_GIT)) app->win->focus = FOCUS_COMMIT;
            app_set_status(app, "message written by the model: read it before committing");
        }
        array_free(&out);
    }
    model_call_free(g->message_call);
    g->message_call = NULL;
    scratch_end(scratch);
    app->dirty = true;
}

bool git_writing_message(const App *app) {
    return app->git.message_asking || app->git.message_call;
}

bool git_query(App *app, Str name, Str arg, Arena *arena, Str *out) {
    Git *g = &app->git;
    if (str_eq(name, S("git.message"))) {
        *out = g->message_buf ? rope_to_str(buf_text(g->message_buf), arena) : S("");
    } else if (str_eq(name, S("git.trust"))) {
        *out = str_from_cstr(g->refused);
    } else if (str_eq(name, S("git.message-state"))) {
        *out = g->message_asking || g->message_call ? S("writing") : S("idle");
    } else if (str_eq(name, S("git.blame-column"))) {
        Tab *t = app_text_tab(app);
        *out = !g->blame_gutter ? S("off") : t && t->view.blame_w > 0 ? S("shown") : S("on");
    } else if (str_eq(name, S("git.blame"))) {
        // The cell of a line (from 1) in the blame column, without the age, which moves with
        // the clock; "-" for a line that shows none.
        Tab *t = app_text_tab(app);
        char cell[GIT_BLAME_BYTES] = "";
        u32 line = (u32)strtoul(str_cstr(arena, arg), NULL, 10);
        if (!t || !line || !git_blame_cell(t->od, line - 1, cell, sizeof cell)) {
            *out = S("-");
        } else {
            Str s = str_from_cstr(cell);
            usize sp = s.len;
            while (sp > 0 && s.ptr[sp - 1] != ' ') sp--;
            *out = str_dup(arena, str_trim(str_sub(s, 0, sp)));
            if (!strcmp(cell, "not committed")) *out = S("not committed");
        }
    } else if (str_eq(name, S("git.blame-age"))) {
        // What the bar of a line (from 1) says in the blame column; "-" for a line without one.
        static const char *const k_names[] = {"day", "week", "month", "year", "older"};
        Tab *t = app_text_tab(app);
        u32 line = (u32)strtoul(str_cstr(arena, arg), NULL, 10);
        GitAge age;
        bool drawn = t && t->view.blame_w > 0 && line && git_blame_age(t->od, line - 1, &age);
        *out = drawn ? str_from_cstr(k_names[age]) : S("-");
    } else if (str_eq(name, S("git.pull"))) {
        *out = str_from_cstr(git_pull_command(app->settings.git.pull));
    } else if (str_eq(name, S("git.push"))) {
        *out = str_from_cstr(git_push_command(g->status.upstream, false));
    } else {
        return false;
    }
    return true;
}

// A changed file for a screen reader: its path, what happened to it, whether it is staged.
static void declare_changed_file(App *app, u32 i, GitFile f, RectF row) {
    Git *g = &app->git;
    A11yNode *n = a11y_node(app, f.path, A11Y_LIST_ITEM, f.path, row);
    if (!n) return;
    char what = f.untracked ? '?' : f.conflict ? '!' : f.work != '.' ? f.work : f.index;
    const char *word = what == '?'   ? "untracked"
                       : what == '!' ? "in conflict"
                       : what == 'D' ? "deleted"
                       : what == 'A' ? "added"
                       : what == 'R' ? "renamed"
                                     : "modified";
    ArenaMark scratch = scratch_begin(NULL);
    n->value = a11y_str(a11y_tree(app), str_fmt(scratch.arena, "%s, %s", word,
                                                is_partly(f)   ? "partly staged"
                                                : is_staged(f) ? "staged"
                                                               : "not staged"));
    scratch_end(scratch);
    n->actions = A11Y_PRESS | A11Y_SHOW_MENU;
    n->index = i + 1;
    n->count = g->status.count;
    if (i == g->selected) {
        n->state |= A11Y_SELECTED;
        if (app->win->focus == FOCUS_GIT) n->state |= A11Y_FOCUSED;
    }
}

void git_panel_draw(App *app, RectF area) {
    Git *g = &app->git;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    f32 pad = px(app, UI_PANEL_PAD), rh = m.line_height + px(app, 4);
    need_message(app);
    if (!g->repo) {
        draw_text(r, app->win->ui_fonts, g->checked ? S("not a git repository") : S("..."),
                  area.x + pad, area.y + m.baseline, g_theme.dim, area.x, area.x + area.w);
        return;
    }
    // The message and its button at the bottom, the files above.
    f32 button_h = m.line_height + px(app, 10), box_h = MIN(px(app, 110), area.h * 0.4f);
    g->button = (RectF){area.x + pad, area.y + area.h - button_h - pad, area.w - 2 * pad, button_h};
    g->box = (RectF){area.x + pad, g->button.y - box_h - px(app, 6), area.w - 2 * pad, box_h};
    g->list = (RectF){area.x, area.y, area.w, g->box.y - area.y - px(app, 6)};
    g->row_h = rh;
    f64 max = MAX((f64)g->status.count * rh - g->list.h, 0);
    if (app->win->focus == FOCUS_GIT) {
        f64 y = (f64)g->selected * rh;
        if (y < g->scroll) g->scroll = y;
        if (y + rh > g->scroll + g->list.h) g->scroll = y + rh - g->list.h;
    }
    g->scroll = CLAMP(g->scroll, 0, max);
    gfx_clip(r, &g->list);
    u32 staged = 0;
    a11y_group(app, S("changes"), A11Y_LIST, S("Changed files"), g->list);
    for (u32 i = 0; i < g->status.count; i++) {
        GitFile f = g->status.files[i];
        staged += is_staged(f);
        f32 y = g->list.y + (f32)i * rh - (f32)floor(g->scroll);
        if (y + rh < g->list.y || y > g->list.y + g->list.h) continue;
        declare_changed_file(app, i, f, (RectF){area.x, y, area.w, rh});
        if (i == g->selected && app->win->focus == FOCUS_GIT)
            gfx_rect(r, (RectF){area.x, y, area.w, rh}, g_theme.selection);
        f32 side = px(app, UI_CHECKBOX_SIDE), bx = area.x + pad,
            by = y + roundf((rh - side) * 0.5f);
        ui_checkbox(app, (RectF){bx, by, side, side}, S("Staged"), is_staged(f) && !is_partly(f),
                    is_partly(f));
        if (a11y_tree(app)) {
            ArenaMark scratch = scratch_begin(NULL);
            a11y_label_last(app, str_fmt(scratch.arena, "Stage %.*s", STR_ARG(f.path)));
            scratch_end(scratch);
        }
        char what = f.untracked ? '?' : f.conflict ? '!' : f.work != '.' ? f.work : f.index;
        Color c = what == '!'   ? g_theme.bad
                  : what == 'D' ? g_theme.git_deleted
                  : what == 'M' ? g_theme.git_modified
                                : g_theme.git_added;
        f32 x = bx + side + px(app, 8), base = y + px(app, 2) + m.baseline;
        draw_text(r, app->win->ui_fonts, (Str){&what, 1}, x, base, c, area.x, area.x + area.w);
        // A column as wide as the widest of the letters, whatever the font.
        x += ceilf(text_width(app->win->ui_fonts, S("M"))) + px(app, UI_GAP);
        // The name first: the folders are the less interesting part.
        usize slash = f.path.len;
        while (slash > 0 && f.path.ptr[slash - 1] != '/') slash--;
        x = draw_text(r, app->win->ui_fonts, str_sub(f.path, slash, f.path.len), x, base,
                      g_theme.text, area.x, area.x + area.w - pad);
        draw_text(r, app->win->ui_fonts, str_sub(f.path, 0, slash), x + m.space_width, base,
                  g_theme.dim, area.x, area.x + area.w - pad);
    }
    a11y_group_end(app);
    scrollbar_draw(app, g, g->list, g->scroll, max, 0, 0);
    gfx_clip(r, NULL);
    if (!g->status.count)
        draw_text(r, app->win->ui_fonts, S("nothing to commit"), area.x + pad, area.y + m.baseline,
                  g_theme.dim, area.x, area.x + area.w);
    bool typing = app->win->focus == FOCUS_COMMIT;
    gfx_rect_styled(r, g->box, g_theme.background, px(app, UI_RADIUS), ui_hair(app),
                    typing ? g_theme.cursor : g_theme.panel_border);
    RectF inner = {g->box.x + px(app, 2), g->box.y + px(app, 4), g->box.w - px(app, 4),
                   g->box.h - px(app, 8)};
    eview_update(&g->message_view, 1, m, inner, app->win->scale, app->now_ns);
    g->message_view.focused = typing;
    eview_draw(&g->message_view, r, app->win->fonts, app->win->scale, app->now_ns);
    a11y_editor(app, S("message"), A11Y_TEXT_AREA, S("Commit message"), g->message,
                &g->message_view, g->box, typing);
    bool writing = g->message_asking || g->message_call;
    if (!buf_len(g->message_buf))
        draw_text(r, app->win->ui_fonts,
                  writing ? S("Writing the message\xe2\x80\xa6") : S("Commit message"),
                  inner.x + px(app, 10), inner.y + m.baseline, g_theme.dim, inner.x,
                  inner.x + inner.w);
    // In the box's corner, with the setting on: the message asked of the model.
    g->generate = (RectF){0};
    if (app->settings.git.commit_message_ai && !writing) {
        Str ask = S("Write Message");
        f32 aw = text_width(app->win->ui_fonts, ask);
        g->generate = (RectF){g->box.x + g->box.w - aw - px(app, 10),
                              g->box.y + g->box.h - m.line_height - px(app, 4), aw + px(app, 6),
                              m.line_height + px(app, 2)};
        A11yNode *node = a11y_node(app, S("write"), A11Y_BUTTON, ask, g->generate);
        if (node) node->actions = A11Y_PRESS;
        gfx_rect(r, g->generate, g_theme.background);
        draw_text(r, app->win->ui_fonts, ask, g->generate.x + px(app, 3),
                  g->generate.y + m.baseline, g_theme.accent, g->generate.x,
                  g->generate.x + g->generate.w);
    }
    char label[96];
    snprintf(label, sizeof label, "Commit %u file%s to %.*s", staged, staged == 1 ? "" : "s",
             (int)MIN(g->status.branch.len, 40), g->status.branch.ptr);
    ui_button(app, g->button, str_from_cstr(label), UI_BUTTON_PRIMARY, staged ? 0 : UI_DISABLED);
}

void git_panel_click(App *app, f32 x, f32 y, u32 clicks) {
    Git *g = &app->git;
    if (!g->repo) return;
    if (rect_contains(g->button, x, y)) {
        commit(app, false);
    } else if (g->generate.w > 0 && rect_contains(g->generate, x, y)) {
        generate_message(app);
    } else if (rect_contains(g->box, x, y)) {
        app->win->focus = FOCUS_COMMIT;
        eview_mouse_down(&g->message_view, x, y, clicks, false, false);
        eview_mouse_up(&g->message_view);
    } else if (rect_contains(g->list, x, y)) {
        u32 row = (u32)(((f64)(y - g->list.y) + g->scroll) / g->row_h);
        app->win->focus = FOCUS_GIT;
        if (row >= g->status.count) return;
        g->selected = row;
        if (x < g->list.x + px(app, 28))
            toggle_file(app, row);
        else
            open_diff(app, g->status.files[row].path);
    }
}

Color git_tree_color(App *app, Str abs, bool is_dir, Color normal) {
    const Git *g = &app->git;
    Str top = str_from_cstr(g->top);
    if (!g->repo || !str_starts_with(abs, top)) return normal;
    // The repository's own folder holds every change; anything else is inside it.
    bool whole = abs.len == top.len;
    if (!whole && abs.ptr[top.len] != '/') return normal;
    if (whole && !is_dir) return normal;
    Str path = whole ? S("") : str_sub(abs, top.len + 1, abs.len);
    for (u32 i = 0; i < g->status.count; i++) {
        GitFile f = g->status.files[i];
        Str rel = f.path;
        bool hit =
            whole    ? true
            : is_dir ? str_starts_with(rel, path) && rel.len > path.len && rel.ptr[path.len] == '/'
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

static void reload_repo_docs(App *app, GitJob *j);

static void switch_answer(App *app, const PickItem *item, Str text) {
    text = str_trim(text);
    GitJob *j = job_new(app);
    if (item->label[0])
        add(j, "switch", str_cstr(j->arena, str_from_cstr(item->label)), NULL, NULL, NULL);
    else if (text.len)
        add(j, "switch", "-c", str_cstr(j->arena, text), NULL, NULL);
    j->done = item->label[0] ? "switched branch" : "created a branch";
    j->after = reload_repo_docs; // the files of the other branch, without waiting for the watcher
    if (j->count)
        run(j);
    else
        job_free(j);
}

// A remote branch: its local branch, made to follow it when there is none yet. The name after
// the remote's is the local one ("origin/topic" gives "topic"), as git itself guesses.
static void remote_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Str name = str_from_cstr(item->label);
    usize slash = str_find_char(name, '/');
    if (!item->icon || slash == STR_NPOS || slash + 1 >= name.len) return;
    GitJob *j = job_new(app);
    add(j, "switch", "--guess", str_cstr(j->arena, str_sub(name, slash + 1, name.len)), NULL, NULL);
    j->done = "switched branch";
    j->after = reload_repo_docs;
    run(j);
}

// A tag is not a branch: its commit is checked out with no branch (detached).
static void tag_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (!item->icon) return;
    GitJob *j = job_new(app);
    add(j, "switch", "--detach", str_cstr(j->arena, str_from_cstr(item->label)), NULL, NULL);
    j->done = "checked out the tag, on no branch";
    j->after = reload_repo_docs;
    run(j);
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

enum { TAB_BRANCHES, TAB_STASHES, TAB_REMOTE, TAB_TAGS };
static const char *const k_branch_tabs[] = {"Branches", "Stashes", "Remote", "Tags"};

static void branch_tab(App *app, u32 tab);

// The picker is still the branch picker, on this tab: a list that comes back late is dropped.
static bool on_branch_tab(App *app, u32 tab) {
    return app->win->picker.open && app->win->picker.on_tab == branch_tab &&
           app->win->picker.tab == tab;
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
    Picker *p = &app->win->picker;
    p->seen_edits = (usize)-1; // filters the new list with what is typed
    app->dirty = true;
}

static void branches_ready(App *app, GitJob *j) {
    Picker *p = &app->win->picker;
    if (!p->open || p->on_tab != branch_tab) {
        picker_open_list(app, "Switch or type to create a branch\xe2\x80\xa6", switch_answer);
        p->two_lines = true;
        p->tab_count = ARRAY_LEN(k_branch_tabs);
        for (u32 i = 0; i < p->tab_count; i++) p->tabs[i] = k_branch_tabs[i];
        p->on_tab = branch_tab;
        p->anchor = app->win->title_branch;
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
    Picker *p = &app->win->picker;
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

// Remote branches or tags, listed as the local branches are.
static void refs_ready(App *app, GitJob *j) {
    Picker *p = &app->win->picker;
    bool tags = p->tab == TAB_TAGS;
    if (!on_branch_tab(app, TAB_REMOTE) && !on_branch_tab(app, TAB_TAGS)) return;
    snprintf(p->title, sizeof p->title,
             tags ? "Check out a tag\xe2\x80\xa6" : "Switch to a remote branch\xe2\x80\xa6");
    snprintf(p->header, sizeof p->header, tags ? "Tags" : "Remote Branches");
    p->create_hint[0] = 0;
    p->accept = tags ? tag_answer : remote_answer;
    p->free_text = false;
    p->preselect = 0;
    array_clear(&p->all);
    GitBranch *b;
    u32 n = git_parse_branches(j->result.out, j->arena, &b);
    for (u32 i = 0; i < n; i++) {
        // "origin/HEAD" (listed as "origin") only says which branch a clone starts on.
        if (!tags && str_find_char(b[i].name, '/') == STR_NPOS) continue;
        if (!tags && str_ends_with(b[i].name, S("/HEAD"))) continue;
        PickItem item = {.ref = (u32)p->all.len, .icon = UI_BRANCH + 1};
        snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(b[i].name.len, 300),
                 b[i].name.ptr);
        Str parts[] = {b[i].author, b[i].when, b[i].subject};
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
    array_clear(&app->win->picker.all);
    list_ready(app);
    if (tab == TAB_BRANCHES) {
        load_branches(app);
        return;
    }
    GitJob *j = job_new(app);
    if (tab == TAB_STASHES) {
        add(j, "stash", "list", "--format=" GIT_STASH_FORMAT, NULL, NULL);
        j->after = stashes_ready;
    } else {
        add(j, "for-each-ref", tab == TAB_TAGS ? "--sort=-creatordate" : "--sort=-committerdate",
            "--format=" GIT_BRANCH_FORMAT, tab == TAB_TAGS ? "refs/tags" : "refs/remotes", NULL);
        j->after = refs_ready;
    }
    run(j);
}

static void pick_branch(App *app) {
    load_branches(app);
}

// --- stashes -------------------------------------------------------------------------------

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
    bool wrote;
    if (!save_all_in_repo(app, &wrote)) return;
    if (!wrote && !app->git.status.count) {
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
    if (strcmp(verb, "drop") != 0 && !save_all_in_repo(app, NULL)) return;
    GitJob *j = job_new(app);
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
    array_clear(&app->win->picker.all); // what an earlier list left
    Picker *p = &app->win->picker;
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
    if (od->load || doc_disk_state(od->doc) != DISK_UNCHANGED) {
        app_set_status(app, od->load ? "still loading" : "not resolved: the file changed on disk");
        return;
    }
    if (app_needs_saving(od) && !app_save_now(app, od)) return;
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
    if (!save_all_in_repo(app, NULL)) return;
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
    // A search leaves out the commits between those it finds: each is drawn alone, with no
    // lines to parents that are not listed.
    for (u32 i = 0; g->log_filter[0] && i < n; i++) c[i].parent_count = 0;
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
    if (!n) all = g->log_filter[0] ? S("no commits match the search\n") : S("no commits\n");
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
    // In front already when the log is searched or read again from its own tab: showing it
    // then would open a second tab of it.
    Tab *t = app_text_tab(app);
    if (!t || t->od != od) app_show_doc(app, od);
    t = app_text_tab(app);
    if (t && t->od == od) editor_set_cursor(t->ed, 0);
    app->win->focus = FOCUS_EDITOR;
    if (g->log_filter[0])
        app_set_status(app, "%u commit%s for \"%s\"; Search Log with nothing shows them all", n,
                       n == 1 ? "" : "s", g->log_filter);
    else
        app_set_status(app, "%u commit%s; Enter shows the commit of the line", n,
                       n == 1 ? "" : "s");
}

static void open_log(App *app) {
    if (!app->git.status.head.len) {
        app_set_status(app, "there are no commits yet");
        return;
    }
    GitJob *j = job_new(app);
    // Full names tell a branch from a remote one, whatever their names.
    const char *const args[] = {"log", "--topo-order",  "--decorate=full",
                                "-n",  LOG_MAX_COMMITS, "--format=" GIT_LOG_FORMAT,
                                NULL};
    const char *const revisions[] = {"--branches", "--remotes", "--tags", "HEAD", NULL};
    const char **cmd = j->commands[0];
    u32 n = 0;
    for (u32 i = 0; args[i]; i++) cmd[n++] = args[i];
    const char *option = NULL, *path = NULL;
    if (!git_log_filter(str_from_cstr(app->git.log_filter), j->arena, &option, &path))
        app->git.log_filter[0] = 0;
    if (option) {
        cmd[n++] = "--fixed-strings";
        cmd[n++] = "--regexp-ignore-case";
        cmd[n++] = option;
    }
    for (u32 i = 0; revisions[i]; i++) cmd[n++] = revisions[i];
    if (path) {
        cmd[n++] = "--";
        cmd[n++] = path;
    }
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

static void log_search_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    snprintf(app->git.log_filter, sizeof app->git.log_filter, "%.*s",
             (int)MIN(str_trim(text).len, sizeof app->git.log_filter - 1), str_trim(text).ptr);
    open_log(app);
}

// The two ends of the selection in the log, compared: what the newer commit has that the
// older has not.
static void log_compare(App *app) {
    Tab *t = app_text_tab(app);
    Git *g = &app->git;
    if (!t || !git_is_log(app, t->od)) {
        app_set_status(app, "select from one commit to another in the Git Log");
        return;
    }
    SelRange s = editor_primary(t->ed);
    const Rope *rope = buf_text(t->od->doc->buf);
    u32 a = rope_offset_to_point(rope, MIN(s.start, s.end)).row,
        b = rope_offset_to_point(rope, MAX(s.start, s.end)).row;
    if (a == b || b >= g->log_count) {
        app_set_status(app, "select from one commit to another in the Git Log");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    // The log is newest first: the lower line is the older commit.
    review_open(
        app,
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s..%.*s", STR_ARG(g->log_hashes[b]),
                                        STR_ARG(g->log_hashes[a]))),
        S(""));
    scratch_end(scratch);
}

// git log -L of the lines selected, as they are in the last commit.
static void line_history(App *app) {
    Tab *t = app_text_tab(app);
    Str rel = t && !t->od->multi ? repo_path(app, t->od) : S("");
    if (!rel.len || !t->od->git || !t->od->git->in_head) {
        app_set_status(app, "the history of lines is for a file that is committed");
        return;
    }
    SelRange s = editor_primary(t->ed);
    const Rope *rope = buf_text(t->od->doc->buf);
    u32 a = rope_offset_to_point(rope, MIN(s.start, s.end)).row,
        b = rope_offset_to_point(rope, MAX(s.start, s.end)).row;
    if (b > a && rope_offset_to_point(rope, MAX(s.start, s.end)).col == 0) b--;
    ArenaMark scratch = scratch_begin(NULL);
    Str range = str_fmt(scratch.arena, "-L%u,%u:%.*s", a + 1, b + 1, STR_ARG(rel));
    Str cmd = str_fmt(scratch.arena, "git log %.*s", STR_ARG(tasks_quote(scratch.arena, range)));
    in_terminal(app, "git log -L", str_cstr(scratch.arena, cmd));
    scratch_end(scratch);
}

// --- merging and rebasing onto a branch ---------------------------------------------------

#define GIT_REF_FORMAT                                                                             \
    "%(HEAD)%00%(refname)%00%(authorname)%00%(committerdate:relative)%00%(contents:subject)"

static void onto_done(App *app, GitJob *j) {
    reload_repo_docs(app, j);
    if (j->result.code != 0 && (str_find(j->result.out, S("CONFLICT")) != STR_NPOS ||
                                str_find(j->result.err, S("CONFLICT")) != STR_NPOS))
        app_set_status(app, "conflicts: resolve them, then Continue Merge or Rebase, or Abort");
}

static void onto_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (!item->icon) return;
    bool rebase = app->git.onto_rebase;
    // What is only in the editor would be lost under files git rewrites.
    if (!save_all_in_repo(app, NULL)) return;
    GitJob *j = job_new(app);
    char *name = str_cstr(j->arena, str_from_cstr(item->label));
    if (rebase)
        add(j, "rebase", name, NULL, NULL, NULL);
    else
        add(j, "merge", "--no-edit", name, NULL, NULL);
    j->done = rebase ? "rebased onto the branch" : "merged the branch";
    j->after = onto_done;
    j->always = true;
    run(j);
}

static void onto_ready(App *app, GitJob *j) {
    Picker *p = &app->win->picker;
    bool rebase = app->git.onto_rebase;
    char title[120];
    snprintf(title, sizeof title,
             rebase ? "Rebase %.*s onto\xe2\x80\xa6" : "Merge into %.*s\xe2\x80\xa6",
             (int)MIN(app->git.status.branch.len, 60), app->git.status.branch.ptr);
    picker_open_list(app, title, onto_answer);
    p->two_lines = true;
    array_clear(&p->all);
    GitBranch *b;
    u32 n = git_parse_branches(j->result.out, j->arena, &b);
    for (u32 i = 0; i < n; i++) {
        Str name = b[i].name;
        bool remote = str_starts_with(name, S("refs/remotes/"));
        if (b[i].head || str_ends_with(name, S("/HEAD"))) continue;
        name = str_sub(name,
                       remote                                    ? 13
                       : str_starts_with(name, S("refs/heads/")) ? 11
                                                                 : 0,
                       name.len);
        PickItem item = {.ref = (u32)p->all.len, .icon = UI_BRANCH + 1};
        snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(name.len, 300), name.ptr);
        snprintf(item.detail, sizeof item.detail, "%s", remote ? "remote" : "");
        Str parts[] = {b[i].author, b[i].when, b[i].subject};
        join_dots(item.sub, sizeof item.sub, parts, ARRAY_LEN(parts));
        array_push(&p->all, item);
    }
    list_ready(app);
    if (!p->all.len) app_set_status(app, "there is no other branch");
}

static void pick_onto(App *app, bool rebase) {
    if (under_way(app)) {
        app_set_status(app, "a %s is under way: continue or abort it first", under_way(app));
        return;
    }
    app->git.onto_rebase = rebase;
    GitJob *j = job_new(app);
    add(j, "for-each-ref", "--sort=-committerdate", "--format=" GIT_REF_FORMAT, "refs/heads",
        "refs/remotes");
    j->after = onto_ready;
    run(j);
}

// --- interactive rebase -------------------------------------------------------------------
//
// In two runs of git. The first asks git for the list of a rebase and gives it up at once: the
// sequence editor is a command that copies the list out and fails, which git takes as "do not
// rebase" and leaves everything as it was. The list is then changed in a read-only tab, and the
// second run hands git that list through a sequence editor that copies it in.

bool git_is_rebase(App *app, const OpenDoc *od) {
    return od && od == app->git.rebase_doc;
}

static void rebase_forget(App *app) {
    Git *g = &app->git;
    array_free(&g->rebase_todo);
    if (g->rebase_arena) arena_free(g->rebase_arena);
    g->rebase_arena = NULL;
    g->rebase_text = S("");
}

void git_doc_closing(App *app, OpenDoc *od) {
    if (app->git.rebase_doc != od) return;
    app->git.rebase_doc = NULL;
    rebase_forget(app);
}

static bool refuse_rebase_edit(void *user, u32 start, u32 end, Str text) {
    UNUSED(start);
    UNUSED(end);
    UNUSED(text);
    app_set_status(user, "p pick, r reword, e edit, s squash, f fixup, d drop, Alt+Up and "
                         "Alt+Down move, Cmd+Enter starts the rebase");
    return false;
}

// The list as the tab shows it, one entry per line: the action, the hash, the subject. A line
// git is given back as it is (exec, break, label...) shows whole, without an action.
static void rebase_show(App *app, u32 cursor_row) {
    Git *g = &app->git;
    ArenaMark scratch = scratch_begin(NULL);
    LogText lt = {0};
    for (usize i = 0; i < g->rebase_todo.len; i++) {
        const RebaseEntry *e = &g->rebase_todo.items[i];
        if (e->action == REBASE_OTHER) {
            log_put(&lt, S("        "), SYN_none);
            log_put(&lt, e->text, SYN_comment);
        } else {
            static const u8 styles[] = {
                [REBASE_PICK] = SYN_keyword,  [REBASE_REWORD] = SYN_function,
                [REBASE_EDIT] = SYN_function, [REBASE_SQUASH] = SYN_string,
                [REBASE_FIXUP] = SYN_string,  [REBASE_DROP] = SYN_comment,
            };
            bool gone = e->action == REBASE_DROP;
            Str name = rebase_action_name(e->action);
            log_put(&lt, str_fmt(scratch.arena, "%-7.*s ", STR_ARG(name)), styles[e->action]);
            log_put(&lt, e->hash, gone ? SYN_comment : SYN_number);
            log_put(&lt, S("  "), SYN_none);
            log_put(&lt, e->subject, gone ? SYN_comment : SYN_none);
        }
        log_put(&lt, S("\n"), SYN_none);
    }
    Str all = {(const char *)lt.text.items, lt.text.len};
    OpenDoc *od = g->rebase_doc;
    if (od) {
        buf_set_edit_filter(od->doc->buf, NULL, NULL);
        Replacement rep = {0, buf_len(od->doc->buf), all};
        app_edit_doc(app, od, &rep, 1);
    } else {
        od = g->rebase_doc = app_add_revision(app, all, "Interactive Rebase", "rebase.txt");
    }
    buf_set_edit_filter(od->doc->buf, refuse_rebase_edit, app);
    if (od->token_arena) arena_free(od->token_arena);
    od->token_arena = arena_new(0);
    od->token_count = (u32)lt.tokens.len;
    od->tokens = arena_alloc_n(od->token_arena, LspToken, lt.tokens.len + 1);
    if (lt.tokens.len) memcpy(od->tokens, lt.tokens.items, lt.tokens.len * sizeof(LspToken));
    od->token_edits = buf_text_edit_count(od->doc->buf);
    array_free(&lt.text);
    array_free(&lt.tokens);
    Tab *t = app_text_tab(app);
    if (!t || t->od != od) app_show_doc(app, od);
    t = app_text_tab(app);
    if (t && t->od == od)
        editor_set_cursor(t->ed, rope_line_start(buf_text(od->doc->buf),
                                                 MIN(cursor_row, (u32)g->rebase_todo.len)));
    app->win->focus = FOCUS_EDITOR;
    scratch_end(scratch);
}

// The entry of the cursor's line in the list; -1 when the list is not the tab.
static i64 rebase_row(App *app) {
    Tab *t = app_text_tab(app);
    if (!t || !git_is_rebase(app, t->od)) return -1;
    u32 row = rope_offset_to_point(buf_text(t->od->doc->buf), sel_head(editor_primary(t->ed))).row;
    return row < app->git.rebase_todo.len ? (i64)row : -1;
}

typedef struct RebaseJob {
    App *app;
    Arena *arena;
    char *dir;
    char commit[80];
    Str todo, error, head;
    bool root;
} RebaseJob;

static void rebase_listed(void *arg) {
    RebaseJob *r = arg;
    App *app = r->app;
    Git *g = &app->git;
    g->busy = false;
    if (g->closing) {
    } else if (!r->todo.len) {
        Str why = first_line(r->error);
        app_set_status(app, "git: %.*s", (int)MIN(why.len, 220), why.ptr);
    } else {
        rebase_forget(app);
        g->rebase_arena = r->arena;
        r->arena = NULL;
        g->rebase_text = r->todo;
        snprintf(g->rebase_head, sizeof g->rebase_head, "%.*s", (int)MIN(r->head.len, 79),
                 r->head.ptr);
        if (r->root)
            snprintf(g->rebase_onto, sizeof g->rebase_onto, "--root");
        else
            snprintf(g->rebase_onto, sizeof g->rebase_onto, "%s^", r->commit);
        if (!rebase_parse(g->rebase_text, &g->rebase_todo) || !g->rebase_todo.len) {
            rebase_forget(app);
            app_set_status(app, "git gave no list of commits to rebase");
        } else {
            rebase_show(app, 0);
            app_set_status(app,
                           "%u line%s, oldest first: p r e s f d choose what happens to a "
                           "commit, Alt+Up and Alt+Down move it, Cmd+Enter starts",
                           (u32)g->rebase_todo.len, g->rebase_todo.len == 1 ? "" : "s");
        }
    }
    refresh(app);
    if (r->arena) arena_free(r->arena);
    free(r);
}

static void rebase_list_work(void *arg) {
    RebaseJob *r = arg;
    char out[] = "/tmp/wye-rebase-XXXXXX";
    const char *parent = str_cstr(r->arena, str_fmt(r->arena, "%s^", r->commit));
    GitResult p =
        git_run(r->arena, r->dir, (const char *[]){"rev-parse", "-q", "--verify", parent, NULL});
    r->root = p.code != 0;
    GitResult h = git_run(r->arena, r->dir, (const char *[]){"rev-parse", "HEAD", NULL});
    r->head = str_trim(h.out);
    if (!os_temp_file(out)) {
        r->error = S("cannot write to /tmp");
    } else {
        // The path is one mkstemp made: no quote in it.
        const char *editor = str_cstr(
            r->arena,
            str_fmt(r->arena, "sequence.editor=sh -c 'cat \"$1\" > \"%s\"; exit 1' sh", out));
        GitResult g = git_run(
            r->arena, r->dir,
            (const char *[]){"-c", editor, "rebase", "-i", r->root ? "--root" : parent, NULL});
        os_read_file(r->arena, out, &r->todo);
        os_remove_file(out);
        // The editor failing is how the list was got; anything said before it is why none was.
        r->error = g.err.len ? g.err : str_trim(g.out);
    }
    pool_post_main(r->app->pool, rebase_listed, r);
}

// The list of the rebase that makes again the commit given and those after it.
static void rebase_list(App *app, Str commit) {
    Git *g = &app->git;
    if (under_way(app)) {
        app_set_status(app, "a %s is under way: continue or abort it first", under_way(app));
        return;
    }
    if (g->busy) {
        app_set_status(app, "git is still busy");
        return;
    }
    if (!commit.len || commit.len >= 79) return;
    // git refuses to rebase over changes that are not committed: say it before asking.
    if (!save_all_in_repo(app, NULL)) return;
    RebaseJob *r = calloc(1, sizeof *r);
    ASSERT(r);
    r->app = app;
    r->arena = arena_new(0);
    r->dir = str_cstr(r->arena, str_from_cstr(g->top));
    snprintf(r->commit, sizeof r->commit, "%.*s", STR_ARG(commit));
    g->busy = true;
    pool_submit_named(app->pool, "Git", rebase_list_work, r);
}

static void rebase_from_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref < app->git.log_count && item->icon)
        rebase_list(app, app->git.log_hashes[item->ref]);
}

// The last commits of the branch, to choose where the rebase starts.
static void rebase_from_ready(App *app, GitJob *j) {
    Git *g = &app->git;
    GitCommit *c;
    u32 n = git_parse_log(j->result.out, j->arena, &c);
    picker_open_list(app, "Rebase from which commit (it and those after it are listed)",
                     rebase_from_answer);
    Picker *p = &app->win->picker;
    array_clear(&p->all);
    // The hashes are kept where the log keeps its own, unless the log's tab has them.
    if (!g->log_doc) {
        if (g->log_arena) arena_free(g->log_arena);
        g->log_arena = arena_new(0);
        g->log_hashes = arena_alloc_n(g->log_arena, Str, n + 1);
        g->log_count = n;
    }
    for (u32 i = 0; i < n; i++) {
        PickItem item = {.ref = i, .icon = UI_BRANCH + 1};
        snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(c[i].subject.len, 300),
                 c[i].subject.ptr);
        snprintf(item.detail, sizeof item.detail, "%.*s", (int)MIN(c[i].hash.len, 7),
                 c[i].hash.ptr);
        if (g->log_doc) {
            // The log's own list is of every branch: find the commit there, or leave it out.
            u32 k = 0;
            while (k < g->log_count && !str_eq(g->log_hashes[k], c[i].hash)) k++;
            if (k == g->log_count) continue;
            item.ref = k;
        } else {
            g->log_hashes[i] = str_dup(g->log_arena, c[i].hash);
        }
        array_push(&p->all, item);
    }
    list_ready(app);
}

static void rebase_interactive(App *app) {
    Str hash = log_commit(app);
    if (hash.len) {
        rebase_list(app, hash);
        return;
    }
    GitJob *j = job_new(app);
    const char *const args[] = {
        "log", "--first-parent", "-n", "50", "--format=" GIT_LOG_FORMAT, "HEAD", NULL};
    for (u32 i = 0; args[i]; i++) j->commands[0][i] = args[i];
    j->count = 1;
    j->after = rebase_from_ready;
    run(j);
}

static void rebase_set(App *app, int action) {
    Git *g = &app->git;
    i64 row = rebase_row(app);
    if (row < 0) {
        app_set_status(app, "put the cursor on a commit of the Interactive Rebase list");
    } else if (!rebase_set_action(&g->rebase_todo, (u32)row, (RebaseAction)action)) {
        app_set_status(app, "this line is not a commit: it is given to git as it is");
    } else {
        rebase_show(app, (u32)row);
        // On to the next line, as when going down a list.
        if ((usize)row + 1 < g->rebase_todo.len) rebase_show(app, (u32)row + 1);
    }
}

static void rebase_move_entry(App *app, int by) {
    Git *g = &app->git;
    i64 row = rebase_row(app);
    i64 to = row + by;
    if (row < 0) {
        app_set_status(app, "put the cursor on a commit of the Interactive Rebase list");
    } else if (to < 0 || to >= (i64)g->rebase_todo.len) {
        app_set_status(app, by < 0 ? "it is the first already" : "it is the last already");
    } else if (!rebase_move(&g->rebase_todo, (u32)row, (u32)to)) {
        app_set_status(app, "this line is not a commit: it stays where it is");
    } else {
        rebase_show(app, (u32)to);
    }
}

// The list has been handed to git: its tab goes, without a question about its text.
static void rebase_close(App *app) {
    Pane *p = app->win->active_pane;
    if (p->tabs.len && p->tabs.items[p->active]->od == app->git.rebase_doc)
        app_close_tab(app, p, p->active, true);
}

static void rebase_done(App *app, GitJob *j) {
    reload_repo_docs(app, j);
    if (j->result.code == 0) {
        Tab *t = app_text_tab(app);
        if (t && git_is_rebase(app, t->od)) rebase_close(app);
    } else if (str_find(j->result.out, S("CONFLICT")) != STR_NPOS ||
               str_find(j->result.err, S("CONFLICT")) != STR_NPOS) {
        app_set_status(app, "conflicts: resolve them, then Continue Merge or Rebase, or Abort");
    } else if (!str_trim(j->result.out).len && !str_trim(j->result.err).len) {
        // The check before the rebase says nothing when it fails.
        app_set_status(app, "the branch moved since this list was made: ask for it again");
    }
}

static void rebase_start(App *app) {
    Git *g = &app->git;
    if (!g->rebase_doc || !g->rebase_todo.len) {
        app_set_status(app, "there is no list of an interactive rebase: Git > Interactive Rebase");
        return;
    }
    if (g->busy) {
        app_set_status(app, "git is still busy");
        return;
    }
    if (!str_eq(str_from_cstr(g->rebase_head), g->status.head)) {
        app_set_status(app, "the branch moved since this list was made: ask for it again");
        return;
    }
    u32 index = 0;
    RebaseProblem problem = rebase_validate(&g->rebase_todo, &index);
    if (problem != REBASE_OK) {
        Str why = rebase_problem_text(problem);
        app_set_status(app, "%.*s", STR_ARG(why));
        if (problem != REBASE_NOTHING_TO_DO) rebase_show(app, index);
        return;
    }
    // A message to write, a stop to make, a command to run: those need a terminal, where an
    // editor can open and the rebase be seen. A list of picks, fixups and drops needs none.
    bool terminal = false;
    for (usize i = 0; i < g->rebase_todo.len; i++) {
        RebaseAction a = g->rebase_todo.items[i].action;
        terminal |=
            a == REBASE_REWORD || a == REBASE_EDIT || a == REBASE_SQUASH || a == REBASE_OTHER;
    }
    if (!save_all_in_repo(app, NULL)) return;
    GitJob *j = job_new(app);
    char tmp[] = "/tmp/wye-rebase-XXXXXX";
    if (!os_temp_file(tmp) || !os_write_file(tmp, rebase_serialize(&g->rebase_todo, j->arena))) {
        app_set_status(app, "cannot write to /tmp");
        job_free(j);
        return;
    }
    const char *editor = str_cstr(j->arena, str_fmt(j->arena, "sequence.editor=cp %s", tmp));
    if (terminal) {
        // Only if the branch is still where the list was made: a commit made since would
        // not be in the list, and so would be left out of the branch.
        Str cmd = str_fmt(j->arena,
                          "if [ \"$(git rev-parse HEAD)\" = %s ]; then git -c %.*s rebase -i %s; "
                          "else echo 'the branch moved since the list was made: nothing was "
                          "done'; fi; rm -f %s",
                          g->rebase_head, STR_ARG(tasks_quote(j->arena, str_from_cstr(editor))),
                          g->rebase_onto, tmp);
        in_terminal(app, "git rebase", str_cstr(j->arena, cmd));
        Tab *t = app_text_tab(app);
        if (t && git_is_rebase(app, t->od)) rebase_close(app);
        job_free(j);
        return;
    }
    // First, that the branch is still where the list was made, whatever the status last read
    // says: each is an ancestor of the other only when they are the same commit.
    char *head = str_cstr(j->arena, str_from_cstr(g->rebase_head));
    add(j, "merge-base", "--is-ancestor", head, "HEAD", NULL);
    add(j, "merge-base", "--is-ancestor", "HEAD", head, NULL);
    const char **cmd = j->commands[2];
    u32 n = 0;
    cmd[n++] = "-c";
    cmd[n++] = editor;
    cmd[n++] = "-c";
    cmd[n++] = "core.editor=true"; // nothing here writes a message: no editor is to open
    cmd[n++] = "rebase";
    cmd[n++] = "-i";
    cmd[n++] = str_cstr(j->arena, str_from_cstr(g->rebase_onto));
    j->count = 3;
    j->remove = str_cstr(j->arena, str_from_cstr(tmp));
    j->done = "rebased";
    j->after = rebase_done;
    j->always = true;
    if (run(j)) app_set_status(app, "rebasing...");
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
    if (!strcmp(action, "git-log-search")) return app->git.status.head.len > 0;
    if (!strcmp(action, "git-rebase-interactive"))
        return app->git.status.head.len > 0 && !under_way(app);
    if (!strncmp(action, "git-log-", 8)) return log_commit(app).len > 0;
    if (!strcmp(action, "git-merge-branch") || !strcmp(action, "git-rebase-branch"))
        return app->git.status.head.len > 0 && !under_way(app);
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

// --- fetch, pull and push ------------------------------------------------------------------
//
// They run in the background, where git can ask nothing: one that fails says why, and can be
// run again in a terminal, where git asks for a password.

typedef struct RemoteJob {
    App *app;
    Arena *arena;
    char *dir;
    const char *args[12];
    GitResult result;
} RemoteJob;

static Str last_line(Str s) {
    s = str_trim(s);
    usize start = s.len;
    while (start && s.ptr[start - 1] != '\n') start--;
    return str_sub(s, start, s.len);
}

static void failed_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 1) in_terminal(app, app->git.remote_label, app->git.remote_command);
}

static void remote_done(void *arg) {
    RemoteJob *j = arg;
    App *app = j->app;
    Git *g = &app->git;
    g->remote_busy = false;
    const char *label = g->remote_label;
    if (j->result.code != 0) {
        // git's last line is the one that says what went wrong ("fatal: ...").
        Str why = last_line(j->result.err.len ? j->result.err : j->result.out);
        app_set_status(app, "%s failed: %.*s", label, (int)MIN(why.len, 200), why.ptr);
        static const char *const choices[] = {"Close", "Run in a Terminal"};
        char title[300];
        snprintf(title, sizeof title, "%s failed: %.*s", label, (int)MIN(why.len, 200), why.ptr);
        if (!g->closing) app_ask(app, title, choices, 2, failed_answer);
    } else {
        // What a pull did is on the last line of what it wrote: "Already up to date.".
        Str said = last_line(j->result.out);
        app_set_status(app, "%s: %.*s", label, (int)MIN(said.len ? said.len : 4, 200),
                       said.len ? said.ptr : "done");
    }
    g->bases_stale = true;
    refresh(app);
    arena_free(j->arena);
    free(j);
}

static void remote_work(void *arg) {
    RemoteJob *j = arg;
    j->result = git_run_remote(j->arena, j->dir, j->args);
    pool_post_main(j->app->pool, remote_done, j);
}

// `command` is git's command line as a terminal would take it, of plain words: "git push".
static void remote_run(App *app, const char *label, const char *command) {
    Git *g = &app->git;
    if (g->remote_busy) {
        app_set_status(app, "%s is still running", g->remote_label);
        return;
    }
    RemoteJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->arena = arena_new(0);
    j->dir = str_cstr(j->arena, str_from_cstr(g->top));
    u32 n = 0;
    for (Str rest = str_from_cstr(command); rest.len && n + 1 < ARRAY_LEN(j->args);) {
        usize sp = MIN(str_find_char(rest, ' '), rest.len);
        Str word = str_sub(rest, 0, sp);
        rest = str_sub(rest, MIN(sp + 1, rest.len), rest.len);
        // The command's own "git" is the program.
        if (word.len && !(n == 0 && str_eq(word, S("git"))))
            j->args[n++] = str_cstr(j->arena, word);
    }
    snprintf(g->remote_label, sizeof g->remote_label, "%s", label);
    snprintf(g->remote_command, sizeof g->remote_command, "%s", command);
    g->remote_busy = true;
    app_set_status(app, "%s…", label);
    pool_submit_named(app->pool, "Git", remote_work, j);
}

static void force_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref != 1) return;
    remote_run(app, "git push", git_push_command(app->git.status.upstream, true));
}

void act_git(App *app, int what, int b) {
    Git *g = &app->git;
    if (what == GIT_PANEL) {
        need_message(app);
        bool here = app_side_shown(app, SIDE_GIT) &&
                    (app->win->focus == FOCUS_GIT || app->win->focus == FOCUS_COMMIT);
        // Again: back to the files when they share the dock, else the dock hides.
        if (!here)
            app_show_side(app, SIDE_GIT);
        else if (app_side_dock(app, SIDE_FILES) == app_side_dock(app, SIDE_GIT))
            app_show_side(app, SIDE_FILES);
        else
            app_hide_side(app, SIDE_GIT);
        app->win->focus = here ? FOCUS_EDITOR : FOCUS_GIT;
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
        app->win->focus = app->win->focus == FOCUS_COMMIT ? FOCUS_GIT : FOCUS_COMMIT;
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
    case GIT_UNSTAGE_LINES:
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
    case GIT_PUSH:
        remote_run(app, "git push", git_push_command(g->status.upstream, false));
        break;
    case GIT_PUSH_FORCE: {
        static const char *const choices[] = {"Cancel", "Force push"};
        char title[220];
        snprintf(title, sizeof title,
                 "Force push %.*s? The remote branch is replaced, unless it moved since the last "
                 "fetch.",
                 (int)MIN(g->status.branch.len, 60), g->status.branch.ptr);
        app_ask(app, title, choices, 2, force_answer);
        break;
    }
    case GIT_PULL:
        remote_run(app, "git pull", git_pull_command(app->settings.git.pull));
        break;
    case GIT_PULL_BY_REBASE:
        remote_run(app, "git pull", git_pull_command(GIT_PULL_REBASE));
        break;
    case GIT_PULL_BY_MERGE:
        remote_run(app, "git pull", git_pull_command(GIT_PULL_MERGE));
        break;
    case GIT_GENERATE_MESSAGE:
        generate_message(app);
        break;
    case GIT_REBASE_INTERACTIVE:
        rebase_interactive(app);
        break;
    case GIT_REBASE_SET:
        rebase_set(app, b);
        break;
    case GIT_REBASE_MOVE:
        rebase_move_entry(app, b);
        break;
    case GIT_REBASE_START:
        rebase_start(app);
        break;
    case GIT_LOG_SEARCH:
        picker_open(app, PICK_INPUT,
                    "Search the log: a message's words, author:NAME, path:FILE, code:TEXT",
                    log_search_answer);
        break;
    case GIT_LOG_COMPARE:
        log_compare(app);
        break;
    case GIT_LINE_HISTORY:
        line_history(app);
        break;
    case GIT_MERGE_BRANCH:
    case GIT_REBASE_BRANCH:
        pick_onto(app, what == GIT_REBASE_BRANCH);
        break;
    case GIT_LINE_COMMIT: {
        Tab *t = app_text_tab(app);
        if (t)
            show_line_commit(
                app, t,
                rope_offset_to_point(buf_text(t->od->doc->buf), sel_head(editor_primary(t->ed)))
                    .row);
        break;
    }
    case GIT_TOGGLE_BLAME:
        g->blame_gutter = !g->blame_gutter;
        zen_apply_look(app);
        app_set_status(app, g->blame_gutter ? "blame column shown" : "blame column hidden");
        app->dirty = true;
        break;
    case GIT_FETCH:
        remote_run(app, "git fetch", "git fetch --all --prune");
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
        Str rule = ignore_rule_for(scratch.arena, rel, is_dir);
        if (!rule.len) {
            app_set_status(app, "a name with a line break cannot be written in .gitignore");
            break;
        }
        // A file that is there and cannot be read is not one to write a new one over.
        if (os_file_info(path).exists && !os_read_file(scratch.arena, path, &old)) {
            app_set_status(app, "cannot read .gitignore: %s", strerror(errno));
            break;
        }
        bool eol = !old.len || old.ptr[old.len - 1] == '\n';
        if (!os_write_file(path, str_fmt(scratch.arena, "%.*s%s%.*s\n", STR_ARG(old),
                                         eol ? "" : "\n", STR_ARG(rule)))) {
            app_set_status(app, "cannot write .gitignore: %s", strerror(errno));
            break;
        }
        app_set_status(app, "added %.*s to .gitignore", STR_ARG(rule));
        app_rescan(app);
        refresh(app);
        break;
    }
    default:
        break;
    }
    scratch_end(scratch);
}

// Git looks at another folder of the project: what it knew is of the one before.
static void follow_folder(App *app, const char *folder) {
    Git *g = &app->git;
    if (!strcmp(folder, git_folder(app))) return;
    snprintf(g->root, sizeof g->root, "%s", strcmp(folder, app->root) ? folder : "");
    g->checked = g->repo = false;
    g->top[0] = g->git_dir[0] = 0;
    g->stamp = 0;
    g->bases_stale = true;
    if (g->arena) arena_free(g->arena);
    g->arena = NULL;
    memset(&g->status, 0, sizeof g->status);
    g->selected = 0;
    g->scroll = 0;
    g->generation++;
    // The log's lines are commits of the other repository: they no longer name any.
    g->log_count = 0;
    if (g->log_doc) {
        OpenDoc *od = g->log_doc;
        Replacement rep = {0, buf_len(od->doc->buf),
                           S("this log was of another folder: open the log again\n")};
        buf_set_edit_filter(od->doc->buf, NULL, NULL);
        app_edit_doc(app, od, &rep, 1);
        buf_set_edit_filter(od->doc->buf, refuse_log_edit, app);
        od->token_count = 0;
    }
    // Marks of the other repository go at once; those of this one come with its status.
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i]->git) load_base(app, app->docs.items[i]);
    refresh(app);
    app->dirty = true;
}

// The folder of the tree's selection when it moved last, else that of the file in front. Not
// while an interactive rebase is prepared or a message is written: those are of the
// repository they started in.
static void follow(App *app) {
    Git *g = &app->git;
    if (app->no_project || g->closing) return;
    if (!app_folder_of(app, git_folder(app))) {
        follow_folder(app, app->root); // taken out of the project
        return;
    }
    if (!app->folder_count && !g->root[0]) return;
    const char *tree = app_tree_folder(app);
    Tab *t = app_active_tab(app);
    const char *doc = t && t->od && t->od->path ? t->od->path : NULL;
    u64 tree_hash = tree ? str_hash(str_from_cstr(tree)) : 0;
    u64 doc_hash = doc ? str_hash(str_from_cstr(doc)) : 0;
    const char *want = NULL;
    if (tree_hash != g->seen_tree) {
        g->seen_tree = tree_hash;
        want = tree;
    }
    if (doc_hash != g->seen_doc) {
        g->seen_doc = doc_hash;
        if (app_folder_of(app, doc)) want = app_folder_of(app, doc);
    }
    if (want && !g->rebase_doc && !g->message_asking && !g->message_call) follow_folder(app, want);
}

void git_tick(App *app) {
    Git *g = &app->git;
    follow(app);
    if (!g->checked && !g->refreshing) refresh(app);
    if (g->refresh_due_ns && app->now_ns > g->refresh_due_ns) {
        g->refresh_due_ns = 0;
        refresh(app);
    }
    if (g->refused[0] && !g->trust_asked && !app->win->picker.open) {
        g->trust_asked = true;
        git_ask_trust(app);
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
            if (wanted == GIT_STAGE_LINES || wanted == GIT_UNSTAGE_LINES)
                stage_lines(app, wanted == GIT_STAGE_LINES);
            else
                stage_hunk(app, wanted == GIT_STAGE_HUNK);
        }
    }
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->views && !od->git) watch_doc(app, od);
        if (od->git) update_hunks(app, od, false);
        // The blame column needs who wrote the lines of every file shown, not only the
        // cursor's.
        if (g->blame_gutter && od->git && od->views && !od->multi && od->git->loaded &&
            od->git->in_head && od->path)
            load_blame(app, od);
    }
    blame_tick(app);
    if (g->message_call && !model_call_poll(g->message_call)) message_answer(app);
}

void git_closing(App *app) {
    app->git.closing = true;
}

void git_shutdown(App *app) {
    Git *g = &app->git;
    if (g->arena) arena_free(g->arena);
    if (g->log_arena) arena_free(g->log_arena);
    rebase_forget(app);
    if (g->message_call) model_call_free(g->message_call);
    editor_free(g->message);
    buf_free(g->message_buf);
}
