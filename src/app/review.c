// The review of a change: the files that differ between a base and the working tree (or two
// revisions), shown as cards of excerpts with a header each, unchanged lines that unfold on a
// click, the words that changed inside a line, comments under the lines they are about, and a
// guide that reads the change in steps.
//
// It is a tab of excerpts, so added lines stay editable when the newer side is the working
// tree. Everything that is not text of a file (headers, "19 unchanged lines", comments, the
// space of a step) sits on blank rows of EXCERPT_SPACE, which the view leaves to the hooks
// here. What is compared, what git says and what is kept come from workspace/review.c.
#include "app/review.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static u64 g_serial;

Review *review_rv_of(const Tab *t) {
    return t && t->kind == TAB_TEXT && t->od && t->od->review ? t->od->review : NULL;
}

bool review_is(const Tab *t) {
    return review_rv_of(t) != NULL;
}

static bool match_review(App *app, Tab *t, void *user) {
    UNUSED(app), UNUSED(user);
    return review_rv_of(t) != NULL;
}

Tab *review_tab(App *app) {
    return app_find_tab(app, false, match_review, NULL);
}

Tab *review_tab_of(App *app, Review *rv) {
    Tab *t = review_tab(app);
    return t && t->od->review == rv ? t : NULL;
}

Review *review_active_review(App *app) {
    return review_rv_of(app_active_tab(app));
}

// The branch checked out in the review's repository, as git last said; empty while git looks
// at another folder of the project.
Str review_branch(const Review *rv) {
    const App *app = rv->app;
    return app->git.repo && !strcmp(rv->top, app->git.top) ? app->git.status.branch : S("");
}

const char *review_top(App *app) {
    Review *rv = review_rv_of(review_tab(app));
    return rv && rv->top[0] ? rv->top : NULL;
}

const ReviewSettings *review_settings(const App *app) {
    return &app->settings.review;
}

Str review_base_name(Str path) {
    usize slash = path.len;
    while (slash > 0 && path.ptr[slash - 1] != '/') slash--;
    return str_sub(path, slash, path.len);
}

Str review_folder_of(Str path) {
    usize slash = path.len;
    while (slash > 0 && path.ptr[slash - 1] != '/') slash--;
    return str_sub(path, 0, slash);
}

void review_ago(i64 t, char *out, usize cap) {
    i64 d = (i64)time(NULL) - t;
    if (d < 60)
        snprintf(out, cap, "just now");
    else if (d < 3600)
        snprintf(out, cap, "%lldm ago", (long long)(d / 60));
    else if (d < 86400)
        snprintf(out, cap, "%lldh ago", (long long)(d / 3600));
    else
        snprintf(out, cap, "%lldd ago", (long long)(d / 86400));
}

// Rows of a text, not counting the empty one after a final newline.
u32 review_content_rows(const Buffer *b) {
    const Rope *rope = buf_text(b);
    u32 rows = rope_line_count(rope);
    if (rows > 1 && rope_line_start(rope, rows - 1) == rope_len(rope)) rows--;
    return buf_len(b) ? rows : 0;
}

Str review_line_text(const Buffer *b, u32 row, Arena *arena) {
    const Rope *rope = buf_text(b);
    if (row >= rope_line_count(rope)) return S("");
    u32 start = rope_line_start(rope, row), end = rope_line_end(rope, row);
    char *p = arena_push(arena, (usize)(end - start) + 1, 1);
    return (Str){p, rope_read(rope, start, end, p)};
}

// The lines [start, start + count) of a text, with their newlines.
Str review_lines_of(Str text, u32 start, u32 count) {
    usize from = 0;
    for (u32 i = 0; i < start && from < text.len; i++) {
        usize n = str_find_char(str_sub(text, from, text.len), '\n');
        from = n == STR_NPOS ? text.len : from + n + 1;
    }
    usize to = from;
    for (u32 i = 0; i < count && to < text.len; i++) {
        usize n = str_find_char(str_sub(text, to, text.len), '\n');
        to = n == STR_NPOS ? text.len : to + n + 1;
    }
    return str_sub(text, from, to);
}

static bool looks_binary(Str s) {
    return s.len && memchr(s.ptr, 0, MIN(s.len, (usize)8000)) != NULL; // no text: no pointer
}

// --- what is kept ---------------------------------------------------------------------------

static void store_save(Review *rv) {
    if (!rv->store_path[0] || !rv->store_dirty) return;
    rv->store_dirty = false;
    // The folders above the file, each made in turn.
    char dir[4096];
    snprintf(dir, sizeof dir, "%s", rv->store_path);
    for (char *p = dir + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        os_make_dir(dir);
        *p = '/';
    }
    ByteBuf out = {0};
    review_store_write(&rv->store, &out);
    if (!os_write_file(rv->store_path, (Str){(const char *)out.items, out.len}))
        app_set_status(rv->app, "cannot write %s", rv->store_path);
    array_free(&out);
}

bool review_file_reviewed(const Review *rv, const RvFile *f) {
    if (!f->hunks.len) return review_is_reviewed(&rv->store, f->key);
    for (usize i = 0; i < f->hunks.len; i++)
        if (!review_is_reviewed(&rv->store, f->hunks.items[i].key)) return false;
    return true;
}

// Marked once, and since changed: the header says so.
bool review_file_stale(const Review *rv, const RvFile *f) {
    return review_path_marked(&rv->store, f->f.path) && !review_file_reviewed(rv, f);
}

u32 review_files_reviewed(const Review *rv) {
    u32 n = 0;
    for (usize i = 0; i < rv->files.len; i++) n += review_file_reviewed(rv, &rv->files.items[i]);
    return n;
}

void review_set_file_reviewed(Review *rv, RvFile *f, bool on) {
    if (!f->hunks.len) review_set_reviewed(&rv->store, f->key, on);
    for (usize i = 0; i < f->hunks.len; i++)
        review_set_reviewed(&rv->store, f->hunks.items[i].key, on);
    review_mark_path(&rv->store, f->f.path, on);
    rv->marks_serial++;
    if (review_settings(rv->app)->collapse_reviewed) {
        f->fold = on;
        f->fold_set = false;
    }
    rv->store_dirty = rv->build_due = true;
}

// A unit of the review is one change, or a file that has none (binary, renamed only).
void review_unit_counts(const Review *rv, u32 *total, u32 *unreviewed) {
    *total = *unreviewed = 0;
    for (usize i = 0; i < rv->files.len; i++) {
        const RvFile *f = &rv->files.items[i];
        if (!f->hunks.len) {
            *total += 1;
            *unreviewed += !review_is_reviewed(&rv->store, f->key);
        }
        for (usize h = 0; h < f->hunks.len; h++) {
            *total += 1;
            *unreviewed += !review_is_reviewed(&rv->store, f->hunks.items[h].key);
        }
    }
}

// Whether the bar's filter shows a change with this key.
static bool key_shown(const Review *rv, const char *key) {
    if (rv->filter == FILTER_ALL) return true;
    return review_is_reviewed(&rv->store, key) == (rv->filter == FILTER_REVIEWED);
}

bool review_file_shown(const Review *rv, const RvFile *f) {
    if (!f->hunks.len) return key_shown(rv, f->key);
    for (usize h = 0; h < f->hunks.len; h++)
        if (key_shown(rv, f->hunks.items[h].key)) return true;
    return false;
}

bool review_hunks_reviewed(const Review *rv, const RvFile *f, u32 h0, u32 h1) {
    for (u32 h = h0; h < h1 && h < f->hunks.len; h++)
        if (!review_is_reviewed(&rv->store, f->hunks.items[h].key)) return false;
    return h1 > h0;
}

void review_set_hunks_reviewed(Review *rv, RvFile *f, u32 h0, u32 h1, bool on) {
    for (u32 h = h0; h < h1 && h < f->hunks.len; h++)
        review_set_reviewed(&rv->store, f->hunks.items[h].key, on);
    // The file is marked once all of it is read, as when its own box is ticked.
    review_mark_path(&rv->store, f->f.path, review_file_reviewed(rv, f));
    rv->marks_serial++;
    rv->store_dirty = rv->build_due = true;
}

// --- comments -------------------------------------------------------------------------------

static RvMark *mark_of(Review *rv, u64 id) {
    for (usize i = 0; i < rv->marks.len; i++)
        if (rv->marks.items[i].id == id) return &rv->marks.items[i];
    return NULL;
}

u32 review_file_index(const Review *rv, Str path) {
    for (usize i = 0; i < rv->files.len; i++)
        if (str_eq(rv->files.items[i].f.path, path)) return (u32)i;
    return UINT32_MAX;
}

// The lines a kept comment is about, in its document: where it was if the text there is the
// same, else where that text is now, else where it was.
static void place_comment(Review *rv, const ReviewComment *c) {
    u32 fi = review_file_index(rv, c->path);
    if (fi == UINT32_MAX) return;
    RvFile *f = &rv->files.items[fi];
    OpenDoc *od = c->old_side ? f->before : f->after;
    if (!od) return;
    Buffer *b = od->doc->buf;
    const Rope *rope = buf_text(b);
    u32 rows = rope_line_count(rope), count = c->last - c->first + 1;
    u32 first = MIN(c->first, rows ? rows - 1 : 0);
    if (c->quote.len) {
        ArenaMark scratch = scratch_begin(NULL);
        Str all = rope_to_str(rope, scratch.arena);
        Str there = review_lines_of(all, c->first, count);
        if (there.len && there.ptr[there.len - 1] == '\n') there.len--;
        if (!str_eq(there, c->quote)) {
            usize at = str_find(all, c->quote);
            if (at != STR_NPOS) first = rope_offset_to_point(rope, (u32)at).row;
        }
        scratch_end(scratch);
    }
    u32 last = MIN(first + count - 1, rows ? rows - 1 : 0);
    RvMark m = {.id = c->id,
                .file = fi,
                .od = od,
                .start = buf_anchor_at(b, rope_line_start(rope, first), BIAS_RIGHT),
                .end = buf_anchor_at(b, rope_line_start(rope, last), BIAS_LEFT)};
    array_push(&rv->marks, m);
}

// A proposal under its last line, when the review has its file and side and the lines are
// there.
static void place_proposal(Review *rv, const RvProposal *p) {
    u32 fi = review_file_index(rv, str_from_cstr(p->path));
    if (fi == UINT32_MAX) return;
    OpenDoc *od = p->left ? rv->files.items[fi].before : rv->files.items[fi].after;
    if (!od) return;
    const Buffer *b = od->doc->buf;
    const Rope *rope = buf_text(b);
    if (p->last >= review_content_rows(b)) return;
    RvMark m = {.id = PROPOSAL_MARK + p->number,
                .file = fi,
                .od = od,
                .start = buf_anchor_at(b, rope_line_start(rope, p->first), BIAS_RIGHT),
                .end = buf_anchor_at(b, rope_line_start(rope, p->last), BIAS_LEFT)};
    array_push(&rv->marks, m);
}

void review_place_comments(Review *rv) {
    array_clear(&rv->marks);
    // One commit alone: the comments are on all the changes, whose lines are not these.
    if (rv->commit[0]) return;
    for (usize i = 0; i < rv->store.comments.len; i++)
        place_comment(rv, &rv->store.comments.items[i]);
    for (usize i = 0; i < rv->proposals.len; i++) place_proposal(rv, &rv->proposals.items[i]);
}

RvProposal *review_proposal_of(Review *rv, u64 id) {
    for (usize i = 0; id > PROPOSAL_MARK && i < rv->proposals.len; i++)
        if (rv->proposals.items[i].number == id - PROPOSAL_MARK) return &rv->proposals.items[i];
    return NULL;
}

void review_proposals_free(Review *rv) {
    for (usize i = 0; i < rv->proposals.len; i++) {
        free(rv->proposals.items[i].path);
        free(rv->proposals.items[i].text);
    }
    array_clear(&rv->proposals);
}

static u32 mark_row(const RvMark *m, bool last) {
    const Buffer *b = m->od->doc->buf;
    return rope_offset_to_point(buf_text(b), buf_anchor_offset(b, last ? m->end : m->start)).row;
}

// The lines of each comment as they are now go into what is kept.
void review_comments_sync(Review *rv) {
    ArenaMark scratch = scratch_begin(NULL);
    for (usize i = 0; i < rv->marks.len; i++) {
        RvMark *m = &rv->marks.items[i];
        ReviewComment *c = review_find_comment(&rv->store, m->id);
        if (!c) continue;
        u32 first = mark_row(m, false), last = MAX(mark_row(m, true), first);
        if (first == c->first && last == c->last) continue;
        c->first = first;
        c->last = last;
        Str all = rope_to_str(buf_text(m->od->doc->buf), scratch.arena);
        Str quote = review_lines_of(all, first, last - first + 1);
        if (quote.len && quote.ptr[quote.len - 1] == '\n') quote.len--;
        c->quote = review_store_str(&rv->store, quote);
        rv->store_dirty = true;
    }
    scratch_end(scratch);
}

void review_count_comments(Review *rv) {
    for (usize i = 0; i < rv->files.len; i++)
        rv->files.items[i].comments = rv->files.items[i].open = 0;
    for (usize i = 0; i < rv->store.comments.len; i++) {
        const ReviewComment *c = &rv->store.comments.items[i];
        u32 fi = review_file_index(rv, c->path);
        if (fi == UINT32_MAX) continue;
        rv->files.items[fi].comments++;
        rv->files.items[fi].open += !c->resolved;
    }
}

u32 review_open_comments(const Review *rv) {
    u32 n = 0;
    for (usize i = 0; i < rv->store.comments.len; i++) n += !rv->store.comments.items[i].resolved;
    return n;
}

// The comments written here that a review of the pull request would send.
u32 review_draft_count(const Review *rv) {
    u32 n = 0;
    for (usize i = 0; i < rv->store.comments.len; i++)
        n += !rv->store.comments.items[i].host && !rv->store.comments.items[i].resolved;
    return n;
}

bool review_resolved_open(const Review *rv, u64 id) {
    for (usize i = 0; i < rv->open_resolved.len; i++)
        if (rv->open_resolved.items[i] == id) return true;
    return false;
}

// --- changes of a file ----------------------------------------------------------------------

Str review_after_text(const RvFile *f, Arena *arena) {
    return f->after ? rope_to_str(buf_text(f->after->doc->buf), arena) : S("");
}

static void file_hunks(Review *rv, RvFile *f) {
    array_clear(&f->hunks);
    f->added = f->removed = 0;
    f->hunks_edits = f->after ? buf_text_edit_count(f->after->doc->buf) : 0;
    if (f->binary || f->too_big) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str now = review_after_text(f, scratch.arena);
    DiffHunks d = {0};
    if (review_settings(rv->app)->ignore_whitespace)
        diff_lines_ignoring_space(f->old_text, now, &d);
    else
        diff_lines(f->old_text, now, &d);
    for (usize i = 0; i < d.len; i++) {
        DiffHunk h = d.items[i];
        RvHunk x = {h.old_start, h.old_count, h.new_start, h.new_count, {0}};
        review_hunk_key(f->f.path, review_lines_of(f->old_text, h.old_start, h.old_count),
                        review_lines_of(now, h.new_start, h.new_count), x.key);
        array_push(&f->hunks, x);
        f->added += h.new_count;
        f->removed += h.old_count;
    }
    array_free(&d);
    scratch_end(scratch);
}

// Whether two lists of changes cover the same lines: then the cards need not be built again.
static bool same_shape(const RvHunks *a, const RvHunks *b) {
    if (a->len != b->len) return false;
    for (usize i = 0; i < a->len; i++) {
        const RvHunk *x = &a->items[i], *y = &b->items[i];
        if (x->old_start != y->old_start || x->old_count != y->old_count ||
            x->new_start != y->new_start || x->new_count != y->new_count)
            return false;
    }
    return true;
}

// --- listing ------------------------------------------------------------------------------

