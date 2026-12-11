// The review of a change: the files that differ between a base and the working tree (or two
// revisions), shown as cards of excerpts with a header each, unchanged lines that unfold on a
// click, the words that changed inside a line, comments under the lines they are about, and a
// guide that reads the change in steps.
//
// It is a tab of excerpts, so added lines stay editable when the newer side is the working
// tree. Everything that is not text of a file (headers, "19 unchanged lines", comments, the
// space of a step) sits on blank rows of EXCERPT_SPACE, which the view leaves to the hooks
// here. What is compared, what git says and what is kept come from workspace/review.c.
#include "app/app.h"

#include "ai/provider.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "text/diff.h"
#include "workspace/review.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EXPAND_LINES 20
#define REBUILD_DELAY_NS 250000000ull // an edit waits this long before the cards follow it
#define GUIDE_BUDGET KB(60)
#define SIDE_LIST_PT 300
#define SIDE_GUIDE_PT 380
#define CARD_MAX_PT 760 // comments are not wider than this

enum { MODE_DIFF, MODE_GUIDE };
enum { FOCUS_LIST, FOCUS_FILTER, FOCUS_COMMENT };

typedef enum RowKind {
    ROW_GAP,      // space between two files
    ROW_FILE,     // a file's header
    ROW_NOTE,     // a line about the file: binary, too big, renamed only
    ROW_EXPAND,   // "N unchanged lines"
    ROW_THREAD,   // a line of a comment and its replies
    ROW_RESOLVED, // "3 resolved comments from A and B"
    ROW_COMPOSER, // where a comment is being written
    ROW_STEP,     // the space of a step of the guide
} RowKind;

enum { LINE_AUTHOR, LINE_TEXT, LINE_REPLY_AUTHOR, LINE_REPLY_TEXT, LINE_PAD };

// One blank row of the view, and what is drawn on it.
typedef struct Row {
    u8 kind;
    u8 sub;           // EXPAND: 0 above the first excerpt, 1 between two, 2 below; THREAD: LINE_*
    bool blocked;     // EXPAND: the lines hold changes of another step of the guide
    u32 file;         // UINT32_MAX for none
    u32 a, b;         // EXPAND: rows of the new side not shown, [a, b); RESOLVED: how many
    u32 step;         // UINT32_MAX for none
    u64 id;           // THREAD, RESOLVED, COMPOSER: the comment
    u32 index, count; // place in its block of rows
    Str text, right;  // THREAD: what the line says; RESOLVED, NOTE: the text
} Row;
typedef Array(Row) Rows;

// What each excerpt of the view is.
typedef struct PartInfo {
    u32 file; // UINT32_MAX for none
    i32 hunk; // the change a removed or added excerpt belongs to, else -1
    u32 row;  // EXCERPT_SPACE: its first Row, else UINT32_MAX
    u32 step; // UINT32_MAX outside the guide
} PartInfo;

typedef struct RvHunk {
    u32 old_start, old_count, new_start, new_count; // rows
    char key[33];
} RvHunk;
typedef Array(RvHunk) RvHunks;

typedef Array(u32) U32s;

typedef struct RvFile {
    ReviewFile f;            // strings in the list arena
    OpenDoc *after, *before; // the newer and the older side; NULL when there is none
    bool live;               // after is the working tree's document, which can be edited
    Str old_text;            // in the list arena
    bool binary, too_big;
    RvHunks hunks;
    usize hunks_edits; // of after's buffer
    u64 edited_ns;
    u32 added, removed;
    bool fold, fold_set; // folded, and whether by hand
    U32s reveal;         // pairs [a, b) of new rows shown beside the context
    u32 comments, open;  // comments on it, and those not resolved
    char key[33];        // stands for the file when it has no change of text
} RvFile;
typedef Array(RvFile) RvFiles;

// Where a comment is while the review is open.
typedef struct RvMark {
    u64 id;
    u32 file;
    OpenDoc *od;
    Anchor start, end;
    bool placed; // shown under its line in the last build
} RvMark;

typedef struct RvDoc {
    char key[33];
    OpenDoc *od;
} RvDoc;

typedef struct ListRow {
    u32 file; // UINT32_MAX: a folder
    Str folder;
} ListRow;

typedef struct StepPlace {
    u32 first_part, last_part;
} StepPlace;

struct Review {
    App *app;
    OpenDoc *od; // the tab's document
    u64 serial;
    char spec[256];
    ReviewBase base;
    ReviewSides sides;
    char top[4096];
    char author[128];
    char error[300];
    u32 commits;
    // The files, as last listed.
    Arena *list_arena;
    RvFiles files;
    u32 total;
    bool listing, list_again, listed;
    u64 list_generation;
    char jump[1024];
    Array(RvDoc) docs; // revision documents made so far, by content
    Buffer *blank;     // the buffer blank rows are said to be in
    // What is kept.
    ReviewStore store;
    char store_path[4096];
    bool store_dirty, store_loaded;
    Array(RvMark) marks;
    Array(u64) open_resolved;
    // The view.
    u8 mode;
    bool show_files;
    bool build_due;
    Arena *rows_arena;
    Rows rows;
    Array(PartInfo) parts;
    Array(u32) cards; // the part of each file's header, in order
    Array(StepPlace) steps;
    f32 built_width;
    ViewHooks hooks;
    u32 hover_row;
    // A comment being written: on a range of a document, or a reply.
    bool composing;
    u32 c_file;
    char *revert_path; // the file "Put it back" was asked about
    OpenDoc *c_od;
    Anchor c_start, c_end;
    u64 c_reply;
    Buffer *c_buf;
    Editor *c_ed;
    EditorView c_view;
    u32 c_rows;
    u32 c_part; // the first of its rows, as last built
    // The list of files.
    u8 focus;
    Buffer *f_buf;
    Editor *f_ed;
    usize f_seen;
    Array(ListRow) list;
    u32 list_sel;
    f64 list_scroll;
    // Layout of the last frame.
    RectF bar, side, view_area, list_rect, filter_rect;
    RectF tab_guide, tab_diff, files_button, comments_button, regen_button;
    RectF sticky;
    u32 sticky_file;
    // The guide.
    Arena *guide_arena;
    ReviewGuide guide;
    ModelCall *call;
    char guide_note[300];
    bool guide_asked;
};

static u64 g_serial;

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

static Review *rv_of(const Tab *t) {
    return t && t->kind == TAB_TEXT && t->od && t->od->review ? t->od->review : NULL;
}

bool review_is(const Tab *t) {
    return rv_of(t) != NULL;
}

static Tab *g_found;
static void match_review(App *app, Tab *t) {
    UNUSED(app);
    if (!g_found && rv_of(t)) g_found = t;
}

static Tab *review_tab(App *app) {
    g_found = NULL;
    app_each_tab(app, app->root_pane, match_review);
    return g_found;
}

static Tab *tab_of(App *app, Review *rv) {
    Tab *t = review_tab(app);
    return t && t->od->review == rv ? t : NULL;
}

static Review *active_review(App *app) {
    return rv_of(app_active_tab(app));
}

static const ReviewSettings *settings(const App *app) {
    return &app->settings.review;
}

static Str base_name(Str path) {
    usize slash = path.len;
    while (slash > 0 && path.ptr[slash - 1] != '/') slash--;
    return str_sub(path, slash, path.len);
}

static Str folder_of(Str path) {
    usize slash = path.len;
    while (slash > 0 && path.ptr[slash - 1] != '/') slash--;
    return str_sub(path, 0, slash);
}