typedef struct ListFile {
    Str old_text, new_text;
    bool old_ok, new_ok;
} ListFile;

typedef struct ListJob {
    App *app;
    u64 serial;
    Arena *arena;
    char top[4096], data[4096];
    ReviewBase base;
    bool ignore_space, want_store;
    bool commit_view;      // `base` is one commit of the review, whose store is `store_base`'s
    ReviewBase store_base; // the review kept
    // What it found.
    bool ok;
    Str error;
    ReviewSides sides;
    ReviewFile *files;
    ListFile *texts;
    u32 count, total, commits;
    RvCommit *log;
    u32 log_count;
    Str author, store_json, store_path;
} ListJob;

// What `git log --format=%H%x1f%s%x1f%an%x1f%at%x1e` printed.
static u32 parse_log(Arena *a, Str out, RvCommit **list) {
    RvCommit *v = arena_alloc_n(a, RvCommit, LOG_MAX + 1);
    u32 n = 0;
    while (out.len && n < LOG_MAX) {
        usize end = str_find_char(out, '\x1e');
        Str rec = str_trim(str_sub(out, 0, end == STR_NPOS ? out.len : end));
        out = end == STR_NPOS ? S("") : str_sub(out, end + 1, out.len);
        Str part[4] = {S(""), S(""), S(""), S("")};
        u32 k = 0;
        while (k < 4) {
            usize cut = str_find_char(rec, '\x1f');
            part[k++] = str_sub(rec, 0, cut == STR_NPOS ? rec.len : cut);
            if (cut == STR_NPOS) break;
            rec = str_sub(rec, cut + 1, rec.len);
        }
        if (k != 4 || part[0].len < 7) continue;
        v[n++] =
            (RvCommit){part[0], part[1], part[2], (i64)strtoll(str_cstr(a, part[3]), NULL, 10)};
    }
    *list = v;
    return n;
}

static RvCommit *log_copy(Arena *a, const RvCommit *src, u32 n) {
    RvCommit *v = arena_alloc_n(a, RvCommit, n + 1);
    for (u32 i = 0; i < n; i++)
        v[i] = (RvCommit){str_dup(a, src[i].sha), str_dup(a, src[i].subject),
                          str_dup(a, src[i].author), src[i].time};
    return v;
}

Review *review_by_serial(App *app, u64 serial) {
    Tab *t = review_tab(app);
    Review *rv = review_rv_of(t);
    return rv && rv->serial == serial ? rv : NULL;
}

static void list_apply(Review *rv, ListJob *j);

static void list_posted(void *arg) {
    ListJob *j = arg;
    App *app = j->app;
    Review *rv = app->git.closing ? NULL : review_by_serial(app, j->serial);
    if (rv) {
        rv->listing = false;
        list_apply(rv, j);
        if (rv->list_again) {
            rv->list_again = false;
            rv->list_generation = UINT64_MAX;
        }
    }
    arena_free(j->arena);
    free(j);
}

static void list_work(void *arg) {
    ListJob *j = arg;
    Arena *a = j->arena;
    j->ok = review_resolve(a, j->top, &j->base, &j->sides, &j->error);
    if (j->ok) {
        j->count =
            review_list(a, j->top, &j->sides, j->ignore_space, &j->files, &j->total, &j->error);
        j->ok = j->error.len == 0;
    }
    j->texts = arena_alloc_n(a, ListFile, j->count + 1);
    for (u32 i = 0; j->ok && i < j->count; i++) {
        ReviewFile *f = &j->files[i];
        ListFile *t = &j->texts[i];
        if (f->binary) continue;
        if (f->status != 'A')
            t->old_ok = review_read_side(a, j->top, &j->sides, true,
                                         f->from.len ? f->from : f->path, &t->old_text);
        if (j->sides.new_rev[0] && f->status != 'D')
            t->new_ok = review_read_side(a, j->top, &j->sides, false, f->path, &t->new_text);
    }
    GitResult who = git_run(a, j->top, (const char *[]){"config", "user.name", NULL});
    j->author = str_trim(who.out);
    const char *range = NULL;
    if (j->ok && j->base.kind == REVIEW_MERGE_BASE)
        range = str_cstr(a, str_fmt(a, "%s..HEAD", j->sides.old_rev));
    else if (j->ok && j->base.kind == REVIEW_RANGE)
        range = str_cstr(a, str_fmt(a, "%s..%s", j->sides.old_rev, j->sides.new_rev));
    if (range) {
        GitResult n = git_run(a, j->top, (const char *[]){"rev-list", "--count", range, NULL});
        j->commits = (u32)strtoul(str_cstr(a, str_trim(n.out)), NULL, 10);
    } else if (j->ok && j->base.kind == REVIEW_COMMIT) {
        j->commits = 1;
    }
    // The commits: of the range, of the one commit, or the last of HEAD when the working tree
    // is what is reviewed.
    if (j->ok && !j->commit_view) {
        char most[16];
        snprintf(most, sizeof most, "%d", j->base.kind == REVIEW_COMMIT ? 1 : LOG_MAX);
        const char *of = range ? range : j->base.kind == REVIEW_COMMIT ? j->sides.new_rev : "HEAD";
        GitResult lg = git_run(
            a, j->top,
            (const char *[]){"log", "--format=%H%x1f%s%x1f%an%x1f%at%x1e", "-n", most, of, NULL});
        if (lg.code == 0) j->log_count = parse_log(a, lg.out, &j->log);
    }
    if (j->want_store) {
        char spec[256];
        review_base_spec(&j->store_base, spec, sizeof spec);
        j->store_path = review_store_path(a, str_from_cstr(j->data), str_from_cstr(j->top),
                                          str_from_cstr(spec));
        if (!os_read_file(a, str_cstr(a, j->store_path), &j->store_json)) j->store_json = S("");
    }
    pool_post_main(j->app->pool, list_posted, j);
}

void review_list_start(Review *rv) {
    App *app = rv->app;
    if (rv->listing) {
        rv->list_again = true;
        return;
    }
    rv->listing = true;
    rv->list_generation = app->git.generation;
    ListJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->serial = rv->serial;
    j->arena = arena_new(0);
    snprintf(j->top, sizeof j->top, "%s", rv->top);
    ArenaMark scratch = scratch_begin(NULL);
    snprintf(j->data, sizeof j->data, "%.*s", STR_ARG(config_data_dir(scratch.arena)));
    scratch_end(scratch);
    j->base = j->store_base = rv->base;
    if (rv->commit[0]) {
        char one[100];
        snprintf(one, sizeof one, "%.70s^!", rv->commit);
        j->commit_view = review_base_parse(str_from_cstr(one), &j->base);
        if (!j->commit_view) j->base = rv->base;
    }
    j->ignore_space = review_settings(app)->ignore_whitespace;
    j->want_store = !rv->store_loaded;
    pool_submit_named(app->pool, "Review", list_work, j);
}

// A revision's document: the one made before for the same text, or a new one.
static OpenDoc *revision_doc(Review *rv, Str path, Str text, const char *side) {
    char key[33];
    review_hunk_key(path, str_from_cstr(side), text, key);
    for (usize i = 0; i < rv->docs.len; i++)
        if (!strcmp(rv->docs.items[i].key, key)) return rv->docs.items[i].od;
    ArenaMark scratch = scratch_begin(NULL);
    char *title = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s (%s)", STR_ARG(path), side));
    char *like = str_cstr(scratch.arena, path);
    OpenDoc *od =
        app_add_revision(rv->app, app_decode_like(rv->app, scratch.arena, text, NULL), title, like);
    scratch_end(scratch);
    multi_hold(rv->od, od);
    RvDoc d = {.od = od};
    memcpy(d.key, key, sizeof key);
    array_push(&rv->docs, d);
    return od;
}

// The working tree's document of a file, loaded without a tab when it is not open.
static OpenDoc *live_doc(Review *rv, Str path) {
    App *app = rv->app;
    ArenaMark scratch = scratch_begin(NULL);
    char *abs = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%.*s", rv->top, STR_ARG(path)));
    OpenDoc *od = app_find_doc(app, abs);
    if (!od && !os_file_info(abs).exists) {
        Document *doc = doc_new(1);
        doc->path = strdup(abs);
        od = app_adopt_doc(app, doc);
        od->missing = true;
    } else if (!od) {
        od = app_load_light(app, abs);
    }
    scratch_end(scratch);
    if (od) multi_hold(rv->od, od);
    return od;
}

static void free_files(Review *rv) {
    for (usize i = 0; i < rv->files.len; i++) {
        array_free(&rv->files.items[i].hunks);
        array_free(&rv->files.items[i].reveal);
    }
    array_clear(&rv->files);
}

static u32 card_caret(Review *rv, u32 card);

static void list_apply(Review *rv, ListJob *j) {
    App *app = rv->app;
    if (!j->ok) {
        snprintf(rv->error, sizeof rv->error, "%.*s", STR_ARG(j->error));
        app_set_status(app, "review: %s", rv->error);
        rv->listed = true;
        review_rebuild(rv);
        return;
    }
    rv->error[0] = 0;
    rv->sides = j->sides;
    if (!j->commit_view) rv->commits = j->commits;
    if (j->author.len) snprintf(rv->author, sizeof rv->author, "%.*s", STR_ARG(j->author));
    if (j->want_store) {
        snprintf(rv->store_path, sizeof rv->store_path, "%.*s", STR_ARG(j->store_path));
        if (j->store_json.len && !review_store_load(&rv->store, j->store_json))
            app_set_status(app,
                           "review: the kept state of this review does not parse; it starts anew");
        rv->store_loaded = true;
    } else {
        review_comments_sync(rv);
    }
    // What the person did to files that are still there is kept across a new listing.
    RvFiles old = rv->files;
    rv->files = (RvFiles){0};
    Arena *keep = rv->list_arena;
    rv->list_arena = arena_new(0);
    // One commit shown alone keeps the list it was chosen from.
    if (!j->commit_view) rv->log_count = j->log_count;
    rv->log = log_copy(rv->list_arena, j->commit_view ? rv->log : j->log, rv->log_count);
    for (u32 i = 0; i < j->count; i++) {
        ReviewFile src = j->files[i];
        RvFile f = {.f = src};
        f.f.path = str_dup(rv->list_arena, src.path);
        f.f.from = str_dup(rv->list_arena, src.from);
        ListFile *t = &j->texts[i];
        f.binary = src.binary || looks_binary(t->old_text) || looks_binary(t->new_text);
        f.too_big = !f.binary && ((src.status != 'A' && !t->old_ok) ||
                                  (rv->sides.new_rev[0] && src.status != 'D' && !t->new_ok));
        if (t->old_ok && !f.binary) {
            f.old_text = str_dup(rv->list_arena,
                                 app_decode_like(rv->app, rv->list_arena, t->old_text, NULL));
            f.before = revision_doc(rv, f.f.from.len ? f.f.from : f.f.path, t->old_text, "before");
        }
        if (rv->sides.new_rev[0]) {
            if (t->new_ok && !f.binary) f.after = revision_doc(rv, f.f.path, t->new_text, "after");
        } else {
            f.after = live_doc(rv, f.f.path);
            f.live = f.after != NULL;
            if (f.after && !f.binary && looks_binary(review_after_text(&f, rv->list_arena)))
                f.binary = true;
            if (f.after && buf_len(f.after->doc->buf) > REVIEW_MAX_FILE_BYTES) f.too_big = true;
        }
        if (f.f.status == 'A' && !f.f.added && f.after)
            f.f.added = review_content_rows(f.after->doc->buf);
        Str stands = str_fmt(rv->list_arena, "%c %.*s", f.f.status, STR_ARG(f.f.from));
        review_hunk_key(f.f.path, stands, f.binary ? S("binary") : S(""), f.key);
        for (usize k = 0; k < old.len; k++) {
            if (!str_eq(old.items[k].f.path, f.f.path)) continue;
            f.fold = old.items[k].fold;
            f.fold_set = old.items[k].fold_set;
            f.reveal = old.items[k].reveal;
            old.items[k].reveal = (U32s){0};
        }
        file_hunks(rv, &f);
        array_push(&rv->files, f);
    }
    // A comment being written stays on its file, wherever that is in the new list.
    if (rv->composing && !rv->c_reply) {
        u32 now = UINT32_MAX;
        for (usize k = 0; rv->c_file < old.len && k < rv->files.len; k++) {
            const RvFile *f = &rv->files.items[k];
            if (str_eq(f->f.path, old.items[rv->c_file].f.path) &&
                (f->before == rv->c_od || f->after == rv->c_od))
                now = (u32)k;
        }
        rv->c_file = now;
    }
    for (usize k = 0; k < old.len; k++) {
        array_free(&old.items[k].hunks);
        array_free(&old.items[k].reveal);
    }
    array_free(&old);
    if (keep) arena_free(keep);
    array_clear(&rv->list); // its folders were in the arena just freed
    rv->total = j->total;
    bool first = !rv->listed;
    rv->listed = true;
    // Folded at first: what was reviewed, when that is what the review_settings ask.
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        if (!f->fold_set && review_settings(app)->collapse_reviewed)
            f->fold = review_file_reviewed(rv, f);
    }
    if (first) {
        // Keys of changes no longer in the review are dropped, once, when it opens.
        Array(char *) keys = {0};
        usize n = 0;
        for (usize i = 0; i < rv->files.len; i++) n += rv->files.items[i].hunks.len + 1;
        char (*all)[33] = calloc(n + 1, 33);
        ASSERT(all);
        u32 k = 0;
        for (usize i = 0; i < rv->files.len; i++) {
            RvFile *f = &rv->files.items[i];
            memcpy(all[k++], f->key, 33);
            for (usize h = 0; h < f->hunks.len; h++) memcpy(all[k++], f->hunks.items[h].key, 33);
        }
        if (rv->files.len) review_keep_only(&rv->store, all, k);
        free(all);
        array_free(&keys);
    }
    review_place_comments(rv);
    review_count_comments(rv);
    review_rebuild(rv);
    if (rv->jump[0]) {
        u32 fi = review_file_index(rv, str_from_cstr(rv->jump));
        rv->jump[0] = 0;
        if (fi != UINT32_MAX) review_go_to_file(rv, fi);
    }
    rv->marks_serial++;
    // The pull request this is the review of has marks and threads of its own to show.
    if (j->want_store) hosting_review_listed(app);
    if (rv->show_thread && !rv->commit[0]) {
        u64 id = rv->show_thread;
        rv->show_thread = 0;
        review_thread_show(rv, id, false);
    }
    if (first) {
        u32 total_files = (u32)rv->files.len;
        if (rv->total > total_files)
            app_set_status(app, "review: %u of %u files shown; the rest is over the limit of %u",
                           total_files, rv->total, REVIEW_MAX_FILES);
        else if (total_files)
            app_set_status(app, "review: %u file%s changed against %s", total_files,
                           total_files == 1 ? "" : "s", rv->sides.label);
        else
            app_set_status(app, "review: nothing changed against %s", rv->sides.label);
    }
}

// --- building the cards ---------------------------------------------------------------------

typedef struct Builder {
    Review *rv;
    MultiBuffer *m;
    MultiBuffer *left; // the older side of the split layout, else NULL
    f32 wrap_w;        // for comments
    u32 step;
    const u8 *include; // per change of the file, for a step of the guide; NULL: all
    bool filtered;     // include is the bar's filter, not a step
} Builder;

static void push_part(Builder *b, u32 file, i32 hunk, u32 row) {
    PartInfo p = {file, hunk, row, b->step};
    array_push(&b->rv->parts, p);
}

static Buffer *space_buffer(Review *rv) {
    return rv->blank;
}

// Blank rows, each described by one Row. In the split layout the older side gets as many,
// so that the two stay level.
static void add_rows(Builder *b, const Row *rows, u32 n) {
    Review *rv = b->rv;
    u32 first = (u32)rv->rows.len;
    for (u32 i = 0; i < n; i++) {
        Row r = rows[i];
        r.index = i;
        r.count = n;
        if (r.step == 0 && b->step != UINT32_MAX) r.step = b->step;
        array_push(&rv->rows, r);
    }
    multi_add_space(b->m, space_buffer(rv), NULL, n, GAP_JOINED);
    push_part(b, n ? rows[0].file : UINT32_MAX, -1, first);
    if (b->left && n && rows[0].kind != ROW_PAD)
        multi_add_space(b->left, space_buffer(rv), NULL, n, GAP_JOINED);
}

// Rows of the newer side that stand beside lines only the older side has.
static void add_pads(Builder *b, u32 file, i32 hunk, u32 n) {
    if (!n) return;
    Row *rows = calloc(n, sizeof *rows);
    ASSERT(rows);
    for (u32 i = 0; i < n; i++) rows[i] = (Row){.kind = ROW_PAD, .file = file, .step = UINT32_MAX};
    add_rows(b, rows, n);
    free(rows);
    // They stand for lines of a change: the next change stops on them too.
    b->rv->parts.items[b->rv->parts.len - 1].hunk = hunk;
}

static i64 old_shift(const RvFile *f, u32 new_row);

Row review_row_of(u8 kind, u32 file) {
    return (Row){.kind = kind, .file = file, .step = UINT32_MAX};
}

Str review_wrap_next(FontSet *fonts, Str *text, f32 width) {
    // Up to the first newline, then as many words as fit.
    usize nl = str_find_char(*text, '\n');
    Str para = str_sub(*text, 0, nl == STR_NPOS ? text->len : nl);
    usize cut = para.len;
    if (text_width(fonts, para) > width) {
        usize best = 0;
        for (usize i = 0; i < para.len; i++) {
            if (para.ptr[i] != ' ') continue;
            if (text_width(fonts, str_sub(para, 0, i)) > width) break;
            best = i;
        }
        if (best) {
            cut = best;
        } else {
            // One long word: as many characters as fit.
            cut = 0;
            while (cut < para.len) {
                usize next = cut + 1;
                while (next < para.len && !utf8_is_boundary((u8)para.ptr[next])) next++;
                if (cut && text_width(fonts, str_sub(para, 0, next)) > width) break;
                cut = next;
            }
        }
    }
    Str line = str_sub(*text, 0, cut);
    usize skip = cut;
    if (skip < text->len && (text->ptr[skip] == ' ' || text->ptr[skip] == '\n')) skip++;
    *text = str_sub(*text, skip, text->len);
    return line;
}

static void add_wrapped(Builder *b, Rows *out, Row proto, Str text, f32 width) {
    App *app = b->rv->app;
    text = str_trim(text);
    if (!text.len) {
        proto.text = S("");
        array_push(out, proto);
        return;
    }
    for (u32 guard = 0; text.len && guard < 400; guard++) {
        proto.text = str_dup(b->rv->rows_arena, review_wrap_next(app->win->ui_fonts, &text, width));
        array_push(out, proto);
    }
}

static void add_composer(Builder *b, u32 file) {
    Review *rv = b->rv;
    Row rows[16];
    u32 n = MIN(rv->c_rows, (u32)ARRAY_LEN(rows));
    for (u32 i = 0; i < n; i++) rows[i] = review_row_of(ROW_COMPOSER, file);
    rv->c_part = (u32)rv->parts.len;
    add_rows(b, rows, n);
}

// A comment and its replies, or the line saying resolved ones are there.
static void add_threads(Builder *b, u32 file, const u64 *ids, u32 n) {
    Review *rv = b->rv;
    App *app = rv->app;
    Rows rows = {0};
    u32 resolved = 0;
    u64 first_resolved = 0;
    char names[200] = "";
    for (u32 i = 0; i < n; i++) {
        RvProposal *pr = review_proposal_of(rv, ids[i]);
        if (pr) {
            // A comment the agent proposes, with what can be done with it.
            RvMark *pm = mark_of(rv, ids[i]);
            if (pm) pm->placed = true;
            Row author = review_row_of(ROW_THREAD, file);
            author.sub = LINE_AUTHOR;
            author.id = ids[i];
            author.text = S("Agent");
            author.right = str_fmt(rv->rows_arena, "Proposal %u%s", pr->number,
                                   pr->rewritten ? ", rewritten" : "");
            array_push(&rows, author);
            Row text = review_row_of(ROW_THREAD, file);
            text.sub = LINE_TEXT;
            text.id = ids[i];
            add_wrapped(b, &rows, text, str_from_cstr(pr->text), b->wrap_w);
            Row pad = review_row_of(ROW_THREAD, file);
            pad.sub = LINE_PAD;
            pad.id = ids[i];
            array_push(&rows, pad);
            add_rows(b, rows.items, (u32)rows.len);
            array_clear(&rows);
            continue;
        }
        ReviewComment *c = review_find_comment(&rv->store, ids[i]);
        RvMark *mk = mark_of(rv, ids[i]);
        if (!c || !mk) continue;
        mk->placed = true;
        if (c->resolved && !review_resolved_open(rv, c->id)) {
            if (!resolved++) first_resolved = c->id;
            Str who = c->author.len ? c->author : S("someone");
            if (!strstr(names, str_cstr(rv->rows_arena, who)) && strlen(names) < 120)
                snprintf(names + strlen(names), sizeof names - strlen(names), "%s%.*s",
                         names[0] ? " and " : "", STR_ARG(who));
            continue;
        }
        f32 width = b->wrap_w;
        char when[32];
        review_ago(c->time, when, sizeof when);
        Row author = review_row_of(ROW_THREAD, file);
        author.sub = LINE_AUTHOR;
        author.id = c->id;
        author.text = str_dup(rv->rows_arena, c->author.len ? c->author : S("You"));
        author.right = str_dup(rv->rows_arena, str_from_cstr(when));
        array_push(&rows, author);
        Row text = review_row_of(ROW_THREAD, file);
        text.sub = LINE_TEXT;
        text.id = c->id;
        add_wrapped(b, &rows, text, c->text, width);
        for (u32 k = 0; k < c->reply_count; k++) {
            review_ago(c->replies[k].time, when, sizeof when);
            Row ra = review_row_of(ROW_THREAD, file);
            ra.sub = LINE_REPLY_AUTHOR;
            ra.id = c->id;
            ra.text =
                str_dup(rv->rows_arena, c->replies[k].author.len ? c->replies[k].author : S("You"));
            ra.right = str_dup(rv->rows_arena, str_from_cstr(when));
            array_push(&rows, ra);
            Row rt = review_row_of(ROW_THREAD, file);
            rt.sub = LINE_REPLY_TEXT;
            rt.id = c->id;
            add_wrapped(b, &rows, rt, c->replies[k].text, width - px(app, 24));
        }
        Row pad = review_row_of(ROW_THREAD, file);
        pad.sub = LINE_PAD;
        pad.id = c->id;
        array_push(&rows, pad);
        if (rows.len) {
            add_rows(b, rows.items, (u32)rows.len);
            array_clear(&rows);
        }
        if (rv->composing && rv->c_reply == c->id) add_composer(b, file);
    }
    if (resolved) {
        Row r = review_row_of(ROW_RESOLVED, file);
        r.id = first_resolved;
        r.a = resolved;
        r.text = str_fmt(rv->rows_arena, "%u resolved comment%s from %s", resolved,
                         resolved == 1 ? "" : "s", names);
        add_rows(b, &r, 1);
    }
    array_free(&rows);
}

// Comments whose last line is `row` of a document of the file, in the order they were made.
static u32 comments_at(Review *rv, u32 file, const OpenDoc *od, u32 row, u64 *out, u32 cap) {
    u32 n = 0;
    if (!review_settings(rv->app)->comments) return 0;
    for (usize i = 0; i < rv->marks.len && n < cap; i++) {
        RvMark *m = &rv->marks.items[i];
        if (m->file == file && m->od == od && !m->placed && mark_row(m, true) == row)
            out[n++] = m->id;
    }
    return n;
}

static bool composer_at(Review *rv, u32 file, const OpenDoc *od, u32 row) {
    if (!rv->composing || rv->c_reply || rv->c_file != file || rv->c_od != od) return false;
    const Buffer *b = od->doc->buf;
    return rope_offset_to_point(buf_text(b), buf_anchor_offset(b, rv->c_end)).row == row;
}

// How far the older side's rows are from the newer side's at a row of the newer side that
// did not change: what the changes above it added and removed.
static i64 old_shift(const RvFile *f, u32 new_row) {
    i64 shift = 0;
    for (usize h = 0; h < f->hunks.len; h++) {
        const RvHunk *x = &f->hunks.items[h];
        if (x->new_start + x->new_count > new_row) break;
        shift = ((i64)x->old_start + x->old_count) - ((i64)x->new_start + x->new_count);
    }
    return shift;
}

// The split layout's older side for unchanged rows [r0, r1) of the newer side: the same lines
// as the old revision has them, with its own numbers. Blank where it has none.
static void left_context(Builder *b, u32 file, u32 r0, u32 r1) {
    Review *rv = b->rv;
    const RvFile *f = &rv->files.items[file];
    u32 n = r1 - r0, have = 0;
    if (f->before) {
        i64 o0 = (i64)r0 + old_shift(f, r0);
        u32 rows = review_content_rows(f->before->doc->buf);
        if (o0 >= 0 && o0 < rows) {
            have = MIN(n, rows - (u32)o0);
            multi_add(b->left, f->before->doc->buf, f->before, (u32)o0, (u32)o0 + have - 1,
                      GAP_JOINED, EXCERPT_TEXT);
        }
    }
    if (have < n) multi_add_space(b->left, space_buffer(rv), NULL, n - have, GAP_JOINED);
}

// Rows [r0, r1) of a document, cut where comments hang below a line.
static void add_lines(Builder *b, u32 file, OpenDoc *od, u32 r0, u32 r1, ExcerptKind kind,
                      i32 hunk) {
    Review *rv = b->rv;
    while (r0 < r1) {
        u32 cut = r1;
        for (u32 r = r0; r < r1; r++) {
            u64 ids[1];
            if (comments_at(rv, file, od, r, ids, 1) || composer_at(rv, file, od, r)) {
                cut = r + 1;
                break;
            }
        }
        multi_add(b->m, od->doc->buf, od, r0, cut - 1, GAP_JOINED, kind);
        push_part(b, file, hunk, UINT32_MAX);
        if (b->left) left_context(b, file, r0, cut);
        u64 ids[32];
        u32 n = comments_at(rv, file, od, cut - 1, ids, ARRAY_LEN(ids));
        if (n) add_threads(b, file, ids, n);
        if (composer_at(rv, file, od, cut - 1)) add_composer(b, file);
        r0 = cut;
    }
}

// What hangs below a line: its comments, and the comment being written on it.
static void add_hanging(Builder *b, u32 file, OpenDoc *od, u32 row) {
    Review *rv = b->rv;
    u64 ids[32];
    u32 n = comments_at(rv, file, od, row, ids, ARRAY_LEN(ids));
    if (n) add_threads(b, file, ids, n);
    if (composer_at(rv, file, od, row)) add_composer(b, file);
}

// A change in the split layout: its old lines at the left and its new ones at the right, the
// first beside the first; the side with fewer lines is blank beside the rest. Cut where
// comments hang below a line of either side.
static void add_pair(Builder *b, u32 fi, u32 h) {
    Review *rv = b->rv;
    RvFile *f = &rv->files.items[fi];
    const RvHunk *x = &f->hunks.items[h];
    u32 oc = f->before ? x->old_count : 0, nc = f->after ? x->new_count : 0, n = MAX(oc, nc);
    for (u32 i = 0; i < n;) {
        u32 cut = n;
        for (u32 k = i; k < n; k++) {
            u64 id[1];
            bool hang = false;
            if (k < oc)
                hang |= comments_at(rv, fi, f->before, x->old_start + k, id, 1) ||
                        composer_at(rv, fi, f->before, x->old_start + k);
            if (k < nc)
                hang |= comments_at(rv, fi, f->after, x->new_start + k, id, 1) ||
                        composer_at(rv, fi, f->after, x->new_start + k);
            if (hang) {
                cut = k + 1;
                break;
            }
        }
        u32 lo = MIN(cut, oc), ro = MIN(cut, nc);
        if (lo > i)
            multi_add(b->left, f->before->doc->buf, f->before, x->old_start + i,
                      x->old_start + lo - 1, GAP_JOINED, EXCERPT_DELETED);
        if (cut > MAX(i, lo))
            multi_add_space(b->left, space_buffer(rv), NULL, cut - MAX(i, lo), GAP_JOINED);
        if (ro > i) {
            multi_add(b->m, f->after->doc->buf, f->after, x->new_start + i, x->new_start + ro - 1,
                      GAP_JOINED, EXCERPT_ADDED);
            push_part(b, fi, (i32)h, UINT32_MAX);
        }
        add_pads(b, fi, (i32)h, cut - MAX(i, ro));
        if (cut <= oc) add_hanging(b, fi, f->before, x->old_start + cut - 1);
        if (cut <= nc) add_hanging(b, fi, f->after, x->new_start + cut - 1);
        i = cut;
    }
}

typedef struct Span {
    u32 a, b;
} Span;
typedef Array(Span) Spans;

static int span_cmp(const void *x, const void *y) {
    const Span *a = x, *b = y;
    return a->a < b->a ? -1 : a->a > b->a;
}

static void spans_add(Spans *s, u32 a, u32 b) {
    if (b > a) array_push(s, ((Span){a, b}));
}

static void spans_merge(Spans *s) {
    if (!s->len) return;
    qsort(s->items, s->len, sizeof *s->items, span_cmp);
    usize k = 0;
    for (usize i = 1; i < s->len; i++) {
        if (s->items[i].a <= s->items[k].b)
            s->items[k].b = MAX(s->items[k].b, s->items[i].b);
        else
            s->items[++k] = s->items[i];
    }
    s->len = k + 1;
}

// Takes [a, b) out of every span.
static void spans_cut(Spans *s, u32 a, u32 b) {
    if (b <= a) return;
    Spans out = {0};
    for (usize i = 0; i < s->len; i++) {
        Span x = s->items[i];
        if (x.b <= a || x.a >= b) {
            array_push(&out, x);
            continue;
        }
        spans_add(&out, x.a, a);
        spans_add(&out, b, x.b);
    }
    array_free(s);
    *s = out;
}

static void add_note(Builder *b, u32 file, const char *text) {
    Row r = review_row_of(ROW_NOTE, file);
    r.text = str_dup(b->rv->rows_arena, str_from_cstr(text));
    add_rows(b, &r, 1);
}

static void add_expander(Builder *b, u32 file, u8 sub, u32 a, u32 z, bool blocked) {
    Row r = review_row_of(ROW_EXPAND, file);
    r.sub = sub;
    r.a = a;
    r.b = z;
    r.blocked = blocked;
    add_rows(b, &r, 1);
}

// The header of the changes [h0, h1) of a file, which are shown with the rows [first, end) of
// the newer side around them: "@@ -12,7 +12,9 @@", as a patch names them, and the mark of
// those changes. It also stands for the unchanged rows [a, z) hidden above it, which it
// unfolds as an expander does.
static void add_hunk_row(Builder *b, u32 file, u8 sub, u32 a, u32 z, bool blocked, u32 h0, u32 h1,
                         u32 first, u32 end) {
    const RvFile *f = &b->rv->files.items[file];
    Row r = review_row_of(ROW_HUNK, file);
    r.sub = sub;
    r.a = a;
    r.b = z;
    r.blocked = blocked;
    r.h0 = h0;
    r.h1 = h1;
    u32 added = 0, removed = 0;
    for (u32 h = h0; h < h1; h++) {
        added += f->hunks.items[h].new_count;
        removed += f->hunks.items[h].old_count;
    }
    u32 new_count = end - first, old_count = new_count - added + removed;
    i64 old_first = (i64)first + old_shift(f, first);
    r.text = str_fmt(b->rv->rows_arena, "@@ -%lld,%u +%u,%u @@",
                     (long long)(old_count ? old_first + 1 : old_first), old_count,
                     new_count ? first + 1 : first, new_count);
    add_rows(b, &r, 1);
}