static void ago(i64 t, char *out, usize cap) {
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
static u32 content_rows(const Buffer *b) {
    const Rope *rope = buf_text(b);
    u32 rows = rope_line_count(rope);
    if (rows > 1 && rope_line_start(rope, rows - 1) == rope_len(rope)) rows--;
    return buf_len(b) ? rows : 0;
}

static Str line_text(const Buffer *b, u32 row, Arena *arena) {
    const Rope *rope = buf_text(b);
    if (row >= rope_line_count(rope)) return S("");
    u32 start = rope_line_start(rope, row), end = rope_line_end(rope, row);
    char *p = arena_push(arena, (usize)(end - start) + 1, 1);
    return (Str){p, rope_read(rope, start, end, p)};
}

// The lines [start, start + count) of a text, with their newlines.
static Str lines_of(Str text, u32 start, u32 count) {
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

static Str readable(Arena *arena, Str s) {
    if (str_starts_with(s, S("\xEF\xBB\xBF"))) s = str_sub(s, 3, s.len);
    if (!utf8_valid(s)) s = utf8_sanitize(arena, s);
    return text_normalize_newlines(arena, s);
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

static bool file_reviewed(const Review *rv, const RvFile *f) {
    if (!f->hunks.len) return review_is_reviewed(&rv->store, f->key);
    for (usize i = 0; i < f->hunks.len; i++)
        if (!review_is_reviewed(&rv->store, f->hunks.items[i].key)) return false;
    return true;
}

// Marked once, and since changed: the header says so.
static bool file_stale(const Review *rv, const RvFile *f) {
    return review_path_marked(&rv->store, f->f.path) && !file_reviewed(rv, f);
}

static u32 files_reviewed(const Review *rv) {
    u32 n = 0;
    for (usize i = 0; i < rv->files.len; i++) n += file_reviewed(rv, &rv->files.items[i]);
    return n;
}

static void set_file_reviewed(Review *rv, RvFile *f, bool on) {
    if (!f->hunks.len) review_set_reviewed(&rv->store, f->key, on);
    for (usize i = 0; i < f->hunks.len; i++)
        review_set_reviewed(&rv->store, f->hunks.items[i].key, on);
    review_mark_path(&rv->store, f->f.path, on);
    if (settings(rv->app)->collapse_reviewed) {
        f->fold = on;
        f->fold_set = false;
    }
    rv->store_dirty = rv->build_due = true;
}

// --- comments -------------------------------------------------------------------------------

static RvMark *mark_of(Review *rv, u64 id) {
    for (usize i = 0; i < rv->marks.len; i++)
        if (rv->marks.items[i].id == id) return &rv->marks.items[i];
    return NULL;
}

static u32 file_index(const Review *rv, Str path) {
    for (usize i = 0; i < rv->files.len; i++)
        if (str_eq(rv->files.items[i].f.path, path)) return (u32)i;
    return UINT32_MAX;
}

// The lines a kept comment is about, in its document: where it was if the text there is the
// same, else where that text is now, else where it was.
static void place_comment(Review *rv, const ReviewComment *c) {
    u32 fi = file_index(rv, c->path);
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
        Str there = lines_of(all, c->first, count);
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

static void place_comments(Review *rv) {
    array_clear(&rv->marks);
    for (usize i = 0; i < rv->store.comments.len; i++)
        place_comment(rv, &rv->store.comments.items[i]);
}

static u32 mark_row(const RvMark *m, bool last) {
    const Buffer *b = m->od->doc->buf;
    return rope_offset_to_point(buf_text(b), buf_anchor_offset(b, last ? m->end : m->start)).row;
}

// The lines of each comment as they are now go into what is kept.
static void comments_sync(Review *rv) {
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
        Str quote = lines_of(all, first, last - first + 1);
        if (quote.len && quote.ptr[quote.len - 1] == '\n') quote.len--;
        c->quote = review_store_str(&rv->store, quote);
        rv->store_dirty = true;
    }
    scratch_end(scratch);
}

static void count_comments(Review *rv) {
    for (usize i = 0; i < rv->files.len; i++)
        rv->files.items[i].comments = rv->files.items[i].open = 0;
    for (usize i = 0; i < rv->store.comments.len; i++) {
        const ReviewComment *c = &rv->store.comments.items[i];
        u32 fi = file_index(rv, c->path);
        if (fi == UINT32_MAX) continue;
        rv->files.items[fi].comments++;
        rv->files.items[fi].open += !c->resolved;
    }
}

static u32 open_comments(const Review *rv) {
    u32 n = 0;
    for (usize i = 0; i < rv->store.comments.len; i++) n += !rv->store.comments.items[i].resolved;
    return n;
}

static bool resolved_open(const Review *rv, u64 id) {
    for (usize i = 0; i < rv->open_resolved.len; i++)
        if (rv->open_resolved.items[i] == id) return true;
    return false;
}

// --- changes of a file ----------------------------------------------------------------------

static Str after_text(const RvFile *f, Arena *arena) {
    return f->after ? rope_to_str(buf_text(f->after->doc->buf), arena) : S("");
}

static void file_hunks(Review *rv, RvFile *f) {
    array_clear(&f->hunks);
    f->added = f->removed = 0;
    f->hunks_edits = f->after ? buf_text_edit_count(f->after->doc->buf) : 0;
    if (f->binary || f->too_big) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str now = after_text(f, scratch.arena);
    DiffHunks d = {0};
    if (settings(rv->app)->ignore_whitespace)
        diff_lines_ignoring_space(f->old_text, now, &d);
    else
        diff_lines(f->old_text, now, &d);
    for (usize i = 0; i < d.len; i++) {
        DiffHunk h = d.items[i];
        RvHunk x = {h.old_start, h.old_count, h.new_start, h.new_count, {0}};
        review_hunk_key(f->f.path, lines_of(f->old_text, h.old_start, h.old_count),
                        lines_of(now, h.new_start, h.new_count), x.key);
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
    // What it found.
    bool ok;
    Str error;
    ReviewSides sides;
    ReviewFile *files;
    ListFile *texts;
    u32 count, total, commits;
    Str author, store_json, store_path;
} ListJob;

static Review *review_by_serial(App *app, u64 serial) {
    Tab *t = review_tab(app);
    Review *rv = rv_of(t);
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
    if (j->want_store) {
        char spec[256];
        review_base_spec(&j->base, spec, sizeof spec);
        j->store_path = review_store_path(a, str_from_cstr(j->data), str_from_cstr(j->top),
                                          str_from_cstr(spec));
        if (!os_read_file(a, str_cstr(a, j->store_path), &j->store_json)) j->store_json = S("");
    }
    pool_post_main(j->app->pool, list_posted, j);
}

static void list_start(Review *rv) {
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
    j->base = rv->base;
    j->ignore_space = settings(app)->ignore_whitespace;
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
    OpenDoc *od = app_add_revision(rv->app, readable(scratch.arena, text), title, like);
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

static void rebuild(Review *rv);
static void go_to_file(Review *rv, u32 fi);

static void list_apply(Review *rv, ListJob *j) {
    App *app = rv->app;
    if (!j->ok) {
        snprintf(rv->error, sizeof rv->error, "%.*s", STR_ARG(j->error));
        app_set_status(app, "review: %s", rv->error);
        rv->listed = true;
        rebuild(rv);
        return;
    }
    rv->error[0] = 0;
    rv->sides = j->sides;
    rv->commits = j->commits;
    if (j->author.len) snprintf(rv->author, sizeof rv->author, "%.*s", STR_ARG(j->author));
    if (j->want_store) {
        snprintf(rv->store_path, sizeof rv->store_path, "%.*s", STR_ARG(j->store_path));
        if (j->store_json.len && !review_store_load(&rv->store, j->store_json))
            app_set_status(app,
                           "review: the kept state of this review does not parse; it starts anew");
        rv->store_loaded = true;
    } else {
        comments_sync(rv);
    }
    // What the person did to files that are still there is kept across a new listing.
    RvFiles old = rv->files;
    rv->files = (RvFiles){0};
    Arena *keep = rv->list_arena;
    rv->list_arena = arena_new(0);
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
            f.old_text = str_dup(rv->list_arena, readable(rv->list_arena, t->old_text));
            f.before = revision_doc(rv, f.f.from.len ? f.f.from : f.f.path, t->old_text, "before");
        }
        if (rv->sides.new_rev[0]) {
            if (t->new_ok && !f.binary) f.after = revision_doc(rv, f.f.path, t->new_text, "after");
        } else {
            f.after = live_doc(rv, f.f.path);
            f.live = f.after != NULL;
            if (f.after && !f.binary && looks_binary(after_text(&f, rv->list_arena)))
                f.binary = true;
            if (f.after && buf_len(f.after->doc->buf) > REVIEW_MAX_FILE_BYTES) f.too_big = true;
        }
        if (f.f.status == 'A' && !f.f.added && f.after) f.f.added = content_rows(f.after->doc->buf);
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
    // Folded at first: what was reviewed, when that is what the settings ask.
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        if (!f->fold_set && settings(app)->collapse_reviewed) f->fold = file_reviewed(rv, f);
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
    place_comments(rv);
    count_comments(rv);
    rebuild(rv);
    if (rv->jump[0]) {
        u32 fi = file_index(rv, str_from_cstr(rv->jump));
        rv->jump[0] = 0;
        if (fi != UINT32_MAX) go_to_file(rv, fi);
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
    f32 wrap_w; // for comments
    u32 step;
    const u8 *include; // per change of the file, for a step of the guide; NULL: all
} Builder;

static void push_part(Builder *b, u32 file, i32 hunk, u32 row) {
    PartInfo p = {file, hunk, row, b->step};
    array_push(&b->rv->parts, p);
}

static Buffer *space_buffer(Review *rv) {
    return rv->blank;
}

// Blank rows, each described by one Row.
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
}

static Row row_of(u8 kind, u32 file) {
    return (Row){.kind = kind, .file = file, .step = UINT32_MAX};
}

static Str wrap_next(FontSet *fonts, Str *text, f32 width) {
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
        proto.text = str_dup(b->rv->rows_arena, wrap_next(app->ui_fonts, &text, width));
        array_push(out, proto);
    }
}

static void add_composer(Builder *b, u32 file) {
    Review *rv = b->rv;
    Row rows[16];
    u32 n = MIN(rv->c_rows, (u32)ARRAY_LEN(rows));
    for (u32 i = 0; i < n; i++) rows[i] = row_of(ROW_COMPOSER, file);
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
        ReviewComment *c = review_find_comment(&rv->store, ids[i]);
        RvMark *mk = mark_of(rv, ids[i]);
        if (!c || !mk) continue;
        mk->placed = true;
        if (c->resolved && !resolved_open(rv, c->id)) {
            if (!resolved++) first_resolved = c->id;
            Str who = c->author.len ? c->author : S("someone");
            if (!strstr(names, str_cstr(rv->rows_arena, who)) && strlen(names) < 120)
                snprintf(names + strlen(names), sizeof names - strlen(names), "%s%.*s",
                         names[0] ? " and " : "", STR_ARG(who));
            continue;
        }
        f32 width = b->wrap_w;
        char when[32];
        ago(c->time, when, sizeof when);
        Row author = row_of(ROW_THREAD, file);
        author.sub = LINE_AUTHOR;
        author.id = c->id;
        author.text = str_dup(rv->rows_arena, c->author.len ? c->author : S("You"));
        author.right = str_dup(rv->rows_arena, str_from_cstr(when));
        array_push(&rows, author);
        Row text = row_of(ROW_THREAD, file);
        text.sub = LINE_TEXT;
        text.id = c->id;
        add_wrapped(b, &rows, text, c->text, width);
        for (u32 k = 0; k < c->reply_count; k++) {
            ago(c->replies[k].time, when, sizeof when);
            Row ra = row_of(ROW_THREAD, file);
            ra.sub = LINE_REPLY_AUTHOR;
            ra.id = c->id;
            ra.text =
                str_dup(rv->rows_arena, c->replies[k].author.len ? c->replies[k].author : S("You"));
            ra.right = str_dup(rv->rows_arena, str_from_cstr(when));
            array_push(&rows, ra);
            Row rt = row_of(ROW_THREAD, file);
            rt.sub = LINE_REPLY_TEXT;
            rt.id = c->id;
            add_wrapped(b, &rows, rt, c->replies[k].text, width - px(app, 24));
        }
        Row pad = row_of(ROW_THREAD, file);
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
        Row r = row_of(ROW_RESOLVED, file);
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
    if (!settings(rv->app)->comments) return 0;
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
        u64 ids[32];
        u32 n = comments_at(rv, file, od, cut - 1, ids, ARRAY_LEN(ids));
        if (n) add_threads(b, file, ids, n);
        if (composer_at(rv, file, od, cut - 1)) add_composer(b, file);
        r0 = cut;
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
    Row r = row_of(ROW_NOTE, file);
    r.text = str_dup(b->rv->rows_arena, str_from_cstr(text));
    add_rows(b, &r, 1);
}

static void add_expander(Builder *b, u32 file, u8 sub, u32 a, u32 z, bool blocked) {
    Row r = row_of(ROW_EXPAND, file);
    r.sub = sub;
    r.a = a;
    r.b = z;
    r.blocked = blocked;
    add_rows(b, &r, 1);
}

// Comments that found no line shown: at the end of their file.
static void add_left_over(Builder *b, u32 file) {
    Review *rv = b->rv;
    u64 ids[64];
    u32 n = 0;
    for (usize i = 0; i < rv->marks.len && n < ARRAY_LEN(ids); i++) {
        RvMark *m = &rv->marks.items[i];
        if (m->file == file && !m->placed) ids[n++] = m->id;
    }
    if (n && settings(rv->app)->comments && b->step == UINT32_MAX) {
        add_note(b, file, "Comments on lines this review no longer shows:");
        add_threads(b, file, ids, n);
    }
}

static void add_file(Builder *b, u32 fi) {
    Review *rv = b->rv;
    RvFile *f = &rv->files.items[fi];
    Row head[2] = {row_of(ROW_GAP, fi), row_of(ROW_FILE, fi)};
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
    u32 ctx = settings(rv->app)->context;
    u32 rows = f->after ? content_rows(f->after->doc->buf) : 0;
    if (!f->after || !rows) {
        // Deleted, or emptied: the old lines are all there is.
        for (usize h = 0; h < f->hunks.len; h++) {
            RvHunk *x = &f->hunks.items[h];
            if (b->include && !b->include[h]) continue;
            if (f->before && x->old_count)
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
    if (!b->include) {
        for (usize i = 0; i + 1 < f->reveal.len; i += 2)
            spans_add(&shown, MIN(f->reveal.items[i], rows), MIN(f->reveal.items[i + 1], rows));
        // The lines of the comments on the newer side, wherever they are.
        for (usize i = 0; i < rv->marks.len && settings(rv->app)->comments; i++) {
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
        if (sp.a > prev) {
            bool blocked = false;
            for (usize h = 0; blocked_any && h < f->hunks.len; h++) {
                RvHunk *x = &f->hunks.items[h];
                blocked |= !b->include[h] && x->new_start < sp.a &&
                           x->new_start + MAX(x->new_count, 1) > prev;
            }
            add_expander(b, fi, s == 0 ? 0 : 1, prev, sp.a, blocked);
        }
        u32 r = sp.a;
        for (usize h = 0; h < f->hunks.len; h++) {
            RvHunk *x = &f->hunks.items[h];
            if ((b->include && !b->include[h]) || x->new_start < sp.a || x->new_start > sp.b)
                continue;
            if (x->new_start == sp.b && (x->new_count || s + 1 < shown.len)) continue;
            if (x->new_start > r) add_lines(b, fi, f->after, r, x->new_start, EXCERPT_TEXT, -1);
            if (x->old_count && f->before)
                add_lines(b, fi, f->before, x->old_start, x->old_start + x->old_count,
                          EXCERPT_DELETED, (i32)h);
            if (x->new_count)
                add_lines(b, fi, f->after, x->new_start, x->new_start + x->new_count, EXCERPT_ADDED,
                          (i32)h);
            r = MAX(r, x->new_start + x->new_count);
        }
        if (sp.b > r) add_lines(b, fi, f->after, r, sp.b, EXCERPT_TEXT, -1);
        prev = sp.b;
    }
    if (prev < rows && shown.len) add_expander(b, fi, 2, prev, rows, false);
    array_free(&shown);
    add_left_over(b, fi);
}

// The changes of the review in order, for the guide.
typedef struct HunkRef {
    u32 file, hunk;
} HunkRef;

static bool find_key(Review *rv, const char *key, HunkRef *out) {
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
    FontMetrics um = fontset_metrics(app->ui_fonts);
    if (s >= rv->guide.step_count || line_h <= 0) return 2;
    const ReviewStep *st = &rv->guide.steps[s];
    u32 lines = 3; // title, the counter, a blank
    Str body = st->body;
    for (u32 guard = 0; body.len && guard < 200; guard++, lines++)
        wrap_next(app->ui_fonts, &body, width);
    // The files of the step.
    u32 files = 0;
    u32 last = UINT32_MAX;
    for (u32 k = 0; k < st->hunk_count; k++) {
        HunkRef h;
        if (find_key(rv, st->hunks[k], &h) && h.file != last) files++, last = h.file;
    }
    f32 px_h = (f32)(lines + 1) * (um.line_height + px(app, 4)) +
               (f32)files * (um.line_height + px(app, 8)) + px(app, 40);
    return (u32)ceilf(px_h / line_h);
}

static void build_guide(Builder *b) {
    Review *rv = b->rv;
    Tab *t = tab_of(rv->app, rv);
    f32 line_h = t ? t->view.line_h : 0;
    f32 width = rv->side.w - px(rv->app, 40);
    for (u32 s = 0; s < rv->guide.step_count; s++) {
        const ReviewStep *st = &rv->guide.steps[s];
        b->step = s;
        StepPlace place = {(u32)rv->parts.len, 0};
        Row head = row_of(ROW_STEP, UINT32_MAX);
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
                if (find_key(rv, st->hunks[k], &h) && h.file == fi) include[h.hunk] = 1, any = true;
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

static void rebuild(Review *rv) {
    App *app = rv->app;
    Tab *t = tab_of(app, rv);
    MultiBuffer *m = rv->od->multi;
    if (!m) return;
    rv->build_due = false;
    // Come back to the same line of the same file.
    u32 at = 0;
    OpenDoc *was = t ? multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at) : NULL;
    Buffer *was_buf = was ? was->doc->buf : NULL;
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
    if (rv->rows_arena) arena_free(rv->rows_arena);
    rv->rows_arena = arena_new(0);
    for (usize i = 0; i < rv->marks.len; i++) rv->marks.items[i].placed = false;
    rv->c_part = UINT32_MAX;
    f32 view_w = rv->view_area.w > 0 ? rv->view_area.w : px(app, 800);
    f32 gutter = t ? t->view.text_x - t->view.area.x : px(app, 60);
    Builder b = {.rv = rv,
                 .m = m,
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
        for (usize fi = 0; fi < rv->files.len; fi++) add_file(&b, (u32)fi);
    }
    Row end[2] = {row_of(ROW_GAP, UINT32_MAX), row_of(ROW_GAP, UINT32_MAX)};
    add_rows(&b, end, 2);
    // Revisions shown are not checked out: they take no edit.
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        if (f->before) multi_protect(m, f->before->doc->buf);
        if (f->after && !f->live) multi_protect(m, f->after->doc->buf);
        if (f->after && f->live && f->after->missing) multi_protect(m, f->after->doc->buf);
    }
    multi_protect(m, rv->blank);
    if (t) {
        u32 back;
        if (was_buf && multi_from_source(m, was_buf, at, &back)) {
            editor_set_cursor(t->ed, back);
            t->view.target_y = t->view.scroll_y = scroll;
        } else if (rv->cards.len) {
            u32 part = rv->cards.items[0] + 1;
            bool text = part < rv->parts.len && rv->parts.items[part].row == UINT32_MAX;
            editor_set_cursor(t->ed, multi_excerpt(m, text ? part : rv->cards.items[0]).start +
                                         (text ? 0 : 1));
        } else {
            editor_set_cursor(t->ed, 0);
        }
    }
    app->dirty = true;
}

// --- where things are ---------------------------------------------------------------------

// The part an offset of the view is in, and the Row when it is a blank one.
static Row *row_at(Review *rv, u32 offset, i32 *part) {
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
static i32 card_at(Review *rv, u32 offset) {
    i32 p = multi_excerpt_at(rv->od->multi, offset);
    i32 card = -1;
    for (usize i = 0; i < rv->cards.len; i++)
        if ((i32)rv->cards.items[i] <= p) card = (i32)i;
    return card;
}

static u32 card_file(Review *rv, u32 card) {
    PartInfo *pi = &rv->parts.items[rv->cards.items[card]];
    return rv->rows.items[pi->row + 1].file;
}

// The offset of a card's header row.
static u32 card_offset(Review *rv, u32 card) {
    return multi_excerpt(rv->od->multi, rv->cards.items[card]).start + 1;
}

// Puts the cursor on a card and its header at the top of the view.
static void go_to_card(Review *rv, u32 card) {
    Tab *t = tab_of(rv->app, rv);
    if (!t || card >= rv->cards.len) return;
    u32 header = card_offset(rv, card);
    // The caret goes on the first line of text, not over the name of the file.
    u32 part = rv->cards.items[card] + 1, caret = header;
    if (part < rv->parts.len && rv->parts.items[part].row == UINT32_MAX)
        caret = multi_excerpt(rv->od->multi, part).start;
    editor_set_cursor(t->ed, caret);
    DisplayPoint p = dmap_offset_to_point(editor_display(t->ed), header, BIAS_LEFT);
    t->view.target_y = MAX(eview_row_y(&t->view, p.row) - t->view.line_h, 0);
    t->view.seen_revision = editor_revision(t->ed);
    rv->app->dirty = true;
}

static void go_to_file(Review *rv, u32 fi) {
    for (usize c = 0; c < rv->cards.len; c++)
        if (card_file(rv, (u32)c) == fi) {
            go_to_card(rv, (u32)c);
            return;
        }
}

static i32 current_card(Review *rv) {
    Tab *t = tab_of(rv->app, rv);
    if (!t || !rv->cards.len) return -1;
    return card_at(rv, sel_head(editor_primary(t->ed)));
}

static u32 current_file(Review *rv) {
    i32 c = current_card(rv);
    return c < 0 ? UINT32_MAX : card_file(rv, (u32)c);
}

// Where a row of the view is on screen, from its offset.
static f32 offset_y(Tab *t, u32 offset) {
    DisplayPoint p = dmap_offset_to_point(editor_display(t->ed), offset, BIAS_LEFT);
    return t->view.area.y + (f32)(eview_row_y(&t->view, p.row) - floor(t->view.scroll_y));
}

// --- drawing --------------------------------------------------------------------------------

static f32 ui_base(App *app, f32 y, f32 h) {
    FontMetrics um = fontset_metrics(app->ui_fonts);
    return y + roundf((h - um.line_height) * 0.5f) + um.baseline;
}

static void checkbox(App *app, RectF box, bool on, bool partly) {
    Renderer *r = app->renderer;
    gfx_rect_styled(r, box, on ? g_theme.accent : color_alpha(g_theme.background, 0), px(app, 3),
                    MAX(1, px(app, 1)), on ? g_theme.accent : g_theme.dim);
    if (on)
        ui_icon_draw(app, UI_CHECK, box, g_theme.background);
    else if (partly)
        gfx_rect(
            r,
            (RectF){box.x + box.w * 0.25f, box.y + box.h * 0.45f, box.w * 0.5f, MAX(1, px(app, 2))},
            g_theme.accent);
}

// A small triangle made of bars: pointing down when open, right when folded.
static void chevron(App *app, f32 x, f32 cy, bool open, Color c) {
    Renderer *r = app->renderer;
    f32 s = px(app, 8);
    u32 steps = (u32)MAX(s / 2, 3);
    for (u32 i = 0; i < steps; i++) {
        f32 t = (f32)i / (f32)steps, len = s * (1 - t);
        if (open)
            gfx_rect(r,
                     (RectF){x + (s - len) * 0.5f, cy - s * 0.25f + (f32)i * s * 0.5f / (f32)steps,
                             len, ceilf(s * 0.5f / (f32)steps)},
                     c);
        else
            gfx_rect(r,
                     (RectF){x + (f32)i * s * 0.5f / (f32)steps, cy - len * 0.5f,
                             ceilf(s * 0.5f / (f32)steps), len},
                     c);
    }
}

// An arrow up or down for the rows that unfold.
static void arrow(App *app, f32 cx, f32 cy, bool up, Color c) {
    Renderer *r = app->renderer;
    f32 s = px(app, 7);
    u32 steps = (u32)MAX(s / 1.5f, 3);
    for (u32 i = 0; i < steps; i++) {
        f32 t = (f32)i / (f32)steps, w = s * (up ? t : 1 - t) + px(app, 1);
        gfx_rect(r,
                 (RectF){cx - w * 0.5f, cy - s * 0.5f + (f32)i * s / (f32)steps, w,
                         ceilf(s / (f32)steps)},
                 c);
    }
}

typedef struct HeaderLayout {
    RectF row, fold, check, menu, name;
    f32 counts_x;
} HeaderLayout;

static HeaderLayout header_layout(App *app, RectF row) {
    HeaderLayout h = {.row = row};
    f32 side = px(app, 13), right = row.x + row.w - px(app, 12);
    h.menu = (RectF){right - px(app, 20), row.y, px(app, 20), row.h};
    f32 label = ceilf(text_width(app->ui_fonts, S("Reviewed")));
    h.check = (RectF){h.menu.x - px(app, 14) - label - px(app, 6) - side,
                      row.y + roundf((row.h - side) * 0.5f), side, side};
    h.counts_x = h.check.x - px(app, 14);
    h.fold = (RectF){row.x, row.y, px(app, 28), row.h};
    h.name = (RectF){row.x + px(app, 28), row.y, h.counts_x - row.x - px(app, 28), row.h};
    return h;
}

static void draw_counts(App *app, RvFile *f, f32 right, f32 base, f32 clip_l) {
    char add[16], del[16];
    snprintf(add, sizeof add, "+%u", f->added);
    snprintf(del, sizeof del, "-%u", f->removed);
    f32 x = right;
    if (f->removed) {
        x -= ceilf(text_width(app->ui_fonts, str_from_cstr(del)));
        draw_text(app->renderer, app->ui_fonts, str_from_cstr(del), x, base, g_theme.bad, clip_l,
                  right);
        x -= px(app, 6);
    }
    if (f->added || !f->removed) {
        x -= ceilf(text_width(app->ui_fonts, str_from_cstr(add)));
        draw_text(app->renderer, app->ui_fonts, str_from_cstr(add), x, base, g_theme.good, clip_l,
                  right);
    }
}

static Color name_color(const RvFile *f) {
    return f->f.status == 'A' ? g_theme.good : f->f.status == 'D' ? g_theme.bad : g_theme.text;
}

static void draw_file_header(Review *rv, RvFile *f, RectF row, bool sticky) {
    App *app = rv->app;
    Renderer *r = app->renderer;
    HeaderLayout h = header_layout(app, row);
    f32 radius = px(app, 6);
    // The band of a card's top, rounded above.
    gfx_clip(r, &row);
    gfx_rect_styled(r, (RectF){row.x + px(app, 4), row.y, row.w - px(app, 8), row.h + radius},
                    g_theme.panel, sticky ? 0 : radius, MAX(1, px(app, 1)), g_theme.panel_border);
    gfx_clip(r, NULL);
    f32 base = ui_base(app, row.y, row.h);
    chevron(app, h.fold.x + px(app, 12), row.y + row.h * 0.5f, !f->fold, g_theme.dim);
    f32 x = h.name.x;
    x += file_icon_draw(app, f->f.path, false, false, x, row.y, row.h, g_theme.dim);
    x += px(app, 4);
    f32 limit = h.counts_x - px(app, 90);
    if (f->f.from.len) {
        ArenaMark scratch = scratch_begin(NULL);
        Str from = str_fmt(scratch.arena, "%.*s → ", STR_ARG(f->f.from));
        x = draw_text(r, app->ui_fonts, from, x, base, g_theme.dim, row.x, limit);
        scratch_end(scratch);
    }
    x = draw_text_styled(r, app->ui_fonts, base_name(f->f.path), x, base, name_color(f), row.x,
                         limit, FONT_BOLD);
    x = draw_text(r, app->ui_fonts, folder_of(f->f.path), x + px(app, 8), base, g_theme.dim, row.x,
                  limit);
    if (file_stale(rv, f))
        draw_text(r, app->ui_fonts, S("changed since reviewed"), x + px(app, 10), base,
                  g_theme.warn, row.x, limit + px(app, 80));
    draw_counts(app, f, h.counts_x, base, h.name.x);
    bool done = file_reviewed(rv, f);
    bool partly = false;
    for (usize i = 0; !done && i < f->hunks.len; i++)
        partly |= review_is_reviewed(&rv->store, f->hunks.items[i].key);
    checkbox(app, h.check, done, partly);
    draw_text(r, app->ui_fonts, S("Reviewed"), h.check.x + h.check.w + px(app, 6), base,
              done ? g_theme.text : g_theme.dim, row.x, row.x + row.w);
    draw_text(r, app->ui_fonts, S("⋯"), h.menu.x + px(app, 4), base, g_theme.dim, row.x,
              row.x + row.w);
}

static RectF card_box(Review *rv, EditorView *view) {
    App *app = rv->app;
    f32 x0 = view->text_x - px(app, 6);
    f32 x1 = MIN(view->area.x + view->area.w - px(app, 16), x0 + px(app, CARD_MAX_PT));
    return (RectF){x0, 0, x1 - x0, 0};
}

typedef struct ThreadButtons {
    RectF resolve, reply, del;
} ThreadButtons;

static ThreadButtons thread_buttons(Review *rv, RectF box, f32 y, f32 h) {
    App *app = rv->app;
    ThreadButtons b;
    f32 x = box.x + box.w - px(app, 12);
    static const char *const labels[] = {"Delete", "Reply", "Resolve"};
    RectF *slots[] = {&b.del, &b.reply, &b.resolve};
    for (int i = 0; i < 3; i++) {
        f32 w = ceilf(text_width(app->ui_fonts, str_from_cstr(labels[i]))) + px(app, 12);
        x -= w;
        *slots[i] = (RectF){x, y, w, h};
        x -= px(app, 4);
    }
    return b;
}

static void draw_thread_row(Review *rv, EditorView *view, Row *row, f32 y) {
    App *app = rv->app;
    Renderer *r = app->renderer;
    f32 lh = view->line_h;
    RectF box = card_box(rv, view);
    f32 top = y - (f32)row->index * lh, height = (f32)row->count * lh - px(app, 4);
    RectF slice = {view->area.x, y, view->area.w, lh};
    gfx_clip(r, &slice);
    gfx_rect_styled(r, (RectF){box.x, top + px(app, 2), box.w, height}, g_theme.panel, px(app, 8),
                    MAX(1, px(app, 1)), g_theme.panel_border);
    ReviewComment *c = review_find_comment(&rv->store, row->id);
    f32 base = ui_base(app, y, lh), x = box.x + px(app, 12);
    switch (row->sub) {
    case LINE_AUTHOR:
    case LINE_REPLY_AUTHOR: {
        if (row->sub == LINE_REPLY_AUTHOR) x += px(app, 24);
        // A round mark with the first letter of the name.
        f32 d = px(app, 18);
        RectF dot = {x, y + roundf((lh - d) * 0.5f), d, d};
        gfx_rect_styled(r, dot, color_alpha(g_theme.accent, 0.35f), d * 0.5f, 0, g_theme.accent);
        Str initial = str_sub(row->text, 0, row->text.len ? 1 : 0);
        draw_text(r, app->ui_fonts, initial, dot.x + px(app, 5), base, g_theme.text, dot.x,
                  dot.x + d);
        f32 nx = draw_text_styled(r, app->ui_fonts, row->text, x + d + px(app, 8), base,
                                  g_theme.text, box.x, box.x + box.w, FONT_BOLD);
        draw_text(r, app->ui_fonts, row->right, nx + px(app, 8), base, g_theme.dim, box.x,
                  box.x + box.w);
        if (row->sub == LINE_AUTHOR && c) {
            ThreadButtons b = thread_buttons(rv, box, y, lh);
            Str labels[3] = {S("Delete"), S("Reply"), c->resolved ? S("Reopen") : S("Resolve")};
            RectF rects[3] = {b.del, b.reply, b.resolve};
            for (int i = 0; i < 3; i++) {
                bool hover = rect_contains(rects[i], app->assist.mouse_x, app->assist.mouse_y);
                if (hover)
                    gfx_rect_styled(r, rects[i], g_theme.line_highlight, px(app, 4), 0,
                                    g_theme.line_highlight);
                draw_text(r, app->ui_fonts, labels[i], rects[i].x + px(app, 6), base,
                          hover ? g_theme.text : g_theme.dim, box.x, box.x + box.w);
            }
            if (c->resolved)
                draw_text(r, app->ui_fonts, S("resolved"), b.resolve.x - px(app, 70), base,
                          g_theme.good, box.x, box.x + box.w);
        }
        break;
    }
    case LINE_TEXT:
        draw_text(r, app->ui_fonts, row->text, x + px(app, 26), base, g_theme.text, box.x,
                  box.x + box.w - px(app, 8));
        break;
    case LINE_REPLY_TEXT:
        draw_text(r, app->ui_fonts, row->text, x + px(app, 50), base, g_theme.text, box.x,
                  box.x + box.w - px(app, 8));
        break;
    default:
        break;
    }
    gfx_clip(r, NULL);
}

typedef struct ComposerLayout {
    RectF box, text, save, cancel;
} ComposerLayout;

static ComposerLayout composer_layout(Review *rv, EditorView *view, f32 top, u32 rows) {
    App *app = rv->app;
    f32 lh = view->line_h;
    RectF card = card_box(rv, view);
    ComposerLayout c;
    c.box = (RectF){card.x, top + px(app, 2), card.w, (f32)rows * lh - px(app, 4)};
    f32 bh = lh - px(app, 4), by = c.box.y + c.box.h - bh - px(app, 4);
    f32 sw = ceilf(text_width(app->ui_fonts, S("Comment"))) + px(app, 20);
    f32 cw = ceilf(text_width(app->ui_fonts, S("Cancel"))) + px(app, 20);
    c.save = (RectF){c.box.x + c.box.w - sw - px(app, 8), by, sw, bh};
    c.cancel = (RectF){c.save.x - cw - px(app, 6), by, cw, bh};
    c.text = (RectF){c.box.x + px(app, 8), c.box.y + px(app, 6), c.box.w - px(app, 16),
                     c.save.y - c.box.y - px(app, 10)};
    return c;
}

static void draw_composer_row(Review *rv, EditorView *view, Row *row, f32 y) {
    App *app = rv->app;
    Renderer *r = app->renderer;
    f32 lh = view->line_h;
    ComposerLayout c = composer_layout(rv, view, y - (f32)row->index * lh, row->count);
    RectF slice = {view->area.x, y, view->area.w, lh};
    gfx_clip(r, &slice);
    bool typing = app->focus == FOCUS_REVIEW && rv->focus == FOCUS_COMMENT;
    gfx_rect_styled(r, c.box, g_theme.background, px(app, 8), MAX(1, px(app, 1)),
                    typing ? g_theme.accent : g_theme.panel_border);
    if (row->index + 1 == row->count) {
        f32 base = ui_base(app, c.save.y, c.save.h);
        gfx_rect_styled(r, c.save, g_theme.accent, px(app, 5), 0, g_theme.accent);
        draw_text(r, app->ui_fonts, S("Comment"), c.save.x + px(app, 10), base, g_theme.background,
                  c.save.x, c.save.x + c.save.w);
        gfx_rect_styled(r, c.cancel, color_alpha(g_theme.background, 0), px(app, 5),
                        MAX(1, px(app, 1)), g_theme.panel_border);
        draw_text(r, app->ui_fonts, S("Cancel"), c.cancel.x + px(app, 10), base, g_theme.text,
                  c.cancel.x, c.cancel.x + c.cancel.w);
        char hint[64];
        menus_keys(app, "review-comment-save", hint, sizeof hint);
        if (hint[0]) {
            char full[96];
            snprintf(full, sizeof full, "%s to save", hint);
            draw_text(r, app->ui_fonts, str_from_cstr(full), c.box.x + px(app, 12), base,
                      g_theme.dim, c.box.x, c.cancel.x);
        }
    }
    gfx_clip(r, NULL);
}

static bool hook_gap_row(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                         f32 y) {
    UNUSED(fonts);
    Review *rv = user;
    App *app = rv->app;
    Row *row = row_at(rv, offset, NULL);
    if (!row) return false;
    f32 lh = view->line_h;
    RectF full = {view->area.x, y, view->area.w, lh};
    f32 base = ui_base(app, y, lh);
    RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
    switch ((RowKind)row->kind) {
    case ROW_GAP:
    case ROW_STEP:
        break;
    case ROW_FILE:
        if (f) draw_file_header(rv, f, full, false);
        break;
    case ROW_NOTE:
        draw_text(r, app->ui_fonts, row->text, view->text_x, base, g_theme.dim, full.x,
                  full.x + full.w);
        break;
    case ROW_EXPAND: {
        bool hover = rect_contains(full, app->assist.mouse_x, app->assist.mouse_y);
        gfx_rect(r, full,
                 hover && !row->blocked ? g_theme.line_highlight
                                        : color_alpha(g_theme.accent, 0.06f));
        f32 cx = view->area.x + px(app, 18), cy = y + lh * 0.5f;
        if (!row->blocked) {
            if (row->sub == 1) {
                arrow(app, cx, cy - lh * 0.22f, false, g_theme.dim);
                arrow(app, cx, cy + lh * 0.22f, true, g_theme.dim);
            } else {
                arrow(app, cx, cy, row->sub == 0, g_theme.dim);
            }
        }
        // The last line folded away above, as git diff shows the function a hunk is in.
        if (row->sub != 2 && f && f->after && row->b > row->a) {
            ArenaMark scratch = scratch_begin(NULL);
            Str line = line_text(f->after->doc->buf, row->b - 1, scratch.arena);
            draw_text(r, fonts, str_trim(line), view->text_x, y + fontset_metrics(fonts).baseline,
                      g_theme.dim, view->text_x, full.x + full.w * 0.45f);
            scratch_end(scratch);
        }
        char label[96];
        u32 n = row->b - row->a;
        snprintf(label, sizeof label,
                 row->blocked ? "%u lines, with changes of another step" : "%u unchanged line%s", n,
                 n == 1 ? "" : "s");
        f32 lx = full.x + full.w * 0.5f;
        draw_text(r, app->ui_fonts, str_from_cstr(label), lx, base, g_theme.dim, full.x,
                  full.x + full.w);
        break;
    }
    case ROW_THREAD:
        draw_thread_row(rv, view, row, y);
        break;
    case ROW_RESOLVED: {
        RectF box = card_box(rv, view);
        RectF band = {box.x, y + px(app, 2), box.w, lh - px(app, 4)};
        bool hover = rect_contains(band, app->assist.mouse_x, app->assist.mouse_y);
        gfx_rect_styled(r, band, hover ? g_theme.line_highlight : g_theme.panel, px(app, 6),
                        MAX(1, px(app, 1)), g_theme.panel_border);
        f32 d = px(app, 13);
        RectF icon = {band.x + px(app, 10), y + roundf((lh - d) * 0.5f), d, d};
        gfx_rect_styled(r, icon, color_alpha(g_theme.good, 0), d * 0.5f, MAX(1, px(app, 1)),
                        g_theme.dim);
        ui_icon_draw(app, UI_CHECK, icon, g_theme.dim);
        draw_text(r, app->ui_fonts, row->text, icon.x + d + px(app, 8), base, g_theme.dim, band.x,
                  band.x + band.w - px(app, 24));
        chevron(app, band.x + band.w - px(app, 20), y + lh * 0.5f, false, g_theme.dim);
        break;
    }
    case ROW_COMPOSER:
        draw_composer_row(rv, view, row, y);
        break;
    }
    return true;
}

static u32 hook_words(void *user, EditorView *view, u32 row_start, u32 row_end, u32 *starts,
                      u32 *ends, u32 cap) {
    UNUSED(view);
    Review *rv = user;
    if (!settings(rv->app)->word_diff) return 0;
    MultiBuffer *m = rv->od->multi;
    i32 p = multi_excerpt_at(m, row_start);
    if (p < 0 || (usize)p >= rv->parts.len) return 0;
    PartInfo *pi = &rv->parts.items[p];
    if (pi->hunk < 0 || pi->file >= rv->files.len) return 0;
    RvFile *f = &rv->files.items[pi->file];
    if ((usize)pi->hunk >= f->hunks.len || !f->before || !f->after) return 0;
    RvHunk *h = &f->hunks.items[pi->hunk];
    Excerpt ex;
    u32 src;
    if (!multi_to_source(m, row_start, &ex, &src)) return 0;
    if (ex.kind != EXCERPT_ADDED && ex.kind != EXCERPT_DELETED) return 0;
    bool removed = ex.kind == EXCERPT_DELETED;
    const Rope *rope = buf_text(ex.source);
    u32 row = rope_offset_to_point(rope, src).row;
    u32 k = removed ? row - h->old_start : row - h->new_start;
    if (row < (removed ? h->old_start : h->new_start) ||
        k >= (removed ? h->new_count : h->old_count))
        return 0;
    ArenaMark scratch = scratch_begin(NULL);
    Str mine = line_text(ex.source, row, scratch.arena);
    Str other = removed ? line_text(f->after->doc->buf, h->new_start + k, scratch.arena)
                        : line_text(f->before->doc->buf, h->old_start + k, scratch.arena);
    DiffSpans a = {0}, b = {0};
    u32 n = 0;
    if (diff_words(removed ? mine : other, removed ? other : mine, &a, &b)) {
        DiffSpans *own = removed ? &a : &b;
        u32 line_start = ex.start + (rope_line_start(rope, row) - ex.source_start);
        for (usize i = 0; i < own->len && n < cap; i++) {
            u32 s = line_start + own->items[i].start, e = line_start + own->items[i].end;
            s = MAX(s, row_start);
            e = MIN(e, row_end);
            if (e > s) starts[n] = s, ends[n++] = e;
        }
    }
    array_free(&a);
    array_free(&b);
    scratch_end(scratch);
    return n;
}

// --- the bar and the side column -------------------------------------------------------------

static f32 pill(App *app, f32 x, RectF bar, const char *label, RectF *out, bool on) {
    Str t = str_from_cstr(label);
    f32 w = ceilf(text_width(app->ui_fonts, t)) + px(app, 18);
    *out = (RectF){x, bar.y + px(app, 4), w, bar.h - px(app, 8)};
    bool hover = rect_contains(*out, app->assist.mouse_x, app->assist.mouse_y);
    gfx_rect_styled(app->renderer, *out,
                    on      ? g_theme.line_highlight
                    : hover ? color_alpha(g_theme.line_highlight, 0.6f)
                            : color_alpha(g_theme.panel, 0),
                    px(app, 6), on ? MAX(1, px(app, 1)) : 0, g_theme.panel_border);
    draw_text(app->renderer, app->ui_fonts, t, x + px(app, 9), ui_base(app, out->y, out->h),
              on ? g_theme.text : g_theme.dim, x, x + w);
    return x + w + px(app, 4);
}

static void totals(Review *rv, u32 *added, u32 *removed) {
    *added = *removed = 0;
    for (usize i = 0; i < rv->files.len; i++) {
        *added += rv->files.items[i].added;
        *removed += rv->files.items[i].removed;
    }
}

static void draw_bar(Review *rv) {
    App *app = rv->app;
    Renderer *r = app->renderer;
    RectF bar = rv->bar;
    gfx_rect(r, bar, g_theme.background);
    f32 row_h = bar.h * 0.5f;
    RectF top = {bar.x, bar.y, bar.w, row_h}, low = {bar.x, bar.y + row_h, bar.w, row_h};
    f32 base = ui_base(app, top.y, top.h), x = bar.x + px(app, 14);
    ui_icon_draw(app, UI_BRANCH, (RectF){x, top.y + px(app, 4), px(app, 16), top.h - px(app, 8)},
                 g_theme.accent);
    x += px(app, 22);
    Str branch = app->git.status.branch.len ? app->git.status.branch : S("HEAD");
    // Drawn and forgotten: the rows' arena lives until the next rebuild, and this runs each
    // frame.
    ArenaMark scratch = scratch_begin(NULL);
    // Two revisions: the newer one is what is read, its base follows the arrow.
    if (rv->base.kind == REVIEW_RANGE) {
        branch = str_fmt(scratch.arena, "%s", rv->base.b);
    } else if (rv->sides.new_rev[0]) {
        char spec[256];
        review_base_spec(&rv->base, spec, sizeof spec);
        branch = str_fmt(scratch.arena, "%s", spec);
    }
    x = draw_text_styled(r, app->ui_fonts, branch, x, base, g_theme.text, bar.x, bar.x + bar.w,
                         FONT_BOLD);
    Str against =
        str_fmt(scratch.arena, "  ←  %s", rv->sides.label[0] ? rv->sides.label : rv->spec);
    x = draw_text(r, app->ui_fonts, against, x, base, g_theme.dim, bar.x, bar.x + bar.w * 0.7f);
    scratch_end(scratch);
    u32 added, removed;
    totals(rv, &added, &removed);
    char counts[48];
    snprintf(counts, sizeof counts, "+%u", added);
    x = draw_text(r, app->ui_fonts, str_from_cstr(counts), x + px(app, 12), base, g_theme.good,
                  bar.x, bar.x + bar.w);
    snprintf(counts, sizeof counts, "-%u", removed);
    draw_text(r, app->ui_fonts, str_from_cstr(counts), x + px(app, 6), base, g_theme.bad, bar.x,
              bar.x + bar.w);
    // How far the reading is, at the right.
    char done[64];
    u32 n = files_reviewed(rv), total = (u32)rv->files.len;
    snprintf(done, sizeof done, "%u / %u reviewed", n, total);
    f32 dw = ceilf(text_width(app->ui_fonts, str_from_cstr(done)));
    f32 meter = px(app, 80), right = bar.x + bar.w - px(app, 14);
    RectF track = {right - meter, top.y + top.h * 0.5f - px(app, 2), meter, px(app, 4)};
    gfx_rect_styled(r, track, g_theme.line_highlight, px(app, 2), 0, g_theme.line_highlight);
    if (total)
        gfx_rect_styled(r, (RectF){track.x, track.y, track.w * (f32)n / (f32)total, track.h},
                        g_theme.good, px(app, 2), 0, g_theme.good);
    draw_text(r, app->ui_fonts, str_from_cstr(done), track.x - dw - px(app, 10), base,
              n == total && total ? g_theme.good : g_theme.dim, bar.x, bar.x + bar.w);
    // The second row: the two views, the list of files, the comments.
    x = bar.x + px(app, 10);
    x = pill(app, x, low, "Guide", &rv->tab_guide, rv->mode == MODE_GUIDE);
    x = pill(app, x, low, "Diff", &rv->tab_diff, rv->mode == MODE_DIFF);
    x += px(app, 12);
    char label[64];
    rv->files_button = rv->comments_button = rv->regen_button = (RectF){0};
    if (rv->mode == MODE_DIFF) {
        snprintf(label, sizeof label, "Files %u", total);
        x = pill(app, x, low, label, &rv->files_button, rv->show_files);
    }
    if (rv->commits) {
        snprintf(label, sizeof label, "Commits %u", rv->commits);
        x = draw_text(r, app->ui_fonts, str_from_cstr(label), x + px(app, 8),
                      ui_base(app, low.y, low.h), g_theme.dim, bar.x, bar.x + bar.w) +
            px(app, 8);
    }
    snprintf(label, sizeof label, "Comments %u", open_comments(rv));
    f32 cw = ceilf(text_width(app->ui_fonts, str_from_cstr(label))) + px(app, 18);
    pill(app, bar.x + bar.w - cw - px(app, 14), low, label, &rv->comments_button, false);
    if (rv->mode == MODE_GUIDE) {
        const char *note = rv->guide_note[0] ? rv->guide_note : "";
        f32 nx = x + px(app, 4);
        if (!rv->call) nx = pill(app, nx, low, "Regenerate", &rv->regen_button, false);
        draw_text(r, app->ui_fonts, str_from_cstr(note), nx + px(app, 6),
                  ui_base(app, low.y, low.h), g_theme.dim, bar.x,
                  rv->comments_button.x - px(app, 8));
    }
    gfx_rect(r, (RectF){bar.x, bar.y + bar.h - MAX(1, px(app, 1)), bar.w, MAX(1, px(app, 1))},
             g_theme.gutter_line);
}

static void list_rows(Review *rv) {
    array_clear(&rv->list);
    ArenaMark scratch = scratch_begin(NULL);
    Str filter = str_trim(rope_to_str(buf_text(rv->f_buf), scratch.arena));
    Str folder = S("\x01");
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        if (filter.len) {
            bool hit = false;
            for (usize k = 0; k + filter.len <= f->f.path.len && !hit; k++) {
                hit = true;
                for (usize j = 0; j < filter.len && hit; j++) {
                    char a = f->f.path.ptr[k + j], b = filter.ptr[j];
                    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
                    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
                    hit = a == b;
                }
            }
            if (!hit) continue;
        }
        Str dir = folder_of(f->f.path);
        if (!str_eq(dir, folder)) {
            folder = dir;
            if (dir.len) array_push(&rv->list, ((ListRow){UINT32_MAX, dir}));
        }
        array_push(&rv->list, ((ListRow){(u32)i, dir}));
    }
    scratch_end(scratch);
}

static f32 list_row_h(App *app) {
    return fontset_metrics(app->ui_fonts).line_height + px(app, 8);
}

static void draw_files(Review *rv) {
    App *app = rv->app;
    Renderer *r = app->renderer;
    RectF side = rv->side;
    gfx_rect(r, side, g_theme.background);
    f32 pad = px(app, 12), rh = list_row_h(app);
    FontMetrics um = fontset_metrics(app->ui_fonts);
    f32 y = side.y + px(app, 10);
    // Progress.
    u32 n = files_reviewed(rv), total = (u32)rv->files.len;
    char done[64];
    snprintf(done, sizeof done, "%u / %u reviewed", n, total);
    draw_text(r, app->ui_fonts, str_from_cstr(done), side.x + pad, y + um.baseline,
              n == total && total ? g_theme.good : g_theme.dim, side.x, side.x + side.w);
    y += um.line_height + px(app, 6);
    RectF track = {side.x + pad, y, side.w - 2 * pad, px(app, 3)};
    gfx_rect_styled(r, track, g_theme.line_highlight, px(app, 2), 0, g_theme.line_highlight);
    if (total)
        gfx_rect_styled(r, (RectF){track.x, track.y, track.w * (f32)n / (f32)total, track.h},
                        g_theme.good, px(app, 2), 0, g_theme.good);
    y += px(app, 10);
    rv->filter_rect = (RectF){side.x + pad, y, side.w - 2 * pad, um.line_height + px(app, 10)};
    bool typing = app->focus == FOCUS_REVIEW && rv->focus == FOCUS_FILTER;
    field_draw(r, app->ui_fonts, rv->f_ed, rv->filter_rect, typing, S("Filter files"), app->now_ns);
    y += rv->filter_rect.h + px(app, 8);
    rv->list_rect = (RectF){side.x, y, side.w, side.y + side.h - y};
    if (rv->f_seen != buf_text_edit_count(rv->f_buf) || !rv->list.len) {
        rv->f_seen = buf_text_edit_count(rv->f_buf);
        list_rows(rv);
    }
    f64 max = MAX((f64)rv->list.len * rh - rv->list_rect.h, 0);
    bool keys = app->focus == FOCUS_REVIEW && rv->focus == FOCUS_LIST;
    if (keys) {
        f64 sy = (f64)rv->list_sel * rh;
        if (sy < rv->list_scroll) rv->list_scroll = sy;
        if (sy + rh > rv->list_scroll + rv->list_rect.h)
            rv->list_scroll = sy + rh - rv->list_rect.h;
    }
    rv->list_scroll = CLAMP(rv->list_scroll, 0, max);
    u32 here = current_file(rv);
    gfx_clip(r, &rv->list_rect);
    for (usize i = 0; i < rv->list.len; i++) {
        f32 ry = rv->list_rect.y + (f32)i * rh - (f32)floor(rv->list_scroll);
        if (ry + rh < rv->list_rect.y || ry > rv->list_rect.y + rv->list_rect.h) continue;
        ListRow *lr = &rv->list.items[i];
        RectF rowr = {side.x + px(app, 6), ry, side.w - px(app, 12), rh};
        f32 base = ui_base(app, ry, rh);
        if (lr->file == UINT32_MAX) {
            draw_text(r, app->ui_fonts, lr->folder, side.x + pad, base, g_theme.dim, side.x,
                      side.x + side.w - pad);
            continue;
        }
        RvFile *f = &rv->files.items[lr->file];
        bool sel = (keys && i == rv->list_sel) || lr->file == here;
        if (sel)
            gfx_rect_styled(r, rowr,
                            keys && i == rv->list_sel ? g_theme.selection : g_theme.line_highlight,
                            px(app, 6), 0, g_theme.line_highlight);
        f32 x = side.x + pad + (lr->folder.len ? px(app, 10) : 0);
        x += file_icon_draw(app, f->f.path, false, false, x, ry, rh, g_theme.dim) + px(app, 4);
        f32 counts = side.x + side.w - pad - px(app, 22);
        x = draw_text(r, app->ui_fonts, base_name(f->f.path), x, base, name_color(f), side.x,
                      counts - px(app, 60));
        if (f->open) {
            char c[16];
            snprintf(c, sizeof c, "%u", f->open);
            RectF badge = {x + px(app, 6), ry + px(app, 5),
                           ceilf(text_width(app->ui_fonts, str_from_cstr(c))) + px(app, 10),
                           rh - px(app, 10)};
            gfx_rect_styled(r, badge, color_alpha(g_theme.accent, 0.25f), badge.h * 0.5f, 0,
                            g_theme.accent);
            draw_text(r, app->ui_fonts, str_from_cstr(c), badge.x + px(app, 5), base, g_theme.text,
                      badge.x, badge.x + badge.w);
        }
        draw_counts(app, f, counts, base, side.x);
        RectF box = {side.x + side.w - pad - px(app, 13), ry + roundf((rh - px(app, 13)) * 0.5f),
                     px(app, 13), px(app, 13)};
        checkbox(app, box, file_reviewed(rv, f), false);
    }
    gfx_clip(r, NULL);
    gfx_rect(r, (RectF){side.x + side.w - MAX(1, px(app, 1)), side.y, MAX(1, px(app, 1)), side.h},
             g_theme.gutter_line);
}

typedef struct StepLayout {
    f32 y, h;
    RectF check;
    RectF files[32];
    u32 file_ids[32];
    u32 file_count;
} StepLayout;

// The text of a step, drawn at y (or only measured when draw is false).
static StepLayout step_text(Review *rv, u32 s, f32 x, f32 y, f32 w, bool draw) {
    App *app = rv->app;
    Renderer *r = app->renderer;
    FontMetrics um = fontset_metrics(app->ui_fonts);
    StepLayout l = {.y = y};
    const ReviewStep *st = &rv->guide.steps[s];
    f32 lh = um.line_height + px(app, 4);
    // The title, larger in weight.
    Str title = st->title;
    f32 cy = y;
    for (u32 guard = 0; title.len && guard < 6; guard++) {
        Str line = wrap_next(app->ui_fonts, &title, w);
        if (draw)
            draw_text_styled(r, app->ui_fonts, line, x, cy + um.baseline, g_theme.text, x, x + w,
                             FONT_BOLD);
        cy += lh;
    }
    // "01 / 07  [ ] Reviewed"
    char counter[32];
    snprintf(counter, sizeof counter, "%02u / %02u", s + 1, rv->guide.step_count);
    bool done = st->hunk_count > 0, partly = false;
    for (u32 k = 0; k < st->hunk_count; k++) {
        bool on = review_is_reviewed(&rv->store, st->hunks[k]);
        done &= on;
        partly |= on;
    }
    f32 nx = x;
    if (draw)
        nx = draw_text(r, app->ui_fonts, str_from_cstr(counter), x, cy + um.baseline, g_theme.dim,
                       x, x + w);
    else
        nx = x + ceilf(text_width(app->ui_fonts, str_from_cstr(counter)));
    l.check = (RectF){nx + px(app, 12), cy + roundf((um.line_height - px(app, 13)) * 0.5f),
                      px(app, 13), px(app, 13)};
    if (draw) {
        checkbox(app, l.check, done, partly);
        draw_text(r, app->ui_fonts, S("Reviewed"), l.check.x + l.check.w + px(app, 6),
                  cy + um.baseline, done ? g_theme.text : g_theme.dim, x, x + w);
    }
    l.check.w += px(app, 6) + ceilf(text_width(app->ui_fonts, S("Reviewed")));
    cy += lh + px(app, 10);
    Str body = st->body;
    for (u32 guard = 0; body.len && guard < 200; guard++) {
        Str line = wrap_next(app->ui_fonts, &body, w);
        if (draw) draw_text(r, app->ui_fonts, line, x, cy + um.baseline, g_theme.text, x, x + w);
        cy += lh;
    }
    cy += px(app, 12);
    // Its files.
    u32 last = UINT32_MAX, here = current_file(rv);
    for (u32 k = 0; k < st->hunk_count && l.file_count < ARRAY_LEN(l.files); k++) {
        HunkRef h;
        if (!find_key(rv, st->hunks[k], &h) || h.file == last) continue;
        last = h.file;
        RvFile *f = &rv->files.items[h.file];
        RectF row = {x - px(app, 6), cy, w + px(app, 12), um.line_height + px(app, 8)};
        l.files[l.file_count] = row;
        l.file_ids[l.file_count++] = h.file;
        if (draw) {
            if (h.file == here)
                gfx_rect_styled(r, row, g_theme.line_highlight, px(app, 6), 0,
                                g_theme.line_highlight);
            f32 base = ui_base(app, row.y, row.h);
            f32 fx = x +
                     file_icon_draw(app, f->f.path, false, false, x, row.y, row.h, g_theme.dim) +
                     px(app, 4);
            fx = draw_text(r, app->ui_fonts, base_name(f->f.path), fx, base, name_color(f), x,
                           x + w - px(app, 60));
            draw_text(r, app->ui_fonts, folder_of(f->f.path), fx + px(app, 8), base, g_theme.dim, x,
                      x + w - px(app, 60));
            draw_counts(app, f, x + w, base, x);
        }
        cy += row.h;
    }
    l.h = cy - y;
    return l;
}

// The text of the step beside its cards: it stays at the top while they scroll under it.
static bool step_place(Review *rv, Tab *t, u32 s, f32 *out_y, StepLayout *out) {
    if (s >= rv->steps.len || s >= rv->guide.step_count) return false;
    App *app = rv->app;
    MultiBuffer *m = rv->od->multi;
    StepPlace pl = rv->steps.items[s];
    f32 top = offset_y(t, multi_excerpt(m, pl.first_part).start);
    Excerpt z = multi_excerpt(m, pl.last_part);
    f32 bottom = offset_y(t, z.end) + t->view.line_h;
    f32 x = rv->side.x + px(app, 22), w = rv->side.w - px(app, 40);
    StepLayout l = step_text(rv, s, x, 0, w, false);
    f32 y = MAX(top + px(app, 14), rv->side.y + px(app, 14));
    y = MIN(y, bottom - l.h - px(app, 10));
    y = MAX(y, top + px(app, 14));
    if (y > rv->side.y + rv->side.h || y + l.h < rv->side.y) return false;
    *out_y = y;
    if (out) *out = step_text(rv, s, x, y, w, false);
    return true;
}

static void draw_guide_side(Review *rv, Tab *t) {
    App *app = rv->app;
    Renderer *r = app->renderer;
    RectF side = rv->side;
    gfx_rect(r, side, g_theme.background);
    gfx_clip(r, &side);
    f32 x = side.x + px(app, 22), w = side.w - px(app, 40);
    for (u32 s = 0; s < rv->guide.step_count; s++) {
        f32 y;
        if (step_place(rv, t, s, &y, NULL)) step_text(rv, s, x, y, w, true);
    }
    if (!rv->guide.step_count) {
        FontMetrics um = fontset_metrics(app->ui_fonts);
        draw_text(r, app->ui_fonts, S("No steps yet."), x, side.y + px(app, 20) + um.baseline,
                  g_theme.dim, side.x, side.x + side.w);
    }
    gfx_clip(r, NULL);
}

// --- the guide ------------------------------------------------------------------------------

static void wake(void *user) {
    App *app = user;
    window_wake(app->window);
}

static Array(ReviewGuideHunk) g_hunks;

// Every change of the review, for the guide and its key.
static void guide_hunks(Review *rv, Arena *arena) {
    array_clear(&g_hunks);
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        Str now = after_text(f, arena);
        if (!f->hunks.len) {
            ReviewGuideHunk g = {.path = f->f.path, .lines = S("(no change of text)\n")};
            memcpy(g.key, f->key, 33);
            array_push(&g_hunks, g);
            continue;
        }
        for (usize h = 0; h < f->hunks.len; h++) {
            RvHunk *x = &f->hunks.items[h];
            ByteBuf b = {0};
            Str old = lines_of(f->old_text, x->old_start, x->old_count);
            Str neu = lines_of(now, x->new_start, x->new_count);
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
            array_push(&g_hunks, g);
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
static void guide_prepare(Review *rv, bool again) {
    App *app = rv->app;
    ArenaMark scratch = scratch_begin(NULL);
    guide_hunks(rv, scratch.arena);
    char key[33];
    review_diff_key(g_hunks.items, (u32)g_hunks.len, key);
    if (!again && rv->store.guide.step_count && !strcmp(rv->store.guide_diff, key)) {
        guide_set(rv, &rv->store.guide);
        snprintf(rv->guide_note, sizeof rv->guide_note, "%s",
                 rv->guide.from_model ? "Written by the model, kept from before"
                                      : "Grouped by folder");
        scratch_end(scratch);
        return;
    }
    ReviewGuide folders;
    review_guide_by_folder(g_hunks.items, (u32)g_hunks.len, scratch.arena, &folders);
    guide_set(rv, &folders);
    const AiConfig *config = agent_config(app);
    bool model = settings(app)->guide && config && ai_config_usable(config) && g_hunks.len;
    if (!model) {
        snprintf(rv->guide_note, sizeof rv->guide_note, "%s",
                 settings(app)->guide ? "Grouped by folder: no model is set up (\"ai\" settings)"
                                      : "Grouped by folder (\"review.guide\" asks a model)");
        review_guide_copy(&rv->store, &folders, key);
        rv->store_dirty = true;
        scratch_end(scratch);
        return;
    }
    Str system, user;
    review_guide_prompt(g_hunks.items, (u32)g_hunks.len, GUIDE_BUDGET, scratch.arena, &system,
                        &user);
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
    guide_hunks(rv, scratch.arena);
    char key[33];
    review_diff_key(g_hunks.items, (u32)g_hunks.len, key);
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
        if (review_parse_guide((Str){(const char *)out.items, out.len}, g_hunks.items,
                               (u32)g_hunks.len, scratch.arena, &g, &why)) {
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

static void set_mode(Review *rv, u8 mode) {
    if (mode == MODE_GUIDE && (!rv->guide_asked || !rv->guide.step_count)) {
        rv->guide_asked = true;
        guide_prepare(rv, false);
    }
    rv->mode = mode;
    rv->build_due = true;
    Tab *t = tab_of(rv->app, rv);
    if (t) t->view.target_y = t->view.scroll_y = 0;
}

// --- comments being written ------------------------------------------------------------------

static void composer_close(Review *rv) {
    rv->composing = false;
    rv->c_reply = 0;
    if (rv->app->focus == FOCUS_REVIEW && rv->focus == FOCUS_COMMENT) rv->app->focus = FOCUS_EDITOR;
    rv->build_due = true;
}

static void composer_open(Review *rv, u32 file, OpenDoc *od, u32 first, u32 last, u64 reply) {
    App *app = rv->app;
    if (!settings(app)->comments) {
        app_set_status(app, "comments are off (\"review\": {\"comments\": false})");
        return;
    }
    if (!rv->c_buf) {
        rv->c_buf = buf_new(1, S(""));
        rv->c_ed = editor_new(rv->c_buf);
        eview_init(&rv->c_view, rv->c_ed);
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
    app->focus = FOCUS_REVIEW;
    rv->build_due = true;
}

static void composer_save(Review *rv) {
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
    } else if (rv->c_od && rv->c_file < rv->files.len) {
        RvFile *f = &rv->files.items[rv->c_file];
        const Buffer *b = rv->c_od->doc->buf;
        const Rope *rope = buf_text(b);
        u32 first = rope_offset_to_point(rope, buf_anchor_offset(b, rv->c_start)).row;
        u32 last = MAX(rope_offset_to_point(rope, buf_anchor_offset(b, rv->c_end)).row, first);
        Str all = rope_to_str(rope, scratch.arena);
        Str quote = lines_of(all, first, last - first + 1);
        if (quote.len && quote.ptr[quote.len - 1] == '\n') quote.len--;
        bool old = rv->c_od == f->before;
        ReviewComment c = {
            .path = old && f->f.from.len ? f->f.path : f->f.path,
            .old_side = old,
            .object = old ? str_from_cstr(rv->sides.old_index ? "index" : rv->sides.old_rev)
                          : str_from_cstr(rv->sides.new_rev),
            .first = first,
            .last = last,
            .quote = quote,
            .author = str_from_cstr(rv->author),
            .text = text,
            .time = now};
        ReviewComment *added = review_add_comment(&rv->store, &c);
        RvMark m = {.id = added->id,
                    .file = rv->c_file,
                    .od = rv->c_od,
                    .start = rv->c_start,
                    .end = rv->c_end};
        array_push(&rv->marks, m);
    }
    rv->store_dirty = true;
    count_comments(rv);
    scratch_end(scratch);
    composer_close(rv);
    app_set_status(app, "comment saved");
}

// A comment on the lines of the selection, or of the cursor.
static void comment_here(Review *rv) {
    Tab *t = tab_of(rv->app, rv);
    if (!t) return;
    SelRange s = editor_primary(t->ed);
    Excerpt ea, eb;
    u32 a, b;
    bool ok_a = multi_to_source(rv->od->multi, s.start, &ea, &a);
    bool ok_b = multi_to_source(rv->od->multi, s.end > s.start ? s.end - 1 : s.end, &eb, &b);
    if (!ok_a || !ok_b || ea.source != eb.source || ea.kind == EXCERPT_SPACE) {
        app_set_status(rv->app, "put the cursor on a line of a file to comment on it");
        return;
    }
    i32 p = multi_excerpt_at(rv->od->multi, s.start);
    u32 file = p >= 0 && (usize)p < rv->parts.len ? rv->parts.items[p].file : UINT32_MAX;
    if (file >= rv->files.len) return;
    const Rope *rope = buf_text(ea.source);
    u32 first = rope_offset_to_point(rope, MIN(a, b)).row,
        last = rope_offset_to_point(rope, MAX(a, b)).row;
    composer_open(rv, file, ea.owner, first, last, 0);
}

// --- input ----------------------------------------------------------------------------------

static void toggle_fold(Review *rv, u32 fi) {
    if (fi >= rv->files.len) return;
    RvFile *f = &rv->files.items[fi];
    f->fold = !f->fold;
    f->fold_set = true;
    rv->build_due = true;
}

static void toggle_reviewed(Review *rv, u32 fi) {
    if (fi >= rv->files.len) return;
    RvFile *f = &rv->files.items[fi];
    bool on = !file_reviewed(rv, f);
    set_file_reviewed(rv, f, on);
    app_set_status(rv->app, "%.*s %s", STR_ARG(f->f.path), on ? "reviewed" : "not reviewed");
}

static void toggle_step(Review *rv, u32 s) {
    if (s >= rv->guide.step_count) return;
    const ReviewStep *st = &rv->guide.steps[s];
    bool all = st->hunk_count > 0;
    for (u32 k = 0; k < st->hunk_count; k++) all &= review_is_reviewed(&rv->store, st->hunks[k]);
    for (u32 k = 0; k < st->hunk_count; k++) review_set_reviewed(&rv->store, st->hunks[k], !all);
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        review_mark_path(&rv->store, f->f.path, file_reviewed(rv, f));
    }
    rv->store_dirty = rv->build_due = true;
}

static void file_menu(Review *rv, f32 x, f32 y) {
    App *app = rv->app;
    Event ev = {.kind = EV_MOUSE_DOWN, .x = x, .y = y, .button = 3};
    menus_context(app, &ev);
}

static void expand(Review *rv, Row *row, int how) {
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
static void comment_resolve(Review *rv, ReviewComment *c) {
    c->resolved = !c->resolved;
    if (!c->resolved) array_push(&rv->open_resolved, c->id);
    rv->store_dirty = rv->build_due = true;
    count_comments(rv);
}

static void comment_delete(Review *rv, u64 id) {
    review_remove_comment(&rv->store, id);
    for (usize i = 0; i < rv->marks.len; i++)
        if (rv->marks.items[i].id == id) {
            array_remove(&rv->marks, i);
            break;
        }
    rv->store_dirty = rv->build_due = true;
    count_comments(rv);
}

// All the resolved threads of the line of a "resolved comments" row open.
static void resolved_show(Review *rv, const Row *row) {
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
static Row *cursor_row(Review *rv, Tab *t) {
    if (!t) return NULL;
    i32 p = multi_excerpt_at(rv->od->multi, sel_head(editor_primary(t->ed)));
    if (p < 0 || (usize)p >= rv->parts.len) return NULL;
    u32 row = rv->parts.items[p].row;
    return row < rv->rows.len ? &rv->rows.items[row] : NULL;
}

static bool click_row(Review *rv, Tab *t, Row *row, u32 offset, f32 x, f32 y, f32 row_y) {
    App *app = rv->app;
    EditorView *view = &t->view;
    f32 lh = view->line_h;
    RectF full = {view->area.x, row_y, view->area.w, lh};
    UNUSED(offset);
    switch ((RowKind)row->kind) {
    case ROW_FILE: {
        HeaderLayout h = header_layout(app, full);
        RectF check = {h.check.x - px(app, 4), full.y, h.counts_x - h.check.x + px(app, 90),
                       full.h};
        if (rect_contains(h.menu, x, y)) {
            go_to_file(rv, row->file);
            editor_set_cursor(t->ed, offset);
            file_menu(rv, x, y);
        } else if (rect_contains(check, x, y) && x >= h.check.x - px(app, 4)) {
            toggle_reviewed(rv, row->file);
        } else {
            toggle_fold(rv, row->file);
        }
        return true;
    }
    case ROW_EXPAND: {
        int how = 0;
        if (x < view->text_x)
            how = row->sub == 0 ? -1 : row->sub == 2 ? 1 : (y < row_y + lh * 0.5f ? 1 : -1);
        expand(rv, row, how);
        return true;
    }
    case ROW_RESOLVED: {
        resolved_show(rv, row);
        return true;
    }
    case ROW_THREAD: {
        if (row->sub != LINE_AUTHOR) return true;
        RectF box = card_box(rv, view);
        ThreadButtons b = thread_buttons(rv, box, row_y, lh);
        ReviewComment *c = review_find_comment(&rv->store, row->id);
        if (!c) return true;
        if (rect_contains(b.resolve, x, y))
            comment_resolve(rv, c);
        else if (rect_contains(b.reply, x, y))
            composer_open(rv, row->file, NULL, 0, 0, c->id);
        else if (rect_contains(b.del, x, y))
            comment_delete(rv, c->id);
        return true;
    }
    case ROW_COMPOSER: {
        ComposerLayout c = composer_layout(rv, view, row_y - (f32)row->index * lh, row->count);
        if (rect_contains(c.save, x, y)) {
            composer_save(rv);
        } else if (rect_contains(c.cancel, x, y)) {
            composer_close(rv);
        } else {
            rv->focus = FOCUS_COMMENT;
            app->focus = FOCUS_REVIEW;
            eview_mouse_down(&rv->c_view, x, y, 1, false, false);
            eview_mouse_up(&rv->c_view);
        }
        return true;
    }
    default:
        return true;
    }
}

static void list_open(Review *rv, u32 index) {
    if (index >= rv->list.len) return;
    ListRow *lr = &rv->list.items[index];
    if (lr->file != UINT32_MAX) go_to_file(rv, lr->file);
}

bool review_mouse_down(App *app, Tab *t, const Event *ev) {
    Review *rv = rv_of(t);
    if (!rv) return false;
    f32 x = ev->x, y = ev->y;
    app->dirty = true;
    if (rect_contains(rv->bar, x, y)) {
        if (rect_contains(rv->tab_guide, x, y))
            set_mode(rv, MODE_GUIDE);
        else if (rect_contains(rv->tab_diff, x, y))
            set_mode(rv, MODE_DIFF);
        else if (rect_contains(rv->files_button, x, y))
            rv->show_files = !rv->show_files;
        else if (rect_contains(rv->comments_button, x, y))
            act_review(app, REVIEW_NEXT_COMMENT, 0);
        else if (rect_contains(rv->regen_button, x, y))
            act_review(app, REVIEW_REGENERATE_GUIDE, 0);
        return true;
    }
    if (rv->side.w > 0 && rect_contains(rv->side, x, y)) {
        if (rv->mode == MODE_GUIDE) {
            for (u32 s = 0; s < rv->guide.step_count; s++) {
                f32 sy;
                StepLayout l;
                if (!step_place(rv, t, s, &sy, &l)) continue;
                if (rect_contains(l.check, x, y)) {
                    toggle_step(rv, s);
                    return true;
                }
                for (u32 k = 0; k < l.file_count; k++) {
                    if (!rect_contains(l.files[k], x, y)) continue;
                    for (usize c = 0; c < rv->cards.len; c++) {
                        PartInfo *pi = &rv->parts.items[rv->cards.items[c]];
                        if (pi->step == s && card_file(rv, (u32)c) == l.file_ids[k]) {
                            go_to_card(rv, (u32)c);
                            break;
                        }
                    }
                    return true;
                }
            }
            return true;
        }
        if (rect_contains(rv->filter_rect, x, y)) {
            rv->focus = FOCUS_FILTER;
            app->focus = FOCUS_REVIEW;
            return true;
        }
        if (rect_contains(rv->list_rect, x, y)) {
            f32 rh = list_row_h(app);
            u32 i = (u32)(((f64)(y - rv->list_rect.y) + rv->list_scroll) / rh);
            if (i >= rv->list.len) return true;
            rv->list_sel = i;
            rv->focus = FOCUS_LIST;
            app->focus = FOCUS_REVIEW;
            ListRow *lr = &rv->list.items[i];
            f32 pad = px(app, 12);
            if (lr->file != UINT32_MAX && x > rv->side.x + rv->side.w - pad - px(app, 18))
                toggle_reviewed(rv, lr->file);
            else
                list_open(rv, i);
        }
        return true;
    }
    if (!rect_contains(t->view.area, x, y)) return false;
    if (rect_contains(rv->sticky, x, y) && rv->sticky_file < rv->files.len) {
        Row fake = row_of(ROW_FILE, rv->sticky_file);
        HeaderLayout h = header_layout(app, rv->sticky);
        if (rect_contains(h.check, x, y) || (x >= h.check.x && x < h.menu.x))
            toggle_reviewed(rv, rv->sticky_file);
        else if (rect_contains(h.menu, x, y))
            file_menu(rv, x, y);
        else
            go_to_file(rv, fake.file);
        return true;
    }
    if (app->focus == FOCUS_REVIEW && rv->focus != FOCUS_COMMENT) app->focus = FOCUS_EDITOR;
    bool in_gap;
    f64 at = (f64)(y - t->view.area.y) + t->view.scroll_y;
    u32 drow = eview_row_at(&t->view, at, &in_gap);
    if (in_gap) return false;
    u32 offset = dmap_point_to_offset(editor_display(t->ed), (DisplayPoint){drow, 0});
    Row *row = row_at(rv, offset, NULL);
    if (row) {
        f32 row_y = t->view.area.y + (f32)(eview_row_y(&t->view, drow) - floor(t->view.scroll_y));
        return click_row(rv, t, row, offset, x, y, row_y);
    }
    // The + in the gutter of a line starts a comment on it.
    if (x < t->view.area.x + px(app, 24) && settings(app)->comments) {
        Excerpt ex;
        u32 src;
        if (multi_to_source(rv->od->multi, offset, &ex, &src) && ex.kind != EXCERPT_SPACE) {
            editor_set_cursor(t->ed, offset);
            comment_here(rv);
            return true;
        }
    }
    if (app->focus == FOCUS_REVIEW) app->focus = FOCUS_EDITOR;
    return false;
}

bool review_scroll(App *app, Tab *t, const Event *ev) {
    Review *rv = rv_of(t);
    if (!rv || rv->mode != MODE_DIFF || !rv->show_files || !rect_contains(rv->side, ev->x, ev->y))
        return false;
    rv->list_scroll += ev->scroll_y;
    app->dirty = true;
    return true;
}

bool review_type(App *app, Str text) {
    Review *rv = active_review(app);
    if (!rv || app->focus != FOCUS_EDITOR || text.len != 1) return false;
    Tab *t = tab_of(app, rv);
    if (!t || editor_sel_count(t->ed) != 1) return false;
    // Single keys on a header or a blank row, where they could not type anyway.
    if (!row_at(rv, sel_head(editor_primary(t->ed)), NULL)) return false;
    switch (text.ptr[0]) {
    case 'n':
        act_review(app, REVIEW_NEXT_FILE, 0);
        return true;
    case 'p':
        act_review(app, REVIEW_PREVIOUS_FILE, 0);
        return true;
    case 'r':
        act_review(app, REVIEW_TOGGLE_REVIEWED, 0);
        return true;
    case 'c':
        act_review(app, REVIEW_COMMENT, 0);
        return true;
    default:
        return false;
    }
}

Editor *review_editor(App *app) {
    Review *rv = active_review(app);
    if (!rv) return NULL;
    if (rv->focus == FOCUS_COMMENT && rv->composing) return rv->c_ed;
    if (rv->focus == FOCUS_FILTER) return rv->f_ed;
    return NULL;
}

const char *review_context(App *app) {
    Review *rv = active_review(app);
    if (!rv) return "review-list";
    return rv->focus == FOCUS_COMMENT  ? "review-comment"
           : rv->focus == FOCUS_FILTER ? "review-filter"
                                       : "review-list";
}

bool review_refused(App *app, OpenDoc *od) {
    Review *rv = od->review;
    if (!rv) return false;
    Tab *t = tab_of(app, rv);
    Excerpt ex;
    u32 at;
    bool revision = t && multi_to_source(od->multi, sel_head(editor_primary(t->ed)), &ex, &at) &&
                    (ex.kind == EXCERPT_DELETED || ex.owner != NULL);
    if (revision && ex.kind != EXCERPT_DELETED) {
        bool live = false;
        for (usize i = 0; i < rv->files.len; i++)
            live |= rv->files.items[i].after == ex.owner && rv->files.items[i].live;
        revision = !live;
    }
    app_set_status(app, revision
                            ? "this side of the review is a revision: open the file to change it"
                            : "an edit has to stay inside the lines of one file");
    return true;
}

// --- layout and drawing of the tab -----------------------------------------------------------

RectF review_layout(App *app, Tab *t, RectF content) {
    Review *rv = rv_of(t);
    if (!rv) return content;
    FontMetrics um = fontset_metrics(app->ui_fonts);
    f32 bar_h = 2 * (um.line_height + px(app, 14));
    rv->bar = (RectF){content.x, content.y, content.w, bar_h};
    f32 side_w = 0;
    if (rv->mode == MODE_GUIDE && rv->guide.step_count)
        side_w = MIN(px(app, SIDE_GUIDE_PT), content.w * 0.38f);
    else if (rv->mode == MODE_DIFF && rv->show_files)
        side_w = MIN(px(app, SIDE_LIST_PT), content.w * 0.32f);
    if (content.w < px(app, 500)) side_w = 0;
    rv->side = (RectF){content.x, content.y + bar_h, side_w, content.h - bar_h};
    rv->view_area =
        (RectF){content.x + side_w, content.y + bar_h, content.w - side_w, content.h - bar_h};
    // Comments wrap to the width: a much wider or narrower view builds them again.
    if (rv->built_width > 0 && fabsf(rv->built_width - rv->view_area.w) > px(app, 40) &&
        (rv->store.comments.len || rv->composing || rv->mode == MODE_GUIDE))
        rv->build_due = true;
    return rv->view_area;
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
    i32 card = card_at(rv, offset);
    if (card < 0) return;
    u32 header = card_offset(rv, (u32)card);
    if (offset <= header) return;
    // Not over the next card's own header.
    u32 fi = card_file(rv, (u32)card);
    if (fi >= rv->files.len || rv->files.items[fi].fold) return;
    RectF row = {view->area.x, view->area.y, view->area.w, view->line_h};
    if ((usize)card + 1 < rv->cards.len) {
        f32 next = offset_y(t, card_offset(rv, (u32)card + 1));
        if (next < row.y + row.h * 2) return;
    }
    gfx_rect(app->renderer, row, g_theme.background);
    draw_file_header(rv, &rv->files.items[fi], row, true);
    rv->sticky = row;
    rv->sticky_file = fi;
}

static void draw_composer(Review *rv, Tab *t) {
    App *app = rv->app;
    if (!rv->composing || rv->c_part == UINT32_MAX || rv->c_part >= rv->parts.len) return;
    Excerpt ex = multi_excerpt(rv->od->multi, rv->c_part);
    f32 top = offset_y(t, ex.start);
    ComposerLayout c = composer_layout(rv, &t->view, top, rv->c_rows);
    if (c.box.y > t->view.area.y + t->view.area.h || c.box.y + c.box.h < t->view.area.y) return;
    FontMetrics m = fontset_metrics(app->ui_fonts);
    bool typing = app->focus == FOCUS_REVIEW && rv->focus == FOCUS_COMMENT;
    rv->c_view.focused = typing;
    eview_update(&rv->c_view, 1, m, c.text, app->scale, app->now_ns);
    gfx_clip(app->renderer, &t->view.area);
    eview_draw(&rv->c_view, app->renderer, app->ui_fonts, app->scale, app->now_ns);
    if (!buf_len(rv->c_buf))
        draw_text(app->renderer, app->ui_fonts, rv->c_reply ? S("Reply…") : S("Leave a comment…"),
                  c.text.x + px(app, 6), c.text.y + m.baseline, g_theme.dim, c.text.x,
                  c.text.x + c.text.w);
    gfx_clip(app->renderer, NULL);
}

// The + to comment, in the gutter of the line under the pointer.
static void draw_hover(Review *rv, Tab *t) {
    App *app = rv->app;
    EditorView *view = &t->view;
    f32 mx = app->assist.mouse_x, my = app->assist.mouse_y;
    if (!settings(app)->comments || !rect_contains(view->area, mx, my) || mx > view->text_x) return;
    bool in_gap;
    u32 drow = eview_row_at(view, (f64)(my - view->area.y) + view->scroll_y, &in_gap);
    if (in_gap) return;
    u32 offset = dmap_point_to_offset(editor_display(t->ed), (DisplayPoint){drow, 0});
    Excerpt ex;
    u32 src;
    if (!multi_to_source(rv->od->multi, offset, &ex, &src) || ex.kind == EXCERPT_SPACE) return;
    f32 y = view->area.y + (f32)(eview_row_y(view, drow) - floor(view->scroll_y));
    f32 d = MIN(view->line_h - px(app, 2), px(app, 18));
    RectF box = {view->area.x + px(app, 3), y + roundf((view->line_h - d) * 0.5f), d, d};
    gfx_rect_styled(app->renderer, box, g_theme.accent, px(app, 4), 0, g_theme.accent);
    f32 bar = MAX(1, px(app, 2));
    gfx_rect(app->renderer, (RectF){box.x + d * 0.25f, box.y + (d - bar) * 0.5f, d * 0.5f, bar},
             g_theme.background);
    gfx_rect(app->renderer, (RectF){box.x + (d - bar) * 0.5f, box.y + d * 0.25f, bar, d * 0.5f},
             g_theme.background);
}

void review_draw(App *app, Tab *t, bool focused) {
    Review *rv = rv_of(t);
    if (!rv) return;
    Renderer *r = app->renderer;
    if (rv->build_due) {
        rebuild(rv);
        // The view lays itself out for the new text.
        eview_update(&t->view, 0, fontset_metrics(app->fonts), rv->view_area, app->scale,
                     app->now_ns);
    }
    draw_bar(rv);
    if (rv->side.w > 0) {
        if (rv->mode == MODE_GUIDE)
            draw_guide_side(rv, t);
        else
            draw_files(rv);
    }
    t->view.lsp = NULL;
    t->view.tokens = NULL;
    t->view.token_count = 0;
    t->view.focused = focused && app->focus == FOCUS_EDITOR;
    t->view.scrollbar_alpha = app_scrollbar_alpha(app, t);
    t->view.hooks = &rv->hooks;
    gfx_clip(r, &rv->view_area);
    eview_draw(&t->view, r, app->fonts, app->scale, app->now_ns);
    gfx_clip(r, &rv->view_area);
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
    rv->show_files = settings(app)->file_list;
    rv->hooks = (ViewHooks){.user = rv, .gap_row = hook_gap_row, .words = hook_words};
    rv->hover_row = UINT32_MAX;
    rv->c_part = UINT32_MAX;
    review_store_init(&rv->store);
    t->od->review = rv;
    t->view.hooks = &rv->hooks;
    return rv;
}

static void set_base(Review *rv, const ReviewBase *base) {
    App *app = rv->app;
    char spec[256];
    review_base_spec(base, spec, sizeof spec);
    bool same = rv->listed && !strcmp(spec, rv->spec);
    rv->base = *base;
    snprintf(rv->spec, sizeof rv->spec, "%s", spec);
    snprintf(rv->top, sizeof rv->top, "%s", app->git.top);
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
    rv->od->title = strdup(title);
    ASSERT(rv->od->title);
    list_start(rv);
    rv->build_due = true;
}

static void open_spec(App *app, Str spec, Str jump) {
    if (!app->git.repo) {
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
    set_base(rv, &base);
    if (!rv->listing && rv->jump[0]) {
        u32 fi = file_index(rv, str_from_cstr(rv->jump));
        if (fi != UINT32_MAX) go_to_file(rv, fi);
        rv->jump[0] = 0;
    }
    app->focus = FOCUS_EDITOR;
}

// "merge-base" in the settings is the branch the review is made against.
static void open_default(App *app, const char *spec) {
    if (!strcmp(spec, "merge-base")) {
        const char *branch = settings(app)->base_branch;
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
        open_default(app,
                     str_cstr(scratch.arena, str_sub(label, 0, cut == STR_NPOS ? label.len : cut)));
        scratch_end(scratch);
    } else if (text.len) {
        ArenaMark scratch = scratch_begin(NULL);
        open_default(app, str_cstr(scratch.arena, text));
        scratch_end(scratch);
    }
}

typedef struct AskJob {
    App *app;
    Arena *arena;
    char top[4096];
    bool compare; // two branches, one after the other, rather than one base
    Str branches, commits, fallback;
} AskJob;

// Comparing two branches: the branches offered, and the one chosen first.
static struct {
    char names[40][200];
    u32 count;
    char current[200], fallback[200], chosen[200];
} g_compare;

// What a list answered: the label chosen, else what was typed.
static void answer_text(const PickItem *item, Str text, char *out, usize cap) {
    text = str_trim(text);
    if (item->label[0])
        snprintf(out, cap, "%s", item->label);
    else
        snprintf(out, cap, "%.*s", (int)MIN(text.len, cap - 1), text.ptr);
}

static void compare_push(Picker *p, const char *name, const char *detail) {
    PickItem it = {0};
    snprintf(it.label, sizeof it.label, "%s", name);
    snprintf(it.detail, sizeof it.detail, "%s", detail);
    array_push(&p->all, it);
}

static void compare_second(App *app, const PickItem *item, Str text) {
    char base[200];
    answer_text(item, text, base, sizeof base);
    if (!base[0] || !g_compare.chosen[0]) return;
    if (!strcmp(base, g_compare.chosen)) {
        app_set_status(app, "a branch compared with itself has no changes");
        return;
    }
    // Three dots: what the branch did since it parted from the base, as a pull request shows.
    char spec[420];
    snprintf(spec, sizeof spec, "%s...%s", base, g_compare.chosen);
    open_spec(app, str_from_cstr(spec), S(""));
}

static void compare_first(App *app, const PickItem *item, Str text) {
    answer_text(item, text, g_compare.chosen, sizeof g_compare.chosen);
    if (!g_compare.chosen[0]) return;
    char title[300];
    snprintf(title, sizeof title, "Compare %s with (the branch it goes into)", g_compare.chosen);
    picker_open_list(app, title, compare_second);
    Picker *p = &app->picker;
    array_clear(&p->all);
    if (g_compare.fallback[0] && strcmp(g_compare.fallback, g_compare.chosen))
        compare_push(p, g_compare.fallback, "the default branch");
    for (u32 i = 0; i < g_compare.count; i++) {
        const char *name = g_compare.names[i];
        if (strcmp(name, g_compare.chosen) && strcmp(name, g_compare.fallback))
            compare_push(p, name, !strcmp(name, g_compare.current) ? "the current branch" : "");
    }
    p->free_text = true;
    p->seen_edits = (usize)-1;
}

static void compare_posted(AskJob *j) {
    App *app = j->app;
    g_compare.count = 0;
    g_compare.chosen[0] = 0;
    snprintf(g_compare.fallback, sizeof g_compare.fallback, "%.*s", (int)MIN(j->fallback.len, 199),
             j->fallback.ptr);
    snprintf(g_compare.current, sizeof g_compare.current, "%.*s",
             (int)MIN(app->git.status.branch.len, 199), app->git.status.branch.ptr);
    for (Str s = j->branches; s.len && g_compare.count < ARRAY_LEN(g_compare.names);) {
        usize n = str_find_char(s, '\n');
        Str line = str_trim(str_sub(s, 0, n == STR_NPOS ? s.len : n));
        s = str_sub(s, n == STR_NPOS ? s.len : n + 1, s.len);
        if (!line.len || str_ends_with(line, S("/HEAD"))) continue;
        snprintf(g_compare.names[g_compare.count++], sizeof g_compare.names[0], "%.*s",
                 (int)MIN(line.len, 199), line.ptr);
    }
    picker_open_list(app, "Compare branches: the branch to review", compare_first);
    Picker *p = &app->picker;
    array_clear(&p->all);
    if (g_compare.current[0]) compare_push(p, g_compare.current, "the current branch");
    for (u32 i = 0; i < g_compare.count; i++)
        if (strcmp(g_compare.names[i], g_compare.current))
            compare_push(p, g_compare.names[i],
                         !strcmp(g_compare.names[i], g_compare.fallback) ? "the default branch"
                                                                         : "");
    p->free_text = true;
    p->seen_edits = (usize)-1;
}

static void ask_posted(void *arg) {
    AskJob *j = arg;
    App *app = j->app;
    if (!app->git.closing && j->compare) {
        compare_posted(j);
    } else if (!app->git.closing) {
        Picker *p = &app->picker;
        picker_open_list(app, "Review against (a branch, a commit, A..B, head, index)",
                         base_answer);
        array_clear(&p->all);
        PickItem it = {0};
        const char *configured = settings(app)->base;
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
                (const char *[]){"for-each-ref", "--sort=-committerdate", "--count=30",
                                 "--format=%(refname:short)", "refs/heads", "refs/remotes", NULL});
    j->branches = b.code == 0 ? b.out : S("");
    GitResult c =
        git_run(j->arena, j->top, (const char *[]){"log", "-n", "15", "--format=%h%x09%s", NULL});
    j->commits = c.code == 0 ? c.out : S("");
    j->fallback = review_default_branch(j->arena, j->top);
    pool_post_main(j->app->pool, ask_posted, j);
}

static void ask_start(App *app, bool compare) {
    AskJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->arena = arena_new(0);
    j->compare = compare;
    snprintf(j->top, sizeof j->top, "%s", app->git.top);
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
            open_default(app, spec);
            return;
        }
        open_spec(app, str_from_cstr(spec), jump);
        return;
    }
    ask_start(app, false);
}

// --- every loop ----------------------------------------------------------------------------

void review_tick(App *app) {
    Tab *t = review_tab(app);
    Review *rv = rv_of(t);
    if (!rv) return;
    // The working tree moved (a save, a commit, a file changed on disk): list again.
    if (!rv->listing && rv->listed && !rv->sides.new_rev[0] &&
        rv->list_generation != app->git.generation)
        list_start(rv);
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
        comments_sync(rv);
        store_save(rv);
    }
}

void review_doc_free(App *app, OpenDoc *od) {
    Review *rv = od->review;
    if (!rv) return;
    UNUSED(app);
    comments_sync(rv);
    rv->store_dirty = true;
    store_save(rv);
    if (rv->call) model_call_free(rv->call);
    free_files(rv);
    array_free(&rv->files);
    array_free(&rv->docs);
    array_free(&rv->marks);
    free(rv->revert_path);
    array_free(&rv->open_resolved);
    array_free(&rv->rows);
    array_free(&rv->parts);
    array_free(&rv->cards);
    array_free(&rv->steps);
    array_free(&rv->list);
    if (rv->rows_arena) arena_free(rv->rows_arena);
    if (rv->list_arena) arena_free(rv->list_arena);
    if (rv->guide_arena) arena_free(rv->guide_arena);
    review_store_free(&rv->store);
    if (rv->c_ed) editor_free(rv->c_ed);
    if (rv->c_buf) buf_free(rv->c_buf);
    editor_free(rv->f_ed);
    buf_free(rv->f_buf);
    buf_free(rv->blank);
    if (app->focus == FOCUS_REVIEW) app->focus = FOCUS_EDITOR;
    free(rv);
    od->review = NULL;
}

// --- actions --------------------------------------------------------------------------------

bool review_enabled(App *app, const char *action) {
    Review *rv = active_review(app);
    if ((!strncmp(action, "review-open", 11) && strcmp(action, "review-open-file") != 0) ||
        !strcmp(action, "review-compare"))
        return app->git.repo;
    if (!rv) return false;
    if (!strcmp(action, "review-regenerate-guide")) return rv->mode == MODE_GUIDE && !rv->call;
    if (!strcmp(action, "review-send-comments") || !strcmp(action, "review-export-comments"))
        return rv->store.comments.len > 0;
    if (!strcmp(action, "review-stage-file") || !strcmp(action, "review-revert-file"))
        return !rv->sides.new_rev[0] && current_file(rv) != UINT32_MAX;
    return true;
}

static void comments_text(Review *rv, bool unresolved, ByteBuf *out) {
    comments_sync(rv);
    char title[300];
    snprintf(title, sizeof title, "%s against %s",
             rv->sides.new_rev[0] ? rv->spec
                                  : (rv->app->git.status.branch.len ? "the working tree" : "HEAD"),
             rv->sides.label);
    review_comments_markdown(&rv->store, str_from_cstr(title), unresolved, out);
}

static void revert_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Review *rv = active_review(app);
    // The file the question named, not the one the cursor is in by now.
    if (!rv || !rv->revert_path) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, str_from_cstr(rv->revert_path));
    free(rv->revert_path);
    rv->revert_path = NULL;
    if (item->ref != 1) {
        scratch_end(scratch);
        return;
    }
    if (rv->sides.old_index) {
        git_run_change(app, (const char *[]){"restore", "--worktree", "--", path, NULL},
                       "put back as staged");
    } else {
        git_run_change(app,
                       (const char *[]){"restore", "--source", rv->sides.old_rev, "--worktree",
                                        "--", path, NULL},
                       "put back as it is in the base");
    }
    scratch_end(scratch);
}

void act_review(App *app, int what, int b) {
    UNUSED(b);
    if (what == REVIEW_OPEN) {
        review_open(app, NULL, S(""));
        return;
    }
    if (what == REVIEW_COMPARE) {
        if (!app->git.repo) {
            app_set_status(app, "this folder is not in a git repository");
            return;
        }
        ask_start(app, true);
        return;
    }
    Review *rv = active_review(app);
    if (!rv) {
        app_set_status(app, "open a review first (Git > Review Changes…)");
        return;
    }
    Tab *t = tab_of(app, rv);
    i32 card = current_card(rv);
    u32 fi = current_file(rv);
    app->dirty = true;
    switch (what) {
    case REVIEW_REFRESH:
        list_start(rv);
        break;
    case REVIEW_NEXT_FILE:
    case REVIEW_PREVIOUS_FILE:
        if (!rv->cards.len) break;
        if (what == REVIEW_NEXT_FILE)
            go_to_card(rv, card < 0 ? 0 : (u32)MIN((usize)card + 1, rv->cards.len - 1));
        else
            go_to_card(rv, card <= 0 ? 0 : (u32)card - 1);
        break;
    case REVIEW_NEXT_UNREVIEWED: {
        for (usize k = 1; k <= rv->cards.len; k++) {
            u32 c = (u32)(((usize)(card < 0 ? 0 : card) + k) % rv->cards.len);
            if (!file_reviewed(rv, &rv->files.items[card_file(rv, c)])) {
                go_to_card(rv, c);
                return;
            }
        }
        app_set_status(app, "every file is reviewed");
        break;
    }
    case REVIEW_TOGGLE_REVIEWED:
        // From the list of files: the file of the row chosen there, and the view stays.
        if (app->focus == FOCUS_REVIEW && rv->focus == FOCUS_LIST) {
            if (rv->list_sel < rv->list.len && rv->list.items[rv->list_sel].file != UINT32_MAX)
                toggle_reviewed(rv, rv->list.items[rv->list_sel].file);
            break;
        }
        if (rv->mode == MODE_GUIDE && card >= 0) {
            u32 step = rv->parts.items[rv->cards.items[card]].step;
            if (step != UINT32_MAX && fi != UINT32_MAX) {
                toggle_reviewed(rv, fi);
                break;
            }
        }
        if (fi != UINT32_MAX) {
            toggle_reviewed(rv, fi);
            if (settings(app)->collapse_reviewed && file_reviewed(rv, &rv->files.items[fi]))
                act_review(app, REVIEW_NEXT_UNREVIEWED, 0);
        }
        break;
    case REVIEW_COLLAPSE_ALL:
    case REVIEW_EXPAND_ALL:
        for (usize i = 0; i < rv->files.len; i++) {
            rv->files.items[i].fold = what == REVIEW_COLLAPSE_ALL;
            rv->files.items[i].fold_set = true;
        }
        rv->build_due = true;
        break;
    case REVIEW_TOGGLE_FILE:
        toggle_fold(rv, fi);
        break;
    case REVIEW_NEXT_CHANGE:
    case REVIEW_PREVIOUS_CHANGE: {
        if (!t) break;
        MultiBuffer *m = rv->od->multi;
        i32 here = multi_excerpt_at(m, sel_head(editor_primary(t->ed)));
        i32 n = (i32)multi_count(m), step = what == REVIEW_NEXT_CHANGE ? 1 : -1;
        for (i32 p = here + step; p >= 0 && p < n; p += step) {
            Excerpt ex = multi_excerpt(m, (u32)p);
            if (ex.kind != EXCERPT_ADDED && ex.kind != EXCERPT_DELETED) continue;
            // The start of a run of changed lines, not its middle.
            if (p > 0 && step > 0) {
                Excerpt prev = multi_excerpt(m, (u32)p - 1);
                if ((prev.kind == EXCERPT_ADDED || prev.kind == EXCERPT_DELETED) && p - 1 != here)
                    continue;
            }
            editor_set_cursor(t->ed, ex.start);
            t->view.seen_revision = 0;
            break;
        }
        break;
    }
    case REVIEW_COMMENT:
        comment_here(rv);
        break;
    case REVIEW_COMMENT_SAVE:
        composer_save(rv);
        break;
    case REVIEW_COMMENT_RESOLVE:
    case REVIEW_COMMENT_REPLY:
    case REVIEW_COMMENT_DELETE: {
        Row *row = cursor_row(rv, t);
        ReviewComment *c =
            row && row->kind == ROW_THREAD ? review_find_comment(&rv->store, row->id) : NULL;
        if (!c) {
            app_set_status(app, "put the cursor on a comment first (review-next-comment)");
        } else if (what == REVIEW_COMMENT_RESOLVE) {
            comment_resolve(rv, c);
            app_set_status(app, c->resolved ? "comment resolved" : "comment open again");
        } else if (what == REVIEW_COMMENT_REPLY) {
            composer_open(rv, row->file, NULL, 0, 0, c->id);
        } else {
            comment_delete(rv, c->id);
            app_set_status(app, "comment deleted");
        }
        break;
    }
    case REVIEW_SHOW_HIDDEN: {
        Row *row = cursor_row(rv, t);
        if (row && row->kind == ROW_EXPAND)
            expand(rv, row, 0);
        else if (row && row->kind == ROW_RESOLVED)
            resolved_show(rv, row);
        else
            app_set_status(app, "nothing is folded where the cursor is");
        break;
    }
    case REVIEW_TOGGLE_STEP: {
        i32 p = t ? multi_excerpt_at(rv->od->multi, sel_head(editor_primary(t->ed))) : -1;
        u32 step = p >= 0 && (usize)p < rv->parts.len ? rv->parts.items[p].step : UINT32_MAX;
        if (rv->mode != MODE_GUIDE || step >= rv->guide.step_count)
            app_set_status(app, "put the cursor in a step of the guide first");
        else
            toggle_step(rv, step);
        break;
    }
    case REVIEW_COMMENT_CANCEL:
        composer_close(rv);
        break;
    case REVIEW_NEXT_COMMENT: {
        if (!t || !rv->store.comments.len) {
            app_set_status(app, "no comments yet: the + beside a line, or %s",
                           app_binding_for(app, "review-comment")
                               ? app_binding_for(app, "review-comment")
                               : "review-comment");
            break;
        }
        u32 head = sel_head(editor_primary(t->ed));
        i32 best = -1, first = -1;
        for (usize i = 0; i < rv->rows.len; i++) {
            Row *row = &rv->rows.items[i];
            if (row->kind != ROW_THREAD && row->kind != ROW_RESOLVED) continue;
            if (row->index) continue;
            // The part of this row.
            for (usize p = 0; p < rv->parts.len; p++) {
                if (rv->parts.items[p].row != i) continue;
                u32 at = multi_excerpt(rv->od->multi, (u32)p).start;
                if (first < 0) first = (i32)at;
                if (at > head && best < 0) best = (i32)at;
                break;
            }
            if (best >= 0) break;
        }
        if (best < 0) best = first;
        if (best >= 0) {
            editor_set_cursor(t->ed, (u32)best);
            t->view.seen_revision = 0;
        } else {
            app_set_status(app, "the comments are on folded files: expand them to see");
        }
        break;
    }
    case REVIEW_EXPORT_COMMENTS: {
        ByteBuf out = {0};
        comments_text(rv, false, &out);
        Str text = {(const char *)out.items, out.len};
        clipboard_set(text);
        Document *doc = doc_new(1);
        buf_free(doc->buf);
        doc->buf = buf_new(1, text);
        OpenDoc *od = app_add_virtual(app, doc, "Review Comments.md");
        od->language_chosen = true;
        od->language = registry_for_path(app->languages, S("comments.md"));
        app_show_doc(app, od);
        app_set_status(app, "the comments, as a checklist, are in a tab and on the clipboard");
        array_free(&out);
        break;
    }
    case REVIEW_SEND_COMMENTS: {
        ByteBuf out = {0};
        comments_text(rv, true, &out);
        Str intro = S("Address these review comments. Each names its file and lines.\n\n");
        ByteBuf all = {0};
        array_append(&all, intro.ptr, intro.len);
        array_append(&all, out.items, out.len);
        agent_attach_text(app, S("review comments"), (Str){(const char *)all.items, all.len});
        array_free(&all);
        array_free(&out);
        break;
    }
    case REVIEW_GUIDE:
        set_mode(rv, MODE_GUIDE);
        break;
    case REVIEW_DIFF:
        set_mode(rv, MODE_DIFF);
        break;
    case REVIEW_REGENERATE_GUIDE:
        rv->guide_asked = true;
        guide_prepare(rv, true);
        rv->mode = MODE_GUIDE;
        rv->build_due = true;
        break;
    case REVIEW_NEXT_STEP:
    case REVIEW_PREVIOUS_STEP: {
        if (rv->mode != MODE_GUIDE || !rv->steps.len || !t) break;
        i32 p = multi_excerpt_at(rv->od->multi, sel_head(editor_primary(t->ed)));
        u32 here = p >= 0 && (usize)p < rv->parts.len ? rv->parts.items[p].step : 0;
        if (here == UINT32_MAX) here = 0;
        u32 to = what == REVIEW_NEXT_STEP ? MIN(here + 1, (u32)rv->steps.len - 1)
                                          : (here ? here - 1 : 0);
        u32 at = multi_excerpt(rv->od->multi, rv->steps.items[to].first_part).start;
        editor_set_cursor(t->ed, at);
        DisplayPoint dp = dmap_offset_to_point(editor_display(t->ed), at, BIAS_LEFT);
        t->view.target_y = eview_row_y(&t->view, dp.row);
        t->view.seen_revision = editor_revision(t->ed);
        break;
    }
    case REVIEW_TOGGLE_FILES:
        rv->show_files = !rv->show_files;
        if (rv->mode != MODE_DIFF) set_mode(rv, MODE_DIFF);
        break;
    case REVIEW_FOCUS_FILES:
        if (rv->mode != MODE_DIFF) set_mode(rv, MODE_DIFF);
        rv->show_files = true;
        rv->focus = FOCUS_FILTER;
        app->focus = FOCUS_REVIEW;
        editor_select_all(rv->f_ed);
        break;
    case REVIEW_LIST_UP:
    case REVIEW_LIST_DOWN:
        if (rv->list.len) {
            i32 d = what == REVIEW_LIST_UP ? -1 : 1;
            i64 i = (i64)rv->list_sel + d;
            while (i >= 0 && i < (i64)rv->list.len && rv->list.items[i].file == UINT32_MAX) i += d;
            if (i >= 0 && i < (i64)rv->list.len) rv->list_sel = (u32)i;
        }
        break;
    case REVIEW_LIST_OPEN:
        if (rv->focus == FOCUS_FILTER) {
            rv->focus = FOCUS_LIST;
            for (usize i = 0; i < rv->list.len; i++)
                if (rv->list.items[i].file != UINT32_MAX) {
                    rv->list_sel = (u32)i;
                    break;
                }
        }
        list_open(rv, rv->list_sel);
        app->focus = FOCUS_EDITOR; // the file opened takes the keys
        break;
    case REVIEW_LIST_LEAVE:
        if (rv->focus == FOCUS_FILTER && buf_len(rv->f_buf)) {
            editor_select_all(rv->f_ed);
            editor_insert(rv->f_ed, S(""));
        } else {
            app->focus = FOCUS_EDITOR;
        }
        break;
    case REVIEW_OPEN_FILE:
        if (fi != UINT32_MAX) {
            RvFile *f = &rv->files.items[fi];
            u32 at = 0;
            OpenDoc *src = t ? multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at) : NULL;
            ArenaMark scratch = scratch_begin(NULL);
            char *abs = str_cstr(scratch.arena,
                                 str_fmt(scratch.arena, "%s/%.*s", rv->top, STR_ARG(f->f.path)));
            Tab *opened = app_open_path(app, abs);
            scratch_end(scratch);
            if (opened && src == f->after && f->live) editor_set_cursor(opened->ed, at);
        }
        break;
    case REVIEW_COPY_PATH:
        if (fi != UINT32_MAX) {
            clipboard_set(rv->files.items[fi].f.path);
            app_set_status(app, "copied %.*s", STR_ARG(rv->files.items[fi].f.path));
        }
        break;
    case REVIEW_STAGE_FILE:
        if (fi != UINT32_MAX && !rv->sides.new_rev[0]) {
            ArenaMark scratch = scratch_begin(NULL);
            char *path = str_cstr(scratch.arena, rv->files.items[fi].f.path);
            OpenDoc *od = rv->files.items[fi].after;
            if (od && doc_is_dirty(od->doc) && od->path) app_save_now(app, od);
            git_run_change(app, (const char *[]){"add", "-A", "--", path, NULL}, "staged");
            scratch_end(scratch);
        }
        break;
    case REVIEW_REVERT_FILE: {
        if (fi == UINT32_MAX || rv->sides.new_rev[0]) break;
        RvFile *f = &rv->files.items[fi];
        if (f->f.status == 'A') {
            app_set_status(app, "%.*s is new: move it to the Trash from the file tree to drop it",
                           STR_ARG(f->f.path));
            break;
        }
        static const char *const choices[] = {"Cancel", "Put it back"};
        char title[400];
        snprintf(title, sizeof title,
                 "Put %.*s back as it is in %s? Its changes in the working tree are lost%s",
                 (int)MIN(f->f.path.len, 150), f->f.path.ptr, rv->sides.label,
                 rv->sides.old_index ? "." : "; committed versions stay in the history.");
        free(rv->revert_path);
        rv->revert_path = strndup(f->f.path.ptr, f->f.path.len);
        ASSERT(rv->revert_path);
        app_ask(app, title, choices, 2, revert_answer);
        break;
    }
    case REVIEW_FILE_HISTORY:
        if (fi != UINT32_MAX) git_show_history(app, rv->files.items[fi].f.path);
        break;
    default:
        break;
    }
}