// Whether change h of a file is shown in the span [a, z) of its newer side; `more` says that
// another span follows.
static bool hunk_in_span(const Builder *b, const RvFile *f, usize h, u32 a, u32 z, bool more) {
    const RvHunk *x = &f->hunks.items[h];
    if ((b->include && !b->include[h]) || x->new_start < a || x->new_start > z) return false;
    return !(x->new_start == z && (x->new_count || more));
}

// Comments that found no line shown: at the end of their file.
static void add_left_over(Builder *b, u32 file) {
    Review *rv = b->rv;
    u64 ids[64];
    u32 n = 0;
    for (usize i = 0; i < rv->marks.len && n < ARRAY_LEN(ids); i++) {
        RvMark *m = &rv->marks.items[i];
        if (m->file == file && !m->placed && m->id < PROPOSAL_MARK) ids[n++] = m->id;
    }
    // With changes filtered out, a comment not shown may be on one of them.
    if (b->filtered && b->include) return;
    if (n && review_settings(rv->app)->comments && b->step == UINT32_MAX) {
        add_note(b, file, "Comments on lines this review no longer shows:");
        add_threads(b, file, ids, n);
    }
}

static void add_file(Builder *b, u32 fi) {
    Review *rv = b->rv;
    RvFile *f = &rv->files.items[fi];
    Row head[2] = {review_row_of(ROW_GAP, fi), review_row_of(ROW_FILE, fi)};
    array_push(&rv->cards, (u32)rv->parts.len);
    add_rows(b, head, 2);
    if (f->fold) return;
    if (f->binary) {
        add_note(b, fi, "A binary file: its content is not shown.");
        return;
    }
    if (f->too_big) {
        add_note(b, fi, "Over 4 MB, or not readable: not shown.");
        return;
    }
    if (!f->hunks.len) {
        add_note(b, fi,
                 f->f.status == 'R'   ? "Renamed, with nothing changed inside."
                 : f->f.status == 'C' ? "Copied, with nothing changed inside."
                                      : "Nothing changed in the text (its mode, perhaps).");
        add_left_over(b, fi);
        return;
    }
    u32 ctx = review_settings(rv->app)->context;
    u32 rows = f->after ? review_content_rows(f->after->doc->buf) : 0;
    if (!f->after || !rows) {
        // Deleted, or emptied: the old lines are all there is.
        for (usize h = 0; h < f->hunks.len; h++) {
            RvHunk *x = &f->hunks.items[h];
            if (b->include && !b->include[h]) continue;
            add_hunk_row(b, fi, 0, 0, 0, false, (u32)h, (u32)h + 1, 0, 0);
            if (b->left)
                add_pair(b, fi, (u32)h);
            else if (f->before && x->old_count)
                add_lines(b, fi, f->before, x->old_start, x->old_start + x->old_count,
                          EXCERPT_DELETED, (i32)h);
        }
        add_left_over(b, fi);
        return;
    }
    Spans shown = {0};
    for (usize h = 0; h < f->hunks.len; h++) {
        RvHunk *x = &f->hunks.items[h];
        if (b->include && !b->include[h]) continue;
        u32 a = x->new_start > ctx ? x->new_start - ctx : 0;
        spans_add(&shown, a, MIN(x->new_start + x->new_count + ctx, rows));
        if (!x->new_count && x->new_start >= rows) spans_add(&shown, a, rows);
    }
    if (rv->full && !b->include) spans_add(&shown, 0, rows);
    if (!b->include || b->filtered) {
        for (usize i = 0; i + 1 < f->reveal.len; i += 2)
            spans_add(&shown, MIN(f->reveal.items[i], rows), MIN(f->reveal.items[i + 1], rows));
        // The lines of the comments on the newer side, wherever they are.
        for (usize i = 0; i < rv->marks.len && review_settings(rv->app)->comments; i++) {
            RvMark *m = &rv->marks.items[i];
            if (m->file != fi || m->od != f->after) continue;
            spans_add(&shown, MIN(mark_row(m, false), rows), MIN(mark_row(m, true) + 1, rows));
        }
        if (rv->composing && !rv->c_reply && rv->c_file == fi && rv->c_od == f->after) {
            const Buffer *ab = f->after->doc->buf;
            u32 r = rope_offset_to_point(buf_text(ab), buf_anchor_offset(ab, rv->c_end)).row;
            spans_add(&shown, MIN(r, rows), MIN(r + 1, rows));
        }
    }
    spans_merge(&shown);
    bool blocked_any = false;
    if (b->include) {
        // Lines of changes that belong to other steps are not shown as if unchanged.
        for (usize h = 0; h < f->hunks.len; h++) {
            RvHunk *x = &f->hunks.items[h];
            if (b->include[h]) continue;
            spans_cut(&shown, x->new_start, x->new_start + MAX(x->new_count, 1));
            blocked_any = true;
        }
    }
    u32 prev = 0;
    for (usize s = 0; s < shown.len; s++) {
        Span sp = shown.items[s];
        bool above = false, above_blocked = false;
        if (sp.a > prev) {
            bool blocked = false;
            for (usize h = 0; blocked_any && h < f->hunks.len; h++) {
                RvHunk *x = &f->hunks.items[h];
                blocked |= !b->include[h] && x->new_start < sp.a &&
                           x->new_start + MAX(x->new_count, 1) > prev;
            }
            above = true;
            above_blocked = blocked;
        }
        // The changes of this span have one header, which also unfolds what is hidden above.
        u32 h0 = UINT32_MAX, h1 = 0;
        for (usize h = 0; h < f->hunks.len; h++) {
            if (!hunk_in_span(b, f, h, sp.a, sp.b, s + 1 < shown.len)) continue;
            h0 = MIN(h0, (u32)h);
            h1 = (u32)h + 1;
        }
        if (h1)
            add_hunk_row(b, fi, s == 0 ? 0 : 1, above ? prev : sp.a, sp.a, above_blocked, h0, h1,
                         sp.a, sp.b);
        else if (above)
            add_expander(b, fi, s == 0 ? 0 : 1, prev, sp.a, above_blocked);
        u32 r = sp.a;
        for (usize h = 0; h < f->hunks.len; h++) {
            RvHunk *x = &f->hunks.items[h];
            if (!hunk_in_span(b, f, h, sp.a, sp.b, s + 1 < shown.len)) continue;
            if (x->new_start > r) add_lines(b, fi, f->after, r, x->new_start, EXCERPT_TEXT, -1);
            if (b->left) {
                add_pair(b, fi, (u32)h);
            } else {
                if (x->old_count && f->before)
                    add_lines(b, fi, f->before, x->old_start, x->old_start + x->old_count,
                              EXCERPT_DELETED, (i32)h);
                if (x->new_count)
                    add_lines(b, fi, f->after, x->new_start, x->new_start + x->new_count,
                              EXCERPT_ADDED, (i32)h);
            }
            r = MAX(r, x->new_start + x->new_count);
        }
        if (sp.b > r) add_lines(b, fi, f->after, r, sp.b, EXCERPT_TEXT, -1);
        prev = sp.b;
    }
    if (prev < rows && shown.len) add_expander(b, fi, 2, prev, rows, false);
    array_free(&shown);
    add_left_over(b, fi);
}

bool review_find_key(Review *rv, const char *key, HunkRef *out) {
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        for (usize h = 0; h < f->hunks.len; h++) {
            if (memcmp(f->hunks.items[h].key, key, 32)) continue;
            *out = (HunkRef){(u32)i, (u32)h};
            return true;
        }
    }
    return false;
}

// Rows the text of a step takes in the column beside it, in rows of the view.
static u32 step_rows(Review *rv, u32 s, f32 width, f32 line_h) {
    App *app = rv->app;
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    if (s >= rv->guide.step_count || line_h <= 0) return 2;
    const ReviewStep *st = &rv->guide.steps[s];
    u32 lines = 3; // title, the counter, a blank
    Str body = st->body;
    for (u32 guard = 0; body.len && guard < 200; guard++, lines++)
        review_wrap_next(app->win->ui_fonts, &body, width);
    // The files of the step.
    u32 files = 0;
    u32 last = UINT32_MAX;
    for (u32 k = 0; k < st->hunk_count; k++) {
        HunkRef h;
        if (review_find_key(rv, st->hunks[k], &h) && h.file != last) files++, last = h.file;
    }
    f32 px_h = (f32)(lines + 1) * (um.line_height + px(app, 4)) +
               (f32)files * (um.line_height + px(app, 8)) + px(app, 40);
    return (u32)ceilf(px_h / line_h);
}

static void build_guide(Builder *b) {
    Review *rv = b->rv;
    Tab *t = review_tab_of(rv->app, rv);
    f32 line_h = t ? t->view.line_h : 0;
    f32 width = rv->side.w - px(rv->app, 40);
    for (u32 s = 0; s < rv->guide.step_count; s++) {
        const ReviewStep *st = &rv->guide.steps[s];
        b->step = s;
        StepPlace place = {(u32)rv->parts.len, 0};
        Row head = review_row_of(ROW_STEP, UINT32_MAX);
        head.step = s;
        Row both[2] = {head, head};
        add_rows(b, both, s ? 2 : 1);
        // Its files, each with only its own changes.
        for (usize fi = 0; fi < rv->files.len; fi++) {
            RvFile *f = &rv->files.items[fi];
            u8 *include = arena_push_zero(rv->rows_arena, f->hunks.len + 1, 1);
            bool any = false;
            for (u32 k = 0; k < st->hunk_count; k++) {
                HunkRef h;
                if (review_find_key(rv, st->hunks[k], &h) && h.file == fi)
                    include[h.hunk] = 1, any = true;
                if (!f->hunks.len && !memcmp(st->hunks[k], f->key, 32)) any = true;
            }
            if (!any) continue;
            b->include = include;
            add_file(b, (u32)fi);
            b->include = NULL;
        }
        // Room for the text beside it.
        u32 have = 0;
        for (usize p = place.first_part; p < rv->parts.len; p++) {
            Excerpt ex = multi_excerpt(b->m, (u32)p);
            have += 1 + (ex.end > ex.start ? (u32)(ex.end - ex.start) / 40 : 0);
        }
        u32 need = step_rows(rv, s, width, line_h);
        u32 rows_now = 0;
        if (rv->parts.len > place.first_part) {
            Excerpt a = multi_excerpt(b->m, place.first_part);
            Excerpt z = multi_excerpt(b->m, (u32)rv->parts.len - 1);
            const Rope *mr = buf_text(multi_buffer(b->m));
            rows_now =
                rope_offset_to_point(mr, z.end).row - rope_offset_to_point(mr, a.start).row + 1;
        }
        UNUSED(have);
        if (rows_now < need) {
            Row fill[64];
            u32 n = MIN(need - rows_now, (u32)ARRAY_LEN(fill));
            for (u32 i = 0; i < n; i++) fill[i] = head;
            add_rows(b, fill, n);
        }
        place.last_part = (u32)rv->parts.len - 1;
        array_push(&rv->steps, place);
    }
    b->step = UINT32_MAX;
}

// Whether the two sides are shown side by side: asked for, in the Diff, in a tab wide enough
// for two columns of text.
static bool split_wanted(const Review *rv) {
    return rv->split && rv->mode == MODE_DIFF && rv->view_area.w >= px(rv->app, SPLIT_MIN_PT);
}

bool review_left_gap_row(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                         f32 y);
u32 review_left_words(void *user, EditorView *view, u32 row_start, u32 row_end, u32 *starts,
                      u32 *ends, u32 cap);

// The older side's own excerpts and view, made the first time the split layout is shown.
static void left_make(Review *rv) {
    if (rv->l_od) return;
    Document *doc = doc_new(1);
    buf_free(doc->buf);
    MultiBuffer *m = multi_new();
    doc->buf = multi_buffer(m);
    rv->l_od = app_add_virtual(rv->app, doc, "Review (older side)");
    rv->l_od->multi = m;
    multi_hold(rv->od, rv->l_od);
    rv->l_ed = editor_new(doc->buf);
    eview_init(rv->app, &rv->l_view, rv->l_ed);
    rv->l_view.od = rv->l_od;
    rv->l_view.focused = false;
    rv->l_view.scrollbar_alpha = 0;
    rv->l_hooks =
        (ViewHooks){.user = rv, .gap_row = review_left_gap_row, .words = review_left_words};
    rv->l_view.hooks = &rv->l_hooks;
}

void review_rebuild(Review *rv) {
    App *app = rv->app;
    Tab *t = review_tab_of(app, rv);
    MultiBuffer *m = rv->od->multi;
    if (!m) return;
    rv->build_due = false;
    bool split = split_wanted(rv);
    if (split) left_make(rv);
    if (t && split != rv->split_on) {
        // The sides line up only when no line takes two rows.
        if (split) rv->wrap_was = t->view.wrap;
        t->view.wrap = split ? false : rv->wrap_was;
    }
    rv->split_on = split;
    if (rv->l_od) multi_clear(rv->l_od->multi);
    // Come back to the same line of the same file.
    u32 at = 0;
    OpenDoc *was = t ? multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at) : NULL;
    Buffer *was_buf = was ? was->doc->buf : NULL;
    // A cursor on a file's header, or on a row of it that is not a line, comes back to that file.
    i32 was_card =
        t && !was_buf && rv->built ? review_card_at(rv, sel_head(editor_primary(t->ed))) : -1;
    f64 scroll = t ? t->view.target_y : 0;
    if (rv->composing && rv->c_ed) {
        u32 lines = rope_line_count(buf_text(rv->c_buf));
        rv->c_rows = CLAMP(lines, 3, 12) + 2;
    }
    multi_clear(m);
    array_clear(&rv->rows);
    array_clear(&rv->parts);
    array_clear(&rv->cards);
    array_clear(&rv->steps);
    array_clear(&rv->list); // listed again: the filter may show other files
    if (rv->rows_arena) arena_free(rv->rows_arena);
    rv->rows_arena = arena_new(0);
    for (usize i = 0; i < rv->marks.len; i++) rv->marks.items[i].placed = false;
    rv->c_part = UINT32_MAX;
    f32 view_w = rv->view_area.w > 0 ? rv->view_area.w : px(app, 800);
    f32 gutter = t ? t->view.text_x - t->view.area.x : px(app, 60);
    Builder b = {.rv = rv,
                 .m = m,
                 .left = split ? rv->l_od->multi : NULL,
                 .wrap_w = MIN(view_w - gutter - px(app, 80), px(app, CARD_MAX_PT) - px(app, 60)),
                 .step = UINT32_MAX};
    rv->built_width = view_w;
    if (!rv->listed) {
        add_note(&b, UINT32_MAX, rv->listing ? "Listing what changed…" : "");
    } else if (rv->error[0]) {
        add_note(&b, UINT32_MAX, rv->error);
    } else if (!rv->files.len) {
        char text[320];
        snprintf(text, sizeof text, "Nothing changed against %s.", rv->sides.label);
        add_note(&b, UINT32_MAX, text);
    } else if (rv->mode == MODE_GUIDE && rv->guide.step_count) {
        build_guide(&b);
    } else {
        // Only what the bar's filter asks for: the changes not read yet, those read, or all.
        u32 shown = 0;
        for (usize fi = 0; fi < rv->files.len; fi++) {
            RvFile *f = &rv->files.items[fi];
            if (!review_file_shown(rv, f)) continue;
            u8 *include = arena_push_zero(rv->rows_arena, f->hunks.len + 1, 1);
            bool all = true;
            for (usize h = 0; h < f->hunks.len; h++) {
                include[h] = key_shown(rv, f->hunks.items[h].key);
                all &= include[h] != 0;
            }
            b.filtered = true;
            b.include = all ? NULL : include;
            add_file(&b, (u32)fi);
            b.include = NULL;
            b.filtered = false;
            shown++;
        }
        if (!shown)
            add_note(&b, UINT32_MAX,
                     rv->filter == FILTER_UNREVIEWED ? "All changes reviewed."
                     : rv->filter == FILTER_REVIEWED
                         ? "Nothing reviewed yet. Mark as reviewed, on a change, or Reviewed, on "
                           "a file, puts it here."
                         : "No changes.");
    }
    Row end[2] = {review_row_of(ROW_GAP, UINT32_MAX), review_row_of(ROW_GAP, UINT32_MAX)};
    add_rows(&b, end, 2);
    // Revisions shown are not checked out: they take no edit.
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        if (f->before) multi_protect(m, f->before->doc->buf);
        if (f->after && !f->live) multi_protect(m, f->after->doc->buf);
        if (f->after && f->live && f->after->missing) multi_protect(m, f->after->doc->buf);
    }
    multi_protect(m, rv->blank);
    if (split) {
        MultiBuffer *left = rv->l_od->multi;
        for (usize i = 0; i < rv->files.len; i++) {
            RvFile *f = &rv->files.items[i];
            if (!f->before) continue;
            multi_hold(rv->l_od, f->before);
            multi_protect(left, f->before->doc->buf);
        }
        multi_protect(left, rv->blank);
        editor_set_cursor(rv->l_ed, 0);
        rv->l_view.seen_revision = editor_revision(rv->l_ed);
    }
    if (t) {
        u32 back;
        // The view stays where it was: moving the cursor back must not scroll to it.
        bool stay = true;
        if (was_buf && multi_from_source(m, was_buf, at, &back)) {
            editor_set_cursor(t->ed, back);
        } else if (was_card >= 0 && (usize)was_card < rv->cards.len) {
            editor_set_cursor(t->ed, card_caret(rv, (u32)was_card));
        } else if (rv->cards.len) {
            editor_set_cursor(t->ed, card_caret(rv, 0));
            stay = rv->built;
        } else {
            editor_set_cursor(t->ed, 0);
            stay = rv->built;
        }
        if (stay) {
            t->view.target_y = t->view.scroll_y = scroll;
            t->view.seen_revision = editor_revision(t->ed);
        }
        rv->built = true;
    }
    app->dirty = true;
}

// --- where things are ---------------------------------------------------------------------

// The geometry the rows that are not lines of a file are drawn and clicked with: the tab's
// view, or in the split layout the whole width of both sides.
static EditorView *rows_view(Review *rv, Tab *t) {
    return rv->split_on ? &rv->wide : &t->view;
}

// The part an offset of the view is in, and the Row when it is a blank one.
Row *review_row_at(Review *rv, u32 offset, i32 *part) {
    MultiBuffer *m = rv->od->multi;
    i32 p = multi_excerpt_at(m, offset);
    if (part) *part = p;
    if (p < 0 || (usize)p >= rv->parts.len) return NULL;
    PartInfo *pi = &rv->parts.items[p];
    if (pi->row == UINT32_MAX) return NULL;
    Excerpt ex = multi_excerpt(m, (u32)p);
    u32 index = offset >= ex.start ? offset - ex.start : 0;
    u32 first = pi->row;
    if (first >= rv->rows.len) return NULL;
    u32 count = rv->rows.items[first].count;
    return &rv->rows.items[first + MIN(index, count ? count - 1 : 0)];
}

// The card (index into cards) an offset is in.
i32 review_card_at(Review *rv, u32 offset) {
    i32 p = multi_excerpt_at(rv->od->multi, offset);
    i32 card = -1;
    for (usize i = 0; i < rv->cards.len; i++)
        if ((i32)rv->cards.items[i] <= p) card = (i32)i;
    return card;
}

u32 review_card_file(Review *rv, u32 card) {
    PartInfo *pi = &rv->parts.items[rv->cards.items[card]];
    return rv->rows.items[pi->row + 1].file;
}

// The offset of a card's header row.
static u32 card_offset(Review *rv, u32 card) {
    return multi_excerpt(rv->od->multi, rv->cards.items[card]).start + 1;
}

// Where the caret goes on a card: its first line of text, past the rows before it (a fold, a
// note), never over the name of the file. A card with no text keeps it on the header.
static u32 card_caret(Review *rv, u32 card) {
    u32 end = card + 1 < rv->cards.len ? rv->cards.items[card + 1] : (u32)rv->parts.len;
    for (u32 part = rv->cards.items[card] + 1; part < end && part < rv->parts.len; part++)
        if (rv->parts.items[part].row == UINT32_MAX)
            return multi_excerpt(rv->od->multi, part).start;
    return card_offset(rv, card);
}

// Puts the cursor on a card and its header at the top of the view.
void review_go_to_card(Review *rv, u32 card) {
    Tab *t = review_tab_of(rv->app, rv);
    if (!t || card >= rv->cards.len) return;
    u32 header = card_offset(rv, card);
    editor_set_cursor(t->ed, card_caret(rv, card));
    DisplayPoint p = dmap_offset_to_point(editor_display(t->ed), header, BIAS_LEFT);
    t->view.target_y = MAX(eview_row_y(&t->view, p.row) - t->view.line_h, 0);
    t->view.seen_revision = editor_revision(t->ed);
    rv->app->dirty = true;
}

void review_go_to_file(Review *rv, u32 fi) {
    for (usize c = 0; c < rv->cards.len; c++)
        if (review_card_file(rv, (u32)c) == fi) {
            review_go_to_card(rv, (u32)c);
            return;
        }
}

i32 review_current_card(Review *rv) {
    Tab *t = review_tab_of(rv->app, rv);
    if (!t || !rv->cards.len) return -1;
    return review_card_at(rv, sel_head(editor_primary(t->ed)));
}

u32 review_current_file(Review *rv) {
    i32 c = review_current_card(rv);
    return c < 0 ? UINT32_MAX : review_card_file(rv, (u32)c);
}

// Where a row of the view is on screen, from its offset.
f32 review_offset_y(Tab *t, u32 offset) {
    DisplayPoint p = dmap_offset_to_point(editor_display(t->ed), offset, BIAS_LEFT);
    return t->view.area.y + (f32)(eview_row_y(&t->view, p.row) - floor(t->view.scroll_y));
}

// --- the guide ------------------------------------------------------------------------------

static void wake(void *user) {
    platform_wake();
}

// Every change of the review, for the guide and its key.
void review_guide_hunks(Review *rv, Arena *arena) {
    array_clear(&rv->guide_hunks);
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        Str now = review_after_text(f, arena);
        if (!f->hunks.len) {
            ReviewGuideHunk g = {.path = f->f.path, .lines = S("(no change of text)\n")};
            memcpy(g.key, f->key, 33);
            array_push(&rv->guide_hunks, g);
            continue;
        }
        for (usize h = 0; h < f->hunks.len; h++) {
            RvHunk *x = &f->hunks.items[h];
            ByteBuf b = {0};
            Str old = review_lines_of(f->old_text, x->old_start, x->old_count);
            Str neu = review_lines_of(now, x->new_start, x->new_count);
            for (Str s = old; s.len;) {
                usize n = str_find_char(s, '\n');
                n = n == STR_NPOS ? s.len : n + 1;
                array_push(&b, '-');
                array_append(&b, s.ptr, n);
                s = str_sub(s, n, s.len);
            }
            for (Str s = neu; s.len;) {
                usize n = str_find_char(s, '\n');
                n = n == STR_NPOS ? s.len : n + 1;
                array_push(&b, '+');
                array_append(&b, s.ptr, n);
                s = str_sub(s, n, s.len);
            }
            ReviewGuideHunk g = {.path = f->f.path,
                                 .old_start = x->old_start,
                                 .old_count = x->old_count,
                                 .new_start = x->new_start,
                                 .new_count = x->new_count,
                                 .lines = str_dup(arena, (Str){(const char *)b.items, b.len})};
            memcpy(g.key, x->key, 33);
            array_push(&rv->guide_hunks, g);
            array_free(&b);
        }
    }
}

static void guide_set(Review *rv, const ReviewGuide *g) {
    if (rv->guide_arena) arena_free(rv->guide_arena);
    rv->guide_arena = arena_new(0);
    ReviewStore tmp = {.arena = rv->guide_arena};
    // review_guide_copy copies into a store's arena; a store made only for that will do.
    review_guide_copy(&tmp, g, "");
    rv->guide = tmp.guide;
}

// The guide for the diff as it is: kept, asked of the model, or by folder.
void review_guide_prepare(Review *rv, bool again) {
    App *app = rv->app;
    ArenaMark scratch = scratch_begin(NULL);
    review_guide_hunks(rv, scratch.arena);
    char key[33];
    review_diff_key(rv->guide_hunks.items, (u32)rv->guide_hunks.len, key);
    if (!again && rv->store.guide.step_count && !strcmp(rv->store.guide_diff, key)) {
        guide_set(rv, &rv->store.guide);
        snprintf(rv->guide_note, sizeof rv->guide_note, "%s",
                 rv->guide.from_model ? "Written by the model, kept from before"
                                      : "Grouped by folder");
        scratch_end(scratch);
        return;
    }
    ReviewGuide folders;
    review_guide_by_folder(rv->guide_hunks.items, (u32)rv->guide_hunks.len, scratch.arena,
                           &folders);
    guide_set(rv, &folders);
    const AiConfig *config = agent_config(app);
    bool model =
        review_settings(app)->guide && config && ai_config_usable(config) && rv->guide_hunks.len;
    if (!model) {
        snprintf(rv->guide_note, sizeof rv->guide_note, "%s",
                 review_settings(app)->guide
                     ? "Grouped by folder: no model is set up (\"ai\" settings)"
                     : "Grouped by folder (\"review.guide\" asks a model)");
        review_guide_copy(&rv->store, &folders, key);
        rv->store_dirty = true;
        scratch_end(scratch);
        return;
    }
    Str system, user;
    review_guide_prompt(rv->guide_hunks.items, (u32)rv->guide_hunks.len, GUIDE_BUDGET,
                        scratch.arena, &system, &user);
    AiConversation conv = {0};
    AiMessage *msg = ai_add_message(&conv, false);
    ai_add_block(msg, AI_TEXT, user, S(""), S(""), false);
    AiRequest req = {.config = config,
                     .model = config->model,
                     .system = system,
                     .conversation = &conv,
                     .max_tokens = 4096};
    if (rv->call) model_call_free(rv->call);
    rv->call = model_call_start(&req, wake, app);
    ai_conversation_free(&conv);
    snprintf(rv->guide_note, sizeof rv->guide_note, "Writing the guide… (by folder until then)");
    scratch_end(scratch);
}

static void guide_answer(Review *rv) {
    App *app = rv->app;
    ModelStream *s = model_call_stream(rv->call);
    const char *error = model_call_error(rv->call);
    ArenaMark scratch = scratch_begin(NULL);
    review_guide_hunks(rv, scratch.arena);
    char key[33];
    review_diff_key(rv->guide_hunks.items, (u32)rv->guide_hunks.len, key);
    if (error) {
        snprintf(rv->guide_note, sizeof rv->guide_note, "Grouped by folder: %s", error);
    } else {
        ByteBuf out = {0};
        for (usize i = 0; i < s->message.blocks.len; i++) {
            const AiBlock *b = &s->message.blocks.items[i];
            if (b->kind == AI_TEXT) array_append(&out, b->text, strlen(b->text));
        }
        ReviewGuide g;
        Str why;
        if (review_parse_guide((Str){(const char *)out.items, out.len}, rv->guide_hunks.items,
                               (u32)rv->guide_hunks.len, scratch.arena, &g, &why)) {
            guide_set(rv, &g);
            review_guide_copy(&rv->store, &g, key);
            rv->store_dirty = true;
            snprintf(rv->guide_note, sizeof rv->guide_note,
                     "Written by the model: check it against the changes");
        } else {
            snprintf(rv->guide_note, sizeof rv->guide_note,
                     "Grouped by folder: the answer did not fit (%.*s)", (int)MIN(why.len, 160),
                     why.ptr);
        }
        array_free(&out);
    }
    model_call_free(rv->call);
    rv->call = NULL;
    scratch_end(scratch);
    if (rv->mode == MODE_GUIDE) rv->build_due = true;
    app->dirty = true;
}

void review_set_mode(Review *rv, u8 mode) {
    if (mode == MODE_GUIDE && (!rv->guide_asked || !rv->guide.step_count)) {
        rv->guide_asked = true;
        review_guide_prepare(rv, false);
    }
    rv->mode = mode;
    rv->build_due = true;
    Tab *t = review_tab_of(rv->app, rv);
    if (t) t->view.target_y = t->view.scroll_y = 0;
}

// A page takes the keys of a list; the changes give them back to the text.
void review_set_section(Review *rv, u8 section) {
    App *app = rv->app;
    if (section >= SEC_COUNT || rv->section == section) return;
    rv->section = section;
    rv->page_sel = 0;
    rv->page_scroll = 0;
    rv->build_due = true;
    if (review_tab_of(app, rv) == app_active_tab(app)) {
        if (section != SEC_CHANGES) {
            if (rv->composing) review_composer_close(rv);
            rv->focus = FOCUS_LIST;
            app->win->focus = FOCUS_REVIEW;
        } else if (app->win->focus == FOCUS_REVIEW) {
            app->win->focus = FOCUS_EDITOR;
        }
    }
    app->dirty = true;
}

void review_set_filter(Review *rv, u8 filter) {
    if (filter >= FILTER_COUNT) return;
    if (rv->mode != MODE_DIFF) review_set_mode(rv, MODE_DIFF);
    if (rv->filter == filter) return;
    rv->filter = filter;
    rv->built = false; // another list of changes: from its top
    rv->build_due = true;
    rv->app->dirty = true;
}

// --- comments being written ------------------------------------------------------------------

void review_composer_close(Review *rv) {
    rv->composing = false;
    rv->c_reply = 0;
    rv->c_explain = rv->c_ask = rv->c_review = (RectF){0};
    if (rv->app->win->focus == FOCUS_REVIEW && rv->focus == FOCUS_COMMENT)
        rv->app->win->focus = FOCUS_EDITOR;
    rv->build_due = true;
}

void review_composer_open(Review *rv, u32 file, OpenDoc *od, u32 first, u32 last, u64 reply) {
    App *app = rv->app;
    if (rv->commit[0]) {
        app_set_status(app, "comments are written on all the changes: Show all changes first");
        return;
    }
    if (!review_settings(app)->comments) {
        app_set_status(app, "comments are off (\"review\": {\"comments\": false})");
        return;
    }
    if (!rv->c_buf) {
        rv->c_buf = buf_new(1, S(""));
        rv->c_ed = editor_new(rv->c_buf);
        eview_init(app, &rv->c_view, rv->c_ed);
        rv->c_view.plain = rv->c_view.wrap = true;
    }
    editor_select_all(rv->c_ed);
    editor_insert(rv->c_ed, S(""));
    rv->composing = true;
    rv->c_reply = reply;
    rv->c_file = file;
    rv->c_od = od;
    if (od) {
        const Buffer *b = od->doc->buf;
        const Rope *rope = buf_text(b);
        rv->c_start = buf_anchor_at(b, rope_line_start(rope, first), BIAS_RIGHT);
        rv->c_end = buf_anchor_at(b, rope_line_start(rope, last), BIAS_LEFT);
    }
    rv->c_rows = 5;
    rv->focus = FOCUS_COMMENT;
    app->win->focus = FOCUS_REVIEW;
    rv->build_due = true;
}

// A comment of the person's on rows [first, last] of a side of a file, kept and placed.
ReviewComment *review_comment_add(Review *rv, u32 file, OpenDoc *od, u32 first, u32 last, Str text,
                                  i64 now) {
    RvFile *f = &rv->files.items[file];
    ArenaMark scratch = scratch_begin(NULL);
    const Buffer *b = od->doc->buf;
    const Rope *rope = buf_text(b);
    Str all = rope_to_str(rope, scratch.arena);
    Str quote = review_lines_of(all, first, last - first + 1);
    if (quote.len && quote.ptr[quote.len - 1] == '\n') quote.len--;
    bool old = od == f->before;
    ReviewComment c = {.path = f->f.path,
                       .old_side = old,
                       .object =
                           old ? str_from_cstr(rv->sides.old_index ? "index" : rv->sides.old_rev)
                               : str_from_cstr(rv->sides.new_rev),
                       .first = first,
                       .last = last,
                       .quote = quote,
                       .author = str_from_cstr(rv->author),
                       .text = text,
                       .time = now};
    ReviewComment *added = review_add_comment(&rv->store, &c);
    RvMark m = {.id = added->id,
                .file = file,
                .od = od,
                .start = buf_anchor_at(b, rope_line_start(rope, first), BIAS_RIGHT),
                .end = buf_anchor_at(b, rope_line_start(rope, last), BIAS_LEFT)};
    array_push(&rv->marks, m);
    rv->store_dirty = true;
    scratch_end(scratch);
    return added;
}

void review_composer_save(Review *rv) {
    App *app = rv->app;
    if (!rv->composing) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = str_trim(rope_to_str(buf_text(rv->c_buf), scratch.arena));
    if (!text.len) {
        app_set_status(app, "write something first, or Escape to drop it");
        scratch_end(scratch);
        return;
    }
    i64 now = (i64)time(NULL);
    if (rv->c_reply) {
        ReviewComment *c = review_find_comment(&rv->store, rv->c_reply);
        if (c) review_add_reply(&rv->store, c, str_from_cstr(rv->author), text, now);
        // A thread of the service: the reply is sent there, and shown here meanwhile.
        if (c && c->host) hosting_thread_reply(app, c->host, text);
    } else if (rv->c_od && rv->c_file < rv->files.len) {
        const Buffer *b = rv->c_od->doc->buf;
        const Rope *rope = buf_text(b);
        u32 first = rope_offset_to_point(rope, buf_anchor_offset(b, rv->c_start)).row;
        u32 last = MAX(rope_offset_to_point(rope, buf_anchor_offset(b, rv->c_end)).row, first);
        review_comment_add(rv, rv->c_file, rv->c_od, first, last, text, now);
    }
    rv->store_dirty = true;
    review_count_comments(rv);
    scratch_end(scratch);
    review_composer_close(rv);
    app_set_status(app, "comment saved");
}

// A comment on the lines of the selection, or of the cursor.
// The lines the selection, or the cursor, is on: a file, one of its sides, and rows [first,
// last] of it. Lines of both sides go to one side: with only removed and unchanged lines, the
// older one; with added lines, the newer one, removed lines at the ends left out. False, with
// why, on a row that is not a line of a file, or across files.
bool review_selected_lines(Review *rv, u32 *file, OpenDoc **od, u32 *first, u32 *last,
                           const char **why) {
    Tab *t = review_tab_of(rv->app, rv);
    *why = "put the cursor on a line of a file";
    if (!t) return false;
    SelRange s = editor_primary(t->ed);
    // In the split layout, a row with no line on the newer side stands beside a removed line:
    // that one is meant.
    Row *pad = rv->split_on ? review_row_at(rv, s.start, NULL) : NULL;
    if (pad && pad->kind == ROW_PAD) {
        u32 drow = dmap_offset_to_point(editor_display(t->ed), s.start, BIAS_LEFT).row;
        DisplayMap *ldm = editor_display(rv->l_ed);
        Excerpt ex;
        u32 src;
        if (drow < dmap_row_count(ldm) &&
            multi_to_source(rv->l_od->multi, dmap_point_to_offset(ldm, (DisplayPoint){drow, 0}),
                            &ex, &src) &&
            ex.kind == EXCERPT_DELETED) {
            u32 fi = review_file_of_before(rv, ex.owner);
            if (fi != UINT32_MAX) {
                *file = fi;
                *od = ex.owner;
                *first = *last = rope_offset_to_point(buf_text(ex.source), src).row;
                return true;
            }
        }
    }
    Excerpt ea, eb;
    u32 a, b;
    bool ok_a = multi_to_source(rv->od->multi, s.start, &ea, &a);
    bool ok_b = multi_to_source(rv->od->multi, s.end > s.start ? s.end - 1 : s.end, &eb, &b);
    if (!ok_a || !ok_b || ea.kind == EXCERPT_SPACE || eb.kind == EXCERPT_SPACE) return false;
    i32 p = multi_excerpt_at(rv->od->multi, s.start);
    u32 fa = p >= 0 && (usize)p < rv->parts.len ? rv->parts.items[p].file : UINT32_MAX;
    if (fa >= rv->files.len) return false;
    u32 r0 = rope_offset_to_point(buf_text(ea.source), a).row,
        r1 = rope_offset_to_point(buf_text(eb.source), b).row;
    *file = fa;
    if (ea.source == eb.source) {
        *od = ea.owner;
        *first = MIN(r0, r1);
        *last = MAX(r0, r1);
        return true;
    }
    i32 q = multi_excerpt_at(rv->od->multi, s.end > s.start ? s.end - 1 : s.end);
    u32 fb = q >= 0 && (usize)q < rv->parts.len ? rv->parts.items[q].file : UINT32_MAX;
    RvFile *f = &rv->files.items[fa];
    if (fb != fa) {
        *why = "the selection runs over more than one file: take the lines of one";
        return false;
    }
    if (ea.kind != EXCERPT_ADDED && eb.kind != EXCERPT_ADDED && f->before) {
        // Removed and unchanged lines: all of them are lines of the older side.
        if (ea.kind != EXCERPT_DELETED) r0 = (u32)((i64)r0 + old_shift(f, r0));
        if (eb.kind != EXCERPT_DELETED) r1 = (u32)((i64)r1 + old_shift(f, r1));
        *od = f->before;
    } else {
        // With added lines, the newer side's: a removed line at the start gives way to the
        // lines that replaced it, one at the end to the line above them.
        i32 ha = rv->parts.items[p].hunk, hb = rv->parts.items[q].hunk;
        if (ea.kind == EXCERPT_DELETED) {
            if (ha < 0 || (usize)ha >= f->hunks.len) return false;
            r0 = f->hunks.items[ha].new_start;
        }
        if (eb.kind == EXCERPT_DELETED) {
            if (hb < 0 || (usize)hb >= f->hunks.len || !f->hunks.items[hb].new_start) return false;
            r1 = f->hunks.items[hb].new_start - 1;
        }
        *od = f->after;
    }
    if (!*od || r0 > r1) return false;
    *first = r0;
    *last = r1;
    return true;
}

// A comment on the lines of the selection, or of the cursor.
void review_comment_here(Review *rv) {
    u32 file, first, last;
    OpenDoc *od;
    const char *why;
    if (review_selected_lines(rv, &file, &od, &first, &last, &why))
        review_composer_open(rv, file, od, first, last, 0);
    else
        app_set_status(rv->app, "%s", why);
}

// A comment on rows [r0, r1] of the split layout's older side, dragged over in its gutter: the
// lines of the older revision there, the blank rows at either end left out.
static void comment_left_rows(Review *rv, u32 r0, u32 r1) {
    DisplayMap *ldm = editor_display(rv->l_ed);
    u32 rows = dmap_row_count(ldm);
    Excerpt ea = {0}, eb = {0};
    u32 a = 0, b = 0;
    bool ok_a = false, ok_b = false;
    for (u32 r = r0; r <= r1 && r < rows && !ok_a; r++)
        ok_a = multi_to_source(rv->l_od->multi, dmap_point_to_offset(ldm, (DisplayPoint){r, 0}),
                               &ea, &a) &&
               ea.kind != EXCERPT_SPACE;
    for (u32 r = MIN(r1, rows ? rows - 1 : 0) + 1; r-- > r0 && !ok_b;)
        ok_b = multi_to_source(rv->l_od->multi, dmap_point_to_offset(ldm, (DisplayPoint){r, 0}),
                               &eb, &b) &&
               eb.kind != EXCERPT_SPACE;
    u32 fi = ok_a ? review_file_of_before(rv, ea.owner) : UINT32_MAX;
    if (!ok_a || !ok_b || ea.source != eb.source || fi == UINT32_MAX) {
        // Rows where the older side has nothing of one file: the newer side's, as dragged.
        review_comment_here(rv);
        return;
    }
    const Rope *rope = buf_text(ea.source);
    review_composer_open(rv, fi, ea.owner, rope_offset_to_point(rope, a).row,
                         rope_offset_to_point(rope, b).row, 0);
}

// The press on a + of the gutter starts selecting whole lines from there.
void review_gutter_press(Review *rv, Tab *t, f32 y, bool left) {
    eview_mouse_down(&t->view, t->view.area.x + 1, y, 1, false, false);
    rv->gutter_press = true;
    rv->gutter_left = left;
    rv->app->win->drag_tab = t;
}

void review_mouse_up(App *app, Tab *t) {
    Review *rv = review_rv_of(t);
    if (!rv || !rv->gutter_press) return;
    rv->gutter_press = false;
    app->dirty = true;
    if (!rv->gutter_left) {
        review_comment_here(rv);
        return;
    }
    SelRange s = editor_primary(t->ed);
    DisplayMap *dm = editor_display(t->ed);
    u32 r0 = dmap_offset_to_point(dm, s.start, BIAS_LEFT).row;
    u32 r1 = dmap_offset_to_point(dm, s.end > s.start ? s.end - 1 : s.end, BIAS_LEFT).row;
    comment_left_rows(rv, r0, MAX(r0, r1));
}

// --- input ----------------------------------------------------------------------------------

void review_toggle_fold(Review *rv, u32 fi) {
    if (fi >= rv->files.len) return;
    RvFile *f = &rv->files.items[fi];
    f->fold = !f->fold;
    f->fold_set = true;
    rv->build_due = true;
}

void review_toggle_reviewed(Review *rv, u32 fi) {
    if (fi >= rv->files.len) return;
    RvFile *f = &rv->files.items[fi];
    bool on = !review_file_reviewed(rv, f);
    review_set_file_reviewed(rv, f, on);
    app_set_status(rv->app, "%.*s %s", STR_ARG(f->f.path), on ? "reviewed" : "not reviewed");
}

void review_toggle_step(Review *rv, u32 s) {
    if (s >= rv->guide.step_count) return;
    const ReviewStep *st = &rv->guide.steps[s];
    bool all = st->hunk_count > 0;
    for (u32 k = 0; k < st->hunk_count; k++) all &= review_is_reviewed(&rv->store, st->hunks[k]);
    for (u32 k = 0; k < st->hunk_count; k++) review_set_reviewed(&rv->store, st->hunks[k], !all);
    rv->marks_serial++;
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        review_mark_path(&rv->store, f->f.path, review_file_reviewed(rv, f));
    }
    rv->store_dirty = rv->build_due = true;
}

void review_file_menu(Review *rv, f32 x, f32 y) {
    App *app = rv->app;
    Event ev = {.kind = EV_MOUSE_DOWN, .x = x, .y = y, .button = 3};
    menus_context(app, &ev);
}

// Puts the changes [h0, h1) of a file of the working tree back as the older side has them: an
// edit of the open file like any other, undone with Undo and kept by saving.
static void revert_hunks(Review *rv, RvFile *f, u32 h0, u32 h1) {
    App *app = rv->app;
    if (!review_hunk_revertable(rv, f)) return;
    const Rope *rope = buf_text(f->after->doc->buf);
    u32 lines = rope_line_count(rope), len = rope_len(rope);
    Replacement *edits = calloc(h1 - h0 + 1, sizeof *edits);
    ASSERT(edits);
    u32 n = 0;
    for (u32 h = h0; h < h1 && h < f->hunks.len; h++) {
        const RvHunk *x = &f->hunks.items[h];
        u32 a = x->new_start < lines ? rope_line_start(rope, x->new_start) : len;
        u32 z = x->new_start + x->new_count < lines
                    ? rope_line_start(rope, x->new_start + x->new_count)
                    : len;
        edits[n++] = (Replacement){a, z, review_lines_of(f->old_text, x->old_start, x->old_count)};
    }
    app_edit_doc(app, f->after, edits, n);
    free(edits);
    rv->armed_ns = 0;
    rv->build_due = true;
    app_set_status(app, "reverted in %.*s: save it to keep that, or undo", STR_ARG(f->f.path));
}

void review_expand(Review *rv, Row *row, int how) {
    if (row->blocked || row->file >= rv->files.len) return;
    RvFile *f = &rv->files.items[row->file];
    u32 a = row->a, b = row->b;
    if (how < 0) a = b > EXPAND_LINES && b - EXPAND_LINES > a ? b - EXPAND_LINES : a; // up
    if (how > 0) b = MIN(b, a + EXPAND_LINES);                                        // down
    array_push(&f->reveal, a);
    array_push(&f->reveal, b);
    rv->build_due = true;
}

// What the buttons of a comment do, and the rows that open: from a click, or from the actions
// of the same names on the row the cursor is in.
void review_comment_resolve(Review *rv, ReviewComment *c) {
    c->resolved = !c->resolved;
    if (c->host) hosting_thread_resolve(rv->app, c->host, c->resolved);
    if (!c->resolved) array_push(&rv->open_resolved, c->id);
    rv->store_dirty = rv->build_due = true;
    review_count_comments(rv);
}

void review_comment_delete(Review *rv, u64 id) {
    ReviewComment *c = review_find_comment(&rv->store, id);
    if (c && c->host) {
        app_set_status(rv->app, "a thread of the hosting service is deleted there, not here");
        return;
    }
    review_remove_comment(&rv->store, id);
    for (usize i = 0; i < rv->marks.len; i++)
        if (rv->marks.items[i].id == id) {
            array_remove(&rv->marks, i);
            break;
        }
    rv->store_dirty = rv->build_due = true;
    review_count_comments(rv);
}

// All the resolved threads of the line of a "resolved comments" row open.
void review_resolved_show(Review *rv, const Row *row) {
    for (usize i = 0; i < rv->store.comments.len; i++) {
        ReviewComment *c = &rv->store.comments.items[i];
        RvMark *m = mark_of(rv, c->id), *first = mark_of(rv, row->id);
        if (c->resolved && m && first && m->od == first->od &&
            mark_row(m, true) == mark_row(first, true))
            array_push(&rv->open_resolved, c->id);
    }
    rv->build_due = true;
}

// The row of the review the cursor is in: a comment, "N unchanged lines"... NULL in the text
// of a file.
Row *review_cursor_row(Review *rv, Tab *t) {
    if (!t) return NULL;
    i32 p = multi_excerpt_at(rv->od->multi, sel_head(editor_primary(t->ed)));
    if (p < 0 || (usize)p >= rv->parts.len) return NULL;
    u32 row = rv->parts.items[p].row;
    return row < rv->rows.len ? &rv->rows.items[row] : NULL;
}

bool review_click_row(Review *rv, Tab *t, Row *row, u32 offset, f32 x, f32 y, f32 row_y) {
    App *app = rv->app;
    EditorView *view = rows_view(rv, t);
    f32 lh = view->line_h;
    RectF full = {view->area.x, row_y, view->area.w, lh};
    UNUSED(offset);
    switch ((RowKind)row->kind) {
    case ROW_FILE: {
        HeaderLayout h = review_header_layout(app, full);
        RectF check = {h.check.x - px(app, 4), full.y, h.counts_x - h.check.x + px(app, 90),
                       full.h};
        if (rect_contains(h.menu, x, y)) {
            review_go_to_file(rv, row->file);
            editor_set_cursor(t->ed, offset);
            review_file_menu(rv, x, y);
        } else if (rect_contains(check, x, y) && x >= h.check.x - px(app, 4)) {
            review_toggle_reviewed(rv, row->file);
        } else {
            review_toggle_fold(rv, row->file);
        }
        return true;
    }
    case ROW_EXPAND: {
        int how = 0;
        if (x < view->text_x)
            how = row->sub == 0 ? -1 : row->sub == 2 ? 1 : (y < row_y + lh * 0.5f ? 1 : -1);
        review_expand(rv, row, how);
        return true;
    }
    case ROW_HUNK: {
        RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
        if (!f) return true;
        HunkLayout h = review_hunk_layout(rv, row, full);
        if (rect_contains(h.mark, x, y)) {
            review_set_hunks_reviewed(rv, f, row->h0, row->h1,
                                      !review_hunks_reviewed(rv, f, row->h0, row->h1));
        } else if (h.revert.w > 0 && rect_contains(h.revert, x, y)) {
            if (h.armed) {
                revert_hunks(rv, f, row->h0, row->h1);
            } else if (row->h0 < f->hunks.len) {
                rv->armed_file = row->file;
                memcpy(rv->armed_key, f->hunks.items[row->h0].key, sizeof rv->armed_key);
                rv->armed_ns = app->now_ns;
            }
        } else if (row->b > row->a && !row->blocked) {
            int how = 0;
            if (x < view->text_x) how = row->sub == 0 ? -1 : (y < row_y + lh * 0.5f ? 1 : -1);
            review_expand(rv, row, how);
        }
        return true;
    }
    case ROW_RESOLVED: {
        review_resolved_show(rv, row);
        return true;
    }
    case ROW_THREAD: {
        if (row->sub != LINE_AUTHOR) return true;
        RectF box = review_card_box(rv, view);
        RvProposal *pr = review_proposal_of(rv, row->id);
        ThreadButtons b = review_thread_buttons(rv, box, row_y, lh, pr != NULL);
        if (pr) {
            const char *verb = rect_contains(b.resolve, x, y) ? "accept"
                               : rect_contains(b.reply, x, y) ? "discuss"
                               : rect_contains(b.del, x, y)   ? "dismiss"
                                                              : NULL;
            char action[64];
            snprintf(action, sizeof action, "review-proposal-%s:%u", verb ? verb : "", pr->number);
            if (verb) app_run_action(app, action);
            return true;
        }
        ReviewComment *c = review_find_comment(&rv->store, row->id);
        if (!c) return true;
        if (rect_contains(b.resolve, x, y))
            review_comment_resolve(rv, c);
        else if (rect_contains(b.reply, x, y))
            review_composer_open(rv, row->file, NULL, 0, 0, c->id);
        else if (rect_contains(b.del, x, y))
            review_comment_delete(rv, c->id);
        return true;
    }
    case ROW_COMPOSER: {
        ComposerLayout c =
            review_composer_layout(rv, view, row_y - (f32)row->index * lh, row->count);
        if (rect_contains(c.save, x, y)) {
            review_composer_save(rv);
        } else if (rect_contains(c.cancel, x, y)) {
            review_composer_close(rv);
        } else if (rect_contains(c.agent, x, y)) {
            app_run_action(app, c.ask ? "review-ask" : "review-explain");
        } else if (rect_contains(c.review, x, y)) {
            app_run_action(app, "review-agent-review-selection");
        } else {
            rv->focus = FOCUS_COMMENT;
            app->win->focus = FOCUS_REVIEW;
            eview_mouse_down(&rv->c_view, x, y, 1, false, false);
            eview_mouse_up(&rv->c_view);
        }
        return true;
    }
    default:
        return true;
    }
}

void review_list_open(Review *rv, u32 index) {
    if (index >= rv->list.len) return;
    ListRow *lr = &rv->list.items[index];
    if (lr->file != UINT32_MAX) review_go_to_file(rv, lr->file);
}

// --- layout and drawing of the tab -----------------------------------------------------------

RectF review_layout(App *app, Tab *t, RectF content) {
    Review *rv = review_rv_of(t);
    if (!rv) return content;
    f32 bar_h = (f32)review_bar_rows(rv) * review_bar_row_h(app);
    rv->bar = (RectF){content.x, content.y, content.w, bar_h};
    f32 side_w = 0;
    if (rv->mode == MODE_GUIDE && rv->guide.step_count)
        side_w = MIN(px(app, SIDE_GUIDE_PT), content.w * 0.38f);
    else if (rv->mode == MODE_DIFF && rv->show_files)
        side_w = MIN(px(app, SIDE_LIST_PT), content.w * 0.32f);
    if (content.w < px(app, 500) || rv->section != SEC_CHANGES) side_w = 0;
    rv->side = (RectF){content.x, content.y + bar_h, side_w, content.h - bar_h};
    rv->view_area =
        (RectF){content.x + side_w, content.y + bar_h, content.w - side_w, content.h - bar_h};
    // Comments wrap to the width: a much wider or narrower view builds them again.
    if (rv->built_width > 0 && fabsf(rv->built_width - rv->view_area.w) > px(app, 40) &&
        (rv->store.comments.len || rv->composing || rv->mode == MODE_GUIDE))
        rv->build_due = true;
    // The split layout comes and goes with the room there is.
    if (split_wanted(rv) != rv->split_on) rv->build_due = true;
    rv->left_area = rv->main_area = rv->view_area;
    if (rv->split_on && !rv->build_due) {
        f32 half = floorf(rv->view_area.w * 0.5f);
        rv->left_area.w = half;
        rv->main_area.x += half;
        rv->main_area.w -= half;
    }
    return rv->main_area;
}

// The file whose card is at the top of the view, when its header is above it.
static void draw_sticky(Review *rv, Tab *t) {
    App *app = rv->app;
    rv->sticky = (RectF){0};
    rv->sticky_file = UINT32_MAX;
    if (!rv->cards.len) return;
    EditorView *view = &t->view;
    bool in_gap;
    u32 drow = eview_row_at(view, view->scroll_y + 1, &in_gap);
    u32 offset = dmap_point_to_offset(editor_display(t->ed), (DisplayPoint){drow, 0});
    i32 card = review_card_at(rv, offset);
    if (card < 0) return;
    u32 header = card_offset(rv, (u32)card);
    if (offset <= header) return;
    // Not over the next card's own header.
    u32 fi = review_card_file(rv, (u32)card);
    if (fi >= rv->files.len || rv->files.items[fi].fold) return;
    const EditorView *across = rows_view(rv, t);
    RectF row = {across->area.x, view->area.y, across->area.w, view->line_h};
    if ((usize)card + 1 < rv->cards.len) {
        f32 next = review_offset_y(t, card_offset(rv, (u32)card + 1));
        if (next < row.y + row.h * 2) return;
    }
    gfx_rect(app->win->renderer, row, g_theme.background);
    review_draw_file_header(rv, &rv->files.items[fi], row, true);
    rv->sticky = row;
    rv->sticky_file = fi;
}

static void draw_composer(Review *rv, Tab *t) {
    App *app = rv->app;
    if (!rv->composing || rv->c_part == UINT32_MAX || rv->c_part >= rv->parts.len) return;
    Excerpt ex = multi_excerpt(rv->od->multi, rv->c_part);
    f32 top = review_offset_y(t, ex.start);
    ComposerLayout c = review_composer_layout(rv, rows_view(rv, t), top, rv->c_rows);
    if (c.box.y > t->view.area.y + t->view.area.h || c.box.y + c.box.h < t->view.area.y) return;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    bool typing = app->win->focus == FOCUS_REVIEW && rv->focus == FOCUS_COMMENT;
    rv->c_view.focused = typing;
    // In the editor's font: a view puts the cursor on a grid of columns, which the interface's
    // font, proportional, does not keep to.
    eview_update(&rv->c_view, 1, fontset_metrics(app->win->fonts), c.text, app->win->scale,
                 app->now_ns);
    gfx_clip(app->win->renderer, &rv->view_area);
    eview_draw(&rv->c_view, app->win->renderer, app->win->fonts, app->win->scale, app->now_ns);
    if (!buf_len(rv->c_buf))
        draw_text(app->win->renderer, app->win->ui_fonts,
                  rv->c_reply ? S("Reply…") : S("Leave a comment…"), c.text.x + px(app, 6),
                  c.text.y + m.baseline, g_theme.dim, c.text.x, c.text.x + c.text.w);
    gfx_clip(app->win->renderer, NULL);
}

// The + to comment, in the gutter of the line under the pointer.
static void draw_hover(Review *rv, Tab *t) {
    App *app = rv->app;
    EditorView *view = &t->view;
    f32 mx = app->assist.mouse_x, my = app->assist.mouse_y;
    bool left = rv->split_on && rect_contains(rv->left_area, mx, my);
    if (left) view = &rv->l_view;
    if (!review_settings(app)->comments || !rect_contains(view->area, mx, my) || mx > view->text_x)
        return;
    bool in_gap;
    u32 drow = eview_row_at(view, (f64)(my - view->area.y) + view->scroll_y, &in_gap);
    if (in_gap) return;
    u32 offset =
        dmap_point_to_offset(editor_display(left ? rv->l_ed : t->ed), (DisplayPoint){drow, 0});
    Excerpt ex;
    u32 src;
    if (!multi_to_source(left ? rv->l_od->multi : rv->od->multi, offset, &ex, &src) ||
        ex.kind == EXCERPT_SPACE)
        return;
    f32 y = view->area.y + (f32)(eview_row_y(view, drow) - floor(view->scroll_y));
    f32 d = MIN(view->line_h - px(app, 2), px(app, 18));
    RectF box = {view->area.x + px(app, 3), y + roundf((view->line_h - d) * 0.5f), d, d};
    gfx_rect_styled(app->win->renderer, box, g_theme.accent, px(app, UI_RADIUS), 0, g_theme.accent);
    f32 bar = MAX(1, px(app, 2));
    gfx_rect(app->win->renderer,
             (RectF){box.x + d * 0.25f, box.y + (d - bar) * 0.5f, d * 0.5f, bar},
             g_theme.background);
    gfx_rect(app->win->renderer,
             (RectF){box.x + (d - bar) * 0.5f, box.y + d * 0.25f, bar, d * 0.5f},
             g_theme.background);
}

// The older side of the split layout, level with the tab's view, and the line between them.
static void draw_left(Review *rv, Tab *t) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    EditorView *left = &rv->l_view;
    left->wrap = false;
    left->focused = false;
    left->scrollbar_alpha = 0;
    left->hooks = &rv->l_hooks;
    left->tab_width = t->view.tab_width;
    left->lsp = NULL;
    left->tokens = NULL;
    left->token_count = 0;
    eview_update(left, 0, fontset_metrics(app->win->fonts), rv->left_area, app->win->scale,
                 app->now_ns);
    left->scroll_y = left->target_y = t->view.scroll_y;
    gfx_clip(r, &rv->left_area);
    eview_draw(left, r, app->win->fonts, app->win->scale, app->now_ns);
    gfx_clip(r, &rv->view_area);
    gfx_rect(r, (RectF){rv->main_area.x, rv->main_area.y, ui_hair(app), rv->main_area.h},
             g_theme.gutter_line);
    // Rows across both sides start where the older side's text does.
    rv->wide = *left;
    rv->wide.area = rv->view_area;
}

// The rows that are not lines of a file, across both sides of the split layout.
static void draw_wide(Review *rv, Tab *t) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    EditorView *view = &t->view;
    DisplayMap *dm = editor_display(t->ed);
    bool in_gap;
    u32 total = dmap_row_count(dm);
    f32 bottom = rv->view_area.y + rv->view_area.h;
    for (u32 drow = eview_row_at(view, view->scroll_y, &in_gap); drow < total; drow++) {
        f32 y = view->area.y + (f32)(eview_row_y(view, drow) - floor(view->scroll_y));
        if (y > bottom) break;
        Row *row = review_row_at(rv, dmap_point_to_offset(dm, (DisplayPoint){drow, 0}), NULL);
        if (!row || row->kind == ROW_PAD) continue;
        gfx_rect(r, (RectF){rv->view_area.x, y, rv->view_area.w, view->line_h}, g_theme.background);
        review_draw_row(rv, &rv->wide, r, app->win->fonts, row, y);
    }
}

void review_draw(App *app, Tab *t, bool focused) {
    Review *rv = review_rv_of(t);
    if (!rv) return;
    Renderer *r = app->win->renderer;
    if (rv->build_due) {
        review_rebuild(rv);
        // The view lays itself out for the new text.
        eview_update(&t->view, 0, fontset_metrics(app->win->fonts), rv->view_area, app->win->scale,
                     app->now_ns);
    }
    review_draw_bar(rv);
    review_hint_bar(rv);
    if (rv->section != SEC_CHANGES) {
        review_draw_page(rv, focused && app->win->focus == FOCUS_REVIEW);
        return;
    }
    if (rv->side.w > 0) {
        if (rv->mode == MODE_GUIDE)
            review_draw_guide_side(rv, t);
        else
            review_draw_files(rv);
    }
    t->view.lsp = NULL;
    t->view.tokens = NULL;
    t->view.token_count = 0;
    t->view.focused = focused && app->win->focus == FOCUS_EDITOR;
    t->view.scrollbar_alpha = app_scrollbar_alpha(app, t);
    t->view.hooks = &rv->hooks;
    if (rv->split_on) draw_left(rv, t);
    gfx_clip(r, &rv->main_area);
    eview_draw(&t->view, r, app->win->fonts, app->win->scale, app->now_ns);
    gfx_clip(r, &rv->view_area);
    if (rv->split_on) draw_wide(rv, t);
    draw_hover(rv, t);
    draw_sticky(rv, t);
    gfx_clip(r, NULL);
    draw_composer(rv, t);
}

// --- opening ------------------------------------------------------------------------------

static Review *review_new(App *app, Tab *t) {
    Review *rv = calloc(1, sizeof *rv);
    ASSERT(rv);
    rv->app = app;
    rv->od = t->od;
    rv->serial = ++g_serial;
    rv->blank = buf_new(1, S(""));
    rv->f_buf = buf_new(1, S(""));
    rv->f_ed = editor_new(rv->f_buf);
    rv->show_files = review_settings(app)->file_list;
    rv->split = review_settings(app)->split;
    rv->hooks = (ViewHooks){.user = rv, .gap_row = review_hook_gap_row, .words = review_hook_words};
    rv->hover_row = UINT32_MAX;
    rv->c_part = UINT32_MAX;
    review_store_init(&rv->store);
    t->od->review = rv;
    t->view.hooks = &rv->hooks;
    return rv;
}

// top: the repository's folder. It is the one git looks at when the review is opened, and
// stays the review's own when git follows another folder of the project.
static void set_base(Review *rv, const ReviewBase *base, const char *top) {
    App *app = rv->app;
    char spec[256];
    review_base_spec(base, spec, sizeof spec);
    bool same = rv->listed && !strcmp(spec, rv->spec) && !strcmp(top, rv->top);
    rv->base = *base;
    snprintf(rv->spec, sizeof rv->spec, "%s", spec);
    snprintf(rv->top, sizeof rv->top, "%s", top);
    if (!same) {
        store_save(rv);
        review_store_free(&rv->store);
        review_store_init(&rv->store);
        rv->store_loaded = false;
        rv->store_path[0] = 0;
        array_clear(&rv->marks);
        rv->listed = false;
        rv->guide_asked = false;
        rv->guide.step_count = 0;
        rv->commits = 0;
        rv->log = NULL;
        rv->log_count = 0;
        rv->commit[0] = rv->commit_subject[0] = 0;
        rv->show_thread = 0;
        rv->page_sel = 0;
        rv->page_scroll = 0;
        free_files(rv);
        rv->mode = MODE_DIFF;
        // Another change: a filter typed for the last one would hide its files.
        editor_select_all(rv->f_ed);
        editor_insert(rv->f_ed, S(""));
        array_clear(&rv->list);
        rv->list_sel = 0;
        rv->list_scroll = 0;
    }
    // The tab says what it compares with.
    free(rv->od->title);
    char title[300];
    snprintf(title, sizeof title, base->kind == REVIEW_HEAD ? "Review" : "Review: %s", spec);
    // A pull request is known by its number and title, not by the commits compared.
    hosting_review_title(app, spec, title, sizeof title);
    rv->od->title = strdup(title);
    ASSERT(rv->od->title);
    review_list_start(rv);
    rv->build_due = true;
}

static void open_spec_in(App *app, Str spec, Str jump, const char *top) {
    if (!top[0]) {
        app_set_status(app, "this folder is not in a git repository");
        return;
    }
    ReviewBase base;
    if (!review_base_parse(spec, &base)) {
        app_set_status(app, "review: \"%.*s\" is not a ref, a range or head",
                       (int)MIN(spec.len, 100), spec.ptr);
        return;
    }
    Tab *t = review_tab(app);
    if (t) {
        app_reveal_tab(app, t);
    } else {
        t = multi_tab_new(app, "Review");
        review_new(app, t);
    }
    Review *rv = t->od->review;
    snprintf(rv->jump, sizeof rv->jump, "%.*s", (int)MIN(jump.len, sizeof rv->jump - 1),
             jump.ptr ? jump.ptr : "");
    set_base(rv, &base, top);
    if (!rv->listing && rv->jump[0]) {
        u32 fi = review_file_index(rv, str_from_cstr(rv->jump));
        if (fi != UINT32_MAX) review_go_to_file(rv, fi);
        rv->jump[0] = 0;
    }
    app->win->focus = FOCUS_EDITOR;
}

static void open_spec(App *app, Str spec, Str jump) {
    open_spec_in(app, spec, jump, app->git.repo ? app->git.top : "");
}

// "merge-base" in the review_settings is the branch the review is made against.
void review_open_default(App *app, const char *spec) {
    if (!strcmp(spec, "merge-base")) {
        const char *branch = review_settings(app)->base_branch;
        if (branch[0]) {
            open_spec(app, str_from_cstr(branch), S(""));
            return;
        }
        ArenaMark scratch = scratch_begin(NULL);
        Str b = review_default_branch(scratch.arena, app->git.top);
        open_spec(app, b.len ? b : S("head"), S(""));
        scratch_end(scratch);
        return;
    }
    open_spec(app, str_from_cstr(spec), S(""));
}

static void base_answer(App *app, const PickItem *item, Str text) {
    text = str_trim(text);
    if (item->label[0]) {
        // The label is "spec  —  what it is".
        Str label = str_from_cstr(item->label);
        usize cut = str_find(label, S("  "));
        ArenaMark scratch = scratch_begin(NULL);
        review_open_default(
            app, str_cstr(scratch.arena, str_sub(label, 0, cut == STR_NPOS ? label.len : cut)));
        scratch_end(scratch);
    } else if (text.len) {
        ArenaMark scratch = scratch_begin(NULL);
        review_open_default(app, str_cstr(scratch.arena, text));
        scratch_end(scratch);
    }
}

typedef struct AskJob {
    App *app;
    Arena *arena;
    char top[4096];
    u8 what; // ASK_BASE: any base; ASK_NEWER, ASK_OLDER: one side of the open review
    Str branches, commits, fallback;
} AskJob;

// The default branch, as last looked up: what a branch that is not checked out is compared
// with when the review had the last commit or the index as its older side.

#define WORKING_TREE "working tree"

// What a list answered: the label chosen, else what was typed.
static void answer_text(const PickItem *item, Str text, char *out, usize cap) {
    text = str_trim(text);
    if (item->label[0])
        snprintf(out, cap, "%s", item->label);
    else
        snprintf(out, cap, "%.*s", (int)MIN(text.len, cap - 1), text.ptr);
}

static void side_push(Picker *p, const char *name, const char *detail) {
    PickItem it = {0};
    snprintf(it.label, sizeof it.label, "%s", name);
    snprintf(it.detail, sizeof it.detail, "%s", detail);
    array_push(&p->all, it);
}

// One side of the open review replaced, the other kept.
static void side_change(App *app, bool newer_side, const char *chosen) {
    Review *rv = review_rv_of(review_tab(app));
    if (!rv || !chosen[0]) return;
    char newer[200], older[200];
    review_base_sides(&rv->base, newer, sizeof newer, older, sizeof older);
    bool two_dots = rv->base.kind == REVIEW_RANGE && !rv->base.symmetric;
    if (newer_side)
        snprintf(newer, sizeof newer, "%s", strcmp(chosen, WORKING_TREE) ? chosen : "");
    else
        snprintf(older, sizeof older, "%s", chosen);
    // A branch that is not checked out is compared with a branch: the default one, when the
    // older side was the last commit, the index or nothing (one commit alone).
    bool fixed = !strcmp(older, "head") || !strcmp(older, "index") || !older[0];
    if (newer[0] && fixed && (newer_side || !older[0]))
        snprintf(older, sizeof older, "%s",
                 app->default_branch[0] && strcmp(app->default_branch, newer) ? app->default_branch
                                                                              : "HEAD");
    if (!newer[0] && !older[0]) snprintf(older, sizeof older, "head");
    ReviewBase base;
    if (!strcmp(newer, older)) {
        app_set_status(app, "review: %s compared with itself has no changes", newer);
        return;
    }
    if (!review_base_compose(str_from_cstr(newer), str_from_cstr(older), two_dots, &base)) {
        app_set_status(app, "review: \"%s\" is not a branch, a tag or a commit", chosen);
        return;
    }
    char spec[420];
    review_base_spec(&base, spec, sizeof spec);
    open_spec_in(app, str_from_cstr(spec), S(""), rv->top);
}

static void newer_answer(App *app, const PickItem *item, Str text) {
    char chosen[200];
    answer_text(item, text, chosen, sizeof chosen);
    side_change(app, true, chosen);
}

static void older_answer(App *app, const PickItem *item, Str text) {
    char chosen[200];
    answer_text(item, text, chosen, sizeof chosen);
    side_change(app, false, chosen);
}

// The list for one side: what the review has now first, then the branches by their last
// commit. A name that is not listed (a tag, a commit) can be typed.
static void side_posted(AskJob *j) {
    App *app = j->app;
    Review *rv = review_rv_of(review_tab(app));
    if (!rv) return;
    char newer[200], older[200];
    review_base_sides(&rv->base, newer, sizeof newer, older, sizeof older);
    ArenaMark scratch = scratch_begin(NULL);
    const char *current = str_cstr(scratch.arena, review_branch(rv));
    bool is_newer = j->what == ASK_NEWER;
    picker_open_list(app,
                     is_newer ? "Review which branch (the newer side)"
                              : "Compare with (the older side: a branch, a tag, a commit)",
                     is_newer ? newer_answer : older_answer);
    Picker *p = &app->win->picker;
    array_clear(&p->all);
    if (is_newer) {
        char detail[64];
        snprintf(detail, sizeof detail, "%.40s, with what is not committed", current);
        side_push(p, WORKING_TREE, detail);
    } else {
        if (app->default_branch[0] && strcmp(app->default_branch, newer))
            side_push(p, app->default_branch, "the default branch");
        if (!newer[0]) {
            side_push(p, "head", "the last commit");
            side_push(p, "index", "what is not staged");
        }
    }
    for (Str s = j->branches; s.len;) {
        usize n = str_find_char(s, '\n');
        Str line = str_trim(str_sub(s, 0, n == STR_NPOS ? s.len : n));
        s = str_sub(s, n == STR_NPOS ? s.len : n + 1, s.len);
        if (!line.len || line.len >= 200 || str_ends_with(line, S("/HEAD"))) continue;
        const char *name = str_cstr(scratch.arena, line);
        // Not the other side, and not what is listed first.
        if (!strcmp(name, is_newer ? older : newer)) continue;
        if (!is_newer && !strcmp(name, app->default_branch)) continue;
        bool cur = !strcmp(name, current);
        side_push(p, name,
                  cur && is_newer                      ? "the current branch, as committed"
                  : cur                                ? "the current branch"
                  : !strcmp(name, app->default_branch) ? "the default branch"
                                                       : "");
    }
    scratch_end(scratch);
    p->free_text = true;
    p->seen_edits = (usize)-1;
}

static void ask_posted(void *arg) {
    AskJob *j = arg;
    App *app = j->app;
    if (!app->git.closing)
        snprintf(app->default_branch, sizeof app->default_branch, "%.*s",
                 (int)MIN(j->fallback.len, sizeof app->default_branch - 1), j->fallback.ptr);
    if (!app->git.closing && j->what != ASK_BASE) {
        side_posted(j);
    } else if (!app->git.closing) {
        Picker *p = &app->win->picker;
        picker_open_list(app, "Review against (a branch, a commit, A..B, head, index)",
                         base_answer);
        array_clear(&p->all);
        PickItem it = {0};
        const char *configured = review_settings(app)->base;
        snprintf(it.label, sizeof it.label, "%s", configured);
        snprintf(it.detail, sizeof it.detail, "%s", "from the settings");
        array_push(&p->all, it);
        static const char *const fixed[][2] = {{"head", "the last commit"},
                                               {"index", "what is not staged"}};
        for (usize i = 0; i < ARRAY_LEN(fixed); i++) {
            if (!strcmp(fixed[i][0], configured)) continue;
            it = (PickItem){0};
            snprintf(it.label, sizeof it.label, "%s", fixed[i][0]);
            snprintf(it.detail, sizeof it.detail, "%s", fixed[i][1]);
            array_push(&p->all, it);
        }
        for (Str s = j->branches; s.len;) {
            usize n = str_find_char(s, '\n');
            Str line = str_trim(str_sub(s, 0, n == STR_NPOS ? s.len : n));
            s = str_sub(s, n == STR_NPOS ? s.len : n + 1, s.len);
            if (!line.len || str_ends_with(line, S("/HEAD"))) continue;
            it = (PickItem){0};
            snprintf(it.label, sizeof it.label, "%.*s", (int)MIN(line.len, 300), line.ptr);
            snprintf(it.detail, sizeof it.detail, "%s",
                     str_eq(line, j->fallback) ? "the default branch" : "from where they parted");
            array_push(&p->all, it);
        }
        for (Str s = j->commits; s.len;) {
            usize n = str_find_char(s, '\n');
            Str line = str_sub(s, 0, n == STR_NPOS ? s.len : n);
            s = str_sub(s, n == STR_NPOS ? s.len : n + 1, s.len);
            usize tab = str_find_char(line, '\t');
            if (tab == STR_NPOS) continue;
            it = (PickItem){0};
            snprintf(it.label, sizeof it.label, "%.*s^!  %.*s", (int)tab, line.ptr,
                     (int)MIN(line.len - tab - 1, 200), line.ptr + tab + 1);
            snprintf(it.detail, sizeof it.detail, "%s", "this commit alone");
            array_push(&p->all, it);
        }
        p->free_text = true;
        p->seen_edits = (usize)-1;
    }
    arena_free(j->arena);
    free(j);
}

static void ask_work(void *arg) {
    AskJob *j = arg;
    GitResult b =
        git_run(j->arena, j->top,
                (const char *[]){"for-each-ref", "--sort=-committerdate",
                                 j->what == ASK_BASE ? "--count=30" : "--count=40",
                                 "--format=%(refname:short)", "refs/heads", "refs/remotes", NULL});
    j->branches = b.code == 0 ? b.out : S("");
    GitResult c =
        git_run(j->arena, j->top, (const char *[]){"log", "-n", "15", "--format=%h%x09%s", NULL});
    j->commits = c.code == 0 ? c.out : S("");
    j->fallback = review_default_branch(j->arena, j->top);
    pool_post_main(j->app->pool, ask_posted, j);
}

void review_ask_start(App *app, u8 what) {
    AskJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->arena = arena_new(0);
    j->what = what;
    // One side of the open review: from its own repository.
    Review *rv = what == ASK_BASE ? NULL : review_rv_of(review_tab(app));
    snprintf(j->top, sizeof j->top, "%s", rv ? rv->top : app->git.top);
    pool_submit_named(app->pool, "Review", ask_work, j);
}

void review_open(App *app, const char *spec, Str jump) {
    if (!app->git.repo) {
        app_set_status(app, app->git.checked ? "this folder is not in a git repository"
                                             : "git is still looking at this folder");
        return;
    }
    if (spec) {
        if (!strcmp(spec, "merge-base") && !jump.len) {
            review_open_default(app, spec);
            return;
        }
        open_spec(app, str_from_cstr(spec), jump);
        return;
    }
    review_ask_start(app, ASK_BASE);
}

// --- every loop ----------------------------------------------------------------------------

void review_tick(App *app) {
    Tab *t = review_tab(app);
    Review *rv = review_rv_of(t);
    if (!rv) return;
    // The working tree moved (a save, a commit, a file changed on disk): list again.
    if (!rv->listing && rv->listed && !rv->sides.new_rev[0] &&
        rv->list_generation != app->git.generation)
        review_list_start(rv);
    // Edits in the files shown: their changes again, and the cards when the lines moved.
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        if (!f->live || !f->after) continue;
        usize edits = buf_text_edit_count(f->after->doc->buf);
        if (edits == f->hunks_edits) continue;
        if (!f->edited_ns) f->edited_ns = app->now_ns;
        if (app->now_ns - f->edited_ns < REBUILD_DELAY_NS) continue;
        f->edited_ns = 0;
        RvHunks was = f->hunks;
        f->hunks = (RvHunks){0};
        file_hunks(rv, f);
        if (!same_shape(&was, &f->hunks)) rv->build_due = true;
        array_free(&was);
        app->dirty = true;
    }
    if (rv->call && !model_call_poll(rv->call)) guide_answer(rv);
    // The comment being written grows with its text.
    if (rv->composing && rv->c_buf) {
        u32 lines = rope_line_count(buf_text(rv->c_buf));
        if (CLAMP(lines, 3, 12) + 2 != rv->c_rows) rv->build_due = true;
    }
    // The pointer over the view: the + of a line and buttons light up.
    if (rect_contains(rv->view_area, app->assist.mouse_x, app->assist.mouse_y)) {
        u32 key = (u32)(app->assist.mouse_y / MAX(t->view.line_h, 1)) * 4 +
                  (app->assist.mouse_x < t->view.text_x);
        if (key != rv->hover_row) {
            rv->hover_row = key;
            app->dirty = true;
        }
    }
    if (rv->store_dirty) {
        review_comments_sync(rv);
        store_save(rv);
    }
}

void review_doc_free(App *app, OpenDoc *od) {
    Review *rv = od->review;
    if (!rv) return;
    UNUSED(app);
    review_comments_sync(rv);
    rv->store_dirty = true;
    store_save(rv);
    if (rv->call) model_call_free(rv->call);
    free_files(rv);
    array_free(&rv->files);
    array_free(&rv->guide_hunks);
    array_free(&rv->docs);
    array_free(&rv->marks);
    review_proposals_free(rv);
    array_free(&rv->proposals);
    free(rv->revert_path);
    array_free(&rv->open_resolved);
    array_free(&rv->rows);
    array_free(&rv->parts);
    array_free(&rv->cards);
    array_free(&rv->steps);
    array_free(&rv->list);
    array_free(&rv->hits);
    if (rv->rows_arena) arena_free(rv->rows_arena);
    if (rv->list_arena) arena_free(rv->list_arena);
    if (rv->guide_arena) arena_free(rv->guide_arena);
    review_store_free(&rv->store);
    if (rv->c_ed) editor_free(rv->c_ed);
    if (rv->c_buf) buf_free(rv->c_buf);
    if (rv->l_ed) editor_free(rv->l_ed); // its text goes with the tab's document's sources
    editor_free(rv->f_ed);
    buf_free(rv->f_buf);
    buf_free(rv->blank);
    if (app->win->focus == FOCUS_REVIEW) app->win->focus = FOCUS_EDITOR;
    free(rv);
    od->review = NULL;
}
