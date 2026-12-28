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
#include "pcb/pcb.h"
#include "platform/os.h"
#include "text/diff.h"
#include "workspace/review.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EXPAND_LINES 20
#define REBUILD_DELAY_NS 250000000ull // an edit waits this long before the cards follow it
#define GUIDE_BUDGET KB(60)
#define SIDE_LIST_PT 300
#define SIDE_GUIDE_PT 380
#define CARD_MAX_PT 760  // comments are not wider than this
#define SPLIT_MIN_PT 560 // a narrower view shows the unified layout

enum { MODE_DIFF, MODE_GUIDE };
// The sections of the tab, as the bar names them: a pull request has Discussion, Changes and
// Commits; any other review has Review (its changes), Commits and Discussion.
enum { SEC_CHANGES, SEC_COMMITS, SEC_DISCUSSION, SEC_COUNT };
// Which changes the Changes show.
enum { FILTER_UNREVIEWED, FILTER_REVIEWED, FILTER_ALL, FILTER_COUNT };
#define REVERT_ARMED_NS 4000000000ull // "Click again to revert" waits this long
enum { FOCUS_LIST, FOCUS_FILTER, FOCUS_COMMENT };

typedef enum RowKind {
    ROW_GAP,      // space between two files
    ROW_FILE,     // a file's header
    ROW_NOTE,     // a line about the file: binary, too big, renamed only
    ROW_EXPAND,   // "N unchanged lines"
    ROW_HUNK,     // the header of the changes that follow: where they are, and their mark
    ROW_THREAD,   // a line of a comment and its replies
    ROW_RESOLVED, // "3 resolved comments from A and B"
    ROW_COMPOSER, // where a comment is being written
    ROW_STEP,     // the space of a step of the guide
    ROW_PAD,      // split layout: this side has no line beside one of the other side
} RowKind;

enum { LINE_AUTHOR, LINE_TEXT, LINE_REPLY_AUTHOR, LINE_REPLY_TEXT, LINE_PAD };

// One blank row of the view, and what is drawn on it.
typedef struct Row {
    u8 kind;
    u8 sub;           // EXPAND: 0 above the first excerpt, 1 between two, 2 below; THREAD: LINE_*
    bool blocked;     // EXPAND: the lines hold changes of another step of the guide
    u32 file;         // UINT32_MAX for none
    u32 a, b;         // EXPAND, HUNK: rows of the new side not shown, [a, b); RESOLVED: how many
    u32 h0, h1;       // HUNK: the changes it stands above, [h0, h1) of the file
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

// A comment the agent proposes. Its mark's id is PROPOSAL_MARK + its number, apart from the
// ids of kept comments.
typedef struct RvProposal {
    u32 number;
    char *path, *text; // owned
    bool left, rewritten;
    u32 first, last; // rows from 0
} RvProposal;

#define PROPOSAL_MARK (1ull << 62)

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

// A commit of what is reviewed, as the Commits list it.
typedef struct RvCommit {
    Str sha, subject, author; // in the list arena
    i64 time;
} RvCommit;

#define LOG_MAX 300 // commits listed

// What takes a click on a page (Commits, Discussion), as last drawn.
enum {
    HIT_COMMIT, // index: of the commit
    HIT_THREAD, // index: of the comment in the store, as for the next three
    HIT_REPLY,
    HIT_RESOLVE,
    HIT_COPY,
    HIT_OPEN,     // the threads not resolved
    HIT_RESOLVED, // the resolved ones
    HIT_CHECKS,
    HIT_NOTE, // a comment on the pull request itself
};

typedef struct PageHit {
    RectF r;
    u8 what;
    u32 index;
} PageHit;

typedef struct StepPlace {
    u32 first_part, last_part;
} StepPlace;

struct Review {
    App *app;
    Array(ReviewGuideHunk) guide_hunks; // every change, as the guide was last made from
    OpenDoc *od;                        // the tab's document
    u64 serial;
    char spec[256];
    ReviewBase base;
    ReviewSides sides;
    char top[4096];
    char author[128];
    char error[300];
    u32 commits;
    // The commits of what is reviewed, the newest first, and the one shown alone: its changes
    // take the place of all of them until "Show all changes".
    RvCommit *log;
    u32 log_count;
    char commit[80], commit_subject[200];
    u64 show_thread; // the comment to go to when the files are listed again
    // The pages, drawn where the changes are: Commits and Discussion.
    f64 page_scroll;
    u32 page_sel;       // the commit or the thread the keys are on
    bool page_reveal;   // bring it into view at the next frame
    bool page_resolved; // the Discussion lists the resolved threads
    Array(PageHit) hits;
    RectF all_button; // "Show all changes"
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
    Array(RvProposal) proposals; // of the agent's thread about this review, waiting
    Array(u64) open_resolved;
    // The view.
    u8 mode;
    u8 section; // SEC_*
    u8 filter;  // FILTER_*
    bool full;  // every unchanged line is shown
    // "Revert" pressed once on a change: the second press within REVERT_ARMED_NS does it.
    u32 armed_file;
    char armed_key[33];
    u64 armed_ns;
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
    // A press on the + of the gutter: the lines it is dragged over are selected, and the
    // comment starts when the button is let go. On the older side of the split layout the
    // newer side's rows beside them are selected, as that side has no cursor.
    bool gutter_press, gutter_left;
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
    RectF tab_guide, tab_diff, regen_button;
    RectF agent_button;                 // the thread of the agent about the review
    RectF c_explain, c_ask, c_review;   // the agent's in the comment being written, last drawn
    RectF newer_button, older_button;   // the two sides compared, each changed by a click
    RectF checks_button, submit_button; // of a pull request under review
    RectF more_button;                  // its menu
    RectF sec_tab[SEC_COUNT], filter_tab[FILTER_COUNT];
    RectF full_button; // "Show unchanged lines"
    u64 marks_serial;  // moves with every mark of a change as read
    // The split layout: the older side in a view of its own at the left of the tab's view, row
    // for row, so that the two scroll as one. Rows that are not lines of a file (headers,
    // hidden lines, comments) are blank in both and drawn once, across them.
    bool split;    // asked for
    bool split_on; // in effect, as last built: the Diff, in a tab wide enough
    bool built;    // built once: a later build keeps the view where it was
    OpenDoc *l_od; // holds the older side's excerpts; kept alive by the tab's document
    Editor *l_ed;
    EditorView l_view;
    ViewHooks l_hooks;
    RectF left_area, main_area;
    EditorView wide; // the geometry of the rows drawn across both sides
    bool wrap_was;   // the tab's soft wrap, off while the sides have to line up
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

static Review *rv_of(const Tab *t) {
    return t && t->kind == TAB_TEXT && t->od && t->od->review ? t->od->review : NULL;
}

bool review_is(const Tab *t) {
    return rv_of(t) != NULL;
}

static bool match_review(App *app, Tab *t, void *user) {
    UNUSED(app), UNUSED(user);
    return rv_of(t) != NULL;
}

static Tab *review_tab(App *app) {
    return app_find_tab(app, false, match_review, NULL);
}

static Tab *tab_of(App *app, Review *rv) {
    Tab *t = review_tab(app);
    return t && t->od->review == rv ? t : NULL;
}

static Review *active_review(App *app) {
    return rv_of(app_active_tab(app));
}

// The branch checked out in the review's repository, as git last said; empty while git looks
// at another folder of the project.
static Str review_branch(const Review *rv) {
    const App *app = rv->app;
    return app->git.repo && !strcmp(rv->top, app->git.top) ? app->git.status.branch : S("");
}

const char *review_top(App *app) {
    Review *rv = rv_of(review_tab(app));
    return rv && rv->top[0] ? rv->top : NULL;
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
    rv->marks_serial++;
    if (settings(rv->app)->collapse_reviewed) {
        f->fold = on;
        f->fold_set = false;
    }
    rv->store_dirty = rv->build_due = true;
}

// A unit of the review is one change, or a file that has none (binary, renamed only).
static void unit_counts(const Review *rv, u32 *total, u32 *unreviewed) {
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

static bool file_shown(const Review *rv, const RvFile *f) {
    if (!f->hunks.len) return key_shown(rv, f->key);
    for (usize h = 0; h < f->hunks.len; h++)
        if (key_shown(rv, f->hunks.items[h].key)) return true;
    return false;
}

static bool hunks_reviewed(const Review *rv, const RvFile *f, u32 h0, u32 h1) {
    for (u32 h = h0; h < h1 && h < f->hunks.len; h++)
        if (!review_is_reviewed(&rv->store, f->hunks.items[h].key)) return false;
    return h1 > h0;
}

static void set_hunks_reviewed(Review *rv, RvFile *f, u32 h0, u32 h1, bool on) {
    for (u32 h = h0; h < h1 && h < f->hunks.len; h++)
        review_set_reviewed(&rv->store, f->hunks.items[h].key, on);
    // The file is marked once all of it is read, as when its own box is ticked.
    review_mark_path(&rv->store, f->f.path, file_reviewed(rv, f));
    rv->marks_serial++;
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

// A proposal under its last line, when the review has its file and side and the lines are
// there.
static void place_proposal(Review *rv, const RvProposal *p) {
    u32 fi = file_index(rv, str_from_cstr(p->path));
    if (fi == UINT32_MAX) return;
    OpenDoc *od = p->left ? rv->files.items[fi].before : rv->files.items[fi].after;
    if (!od) return;
    const Buffer *b = od->doc->buf;
    const Rope *rope = buf_text(b);
    if (p->last >= content_rows(b)) return;
    RvMark m = {.id = PROPOSAL_MARK + p->number,
                .file = fi,
                .od = od,
                .start = buf_anchor_at(b, rope_line_start(rope, p->first), BIAS_RIGHT),
                .end = buf_anchor_at(b, rope_line_start(rope, p->last), BIAS_LEFT)};
    array_push(&rv->marks, m);
}

static void place_comments(Review *rv) {
    array_clear(&rv->marks);
    // One commit alone: the comments are on all the changes, whose lines are not these.
    if (rv->commit[0]) return;
    for (usize i = 0; i < rv->store.comments.len; i++)
        place_comment(rv, &rv->store.comments.items[i]);
    for (usize i = 0; i < rv->proposals.len; i++) place_proposal(rv, &rv->proposals.items[i]);
}

static RvProposal *proposal_of(Review *rv, u64 id) {
    for (usize i = 0; id > PROPOSAL_MARK && i < rv->proposals.len; i++)
        if (rv->proposals.items[i].number == id - PROPOSAL_MARK) return &rv->proposals.items[i];
    return NULL;
}

static void proposals_free(Review *rv) {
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

// The comments written here that a review of the pull request would send.
static u32 review_draft_count(const Review *rv) {
    u32 n = 0;
    for (usize i = 0; i < rv->store.comments.len; i++)
        n += !rv->store.comments.items[i].host && !rv->store.comments.items[i].resolved;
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

static Review *review_by_serial(App *app, u64 serial) {
    Tab *t = review_tab(app);
    Review *rv = rv_of(t);
    return rv && rv->serial == serial ? rv : NULL;
}

static void list_apply(Review *rv, ListJob *j);
static void thread_show(Review *rv, u64 id, bool reply);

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
    j->base = j->store_base = rv->base;
    if (rv->commit[0]) {
        char one[100];
        snprintf(one, sizeof one, "%.70s^!", rv->commit);
        j->commit_view = review_base_parse(str_from_cstr(one), &j->base);
        if (!j->commit_view) j->base = rv->base;
    }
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

static void rebuild(Review *rv);
static i32 card_at(Review *rv, u32 offset);
static u32 card_caret(Review *rv, u32 card);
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
    if (!j->commit_view) rv->commits = j->commits;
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
    rv->marks_serial++;
    // The pull request this is the review of has marks and threads of its own to show.
    if (j->want_store) hosting_review_listed(app);
    if (rv->show_thread && !rv->commit[0]) {
        u64 id = rv->show_thread;
        rv->show_thread = 0;
        thread_show(rv, id, false);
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
        proto.text = str_dup(b->rv->rows_arena, wrap_next(app->win->ui_fonts, &text, width));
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
        RvProposal *pr = proposal_of(rv, ids[i]);
        if (pr) {
            // A comment the agent proposes, with what can be done with it.
            RvMark *pm = mark_of(rv, ids[i]);
            if (pm) pm->placed = true;
            Row author = row_of(ROW_THREAD, file);
            author.sub = LINE_AUTHOR;
            author.id = ids[i];
            author.text = S("Agent");
            author.right = str_fmt(rv->rows_arena, "Proposal %u%s", pr->number,
                                   pr->rewritten ? ", rewritten" : "");
            array_push(&rows, author);
            Row text = row_of(ROW_THREAD, file);
            text.sub = LINE_TEXT;
            text.id = ids[i];
            add_wrapped(b, &rows, text, str_from_cstr(pr->text), b->wrap_w);
            Row pad = row_of(ROW_THREAD, file);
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
        u32 rows = content_rows(f->before->doc->buf);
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

// The header of the changes [h0, h1) of a file, which are shown with the rows [first, end) of
// the newer side around them: "@@ -12,7 +12,9 @@", as a patch names them, and the mark of
// those changes. It also stands for the unchanged rows [a, z) hidden above it, which it
// unfolds as an expander does.
static void add_hunk_row(Builder *b, u32 file, u8 sub, u32 a, u32 z, bool blocked, u32 h0, u32 h1,
                         u32 first, u32 end) {
    const RvFile *f = &b->rv->files.items[file];
    Row r = row_of(ROW_HUNK, file);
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
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    if (s >= rv->guide.step_count || line_h <= 0) return 2;
    const ReviewStep *st = &rv->guide.steps[s];
    u32 lines = 3; // title, the counter, a blank
    Str body = st->body;
    for (u32 guard = 0; body.len && guard < 200; guard++, lines++)
        wrap_next(app->win->ui_fonts, &body, width);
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

// Whether the two sides are shown side by side: asked for, in the Diff, in a tab wide enough
// for two columns of text.
static bool split_wanted(const Review *rv) {
    return rv->split && rv->mode == MODE_DIFF && rv->view_area.w >= px(rv->app, SPLIT_MIN_PT);
}

static bool left_gap_row(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                         f32 y);
static u32 left_words(void *user, EditorView *view, u32 row_start, u32 row_end, u32 *starts,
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
    rv->l_hooks = (ViewHooks){.user = rv, .gap_row = left_gap_row, .words = left_words};
    rv->l_view.hooks = &rv->l_hooks;
}

static void rebuild(Review *rv) {
    App *app = rv->app;
    Tab *t = tab_of(app, rv);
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
    i32 was_card = t && !was_buf && rv->built ? card_at(rv, sel_head(editor_primary(t->ed))) : -1;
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
            if (!file_shown(rv, f)) continue;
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
static void go_to_card(Review *rv, u32 card) {
    Tab *t = tab_of(rv->app, rv);
    if (!t || card >= rv->cards.len) return;
    u32 header = card_offset(rv, card);
    editor_set_cursor(t->ed, card_caret(rv, card));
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

// An arrow up or down for the rows that unfold.
static void arrow(App *app, f32 cx, f32 cy, bool up, Color c) {
    Renderer *r = app->win->renderer;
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

// Where the Reviewed box of a file's header and of each of its changes starts: one place for
// both, with room for the longer of their labels before the header's menu.
static f32 check_x(App *app, RectF row) {
    f32 label = ceilf(text_width(app->win->ui_fonts, S("Mark as reviewed")));
    return row.x + row.w - px(app, 32) - px(app, UI_PAD) - label - px(app, UI_GAP) -
           px(app, UI_CHECKBOX_SIDE);
}

typedef struct HeaderLayout {
    RectF row, fold, check, menu, name;
    f32 counts_x;
} HeaderLayout;

static HeaderLayout header_layout(App *app, RectF row) {
    HeaderLayout h = {.row = row};
    f32 side = px(app, UI_CHECKBOX_SIDE), right = row.x + row.w - px(app, 12);
    h.menu = (RectF){right - px(app, 20), row.y, px(app, 20), row.h};
    h.check = (RectF){check_x(app, row), row.y + roundf((row.h - side) * 0.5f), side, side};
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
        x -= ceilf(text_width(app->win->ui_fonts, str_from_cstr(del)));
        draw_text(app->win->renderer, app->win->ui_fonts, str_from_cstr(del), x, base, g_theme.bad,
                  clip_l, right);
        x -= px(app, 6);
    }
    if (f->added || !f->removed) {
        x -= ceilf(text_width(app->win->ui_fonts, str_from_cstr(add)));
        draw_text(app->win->renderer, app->win->ui_fonts, str_from_cstr(add), x, base, g_theme.good,
                  clip_l, right);
    }
}

static Color name_color(const RvFile *f) {
    return f->f.status == 'A' ? g_theme.good : f->f.status == 'D' ? g_theme.bad : g_theme.text;
}

// "changed lines: 18 of 25 covered" for a file whose newer side is the working tree's: the
// coverage of the rows its changes added or modified. False when no report says anything.
static bool changed_coverage(Review *rv, const RvFile *f, char *out, usize cap, bool *all) {
    if (!f->live || !f->after || !f->hunks.len) return false;
    U32s rows = {0};
    for (usize i = 0; i < f->hunks.len; i++)
        for (u32 k = 0; k < f->hunks.items[i].new_count && rows.len < 100000; k++)
            array_push(&rows, f->hunks.items[i].new_start + k);
    bool any = coverage_changed_text(rv->app, f->after, rows.items, (u32)rows.len, out, cap, all);
    array_free(&rows);
    return any;
}

static void draw_file_header(Review *rv, RvFile *f, RectF row, bool sticky) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    HeaderLayout h = header_layout(app, row);
    f32 radius = px(app, UI_RADIUS_CARD);
    // The band of a card's top, rounded above.
    gfx_clip(r, &row);
    gfx_rect_styled(r, (RectF){row.x + px(app, 4), row.y, row.w - px(app, 8), row.h + radius},
                    g_theme.panel, sticky ? 0 : radius, ui_hair(app), g_theme.panel_border);
    gfx_clip(r, NULL);
    f32 base = ui_text_base(app->win->ui_fonts, row.y, row.h);
    ui_disclosure(app, h.fold.x + px(app, 12), row.y + row.h * 0.5f, px(app, 4), !f->fold,
                  g_theme.dim);
    f32 x = h.name.x;
    f32 limit = h.counts_x - px(app, 90);
    FontMetrics cm = fontset_metrics(app->win->fonts);
    f32 mono = row.y + roundf((row.h - cm.line_height) * 0.5f) + cm.baseline;
    if (f->f.from.len) {
        ArenaMark scratch = scratch_begin(NULL);
        Str from = str_fmt(scratch.arena, "%.*s → ", STR_ARG(f->f.from));
        x = draw_text(r, app->win->fonts, from, x, mono, g_theme.dim, row.x, limit);
        scratch_end(scratch);
    }
    x = ui_file_title(app, app->win->fonts, f->f.path, x, row, name_color(f), limit);
    if (file_stale(rv, f))
        x = draw_text(r, app->win->ui_fonts, S("changed since reviewed"), x + px(app, 10), base,
                      g_theme.warn, row.x, limit + px(app, 80));
    // How much of what the change added or modified the tests ran, with a report loaded.
    char covered[64];
    bool all_covered;
    if (changed_coverage(rv, f, covered, sizeof covered, &all_covered))
        draw_text(r, app->win->ui_fonts, str_from_cstr(covered), x + px(app, 10), base,
                  all_covered ? g_theme.dim : g_theme.warn, row.x, limit + px(app, 80));
    draw_counts(app, f, h.counts_x, base, h.name.x);
    bool done = file_reviewed(rv, f);
    bool partly = false;
    for (usize i = 0; !done && i < f->hunks.len; i++)
        partly |= review_is_reviewed(&rv->store, f->hunks.items[i].key);
    ui_checkbox(app, h.check, S("Reviewed"), done, partly);
    draw_text(r, app->win->ui_fonts, S("Reviewed"), h.check.x + h.check.w + px(app, 6), base,
              done ? g_theme.text : g_theme.dim, row.x, row.x + row.w);
    draw_text(r, app->win->ui_fonts, S("⋯"), h.menu.x + px(app, 4), base, g_theme.dim, row.x,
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

// The buttons of a comment's first row, from the right: Delete, Reply, Resolve; for a proposal
// of the agent's, Dismiss, Discuss, Accept.
static ThreadButtons thread_buttons(Review *rv, RectF box, f32 y, f32 h, bool proposal) {
    App *app = rv->app;
    ThreadButtons b;
    f32 x = box.x + box.w - px(app, 12);
    static const char *const k_comment[] = {"Delete", "Reply", "Resolve"};
    static const char *const k_proposal[] = {"Dismiss", "Discuss", "Accept"};
    const char *const *labels = proposal ? k_proposal : k_comment;
    RectF *slots[] = {&b.del, &b.reply, &b.resolve};
    for (int i = 0; i < 3; i++) {
        f32 w = ceilf(text_width(app->win->ui_fonts, str_from_cstr(labels[i]))) + px(app, 12);
        x -= w;
        *slots[i] = (RectF){x, y, w, h};
        x -= px(app, 4);
    }
    return b;
}

static void draw_thread_row(Review *rv, EditorView *view, Row *row, f32 y) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    f32 lh = view->line_h;
    RectF box = card_box(rv, view);
    f32 top = y - (f32)row->index * lh, height = (f32)row->count * lh - px(app, 4);
    RectF slice = {view->area.x, y, view->area.w, lh};
    gfx_clip(r, &slice);
    RvProposal *pr = proposal_of(rv, row->id);
    gfx_rect_styled(r, (RectF){box.x, top + px(app, 2), box.w, height}, g_theme.panel,
                    px(app, UI_RADIUS_CARD), ui_hair(app),
                    pr ? g_theme.accent : g_theme.panel_border);
    ReviewComment *c = review_find_comment(&rv->store, row->id);
    f32 base = ui_text_base(app->win->ui_fonts, y, lh), x = box.x + px(app, 12);
    switch (row->sub) {
    case LINE_AUTHOR:
    case LINE_REPLY_AUTHOR: {
        if (row->sub == LINE_REPLY_AUTHOR) x += px(app, 24);
        // A round mark with the first letter of the name.
        f32 d = px(app, 18);
        RectF dot = {x, y + roundf((lh - d) * 0.5f), d, d};
        gfx_rect_styled(r, dot, color_alpha(g_theme.accent, 0.35f), d * 0.5f, 0, g_theme.accent);
        Str initial = str_sub(row->text, 0, row->text.len ? 1 : 0);
        draw_text(r, app->win->ui_fonts, initial, dot.x + px(app, 5), base, g_theme.text, dot.x,
                  dot.x + d);
        f32 nx = draw_text_styled(r, app->win->ui_fonts, row->text, x + d + px(app, 8), base,
                                  g_theme.text, box.x, box.x + box.w, FONT_BOLD);
        draw_text(r, app->win->ui_fonts, row->right, nx + px(app, 8), base, g_theme.dim, box.x,
                  box.x + box.w);
        if (row->sub == LINE_AUTHOR && (c || pr)) {
            ThreadButtons b = thread_buttons(rv, box, y, lh, pr != NULL);
            Str labels[3] = {S("Delete"), S("Reply"),
                             c && c->resolved ? S("Reopen") : S("Resolve")};
            if (pr) labels[0] = S("Dismiss"), labels[1] = S("Discuss"), labels[2] = S("Accept");
            RectF rects[3] = {b.del, b.reply, b.resolve};
            for (int i = 0; i < 3; i++) {
                bool hover = rect_contains(rects[i], app->assist.mouse_x, app->assist.mouse_y);
                if (hover)
                    gfx_rect_styled(r, rects[i], g_theme.line_highlight, px(app, UI_RADIUS), 0,
                                    g_theme.line_highlight);
                draw_text(r, app->win->ui_fonts, labels[i], rects[i].x + px(app, 6), base,
                          hover ? g_theme.text : g_theme.dim, box.x, box.x + box.w);
            }
            if (c && c->resolved)
                draw_text(r, app->win->ui_fonts, S("resolved"), b.resolve.x - px(app, 70), base,
                          g_theme.good, box.x, box.x + box.w);
        }
        break;
    }
    case LINE_TEXT:
        draw_text(r, app->win->ui_fonts, row->text, x + px(app, 26), base, g_theme.text, box.x,
                  box.x + box.w - px(app, 8));
        break;
    case LINE_REPLY_TEXT:
        draw_text(r, app->win->ui_fonts, row->text, x + px(app, 50), base, g_theme.text, box.x,
                  box.x + box.w - px(app, 8));
        break;
    default:
        break;
    }
    gfx_clip(r, NULL);
}

typedef struct ComposerLayout {
    RectF box, text, save, cancel;
    // The agent's, about the lines commented, empty without an agent: Explain while nothing is
    // written, else Ask Agent (what is written is the question); Review.
    RectF agent, review;
    bool ask;
} ComposerLayout;

static ComposerLayout composer_layout(Review *rv, EditorView *view, f32 top, u32 rows) {
    App *app = rv->app;
    f32 lh = view->line_h;
    RectF card = card_box(rv, view);
    ComposerLayout c;
    c.box = (RectF){card.x, top + px(app, 2), card.w, (f32)rows * lh - px(app, 4)};
    f32 bh = lh - px(app, 4), by = c.box.y + c.box.h - bh - px(app, 4);
    f32 sw = ui_button_width(app, S("Comment"), 0), cw = ui_button_width(app, S("Cancel"), 0);
    c.save = (RectF){c.box.x + c.box.w - sw - px(app, UI_PAD), by, sw, bh};
    c.cancel = (RectF){c.save.x - cw - px(app, UI_GAP), by, cw, bh};
    c.agent = c.review = (RectF){0};
    c.ask = rv->c_buf && buf_len(rv->c_buf) > 0;
    if (app->agent && !rv->c_reply) {
        f32 rw = ui_button_width(app, S("Review"), 0);
        f32 aw = ui_button_width(app, c.ask ? S("Ask Agent") : S("Explain"), 0);
        c.review = (RectF){c.cancel.x - rw - px(app, 14), by, rw, bh};
        c.agent = (RectF){c.review.x - aw - px(app, UI_GAP), by, aw, bh};
        // Not over the hint at the left.
        if (c.agent.x < c.box.x + px(app, 140)) c.agent = c.review = (RectF){0};
    }
    c.text = (RectF){c.box.x + px(app, 8), c.box.y + px(app, 6), c.box.w - px(app, 16),
                     c.save.y - c.box.y - px(app, 10)};
    return c;
}

static void draw_composer_row(Review *rv, EditorView *view, Row *row, f32 y) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    f32 lh = view->line_h;
    ComposerLayout c = composer_layout(rv, view, y - (f32)row->index * lh, row->count);
    RectF slice = {view->area.x, y, view->area.w, lh};
    gfx_clip(r, &slice);
    bool typing = app->win->focus == FOCUS_REVIEW && rv->focus == FOCUS_COMMENT;
    gfx_rect_styled(r, c.box, g_theme.background, px(app, UI_RADIUS_CARD), ui_hair(app),
                    typing ? g_theme.accent : g_theme.panel_border);
    if (row->index + 1 == row->count) {
        f32 base = ui_text_base(app->win->ui_fonts, c.save.y, c.save.h);
        ui_button(app, c.save, S("Comment"), UI_BUTTON_PRIMARY, 0);
        ui_button(app, c.cancel, S("Cancel"), UI_BUTTON_OUTLINE, 0);
        rv->c_explain = c.ask ? (RectF){0} : c.agent;
        rv->c_ask = c.ask ? c.agent : (RectF){0};
        rv->c_review = c.review;
        const RectF agent_buttons[2] = {c.agent, c.review};
        const char *const k_agent_labels[2] = {c.ask ? "Ask Agent" : "Explain", "Review"};
        const char *const k_agent_actions[2] = {c.ask ? "review-ask" : "review-explain",
                                                "review-agent-review-selection"};
        for (int i = 0; i < 2; i++) {
            if (agent_buttons[i].w <= 0) continue;
            ui_button(app, agent_buttons[i], str_from_cstr(k_agent_labels[i]), UI_BUTTON_OUTLINE,
                      0);
            app_hint(app, agent_buttons[i], k_agent_actions[i]);
        }
        char hint[64];
        menus_keys(app, "review-comment-save", hint, sizeof hint);
        if (hint[0]) {
            char full[96];
            snprintf(full, sizeof full, "%s to save", hint);
            draw_text(r, app->win->ui_fonts, str_from_cstr(full), c.box.x + px(app, 12), base,
                      g_theme.dim, c.box.x, c.agent.w > 0 ? c.agent.x : c.cancel.x);
        }
    }
    gfx_clip(r, NULL);
}

// What the lines after a row of hidden lines are in: the first line of the function, type or
// heading around them, as git diff shows after its @@; when they are in none, or it starts on
// the very line shown, the last line hidden.
static Str expander_context(const RvFile *f, const Row *row, Arena *arena) {
    if (row->sub == 2 || !f || !f->after || row->b <= row->a) return S("");
    const Buffer *buf = f->after->doc->buf;
    const Rope *rope = buf_text(buf);
    if (row->b < rope_line_count(rope)) {
        const Outline *o = outline_of(f->after);
        u32 around[8];
        u32 n = o ? outline_enclosing(o->items, o->len, rope_line_start(rope, row->b), around,
                                      ARRAY_LEN(around))
                  : 0;
        // The innermost one that starts above the first line shown.
        for (u32 i = n; i-- > 0;) {
            const OutlineItem *it = &o->items[around[i]];
            if (it->row < row->b) return str_trim(line_text(buf, it->row, arena));
        }
    }
    return str_trim(line_text(buf, row->b - 1, arena));
}

// The faint band of a row that has no line on this side of the split layout.
static void draw_pad(EditorView *view, Renderer *r, f32 y) {
    gfx_rect(r, (RectF){view->area.x, y, view->area.w, view->line_h},
             color_alpha(g_theme.dim, 0.07f));
}

static void draw_row(Review *rv, EditorView *view, Renderer *r, FontSet *fonts, Row *row, f32 y);

static bool hook_gap_row(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                         f32 y) {
    Review *rv = user;
    Row *row = row_at(rv, offset, NULL);
    if (!row) return false;
    if (row->kind == ROW_PAD)
        draw_pad(view, r, y);
    else if (!rv->split_on) // else drawn across both sides, after them (draw_wide)
        draw_row(rv, view, r, fonts, row, y);
    return true;
}

// The row of the tab's view level with a row of the older side's: the two have as many.
static bool level_row(Review *rv, u32 left_offset, Excerpt *ex, Row **row) {
    Tab *t = tab_of(rv->app, rv);
    if (!t) return false;
    u32 drow = dmap_offset_to_point(editor_display(rv->l_ed), left_offset, BIAS_LEFT).row;
    DisplayMap *dm = editor_display(t->ed);
    if (drow >= dmap_row_count(dm)) return false;
    u32 offset = dmap_point_to_offset(dm, (DisplayPoint){drow, 0});
    *row = row_at(rv, offset, NULL);
    u32 src;
    if (!*row && !multi_to_source(rv->od->multi, offset, ex, &src)) return false;
    return true;
}

// The older side's blank rows: nothing where a row is drawn across both sides, a faint band
// beside a line only the newer side has.
static bool left_gap_row(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                         f32 y) {
    UNUSED(fonts);
    Review *rv = user;
    Excerpt ex;
    Row *row = NULL;
    if (level_row(rv, offset, &ex, &row) && !row) draw_pad(view, r, y);
    return true;
}

typedef struct HunkLayout {
    RectF check, mark, revert; // the box, the box with its label, "Revert"
    bool armed;
} HunkLayout;

// A change can be put back when its lines are the working tree's and there is an older side
// to take them from.
static bool hunk_revertable(const Review *rv, const RvFile *f) {
    return f && f->live && f->after && !f->after->missing && f->before && !rv->sides.new_rev[0];
}

static bool hunk_armed(const Review *rv, const Row *row) {
    const RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
    return f && row->h0 < f->hunks.len && rv->armed_file == row->file &&
           !memcmp(rv->armed_key, f->hunks.items[row->h0].key, 32) &&
           rv->app->now_ns - rv->armed_ns < REVERT_ARMED_NS;
}

// The right end of a change's header, under the Reviewed box of the file's.
static HunkLayout hunk_layout(Review *rv, const Row *row, RectF full) {
    App *app = rv->app;
    HunkLayout h = {0};
    f32 side = px(app, UI_CHECKBOX_SIDE), right = full.x + full.w - px(app, 32);
    h.check = (RectF){check_x(app, full), full.y + roundf((full.h - side) * 0.5f), side, side};
    h.mark = (RectF){h.check.x - px(app, 6), full.y, right - h.check.x + px(app, 6), full.h};
    const RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
    f32 revert_right = h.mark.x - px(app, 10);
    // A file with one change has one box, its own: a second one under it would say the same.
    if (f && f->hunks.len < 2) h.check = h.mark = (RectF){0};
    if (hunk_revertable(rv, f)) {
        h.armed = hunk_armed(rv, row);
        f32 w = ceilf(text_width(app->win->ui_fonts,
                                 h.armed ? S("Click again to revert") : S("Revert"))) +
                px(app, 16);
        h.revert = (RectF){revert_right - w, full.y + px(app, 2), w, full.h - px(app, 4)};
    }
    return h;
}

static Str expander_context(const RvFile *f, const Row *row, Arena *arena);

static void draw_hunk_row(Review *rv, EditorView *view, FontSet *fonts, Row *row, f32 y) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    f32 lh = view->line_h;
    RectF full = {view->area.x, y, view->area.w, lh};
    RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
    if (!f) return;
    bool hover = rect_contains(full, app->assist.mouse_x, app->assist.mouse_y);
    bool unfolds = row->b > row->a && !row->blocked;
    gfx_rect(r, full, color_alpha(g_theme.accent, hover && unfolds ? 0.10f : 0.06f));
    f32 cx = view->area.x + px(app, 18), cy = y + lh * 0.5f;
    if (unfolds) {
        if (row->sub == 1) {
            arrow(app, cx, cy - lh * 0.22f, false, g_theme.dim);
            arrow(app, cx, cy + lh * 0.22f, true, g_theme.dim);
        } else {
            arrow(app, cx, cy, true, g_theme.dim);
        }
    }
    HunkLayout h = hunk_layout(rv, row, full);
    f32 limit = (h.revert.w > 0 ? h.revert.x
                 : h.mark.w > 0 ? h.mark.x
                                : full.x + full.w) -
                px(app, 12);
    f32 base = y + fontset_metrics(fonts).baseline;
    f32 x = draw_text(r, fonts, row->text, view->text_x, base, g_theme.dim, view->text_x, limit);
    ArenaMark scratch = scratch_begin(NULL);
    Str where = expander_context(f, row, scratch.arena);
    if (where.len)
        draw_text(r, fonts, where, x + px(app, 10), base, color_alpha(g_theme.dim, 0.8f),
                  view->text_x, limit);
    scratch_end(scratch);
    f32 ui = ui_text_base(app->win->ui_fonts, y, lh);
    if (h.revert.w > 0) {
        bool over = rect_contains(h.revert, app->assist.mouse_x, app->assist.mouse_y);
        if (h.armed || over)
            gfx_rect_styled(r, h.revert,
                            h.armed ? color_alpha(g_theme.bad, 0.18f) : g_theme.line_highlight,
                            px(app, UI_RADIUS), 0, g_theme.panel_border);
        draw_text(r, app->win->ui_fonts, h.armed ? S("Click again to revert") : S("Revert"),
                  h.revert.x + px(app, 8), ui, h.armed ? g_theme.bad : g_theme.dim, h.revert.x,
                  h.revert.x + h.revert.w);
    }
    if (h.check.w <= 0) return;
    bool done = hunks_reviewed(rv, f, row->h0, row->h1);
    ui_checkbox(app, h.check, S("Mark as reviewed"), done, false);
    draw_text(r, app->win->ui_fonts, done ? S("Reviewed") : S("Mark as reviewed"),
              h.check.x + h.check.w + px(app, 6), ui, done ? g_theme.text : g_theme.dim, full.x,
              full.x + full.w);
}

static void draw_row(Review *rv, EditorView *view, Renderer *r, FontSet *fonts, Row *row, f32 y) {
    App *app = rv->app;
    f32 lh = view->line_h;
    RectF full = {view->area.x, y, view->area.w, lh};
    f32 base = ui_text_base(app->win->ui_fonts, y, lh);
    RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
    switch ((RowKind)row->kind) {
    case ROW_GAP:
    case ROW_STEP:
    case ROW_PAD:
        break;
    case ROW_FILE:
        if (f) draw_file_header(rv, f, full, false);
        break;
    case ROW_NOTE:
        draw_text(r, app->win->ui_fonts, row->text, view->text_x, base, g_theme.dim, full.x,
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
        {
            ArenaMark scratch = scratch_begin(NULL);
            Str line = expander_context(f, row, scratch.arena);
            if (line.len)
                draw_text(r, fonts, line, view->text_x, y + fontset_metrics(fonts).baseline,
                          g_theme.dim, view->text_x, full.x + full.w * 0.45f);
            scratch_end(scratch);
        }
        char label[96];
        u32 n = row->b - row->a;
        snprintf(label, sizeof label,
                 row->blocked ? (rv->mode == MODE_GUIDE ? "%u lines, with changes of another step"
                                                        : "%u lines, with changes not shown")
                              : "%u unchanged line%s",
                 n, n == 1 ? "" : "s");
        f32 lx = full.x + full.w * 0.5f;
        draw_text(r, app->win->ui_fonts, str_from_cstr(label), lx, base, g_theme.dim, full.x,
                  full.x + full.w);
        break;
    }
    case ROW_HUNK:
        draw_hunk_row(rv, view, fonts, row, y);
        break;
    case ROW_THREAD:
        draw_thread_row(rv, view, row, y);
        break;
    case ROW_RESOLVED: {
        RectF box = card_box(rv, view);
        RectF band = {box.x, y + px(app, 2), box.w, lh - px(app, 4)};
        bool hover = rect_contains(band, app->assist.mouse_x, app->assist.mouse_y);
        gfx_rect_styled(r, band, hover ? g_theme.line_highlight : g_theme.panel,
                        px(app, UI_RADIUS_CARD), ui_hair(app), g_theme.panel_border);
        f32 d = px(app, 13);
        RectF icon = {band.x + px(app, 10), y + roundf((lh - d) * 0.5f), d, d};
        gfx_rect_styled(r, icon, color_alpha(g_theme.good, 0), d * 0.5f, ui_hair(app), g_theme.dim);
        ui_icon_draw(app, UI_CHECK, icon, g_theme.dim);
        draw_text(r, app->win->ui_fonts, row->text, icon.x + d + px(app, 8), base, g_theme.dim,
                  band.x, band.x + band.w - px(app, 24));
        ui_disclosure(app, band.x + band.w - px(app, 20), y + lh * 0.5f, px(app, 4), false,
                      g_theme.dim);
        break;
    }
    case ROW_COMPOSER:
        draw_composer_row(rv, view, row, y);
        break;
    }
}

// The file a document is the older side of, or UINT32_MAX.
static u32 file_of_before(const Review *rv, const OpenDoc *od) {
    for (usize i = 0; i < rv->files.len; i++)
        if (rv->files.items[i].before == od) return (u32)i;
    return UINT32_MAX;
}

// The words that changed in a removed line of the older side, against the added line it is
// beside.
static u32 left_words(void *user, EditorView *view, u32 row_start, u32 row_end, u32 *starts,
                      u32 *ends, u32 cap) {
    UNUSED(view);
    Review *rv = user;
    if (!settings(rv->app)->word_diff || !rv->l_od) return 0;
    Excerpt ex;
    u32 src;
    if (!multi_to_source(rv->l_od->multi, row_start, &ex, &src) || ex.kind != EXCERPT_DELETED)
        return 0;
    u32 fi = file_of_before(rv, ex.owner);
    if (fi == UINT32_MAX) return 0;
    RvFile *f = &rv->files.items[fi];
    if (!f->after) return 0;
    const Rope *rope = buf_text(ex.source);
    u32 row = rope_offset_to_point(rope, src).row;
    const RvHunk *h = NULL;
    for (usize i = 0; i < f->hunks.len && !h; i++) {
        const RvHunk *x = &f->hunks.items[i];
        if (row >= x->old_start && row < x->old_start + x->old_count) h = x;
    }
    if (!h || row - h->old_start >= h->new_count) return 0;
    ArenaMark scratch = scratch_begin(NULL);
    Str mine = line_text(ex.source, row, scratch.arena);
    Str other = line_text(f->after->doc->buf, h->new_start + (row - h->old_start), scratch.arena);
    DiffSpans a = {0}, b = {0};
    u32 n = 0;
    if (diff_words(mine, other, &a, &b)) {
        u32 line_start = ex.start + (rope_line_start(rope, row) - ex.source_start);
        for (usize i = 0; i < a.len && n < cap; i++) {
            u32 s0 = MAX(line_start + a.items[i].start, row_start);
            u32 e0 = MIN(line_start + a.items[i].end, row_end);
            if (e0 > s0) starts[n] = s0, ends[n++] = e0;
        }
    }
    array_free(&a);
    array_free(&b);
    scratch_end(scratch);
    return n;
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
    f32 inset = px(app, UI_INSET);
    *out = (RectF){x, bar.y + inset, ui_button_width(app, t, 0), bar.h - 2 * inset};
    ui_button(app, *out, t, UI_BUTTON_FLAT, on ? UI_ON : 0);
    return x + out->w + px(app, UI_INSET);
}

static void totals(Review *rv, u32 *added, u32 *removed) {
    *added = *removed = 0;
    for (usize i = 0; i < rv->files.len; i++) {
        *added += rv->files.items[i].added;
        *removed += rv->files.items[i].removed;
    }
}

// What the two sides are called in the bar: the branch reviewed (the current branch for the
// working tree), what it is compared with, and what the label adds to that name, such as
// "(merge base 1a2b3c4)".
static void side_names(const Review *rv, Arena *arena, Str *newer, Str *older, Str *detail) {
    const App *app = rv->app;
    char n[200], o[200];
    review_base_sides(&rv->base, n, sizeof n, o, sizeof o);
    Str label = str_from_cstr(rv->sides.label);
    *detail = S("");
    *newer = n[0]                    ? str_dup(arena, str_from_cstr(n))
             : review_branch(rv).len ? review_branch(rv)
                                     : S("HEAD");
    char pull_branch[200];
    if (hosting_review_branch((App *)app, rv->spec, pull_branch, sizeof pull_branch))
        *newer = str_dup(arena, str_from_cstr(pull_branch));
    switch (rv->base.kind) {
    case REVIEW_HEAD:
    case REVIEW_INDEX:
        *older = label.len ? label : str_dup(arena, str_from_cstr(o));
        break;
    case REVIEW_COMMIT:
        *older = S("its parent");
        break;
    default:
        *older = str_dup(arena, str_from_cstr(o));
        if (str_starts_with(label, *older))
            *detail = str_trim(str_sub(label, older->len, label.len));
        break;
    }
}

// A side of the comparison in the bar: its name and a small triangle, in a box that lights up
// under the pointer.
static f32 chip(App *app, f32 x, RectF row, Str label, bool strong, RectF *out) {
    u32 state = UI_DROPDOWN | (strong ? UI_BOLD : 0);
    f32 inset = px(app, UI_INSET);
    *out = (RectF){x, row.y + inset, ui_button_width(app, label, state), row.h - 2 * inset};
    ui_button(app, *out, label, UI_BUTTON_OUTLINE, state);
    return x + out->w;
}

// The bar's buttons, for the shortcut hints.
static void hint_bar(Review *rv) {
    App *app = rv->app;
    app_hint(app, rv->newer_button, "review-choose-branch");
    app_hint(app, rv->older_button, "review-choose-base");
    app_hint(app, rv->sec_tab[SEC_CHANGES], "review-section-changes");
    app_hint(app, rv->sec_tab[SEC_COMMITS], "review-section-commits");
    app_hint(app, rv->sec_tab[SEC_DISCUSSION], "review-section-discussion");
    app_hint(app, rv->filter_tab[FILTER_UNREVIEWED], "review-filter-unreviewed");
    app_hint(app, rv->filter_tab[FILTER_REVIEWED], "review-filter-reviewed");
    app_hint(app, rv->filter_tab[FILTER_ALL], "review-filter-all");
    app_hint(app, rv->full_button, "review-toggle-unchanged");
    app_hint(app, rv->tab_diff, "review-diff");
    app_hint(app, rv->agent_button, "review-agent");
    app_hint(app, rv->checks_button, "hosting-checks");
    app_hint(app, rv->submit_button, "hosting-submit-review");
}

static f32 bar_row_h(App *app) {
    return fontset_metrics(app->win->ui_fonts).line_height + px(app, 14);
}

// Whether the review is a pull request's own page, opened from the list: its header names
// the pull request, where any other review names the branch and what it is compared with.
static bool pull_page(const Review *rv, HostingPull *pull) {
    HostingPull p;
    bool is = hosting_review_pull(rv->app, rv->spec, &p);
    if (pull) *pull = is ? p : (HostingPull){0};
    return is && !p.linked;
}

static u32 bar_rows(const Review *rv) {
    return 2 + (pull_page(rv, NULL) ? 1 : 0) + (rv->section == SEC_CHANGES ? 1 : 0) +
           (rv->section == SEC_CHANGES && rv->commit[0] ? 1 : 0);
}

// A tab of the bar: its label, and a count in a small pill when there is one (count < 0: none).
static f32 tab_draw(App *app, f32 x, RectF row, const char *label, i64 count, bool on, bool minor,
                    RectF *out) {
    Renderer *r = app->win->renderer;
    Str t = str_from_cstr(label);
    char num[24];
    snprintf(num, sizeof num, "%lld", (long long)count);
    Str n = str_from_cstr(num);
    f32 pad = px(app, UI_PAD), gap = px(app, UI_GAP), inset = px(app, UI_INSET);
    bool bold = on && !minor;
    f32 tw = ceilf(text_width(app->win->ui_fonts, t)) * (bold ? 1.06f : 1.0f);
    f32 nw = count >= 0 ? ui_badge_width(app, n) - px(app, UI_INSET) : 0;
    f32 w = tw + 2 * pad + (nw > 0 ? nw + gap : 0);
    *out = (RectF){x, row.y + inset, w, row.h - 2 * inset};
    // The tabs of the sections carry the accent; a choice inside a section is quieter: the
    // fill and the border of a flat button that is on.
    gfx_rect_styled(r, *out,
                    on && minor         ? g_theme.line_highlight
                    : on                ? color_alpha(g_theme.accent, 0.22f)
                    : ui_hot(app, *out) ? color_alpha(g_theme.line_highlight, 0.6f)
                                        : color_alpha(g_theme.panel, 0),
                    px(app, UI_RADIUS), on && minor ? ui_hair(app) : 0, g_theme.panel_border);
    f32 base = ui_text_base(app->win->ui_fonts, out->y, out->h);
    if (bold)
        draw_text_styled(r, app->win->ui_fonts, t, x + pad, base, g_theme.text, x, x + w,
                         FONT_BOLD);
    else
        draw_text(r, app->win->ui_fonts, t, x + pad, base, on ? g_theme.text : g_theme.dim, x,
                  x + w);
    // The count keeps its ring on the tab that is on, in the color of its text.
    if (nw > 0)
        ui_badge(app, (RectF){x + pad + tw + gap, out->y + px(app, 3), nw, out->h - px(app, 6)}, n,
                 on ? g_theme.text : g_theme.dim, false);
    return x + w + px(app, UI_INSET);
}

static f32 bar_tab(App *app, f32 x, RectF row, const char *label, i64 count, bool on, RectF *out) {
    return tab_draw(app, x, row, label, count, on, false, out);
}

// A choice inside a section: which changes are listed, which threads.
static f32 filter_tab(App *app, f32 x, RectF row, const char *label, i64 count, bool on,
                      RectF *out) {
    return tab_draw(app, x, row, label, count, on, true, out);
}

// A button at the right of a row, laid out from the right: plain (0), with a border (1), or
// the one that matters (2). Returns where the next one ends.
static f32 bar_button(App *app, f32 right, RectF row, const char *label, int style, RectF *out) {
    Str t = str_from_cstr(label);
    f32 inset = px(app, UI_INSET), w = ui_button_width(app, t, 0);
    *out = (RectF){right - w, row.y + inset, w, row.h - 2 * inset};
    ui_button(app, *out, t,
              style == 2   ? UI_BUTTON_PRIMARY
              : style == 1 ? UI_BUTTON_OUTLINE
                           : UI_BUTTON_FLAT,
              0);
    return out->x - px(app, UI_GAP);
}

// A word in a tinted box: the state of a pull request.
static f32 bar_label(App *app, f32 x, RectF row, const char *label, Color c) {
    Str t = str_from_cstr(label);
    f32 w = ui_badge_width(app, t);
    ui_badge(app, (RectF){x, row.y + px(app, 5), w, row.h - px(app, 10)}, t, c, true);
    return x + w;
}

static void draw_bar(Review *rv) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    RectF bar = rv->bar;
    gfx_rect(r, bar, g_theme.background);
    f32 rh = bar_row_h(app), left = bar.x + px(app, 14), right = bar.x + bar.w - px(app, 14);
    HostingPull pull;
    bool page = pull_page(rv, &pull);
    rv->newer_button = rv->older_button = rv->checks_button = rv->submit_button = (RectF){0};
    rv->more_button = rv->agent_button = rv->full_button = rv->tab_diff = (RectF){0};
    rv->regen_button = rv->all_button = (RectF){0};
    memset(rv->sec_tab, 0, sizeof rv->sec_tab);
    memset(rv->filter_tab, 0, sizeof rv->filter_tab);
    u32 added, removed;
    totals(rv, &added, &removed);
    char label[160];
    ArenaMark scratch = scratch_begin(NULL);

    // The first row: what is reviewed, and at the right what can be done with it.
    RectF row = {bar.x, bar.y, bar.w, rh};
    f32 base = ui_text_base(app->win->ui_fonts, row.y, row.h), end = right;
    if (pull.number) {
        end = bar_button(app, end, row, "\xe2\x8b\xaf", 0, &rv->more_button);
        u32 drafts = review_draft_count(rv);
        if (drafts)
            snprintf(label, sizeof label, "Review (%u)", drafts);
        else
            snprintf(label, sizeof label, "Review");
        end = bar_button(app, end, row, label, 2, &rv->submit_button);
    }
    if (app->agent) end = bar_button(app, end, row, "Agent", 0, &rv->agent_button);
    f32 x = left;
    ui_icon_draw(app, UI_BRANCH, (RectF){x, row.y + px(app, 6), px(app, 16), row.h - px(app, 12)},
                 page && pull.draft ? g_theme.dim
                 : page             ? g_theme.good
                                    : g_theme.accent);
    x += px(app, 24);
    if (page) {
        snprintf(label, sizeof label, "#%u ", pull.number);
        x = draw_text(r, app->win->ui_fonts, str_from_cstr(label), x, base, g_theme.dim, bar.x,
                      end);
        draw_text_styled(r, app->win->ui_fonts, str_from_cstr(pull.title), x, base, g_theme.text,
                         bar.x, end - px(app, 8), FONT_BOLD);
    } else {
        // The two sides, each a button that asks for another: the branch reviewed, then what it
        // is compared with.
        Str newer, older, detail;
        side_names(rv, scratch.arena, &newer, &older, &detail);
        x = chip(app, x - px(app, 6), row, newer, true, &rv->newer_button);
        x = draw_text(r, app->win->ui_fonts, S("since"), x + px(app, 8), base, g_theme.dim, bar.x,
                      end);
        x = chip(app, x + px(app, 8), row, older, false, &rv->older_button);
        if (detail.len)
            x = draw_text(r, app->win->ui_fonts, detail, x + px(app, 6), base, g_theme.dim, bar.x,
                          MIN(end, bar.x + bar.w * 0.7f));
        if (pull.number) {
            // The branch has a pull request: its number and what its checks say.
            snprintf(label, sizeof label, "#%u%s%s", pull.number,
                     pull.checks[0] ? " \xc2\xb7 " : "", pull.checks);
            if (x + px(app, 12) + text_width(app->win->ui_fonts, str_from_cstr(label)) < end)
                pill(app, x + px(app, 12), row, label, &rv->checks_button, false);
        }
    }

    // A pull request: its state, and who wants to merge what into what.
    if (page) {
        row.y += rh;
        base = ui_text_base(app->win->ui_fonts, row.y, row.h);
        x = bar_label(app, left, row, pull.draft ? "Draft" : "Open",
                      pull.draft ? g_theme.dim : g_theme.good);
        x = draw_text_styled(r, app->win->ui_fonts, str_from_cstr(pull.author), x + px(app, 10),
                             base, g_theme.text, bar.x, right, FONT_BOLD);
        x = draw_text(r, app->win->ui_fonts, S(" wants to merge "), x, base, g_theme.dim, bar.x,
                      right);
        f32 mono = row.y + roundf((row.h - fontset_metrics(app->win->fonts).line_height) * 0.5f) +
                   fontset_metrics(app->win->fonts).baseline;
        x = draw_text(r, app->win->fonts, str_from_cstr(pull.head), x, mono, g_theme.accent, bar.x,
                      right);
        x = draw_text(r, app->win->ui_fonts, S(" into "), x, base, g_theme.dim, bar.x, right);
        x = draw_text(r, app->win->fonts, str_from_cstr(pull.base), x, mono, g_theme.accent, bar.x,
                      right);
        snprintf(label, sizeof label, "+%u", added);
        x = draw_text(r, app->win->ui_fonts, str_from_cstr(label), x + px(app, 14), base,
                      g_theme.good, bar.x, right);
        snprintf(label, sizeof label, "\xe2\x88\x92%u", removed);
        x = draw_text(r, app->win->ui_fonts, str_from_cstr(label), x + px(app, 6), base,
                      g_theme.bad, bar.x, right);
        if (pull.checks[0] &&
            x + px(app, 14) + text_width(app->win->ui_fonts, str_from_cstr(pull.checks)) < right)
            pill(app, x + px(app, 14), row, pull.checks, &rv->checks_button, false);
    }

    // The sections.
    row.y += rh;
    x = bar.x + px(app, 10);
    u32 total, unreviewed;
    unit_counts(rv, &total, &unreviewed);
    static const u8 k_pull_order[] = {SEC_DISCUSSION, SEC_CHANGES, SEC_COMMITS};
    static const u8 k_local_order[] = {SEC_CHANGES, SEC_COMMITS, SEC_DISCUSSION};
    for (u32 i = 0; i < SEC_COUNT; i++) {
        u8 sec = page ? k_pull_order[i] : k_local_order[i];
        const char *name = sec == SEC_COMMITS      ? "Commits"
                           : sec == SEC_DISCUSSION ? "Discussion"
                           : page                  ? "Changes"
                                                   : "Review";
        i64 count = sec == SEC_COMMITS      ? (rv->commits ? (i64)rv->commits : -1)
                    : sec == SEC_DISCUSSION ? (page ? -1 : (i64)open_comments(rv))
                    : !rv->listed           ? -1
                    : page                  ? (i64)rv->files.len
                                            : (i64)unreviewed;
        if (sec == SEC_DISCUSSION && count == 0) count = -1;
        x = bar_tab(app, x, row, name, count, rv->section == sec, &rv->sec_tab[sec]);
    }

    // The Changes: which of them are shown, and how much there is.
    if (rv->section == SEC_CHANGES) {
        gfx_rect(r, (RectF){bar.x, row.y + rh - ui_hair(app), bar.w, ui_hair(app)},
                 g_theme.gutter_line);
        if (rv->commit[0]) {
            // One commit alone, and the way back.
            row.y += rh;
            gfx_rect(r, row, color_alpha(g_theme.accent, 0.10f));
            base = ui_text_base(app->win->ui_fonts, row.y, row.h);
            end = bar_button(app, right, row, "Show all changes", 1, &rv->all_button);
            snprintf(label, sizeof label, "Commit %.7s: ", rv->commit);
            x = draw_text(r, app->win->ui_fonts, str_from_cstr(label), left, base, g_theme.dim,
                          bar.x, end);
            draw_text_styled(r, app->win->ui_fonts, str_from_cstr(rv->commit_subject), x, base,
                             g_theme.text, bar.x, end - px(app, 8), FONT_BOLD);
        }
        row.y += rh;
        base = ui_text_base(app->win->ui_fonts, row.y, row.h);
        x = bar.x + px(app, 10);
        if (rv->mode == MODE_GUIDE) {
            x = bar_tab(app, x, row, "Guide", -1, true, &rv->tab_guide);
            x = bar_tab(app, x, row, "Changes", -1, false, &rv->tab_diff);
            if (!rv->call)
                x = pill(app, x + px(app, 8), row, "Regenerate", &rv->regen_button, false);
            draw_text(r, app->win->ui_fonts, str_from_cstr(rv->guide_note), x + px(app, 6), base,
                      g_theme.dim, bar.x, right);
        } else {
            rv->tab_guide = (RectF){0};
            x = filter_tab(app, x, row, "Unreviewed", rv->listed ? (i64)unreviewed : -1,
                           rv->filter == FILTER_UNREVIEWED, &rv->filter_tab[FILTER_UNREVIEWED]);
            x = filter_tab(app, x, row, "Reviewed", rv->listed ? (i64)(total - unreviewed) : -1,
                           rv->filter == FILTER_REVIEWED, &rv->filter_tab[FILTER_REVIEWED]);
            x = filter_tab(app, x, row, "All", rv->listed ? (i64)total : -1,
                           rv->filter == FILTER_ALL, &rv->filter_tab[FILTER_ALL]);
            end = bar_button(app, right, row,
                             rv->full ? "Hide unchanged lines" : "Show unchanged lines", 0,
                             &rv->full_button);
            // How much changed, when there is room for it.
            char files[48], add[24], del[24];
            snprintf(files, sizeof files, "%zu file%s", rv->files.len,
                     rv->files.len == 1 ? "" : "s");
            snprintf(add, sizeof add, "+%u", added);
            snprintf(del, sizeof del, "\xe2\x88\x92%u", removed);
            f32 w = text_width(app->win->ui_fonts, str_from_cstr(files)) +
                    text_width(app->win->ui_fonts, str_from_cstr(add)) +
                    text_width(app->win->ui_fonts, str_from_cstr(del)) + px(app, 30);
            if (rv->listed && end - w > x + px(app, 8)) {
                f32 cx = end - w;
                cx = draw_text(r, app->win->ui_fonts, str_from_cstr(files), cx, base, g_theme.dim,
                               bar.x, end);
                cx = draw_text(r, app->win->ui_fonts, str_from_cstr(add), cx + px(app, 10), base,
                               g_theme.good, bar.x, end);
                draw_text(r, app->win->ui_fonts, str_from_cstr(del), cx + px(app, 6), base,
                          g_theme.bad, bar.x, end);
            }
        }
    }
    scratch_end(scratch);
    gfx_rect(r, (RectF){bar.x, bar.y + bar.h - ui_hair(app), bar.w, ui_hair(app)},
             g_theme.gutter_line);
}

static void list_rows(Review *rv) {
    array_clear(&rv->list);
    ArenaMark scratch = scratch_begin(NULL);
    Str filter = str_trim(rope_to_str(buf_text(rv->f_buf), scratch.arena));
    Str folder = S("\x01");
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        // The list is of what the cards show.
        if (rv->mode == MODE_DIFF && !file_shown(rv, f)) continue;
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
    return fontset_metrics(app->win->ui_fonts).line_height + px(app, 8);
}

static void draw_files(Review *rv) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    RectF side = rv->side;
    gfx_rect(r, side, g_theme.background);
    f32 pad = px(app, UI_PANEL_PAD), rh = list_row_h(app);
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    f32 y = side.y + px(app, 8);
    rv->filter_rect = (RectF){side.x + pad, y, side.w - 2 * pad, um.line_height + px(app, 10)};
    bool typing = app->win->focus == FOCUS_REVIEW && rv->focus == FOCUS_FILTER;
    field_draw(app, r, app->win->ui_fonts, rv->f_ed, rv->filter_rect, typing, S("Filter files"),
               app->win->scale, app->now_ns);
    y += rv->filter_rect.h + px(app, 8);
    rv->list_rect = (RectF){side.x, y, side.w, side.y + side.h - y};
    if (rv->f_seen != buf_text_edit_count(rv->f_buf) || !rv->list.len) {
        rv->f_seen = buf_text_edit_count(rv->f_buf);
        list_rows(rv);
    }
    f64 max = MAX((f64)rv->list.len * rh - rv->list_rect.h, 0);
    bool keys = app->win->focus == FOCUS_REVIEW && rv->focus == FOCUS_LIST;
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
        f32 base = ui_text_base(app->win->ui_fonts, ry, rh);
        if (lr->file == UINT32_MAX) {
            // A folder: its icon and its path, without the last "/".
            f32 fx = side.x + pad;
            fx += file_icon_draw(app, lr->folder, true, true, fx, ry, rh, g_theme.dim) + px(app, 4);
            draw_text(r, app->win->ui_fonts, str_sub(lr->folder, 0, lr->folder.len - 1), fx, base,
                      g_theme.dim, side.x, side.x + side.w - pad);
            continue;
        }
        RvFile *f = &rv->files.items[lr->file];
        bool sel = (keys && i == rv->list_sel) || lr->file == here;
        if (sel)
            gfx_rect_styled(r, rowr,
                            keys && i == rv->list_sel ? g_theme.selection : g_theme.line_highlight,
                            px(app, UI_RADIUS), 0, g_theme.line_highlight);
        f32 x = side.x + pad + (lr->folder.len ? px(app, 14) : 0);
        // What happened to it, as git says it: Added, Modified, Deleted, Renamed.
        char letter[2] = {f->f.status ? f->f.status : 'M', 0};
        bool read = file_reviewed(rv, f);
        draw_text_styled(r, app->win->ui_fonts, str_from_cstr(letter), x, base,
                         f->f.status == 'A'   ? g_theme.good
                         : f->f.status == 'D' ? g_theme.bad
                                              : g_theme.warn,
                         side.x, side.x + side.w, FONT_BOLD);
        x += px(app, 18);
        f32 counts = side.x + side.w - pad - px(app, 22);
        // A name longer than the room ends with an ellipsis rather than being cut.
        ArenaMark fit = scratch_begin(NULL);
        Str name = text_fit(fit.arena, app->win->ui_fonts, base_name(f->f.path),
                            MAX(counts - px(app, 30) - x, 0));
        x = draw_text(r, app->win->ui_fonts, name, x, base, read ? g_theme.dim : g_theme.text,
                      side.x, counts - px(app, 30));
        scratch_end(fit);
        if (f->open) {
            char c[16];
            snprintf(c, sizeof c, "%u", f->open);
            RectF badge = {x + px(app, 6), ry + px(app, 5),
                           ceilf(text_width(app->win->ui_fonts, str_from_cstr(c))) + px(app, 10),
                           rh - px(app, 10)};
            gfx_rect_styled(r, badge, color_alpha(g_theme.accent, 0.25f), badge.h * 0.5f, 0,
                            g_theme.accent);
            draw_text(r, app->win->ui_fonts, str_from_cstr(c), badge.x + px(app, 5), base,
                      g_theme.text, badge.x, badge.x + badge.w);
        }
        // Read: a check. Partly read: a dot. A click there marks the whole file, or unmarks it.
        RectF box = {side.x + side.w - pad - px(app, UI_CHECKBOX_SIDE),
                     ry + roundf((rh - px(app, UI_CHECKBOX_SIDE)) * 0.5f),
                     px(app, UI_CHECKBOX_SIDE), px(app, UI_CHECKBOX_SIDE)};
        bool partly = false;
        for (usize h = 0; !read && h < f->hunks.len; h++)
            partly |= review_is_reviewed(&rv->store, f->hunks.items[h].key);
        if (read) {
            ui_icon_draw(app, UI_CHECK, box, g_theme.good);
        } else if (partly) {
            f32 d = px(app, 7);
            gfx_rect_styled(r,
                            (RectF){box.x + (box.w - d) * 0.5f, box.y + (box.h - d) * 0.5f, d, d},
                            g_theme.warn, d * 0.5f, 0, g_theme.warn);
        } else if (rect_contains(rowr, app->assist.mouse_x, app->assist.mouse_y)) {
            ui_checkbox(app, box, S("Viewed"), false, false);
        }
    }
    gfx_clip(r, NULL);
    scrollbar_draw(app, &rv->list, rv->list_rect, rv->list_scroll, max, 0, 0);
    gfx_rect(r, (RectF){side.x + side.w - ui_hair(app), side.y, ui_hair(app), side.h},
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
    Renderer *r = app->win->renderer;
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    StepLayout l = {.y = y};
    const ReviewStep *st = &rv->guide.steps[s];
    f32 lh = um.line_height + px(app, 4);
    // The title, larger in weight.
    Str title = st->title;
    f32 cy = y;
    for (u32 guard = 0; title.len && guard < 6; guard++) {
        Str line = wrap_next(app->win->ui_fonts, &title, w);
        if (draw)
            draw_text_styled(r, app->win->ui_fonts, line, x, cy + um.baseline, g_theme.text, x,
                             x + w, FONT_BOLD);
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
        nx = draw_text(r, app->win->ui_fonts, str_from_cstr(counter), x, cy + um.baseline,
                       g_theme.dim, x, x + w);
    else
        nx = x + ceilf(text_width(app->win->ui_fonts, str_from_cstr(counter)));
    l.check =
        (RectF){nx + px(app, 12), cy + roundf((um.line_height - px(app, UI_CHECKBOX_SIDE)) * 0.5f),
                px(app, UI_CHECKBOX_SIDE), px(app, UI_CHECKBOX_SIDE)};
    if (draw) {
        ui_checkbox(app, l.check, S("Reviewed"), done, partly);
        draw_text(r, app->win->ui_fonts, S("Reviewed"), l.check.x + l.check.w + px(app, 6),
                  cy + um.baseline, done ? g_theme.text : g_theme.dim, x, x + w);
    }
    l.check.w += px(app, 6) + ceilf(text_width(app->win->ui_fonts, S("Reviewed")));
    cy += lh + px(app, 10);
    Str body = st->body;
    for (u32 guard = 0; body.len && guard < 200; guard++) {
        Str line = wrap_next(app->win->ui_fonts, &body, w);
        if (draw)
            draw_text(r, app->win->ui_fonts, line, x, cy + um.baseline, g_theme.text, x, x + w);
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
                gfx_rect_styled(r, row, g_theme.line_highlight, px(app, UI_RADIUS), 0,
                                g_theme.line_highlight);
            f32 base = ui_text_base(app->win->ui_fonts, row.y, row.h);
            f32 fx = x +
                     file_icon_draw(app, f->f.path, false, false, x, row.y, row.h, g_theme.dim) +
                     px(app, 4);
            fx = draw_text(r, app->win->ui_fonts, base_name(f->f.path), fx, base, name_color(f), x,
                           x + w - px(app, 60));
            draw_text(r, app->win->ui_fonts, folder_of(f->f.path), fx + px(app, 8), base,
                      g_theme.dim, x, x + w - px(app, 60));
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
    Renderer *r = app->win->renderer;
    RectF side = rv->side;
    gfx_rect(r, side, g_theme.background);
    gfx_clip(r, &side);
    f32 x = side.x + px(app, 22), w = side.w - px(app, 40);
    for (u32 s = 0; s < rv->guide.step_count; s++) {
        f32 y;
        if (step_place(rv, t, s, &y, NULL)) step_text(rv, s, x, y, w, true);
    }
    if (!rv->guide.step_count) {
        FontMetrics um = fontset_metrics(app->win->ui_fonts);
        draw_text(r, app->win->ui_fonts, S("No steps yet."), x, side.y + px(app, 20) + um.baseline,
                  g_theme.dim, side.x, side.x + side.w);
    }
    gfx_clip(r, NULL);
}

// --- the guide ------------------------------------------------------------------------------

static void wake(void *user) {
    platform_wake();
}

// Every change of the review, for the guide and its key.
static void guide_hunks(Review *rv, Arena *arena) {
    array_clear(&rv->guide_hunks);
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        Str now = after_text(f, arena);
        if (!f->hunks.len) {
            ReviewGuideHunk g = {.path = f->f.path, .lines = S("(no change of text)\n")};
            memcpy(g.key, f->key, 33);
            array_push(&rv->guide_hunks, g);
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
static void guide_prepare(Review *rv, bool again) {
    App *app = rv->app;
    ArenaMark scratch = scratch_begin(NULL);
    guide_hunks(rv, scratch.arena);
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
    bool model = settings(app)->guide && config && ai_config_usable(config) && rv->guide_hunks.len;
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
    guide_hunks(rv, scratch.arena);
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

static void composer_close(Review *rv);

// A page takes the keys of a list; the changes give them back to the text.
static void set_section(Review *rv, u8 section) {
    App *app = rv->app;
    if (section >= SEC_COUNT || rv->section == section) return;
    rv->section = section;
    rv->page_sel = 0;
    rv->page_scroll = 0;
    rv->build_due = true;
    if (tab_of(app, rv) == app_active_tab(app)) {
        if (section != SEC_CHANGES) {
            if (rv->composing) composer_close(rv);
            rv->focus = FOCUS_LIST;
            app->win->focus = FOCUS_REVIEW;
        } else if (app->win->focus == FOCUS_REVIEW) {
            app->win->focus = FOCUS_EDITOR;
        }
    }
    app->dirty = true;
}

static void set_filter(Review *rv, u8 filter) {
    if (filter >= FILTER_COUNT) return;
    if (rv->mode != MODE_DIFF) set_mode(rv, MODE_DIFF);
    if (rv->filter == filter) return;
    rv->filter = filter;
    rv->built = false; // another list of changes: from its top
    rv->build_due = true;
    rv->app->dirty = true;
}

// --- comments being written ------------------------------------------------------------------

static void composer_close(Review *rv) {
    rv->composing = false;
    rv->c_reply = 0;
    rv->c_explain = rv->c_ask = rv->c_review = (RectF){0};
    if (rv->app->win->focus == FOCUS_REVIEW && rv->focus == FOCUS_COMMENT)
        rv->app->win->focus = FOCUS_EDITOR;
    rv->build_due = true;
}

static void composer_open(Review *rv, u32 file, OpenDoc *od, u32 first, u32 last, u64 reply) {
    App *app = rv->app;
    if (rv->commit[0]) {
        app_set_status(app, "comments are written on all the changes: Show all changes first");
        return;
    }
    if (!settings(app)->comments) {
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
static ReviewComment *comment_add(Review *rv, u32 file, OpenDoc *od, u32 first, u32 last, Str text,
                                  i64 now) {
    RvFile *f = &rv->files.items[file];
    ArenaMark scratch = scratch_begin(NULL);
    const Buffer *b = od->doc->buf;
    const Rope *rope = buf_text(b);
    Str all = rope_to_str(rope, scratch.arena);
    Str quote = lines_of(all, first, last - first + 1);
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
        // A thread of the service: the reply is sent there, and shown here meanwhile.
        if (c && c->host) hosting_thread_reply(app, c->host, text);
    } else if (rv->c_od && rv->c_file < rv->files.len) {
        const Buffer *b = rv->c_od->doc->buf;
        const Rope *rope = buf_text(b);
        u32 first = rope_offset_to_point(rope, buf_anchor_offset(b, rv->c_start)).row;
        u32 last = MAX(rope_offset_to_point(rope, buf_anchor_offset(b, rv->c_end)).row, first);
        comment_add(rv, rv->c_file, rv->c_od, first, last, text, now);
    }
    rv->store_dirty = true;
    count_comments(rv);
    scratch_end(scratch);
    composer_close(rv);
    app_set_status(app, "comment saved");
}

// A comment on the lines of the selection, or of the cursor.
// The lines the selection, or the cursor, is on: a file, one of its sides, and rows [first,
// last] of it. Lines of both sides go to one side: with only removed and unchanged lines, the
// older one; with added lines, the newer one, removed lines at the ends left out. False, with
// why, on a row that is not a line of a file, or across files.
static bool selected_lines(Review *rv, u32 *file, OpenDoc **od, u32 *first, u32 *last,
                           const char **why) {
    Tab *t = tab_of(rv->app, rv);
    *why = "put the cursor on a line of a file";
    if (!t) return false;
    SelRange s = editor_primary(t->ed);
    // In the split layout, a row with no line on the newer side stands beside a removed line:
    // that one is meant.
    Row *pad = rv->split_on ? row_at(rv, s.start, NULL) : NULL;
    if (pad && pad->kind == ROW_PAD) {
        u32 drow = dmap_offset_to_point(editor_display(t->ed), s.start, BIAS_LEFT).row;
        DisplayMap *ldm = editor_display(rv->l_ed);
        Excerpt ex;
        u32 src;
        if (drow < dmap_row_count(ldm) &&
            multi_to_source(rv->l_od->multi, dmap_point_to_offset(ldm, (DisplayPoint){drow, 0}),
                            &ex, &src) &&
            ex.kind == EXCERPT_DELETED) {
            u32 fi = file_of_before(rv, ex.owner);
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
static void comment_here(Review *rv) {
    u32 file, first, last;
    OpenDoc *od;
    const char *why;
    if (selected_lines(rv, &file, &od, &first, &last, &why))
        composer_open(rv, file, od, first, last, 0);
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
    u32 fi = ok_a ? file_of_before(rv, ea.owner) : UINT32_MAX;
    if (!ok_a || !ok_b || ea.source != eb.source || fi == UINT32_MAX) {
        // Rows where the older side has nothing of one file: the newer side's, as dragged.
        comment_here(rv);
        return;
    }
    const Rope *rope = buf_text(ea.source);
    composer_open(rv, fi, ea.owner, rope_offset_to_point(rope, a).row,
                  rope_offset_to_point(rope, b).row, 0);
}

// The press on a + of the gutter starts selecting whole lines from there.
static void gutter_press(Review *rv, Tab *t, f32 y, bool left) {
    eview_mouse_down(&t->view, t->view.area.x + 1, y, 1, false, false);
    rv->gutter_press = true;
    rv->gutter_left = left;
    rv->app->win->drag_tab = t;
}

void review_mouse_up(App *app, Tab *t) {
    Review *rv = rv_of(t);
    if (!rv || !rv->gutter_press) return;
    rv->gutter_press = false;
    app->dirty = true;
    if (!rv->gutter_left) {
        comment_here(rv);
        return;
    }
    SelRange s = editor_primary(t->ed);
    DisplayMap *dm = editor_display(t->ed);
    u32 r0 = dmap_offset_to_point(dm, s.start, BIAS_LEFT).row;
    u32 r1 = dmap_offset_to_point(dm, s.end > s.start ? s.end - 1 : s.end, BIAS_LEFT).row;
    comment_left_rows(rv, r0, MAX(r0, r1));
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
    rv->marks_serial++;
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

// Puts the changes [h0, h1) of a file of the working tree back as the older side has them: an
// edit of the open file like any other, undone with Undo and kept by saving.
static void revert_hunks(Review *rv, RvFile *f, u32 h0, u32 h1) {
    App *app = rv->app;
    if (!hunk_revertable(rv, f)) return;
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
        edits[n++] = (Replacement){a, z, lines_of(f->old_text, x->old_start, x->old_count)};
    }
    app_edit_doc(app, f->after, edits, n);
    free(edits);
    rv->armed_ns = 0;
    rv->build_due = true;
    app_set_status(app, "reverted in %.*s: save it to keep that, or undo", STR_ARG(f->f.path));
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
    if (c->host) hosting_thread_resolve(rv->app, c->host, c->resolved);
    if (!c->resolved) array_push(&rv->open_resolved, c->id);
    rv->store_dirty = rv->build_due = true;
    count_comments(rv);
}

static void comment_delete(Review *rv, u64 id) {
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
    EditorView *view = rows_view(rv, t);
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
    case ROW_HUNK: {
        RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
        if (!f) return true;
        HunkLayout h = hunk_layout(rv, row, full);
        if (rect_contains(h.mark, x, y)) {
            set_hunks_reviewed(rv, f, row->h0, row->h1, !hunks_reviewed(rv, f, row->h0, row->h1));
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
            expand(rv, row, how);
        }
        return true;
    }
    case ROW_RESOLVED: {
        resolved_show(rv, row);
        return true;
    }
    case ROW_THREAD: {
        if (row->sub != LINE_AUTHOR) return true;
        RectF box = card_box(rv, view);
        RvProposal *pr = proposal_of(rv, row->id);
        ThreadButtons b = thread_buttons(rv, box, row_y, lh, pr != NULL);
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

static void list_open(Review *rv, u32 index) {
    if (index >= rv->list.len) return;
    ListRow *lr = &rv->list.items[index];
    if (lr->file != UINT32_MAX) go_to_file(rv, lr->file);
}

// --- the pages: Commits and Discussion --------------------------------------------------------
//
// Drawn where the changes are, over the view, which stays as it was underneath. What takes a
// click is noted while drawing (rv->hits); the keys of a list move rv->page_sel.

// One commit's changes in place of all of them, with the marks of the review: a change read
// here is read there, as both are known by their lines.
static void commit_open(Review *rv, u32 index) {
    if (index >= rv->log_count || rv->listing) return;
    const RvCommit *c = &rv->log[index];
    snprintf(rv->commit, sizeof rv->commit, "%.*s", (int)MIN(c->sha.len, sizeof rv->commit - 1),
             c->sha.ptr);
    snprintf(rv->commit_subject, sizeof rv->commit_subject, "%.*s",
             (int)MIN(c->subject.len, sizeof rv->commit_subject - 1), c->subject.ptr);
    if (rv->composing) composer_close(rv);
    comments_sync(rv);
    rv->built = false;
    rv->mode = MODE_DIFF;
    set_section(rv, SEC_CHANGES);
    rv->build_due = true;
    list_start(rv);
}

static void commit_close(Review *rv) {
    if (!rv->commit[0]) return;
    rv->commit[0] = rv->commit_subject[0] = 0;
    rv->built = false;
    rv->build_due = true;
    if (rv->listing)
        rv->list_again = true;
    else
        list_start(rv);
}

static bool thread_listed(const Review *rv, const ReviewComment *c) {
    return c->resolved == rv->page_resolved;
}

static u32 page_items(const Review *rv) {
    if (rv->section == SEC_COMMITS) return rv->log_count;
    u32 n = 0;
    for (usize i = 0; i < rv->store.comments.len; i++)
        n += thread_listed(rv, &rv->store.comments.items[i]);
    return n;
}

// The comment the Discussion lists at a place, counted from 0; NULL past the last.
static ReviewComment *page_thread(Review *rv, u32 nth) {
    for (usize i = 0; i < rv->store.comments.len; i++) {
        ReviewComment *c = &rv->store.comments.items[i];
        if (thread_listed(rv, c) && nth-- == 0) return c;
    }
    return NULL;
}

// Shows a comment where it was made, among all the changes, and starts a reply when asked.
static void thread_show(Review *rv, u64 id, bool reply) {
    App *app = rv->app;
    ReviewComment *c = review_find_comment(&rv->store, id);
    Tab *t = tab_of(app, rv);
    if (!c || !t) return;
    if (rv->commit[0]) {
        // Its lines are not this commit's: once all the changes are back.
        rv->show_thread = id;
        commit_close(rv);
        return;
    }
    if (c->resolved && !resolved_open(rv, id)) array_push(&rv->open_resolved, id);
    rv->mode = MODE_DIFF;
    rv->filter = FILTER_ALL;
    set_section(rv, SEC_CHANGES);
    rebuild(rv);
    app->win->focus = FOCUS_EDITOR;
    for (usize p = 0; p < rv->parts.len; p++) {
        u32 first = rv->parts.items[p].row;
        if (first == UINT32_MAX) continue;
        Excerpt e = multi_excerpt(rv->od->multi, (u32)p);
        for (u32 k = 0; first < rv->rows.len && k < rv->rows.items[first].count; k++) {
            const Row *row = &rv->rows.items[first + k];
            if (row->kind != ROW_THREAD || row->id != id) continue;
            editor_set_cursor(t->ed, e.start + k);
            DisplayPoint at = dmap_offset_to_point(editor_display(t->ed), e.start + k, BIAS_LEFT);
            t->view.target_y = MAX(eview_row_y(&t->view, at.row) - 4 * t->view.line_h, 0);
            t->view.seen_revision = editor_revision(t->ed);
            if (reply) composer_open(rv, row->file, NULL, 0, 0, id);
            app->dirty = true;
            return;
        }
    }
    app_set_status(app, "the lines of this comment are not among the changes any more");
}

// A comment as text for somewhere else: where it is, the lines, what was said.
static Str thread_text(const ReviewComment *c, Arena *arena) {
    Str s = str_fmt(arena, "%.*s:%u\n", STR_ARG(c->path), c->last + 1);
    Str quote = c->quote;
    while (quote.len) {
        usize nl = str_find_char(quote, '\n');
        s = str_fmt(arena, "%.*s> %.*s\n", STR_ARG(s), (int)(nl == STR_NPOS ? quote.len : nl),
                    quote.ptr);
        quote = nl == STR_NPOS ? S("") : str_sub(quote, nl + 1, quote.len);
    }
    s = str_fmt(arena, "%.*s\n%.*s\n", STR_ARG(s), STR_ARG(c->text));
    for (u32 k = 0; k < c->reply_count; k++)
        s = str_fmt(arena, "%.*s\n%.*s: %.*s\n", STR_ARG(s), STR_ARG(c->replies[k].author),
                    STR_ARG(c->replies[k].text));
    return s;
}

static void page_hit(Review *rv, PageHit h) {
    App *app = rv->app;
    ReviewComment *c =
        h.what >= HIT_THREAD && h.what <= HIT_COPY && h.index < rv->store.comments.len
            ? &rv->store.comments.items[h.index]
            : NULL;
    switch (h.what) {
    case HIT_COMMIT:
        commit_open(rv, h.index);
        break;
    case HIT_THREAD:
        if (c) thread_show(rv, c->id, false);
        break;
    case HIT_REPLY:
        if (c) thread_show(rv, c->id, true);
        break;
    case HIT_RESOLVE:
        if (c) comment_resolve(rv, c);
        break;
    case HIT_COPY:
        if (c) {
            ArenaMark scratch = scratch_begin(NULL);
            bool copied = clipboard_set(thread_text(c, scratch.arena));
            scratch_end(scratch);
            if (!c->resolved) comment_resolve(rv, c);
            app_set_status(app, copied ? "comment copied and resolved" : "comment resolved");
        }
        break;
    case HIT_OPEN:
    case HIT_RESOLVED:
        rv->page_resolved = h.what == HIT_RESOLVED;
        rv->page_sel = 0;
        rv->page_scroll = 0;
        break;
    case HIT_CHECKS:
        app_run_action(app, "hosting-checks");
        break;
    case HIT_NOTE:
        app_run_action(app, "hosting-comment");
        break;
    default:
        break;
    }
    app->dirty = true;
}

static bool page_mouse_down(Review *rv, f32 x, f32 y) {
    rv->focus = FOCUS_LIST;
    rv->app->win->focus = FOCUS_REVIEW;
    // The buttons of a card were noted after the card.
    for (usize i = rv->hits.len; i-- > 0;) {
        PageHit h = rv->hits.items[i];
        if (!rect_contains(h.r, x, y)) continue;
        page_hit(rv, h);
        break;
    }
    return true;
}

static void page_note(Review *rv, RectF r, u8 what, u32 index) {
    PageHit h = {r, what, index};
    array_push(&rv->hits, h);
}

static f32 code_base(App *app, f32 y, f32 h) {
    FontMetrics m = fontset_metrics(app->win->fonts);
    return y + roundf((h - m.line_height) * 0.5f) + m.baseline;
}

// A word that takes a click, laid out from the right. Returns where the next one ends.
static f32 page_button(Review *rv, f32 right, f32 y, f32 h, const char *label, u8 what, u32 index) {
    App *app = rv->app;
    Str t = str_from_cstr(label);
    f32 w = ui_button_width(app, t, 0);
    RectF b = {right - w, y + px(app, 1), w, h - px(app, 2)};
    ui_button(app, b, t, UI_BUTTON_FLAT, 0);
    page_note(rv, b, what, index);
    return b.x - px(app, UI_INSET);
}

static f32 page_line_h(App *app) {
    return fontset_metrics(app->win->ui_fonts).line_height + px(app, 6);
}

// A text in lines no wider than `w`, from `y` down; returns the height it takes. Only
// measured when `draw` is false.
static f32 page_text(App *app, Str text, f32 x, f32 y, f32 w, Color c, bool draw) {
    f32 lh = page_line_h(app), h = 0;
    u32 lines = 0;
    while (text.len && lines++ < 400) {
        Str line = wrap_next(app->win->ui_fonts, &text, w);
        if (draw)
            draw_text(app->win->renderer, app->win->ui_fonts, line, x,
                      ui_text_base(app->win->ui_fonts, y + h, lh), c, x, x + w);
        h += lh;
    }
    return h;
}

// One comment of the Discussion with its replies, in a box `w` wide at `y`. Returns its height.
static f32 thread_card(Review *rv, u32 index, f32 x, f32 y, f32 w, bool draw, bool draft) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    const ReviewComment *c = &rv->store.comments.items[index];
    f32 lh = page_line_h(app), pad = px(app, UI_CARD_PAD), cy = y + px(app, 8);
    ArenaMark scratch = scratch_begin(NULL);
    if (draw) {
        f32 right = x + w - pad + px(app, 6);
        if (!c->resolved)
            right = page_button(rv, right, cy, lh, "Copy and resolve", HIT_COPY, index);
        right = page_button(rv, right, cy, lh, c->resolved ? "Unresolve" : "Resolve", HIT_RESOLVE,
                            index);
        right = page_button(rv, right, cy, lh, "Reply", HIT_REPLY, index);
        Str place = str_fmt(scratch.arena, "%.*s:%u%s", STR_ARG(c->path), c->last + 1,
                            c->old_side ? " (old)" : "");
        draw_text(r, app->win->fonts, place, x + pad, code_base(app, cy, lh), g_theme.accent, x,
                  right - px(app, 8));
    }
    cy += lh;
    // The lines it is on, as they were: the first few.
    Str quote = c->quote;
    f32 quote_top = cy;
    for (u32 k = 0; k < 3 && quote.len; k++) {
        usize nl = str_find_char(quote, '\n');
        Str line = str_sub(quote, 0, nl == STR_NPOS ? quote.len : nl);
        quote = nl == STR_NPOS ? S("") : str_sub(quote, nl + 1, quote.len);
        if (draw)
            draw_text(r, app->win->fonts, line, x + pad + px(app, 10), code_base(app, cy, lh),
                      g_theme.dim, x, x + w - pad);
        cy += lh;
    }
    if (draw && cy > quote_top)
        gfx_rect(r,
                 (RectF){x + pad, quote_top + px(app, 2), MAX(2, px(app, 2)),
                         cy - quote_top - px(app, 4)},
                 g_theme.panel_border);
    for (u32 k = 0; k <= c->reply_count; k++) {
        Str author = k ? c->replies[k - 1].author : c->author;
        Str text = k ? c->replies[k - 1].text : c->text;
        i64 when = k ? c->replies[k - 1].time : c->time;
        f32 in = k ? px(app, 24) : 0;
        if (draw) {
            f32 base = ui_text_base(app->win->ui_fonts, cy, lh);
            f32 nx = draw_text_styled(r, app->win->ui_fonts, author, x + pad + in, base,
                                      g_theme.text, x, x + w - pad, FONT_BOLD);
            char since[32] = "";
            if (when > 0) ago(when, since, sizeof since);
            nx = draw_text(r, app->win->ui_fonts, str_from_cstr(since), nx + px(app, 8), base,
                           g_theme.dim, x, x + w - pad);
            if (!k && draft)
                draw_text(r, app->win->ui_fonts, S("Draft"), nx + px(app, 10), base,
                          g_theme.diagnostic_warning, x, x + w - pad);
        }
        cy += lh;
        cy += page_text(app, text, x + pad + in, cy, w - 2 * pad - in, g_theme.text, draw);
    }
    scratch_end(scratch);
    return cy + px(app, 8) - y;
}

static void draw_page(Review *rv, bool focused) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    RectF area = rv->view_area;
    array_clear(&rv->hits);
    gfx_rect(r, area, g_theme.background);
    gfx_clip(r, &area);
    f32 lh = page_line_h(app), line = ui_hair(app);
    f32 w = MIN(area.w - px(app, 48), px(app, 900)), x = area.x + px(app, 24);
    f32 y = area.y + px(app, 14) - (f32)floor(rv->page_scroll);
    HostingPull pull;
    bool page = pull_page(rv, &pull);
    RectF sel_box = {0};
    ArenaMark scratch = scratch_begin(NULL);
    if (rv->error[0] || !rv->listed) {
        draw_text(r, app->win->ui_fonts,
                  rv->error[0] ? str_from_cstr(rv->error) : S("Listing\xe2\x80\xa6"), x,
                  ui_text_base(app->win->ui_fonts, y, lh), g_theme.dim, x, x + w);
        y += lh;
    } else if (rv->section == SEC_COMMITS) {
        if (!rv->log_count) {
            draw_text(r, app->win->ui_fonts, S("No commits."), x,
                      ui_text_base(app->win->ui_fonts, y, lh), g_theme.dim, x, x + w);
            y += lh;
        }
        f32 sha_w = ceilf(text_width(app->win->fonts, S("0000000"))) + px(app, 16);
        for (u32 i = 0; i < rv->log_count; i++) {
            const RvCommit *c = &rv->log[i];
            RectF row = {x, y, w, lh + px(app, 6)};
            bool sel = rv->page_sel == i;
            bool hover = rect_contains(row, app->assist.mouse_x, app->assist.mouse_y) &&
                         rect_contains(area, app->assist.mouse_x, app->assist.mouse_y);
            if ((sel && focused) || hover)
                gfx_rect_styled(r, row,
                                sel && focused ? color_alpha(g_theme.accent, 0.18f)
                                               : color_alpha(g_theme.line_highlight, 0.6f),
                                px(app, UI_RADIUS), 0, g_theme.panel_border);
            if (sel) sel_box = row;
            page_note(rv, row, HIT_COMMIT, i);
            char since[32] = "";
            if (c->time > 0) ago(c->time, since, sizeof since);
            Str who = str_fmt(scratch.arena, "%.*s%s%s", STR_ARG(c->author),
                              since[0] ? " \xc2\xb7 " : "", since);
            f32 ww = ceilf(text_width(app->win->ui_fonts, who)), end = x + w - px(app, 10);
            draw_text(r, app->win->fonts, str_sub(c->sha, 0, MIN(c->sha.len, 7)), x + px(app, 10),
                      code_base(app, row.y, row.h), g_theme.accent, x, x + w);
            draw_text(r, app->win->ui_fonts, c->subject, x + px(app, 10) + sha_w,
                      ui_text_base(app->win->ui_fonts, row.y, row.h), g_theme.text, x,
                      end - ww - px(app, 12));
            draw_text(r, app->win->ui_fonts, who, end - ww,
                      ui_text_base(app->win->ui_fonts, row.y, row.h), g_theme.dim, x, end);
            y += row.h;
        }
    } else {
        if (page) {
            // What the pull request says it is.
            Str body = hosting_review_body(app, rv->spec);
            if (!str_trim(body).len) body = S("No description provided.");
            f32 inner = w - px(app, 24);
            f32 h = lh + page_text(app, body, x, y, inner, g_theme.text, false) + px(app, 16);
            gfx_rect_styled(r, (RectF){x, y, w, h}, g_theme.panel, px(app, UI_RADIUS_CARD), line,
                            g_theme.panel_border);
            f32 base = ui_text_base(app->win->ui_fonts, y + px(app, 8), lh);
            f32 nx = draw_text_styled(r, app->win->ui_fonts, str_from_cstr(pull.author),
                                      x + px(app, 12), base, g_theme.text, x, x + w, FONT_BOLD);
            draw_text(r, app->win->ui_fonts, S("opened this pull request"), nx + px(app, 6), base,
                      g_theme.dim, x, x + w - px(app, 12));
            page_text(app, body, x + px(app, 12), y + px(app, 8) + lh, inner, g_theme.text, true);
            y += h + px(app, 12);
            // Its conversation: what was said of the whole of it.
            Str who, said;
            i64 when;
            for (u32 k = 0; hosting_review_note(app, rv->spec, k, &who, &said, &when); k++) {
                h = lh + page_text(app, said, x, y, inner, g_theme.text, false) + px(app, 16);
                gfx_rect_styled(r, (RectF){x, y, w, h}, g_theme.panel, px(app, UI_RADIUS_CARD),
                                line, g_theme.panel_border);
                base = ui_text_base(app->win->ui_fonts, y + px(app, 8), lh);
                nx = draw_text_styled(r, app->win->ui_fonts, who, x + px(app, 12), base,
                                      g_theme.text, x, x + w, FONT_BOLD);
                char since[32] = "";
                if (when > 0) ago(when, since, sizeof since);
                nx = draw_text(r, app->win->ui_fonts, S("commented"), nx + px(app, 6), base,
                               g_theme.dim, x, x + w - px(app, 12));
                draw_text(r, app->win->ui_fonts, str_from_cstr(since), nx + px(app, 8), base,
                          g_theme.dim, x, x + w - px(app, 12));
                page_text(app, said, x + px(app, 12), y + px(app, 8) + lh, inner, g_theme.text,
                          true);
                y += h + px(app, 12);
            }
        }
        // Which threads: those to answer, or those done with.
        u32 open = open_comments(rv), all = (u32)rv->store.comments.len;
        RectF tabs = {x, y, w, bar_row_h(app)}, tab;
        f32 tx = filter_tab(app, x, tabs, "Open", open, !rv->page_resolved, &tab);
        page_note(rv, tab, HIT_OPEN, 0);
        filter_tab(app, tx, tabs, "Resolved", all - open, rv->page_resolved, &tab);
        page_note(rv, tab, HIT_RESOLVED, 0);
        y += tabs.h + px(app, 8);
        u32 nth = 0;
        for (usize i = 0; i < rv->store.comments.len; i++) {
            const ReviewComment *c = &rv->store.comments.items[i];
            if (!thread_listed(rv, c)) continue;
            bool draft = pull.number && !c->host && !c->resolved;
            f32 h = thread_card(rv, (u32)i, x, y, w, false, draft);
            RectF box = {x, y, w, h};
            bool sel = rv->page_sel == nth;
            if (y + h >= area.y && y <= area.y + area.h) {
                gfx_rect_styled(r, box, g_theme.panel, px(app, UI_RADIUS_CARD), line,
                                sel && focused ? g_theme.accent : g_theme.panel_border);
                page_note(rv, box, HIT_THREAD, (u32)i);
                thread_card(rv, (u32)i, x, y, w, true, draft);
            }
            if (sel) sel_box = box;
            y += h + px(app, 10);
            nth++;
        }
        if (!nth) {
            draw_text(r, app->win->ui_fonts,
                      rv->page_resolved ? S("No resolved threads.")
                      : all             ? S("No open threads.")
                                        : S("No comments yet. Comment on a line of the changes "
                                            "with the + beside it."),
                      x, ui_text_base(app->win->ui_fonts, y, lh), g_theme.dim, x, x + w);
            y += lh;
        }
        if (page) {
            // Where the pull request stands.
            y += px(app, 6);
            u32 drafts = review_draft_count(rv);
            f32 h = lh * (drafts ? 2 : 1) + px(app, 16);
            gfx_rect_styled(r, (RectF){x, y, w, h}, g_theme.panel, px(app, UI_RADIUS_CARD), line,
                            g_theme.panel_border);
            f32 cy = y + px(app, 8), base = ui_text_base(app->win->ui_fonts, cy, lh);
            f32 nx = draw_text_styled(r, app->win->ui_fonts, S("Checks"), x + px(app, 12), base,
                                      g_theme.text, x, x + w, FONT_BOLD);
            draw_text(r, app->win->ui_fonts,
                      pull.checks[0] ? str_from_cstr(pull.checks) : S("none reported yet"),
                      nx + px(app, 10), base, g_theme.dim, x, x + w - px(app, 120));
            f32 bx = page_button(rv, x + w - px(app, 8), cy, lh, "Show checks", HIT_CHECKS, 0);
            page_button(rv, bx, cy, lh, "Comment", HIT_NOTE, 0);
            if (drafts) {
                Str note = str_fmt(scratch.arena,
                                   "%u draft comment%s: sent with the review (Review, above).",
                                   drafts, drafts == 1 ? "" : "s");
                draw_text(r, app->win->ui_fonts, note, x + px(app, 12),
                          ui_text_base(app->win->ui_fonts, cy + lh, lh), g_theme.dim, x,
                          x + w - px(app, 12));
            }
            y += h;
        }
    }
    scratch_end(scratch);
    gfx_clip(r, NULL);
    f64 height = (f64)(y - area.y) + floor(rv->page_scroll) + px(app, 24);
    f64 max = MAX(height - area.h, 0);
    // The commit or thread the keys moved to comes into view.
    if (rv->page_reveal && sel_box.h > 0) {
        if (sel_box.y < area.y) rv->page_scroll -= area.y - sel_box.y + px(app, 8);
        if (sel_box.y + sel_box.h > area.y + area.h)
            rv->page_scroll += sel_box.y + sel_box.h - (area.y + area.h) + px(app, 8);
        app->dirty = true;
    }
    rv->page_reveal = false;
    if (rv->page_scroll > max || rv->page_scroll < 0) {
        rv->page_scroll = CLAMP(rv->page_scroll, 0, max);
        app->dirty = true;
    }
    scrollbar_draw(app, &rv->hits, area, rv->page_scroll, max, 0, 0);
}

// A click on the older side of the split layout. Its rows are level with the tab's view's, so
// a row drawn across both sides is clicked as there; the + of a line's gutter comments on it,
// a removed line as it was, an unchanged one as it is now. Anywhere else the cursor of the
// tab's view goes to the row beside the click: the older side has none of its own.
static bool left_mouse_down(Review *rv, Tab *t, f32 x, f32 y) {
    App *app = rv->app;
    EditorView *left = &rv->l_view;
    bool in_gap;
    u32 drow = eview_row_at(left, (f64)(y - left->area.y) + left->scroll_y, &in_gap);
    DisplayMap *dm = editor_display(t->ed);
    if (in_gap || drow >= dmap_row_count(dm)) return true;
    u32 offset = dmap_point_to_offset(dm, (DisplayPoint){drow, 0});
    f32 row_y = left->area.y + (f32)(eview_row_y(left, drow) - floor(left->scroll_y));
    Row *row = row_at(rv, offset, NULL);
    if (row && row->kind != ROW_PAD) return click_row(rv, t, row, offset, x, y, row_y);
    if (app->win->focus == FOCUS_REVIEW && rv->focus != FOCUS_COMMENT)
        app->win->focus = FOCUS_EDITOR;
    editor_set_cursor(t->ed, offset);
    if (x >= left->area.x + px(app, 24) || !settings(app)->comments) return true;
    Excerpt ex;
    u32 src;
    u32 left_offset = dmap_point_to_offset(editor_display(rv->l_ed), (DisplayPoint){drow, 0});
    if (!multi_to_source(rv->l_od->multi, left_offset, &ex, &src) || ex.kind == EXCERPT_SPACE)
        return true;
    gutter_press(rv, t, y, true);
    return true;
}

bool review_mouse_down(App *app, Tab *t, const Event *ev) {
    Review *rv = rv_of(t);
    if (!rv) return false;
    f32 x = ev->x, y = ev->y;
    app->dirty = true;
    if (rect_contains(rv->bar, x, y)) {
        for (u8 i = 0; i < SEC_COUNT; i++)
            if (rect_contains(rv->sec_tab[i], x, y)) set_section(rv, i);
        for (u8 i = 0; i < FILTER_COUNT; i++)
            if (rect_contains(rv->filter_tab[i], x, y)) set_filter(rv, i);
        if (rect_contains(rv->tab_diff, x, y))
            set_mode(rv, MODE_DIFF);
        else if (rect_contains(rv->all_button, x, y))
            commit_close(rv);
        else if (rect_contains(rv->full_button, x, y))
            act_review(app, REVIEW_TOGGLE_UNCHANGED, 0);
        else if (rect_contains(rv->more_button, x, y))
            app_run_action(app, "hosting-pull-menu");
        else if (rect_contains(rv->agent_button, x, y))
            app_run_action(app, "review-agent");
        else if (rect_contains(rv->checks_button, x, y))
            app_run_action(app, "hosting-checks");
        else if (rect_contains(rv->submit_button, x, y))
            app_run_action(app, "hosting-submit-review");
        else if (rect_contains(rv->regen_button, x, y))
            act_review(app, REVIEW_REGENERATE_GUIDE, 0);
        else if (rect_contains(rv->newer_button, x, y))
            act_review(app, REVIEW_CHOOSE_NEWER, 0);
        else if (rect_contains(rv->older_button, x, y))
            act_review(app, REVIEW_CHOOSE_OLDER, 0);
        return true;
    }
    if (rv->section != SEC_CHANGES) return page_mouse_down(rv, x, y);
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
            app->win->focus = FOCUS_REVIEW;
            return true;
        }
        if (rect_contains(rv->list_rect, x, y)) {
            f32 rh = list_row_h(app);
            u32 i = (u32)(((f64)(y - rv->list_rect.y) + rv->list_scroll) / rh);
            if (i >= rv->list.len) return true;
            rv->list_sel = i;
            rv->focus = FOCUS_LIST;
            app->win->focus = FOCUS_REVIEW;
            ListRow *lr = &rv->list.items[i];
            f32 pad = px(app, UI_CARD_PAD);
            if (lr->file != UINT32_MAX && x > rv->side.x + rv->side.w - pad - px(app, 18))
                toggle_reviewed(rv, lr->file);
            else
                list_open(rv, i);
        }
        return true;
    }
    if (rv->split_on && rect_contains(rv->left_area, x, y) && !rect_contains(rv->sticky, x, y))
        return left_mouse_down(rv, t, x, y);
    if (!rect_contains(t->view.area, x, y) && !rect_contains(rv->sticky, x, y)) return false;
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
    if (app->win->focus == FOCUS_REVIEW && rv->focus != FOCUS_COMMENT)
        app->win->focus = FOCUS_EDITOR;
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
    // The + in the gutter of a line starts a comment on it, and on the lines it is dragged over.
    if (x < t->view.area.x + px(app, 24) && settings(app)->comments) {
        Excerpt ex;
        u32 src;
        if (multi_to_source(rv->od->multi, offset, &ex, &src) && ex.kind != EXCERPT_SPACE) {
            gutter_press(rv, t, y, false);
            return true;
        }
    }
    if (app->win->focus == FOCUS_REVIEW) app->win->focus = FOCUS_EDITOR;
    return false;
}

bool review_scroll(App *app, Tab *t, const Event *ev) {
    Review *rv = rv_of(t);
    if (rv && rv->section != SEC_CHANGES) {
        rv->page_scroll += ev->scroll_y;
        app->dirty = true;
        return true;
    }
    if (rv && rv->split_on && rect_contains(rv->left_area, ev->x, ev->y)) {
        // The two sides go up and down as one; each goes sideways on its own.
        eview_scroll_by(&t->view, 0, ev->scroll_y, false);
        eview_scroll_by(&rv->l_view, ev->scroll_x, 0, false);
        app->dirty = true;
        return true;
    }
    if (!rv || rv->mode != MODE_DIFF || !rv->show_files || !rect_contains(rv->side, ev->x, ev->y))
        return false;
    rv->list_scroll += ev->scroll_y;
    app->dirty = true;
    return true;
}

bool review_type(App *app, Str text) {
    Review *rv = active_review(app);
    if (!rv || app->win->focus != FOCUS_EDITOR || text.len != 1) return false;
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
    f32 bar_h = (f32)bar_rows(rv) * bar_row_h(app);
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
    i32 card = card_at(rv, offset);
    if (card < 0) return;
    u32 header = card_offset(rv, (u32)card);
    if (offset <= header) return;
    // Not over the next card's own header.
    u32 fi = card_file(rv, (u32)card);
    if (fi >= rv->files.len || rv->files.items[fi].fold) return;
    const EditorView *across = rows_view(rv, t);
    RectF row = {across->area.x, view->area.y, across->area.w, view->line_h};
    if ((usize)card + 1 < rv->cards.len) {
        f32 next = offset_y(t, card_offset(rv, (u32)card + 1));
        if (next < row.y + row.h * 2) return;
    }
    gfx_rect(app->win->renderer, row, g_theme.background);
    draw_file_header(rv, &rv->files.items[fi], row, true);
    rv->sticky = row;
    rv->sticky_file = fi;
}

static void draw_composer(Review *rv, Tab *t) {
    App *app = rv->app;
    if (!rv->composing || rv->c_part == UINT32_MAX || rv->c_part >= rv->parts.len) return;
    Excerpt ex = multi_excerpt(rv->od->multi, rv->c_part);
    f32 top = offset_y(t, ex.start);
    ComposerLayout c = composer_layout(rv, rows_view(rv, t), top, rv->c_rows);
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
    if (!settings(app)->comments || !rect_contains(view->area, mx, my) || mx > view->text_x) return;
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
        Row *row = row_at(rv, dmap_point_to_offset(dm, (DisplayPoint){drow, 0}), NULL);
        if (!row || row->kind == ROW_PAD) continue;
        gfx_rect(r, (RectF){rv->view_area.x, y, rv->view_area.w, view->line_h}, g_theme.background);
        draw_row(rv, &rv->wide, r, app->win->fonts, row, y);
    }
}

void review_draw(App *app, Tab *t, bool focused) {
    Review *rv = rv_of(t);
    if (!rv) return;
    Renderer *r = app->win->renderer;
    if (rv->build_due) {
        rebuild(rv);
        // The view lays itself out for the new text.
        eview_update(&t->view, 0, fontset_metrics(app->win->fonts), rv->view_area, app->win->scale,
                     app->now_ns);
    }
    draw_bar(rv);
    hint_bar(rv);
    if (rv->section != SEC_CHANGES) {
        draw_page(rv, focused && app->win->focus == FOCUS_REVIEW);
        return;
    }
    if (rv->side.w > 0) {
        if (rv->mode == MODE_GUIDE)
            draw_guide_side(rv, t);
        else
            draw_files(rv);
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
    rv->show_files = settings(app)->file_list;
    rv->split = settings(app)->split;
    rv->hooks = (ViewHooks){.user = rv, .gap_row = hook_gap_row, .words = hook_words};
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
    list_start(rv);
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
        u32 fi = file_index(rv, str_from_cstr(rv->jump));
        if (fi != UINT32_MAX) go_to_file(rv, fi);
        rv->jump[0] = 0;
    }
    app->win->focus = FOCUS_EDITOR;
}

static void open_spec(App *app, Str spec, Str jump) {
    open_spec_in(app, spec, jump, app->git.repo ? app->git.top : "");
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

enum { ASK_BASE, ASK_NEWER, ASK_OLDER };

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
    Review *rv = rv_of(review_tab(app));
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
    Review *rv = rv_of(review_tab(app));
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

static void ask_start(App *app, u8 what) {
    AskJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->arena = arena_new(0);
    j->what = what;
    // One side of the open review: from its own repository.
    Review *rv = what == ASK_BASE ? NULL : rv_of(review_tab(app));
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
            open_default(app, spec);
            return;
        }
        open_spec(app, str_from_cstr(spec), jump);
        return;
    }
    ask_start(app, ASK_BASE);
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
    array_free(&rv->guide_hunks);
    array_free(&rv->docs);
    array_free(&rv->marks);
    proposals_free(rv);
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

// --- for application tests --------------------------------------------------------------------

bool review_query(App *app, Str name, Str arg, Arena *arena, Str *out, Str *error) {
    UNUSED(arg);
    Review *rv = rv_of(review_tab(app));
    if (!rv) {
        *error = S("no review is open");
        return false;
    }
    Str newer, older, detail;
    side_names(rv, arena, &newer, &older, &detail);
    if (str_eq(name, S("review.spec"))) {
        *out = str_dup(arena, str_from_cstr(rv->spec));
    } else if (str_eq(name, S("review.branch"))) {
        *out = str_dup(arena, newer);
    } else if (str_eq(name, S("review.base"))) {
        *out = str_dup(arena, older);
    } else if (str_eq(name, S("review.against"))) {
        // The whole of what follows the arrow: "main (merge base 1a2b3c4)".
        *out = str_dup(arena, str_from_cstr(rv->sides.label));
    } else if (str_eq(name, S("review.editable"))) {
        *out = rv->listed && !rv->sides.new_rev[0] ? S("true") : S("false");
    } else if (str_eq(name, S("review.files"))) {
        // The files in order, each with its status letter and counts: "M a.txt +1 -1".
        *out = S("");
        for (usize i = 0; i < rv->files.len; i++) {
            const RvFile *f = &rv->files.items[i];
            *out = str_fmt(arena, "%.*s%s%c %.*s +%u -%u", STR_ARG(*out), i ? ", " : "",
                           f->f.status, STR_ARG(f->f.path), f->added, f->removed);
        }
    } else if (str_eq(name, S("review.coverage"))) {
        // What each file's header says of its changed lines: "a.c: changed lines: 1 of 2 covered".
        *out = S("");
        for (usize i = 0; i < rv->files.len; i++) {
            const RvFile *f = &rv->files.items[i];
            char text[64];
            bool all;
            if (!changed_coverage(rv, f, text, sizeof text, &all)) continue;
            *out = str_fmt(arena, "%.*s%s%.*s: %s", STR_ARG(*out), out->len ? "; " : "",
                           STR_ARG(f->f.path), text);
        }
    } else if (str_eq(name, S("review.hidden"))) {
        // Each row of hidden lines as the view has them now: how many, and what the row says
        // the lines after it are in. "13: int main(void) {; 1: "
        *out = S("");
        bool any = false;
        for (usize i = 0; i < rv->rows.len; i++) {
            const Row *row = &rv->rows.items[i];
            // The header of a change stands for the lines hidden above it.
            if (row->kind != ROW_EXPAND && !(row->kind == ROW_HUNK && row->b > row->a)) continue;
            const RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
            *out = str_fmt(arena, "%.*s%s%u: %.*s", STR_ARG(*out), any ? "; " : "", row->b - row->a,
                           STR_ARG(expander_context(f, row, arena)));
            any = true;
        }
    } else if (str_eq(name, S("review.layout"))) {
        // What is shown, then what was asked for when that differs: "unified (split asked)".
        *out = rv->split_on ? S("split") : rv->split ? S("unified (split asked)") : S("unified");
    } else if (str_eq(name, S("review.rows"))) {
        // The display rows of the newer side, and of the older side in the split layout: the
        // same number when the two are level.
        Tab *t = tab_of(app, rv);
        u32 n = t ? dmap_row_count(editor_display(t->ed)) : 0;
        *out = rv->split_on ? str_fmt(arena, "%u | %u", dmap_row_count(editor_display(rv->l_ed)), n)
                            : str_fmt(arena, "%u", n);
    } else if (str_eq(name, S("review.row"))) {
        // Display row N, from 1: the text of the newer side, or in the split layout
        // "older | newer". A row that is not a line of a file is empty; one with no line on
        // a side says "~".
        Tab *t = tab_of(app, rv);
        u32 n = 0;
        for (usize i = 0; i < arg.len && arg.ptr[i] >= '0' && arg.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(arg.ptr[i] - '0');
        if (!t || n < 1 || n > dmap_row_count(editor_display(t->ed))) {
            *error = S("there is no such row");
            return false;
        }
        Str side[2] = {S(""), S("")};
        for (u32 k = 0; k < 2; k++) {
            if (k == 0 && !rv->split_on) continue;
            Editor *ed = k == 0 ? rv->l_ed : t->ed;
            MultiBuffer *m = k == 0 ? rv->l_od->multi : rv->od->multi;
            DisplayMap *dm = editor_display(ed);
            if (n > dmap_row_count(dm)) continue;
            u32 offset = dmap_point_to_offset(dm, (DisplayPoint){n - 1, 0});
            Excerpt ex;
            u32 src;
            if (!multi_to_source(m, offset, &ex, &src) || ex.kind == EXCERPT_SPACE) {
                Row *row = k == 1 ? row_at(rv, offset, NULL) : NULL;
                Excerpt other;
                bool pad = k == 1 ? row && row->kind == ROW_PAD
                                  : level_row(rv, offset, &other, &row) && !row;
                side[k] = pad ? S("~") : S("");
                continue;
            }
            const Rope *rope = buf_text(ex.source);
            side[k] = line_text(ex.source, rope_offset_to_point(rope, src).row, arena);
        }
        *out = rv->split_on ? str_fmt(arena, "%.*s | %.*s", STR_ARG(side[0]), STR_ARG(side[1]))
                            : side[1];
    } else if (str_eq(name, S("review.file"))) {
        // The path of the file the cursor is in, empty off every file.
        Tab *t = tab_of(app, rv);
        i32 card = t ? card_at(rv, sel_head(editor_primary(t->ed))) : -1;
        u32 fi = card >= 0 ? card_file(rv, (u32)card) : UINT32_MAX;
        *out = fi < rv->files.len ? str_dup(arena, rv->files.items[fi].f.path) : S("");
    } else if (str_eq(name, S("review.reviewed"))) {
        *out = str_fmt(arena, "%u / %zu", files_reviewed(rv), rv->files.len);
    } else if (str_eq(name, S("review.mode"))) {
        *out = rv->mode == MODE_GUIDE ? S("guide") : S("diff");
    } else if (str_eq(name, S("review.commits"))) {
        *out = str_fmt(arena, "%u", rv->commits);
    } else if (str_eq(name, S("review.comments"))) {
        *out = str_fmt(arena, "%u", open_comments(rv));
    } else if (str_eq(name, S("review.proposals"))) {
        // The agent's proposals waiting under their lines: "a.c:3 (old) N", one per line.
        Str list = S("");
        for (usize i = 0; i < rv->proposals.len; i++) {
            const RvProposal *p = &rv->proposals.items[i];
            list = str_fmt(arena, "%.*s%s%s:%u%s %u", STR_ARG(list), i ? "\n" : "", p->path,
                           p->last + 1, p->left ? " (old)" : "", p->number);
        }
        *out = list;
    } else if (str_eq(name, S("review.threads"))) {
        *out = str_fmt(arena, "%zu", rv->store.comments.len);
    } else if (str_eq(name, S("review.thread"))) {
        // "path:LINE author: text | author: reply", then what it is: resolved, of the service.
        u64 n = 0;
        for (usize i = 0; i < arg.len && i < 9; i++)
            n = arg.ptr[i] >= '0' && arg.ptr[i] <= '9' ? n * 10 + (u64)(arg.ptr[i] - '0') : 0;
        if (!n || n > rv->store.comments.len) {
            *error = S("review.thread takes the number of a thread, from 1");
            return false;
        }
        const ReviewComment *c = &rv->store.comments.items[n - 1];
        Str s = str_fmt(arena, "%.*s:%u%s %.*s: %.*s", STR_ARG(c->path), c->last + 1,
                        c->old_side ? " (old)" : "", STR_ARG(c->author), STR_ARG(c->text));
        for (u32 k = 0; k < c->reply_count; k++)
            s = str_fmt(arena, "%.*s | %.*s: %.*s", STR_ARG(s), STR_ARG(c->replies[k].author),
                        STR_ARG(c->replies[k].text));
        *out = str_fmt(arena, "%.*s%s%s", STR_ARG(s), c->resolved ? " [resolved]" : "",
                       c->host ? " [service]" : "");
    } else if (str_eq(name, S("review.section"))) {
        static const char *const k_names[] = {"changes", "commits", "discussion"};
        *out = str_from_cstr(k_names[rv->section]);
    } else if (str_eq(name, S("review.filter"))) {
        static const char *const k_names[] = {"unreviewed", "reviewed", "all"};
        *out = str_from_cstr(k_names[rv->filter]);
    } else if (str_eq(name, S("review.changes"))) {
        // The changes not read yet, of all of them: "2 / 5".
        u32 total, unreviewed;
        unit_counts(rv, &total, &unreviewed);
        *out = str_fmt(arena, "%u / %u", unreviewed, total);
    } else if (str_eq(name, S("review.hunks"))) {
        // The header of each change shown, in order: "@@ -1,3 +1,4 @@", then "[reviewed]".
        *out = S("");
        bool any = false;
        for (usize i = 0; i < rv->rows.len; i++) {
            const Row *row = &rv->rows.items[i];
            const RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
            if (row->kind != ROW_HUNK || !f) continue;
            *out =
                str_fmt(arena, "%.*s%s%.*s%s", STR_ARG(*out), any ? "; " : "", STR_ARG(row->text),
                        hunks_reviewed(rv, f, row->h0, row->h1) ? " [reviewed]" : "");
            any = true;
        }
    } else if (str_eq(name, S("review.unchanged"))) {
        *out = rv->full ? S("shown") : S("hidden");
    } else if (str_eq(name, S("review.log"))) {
        // The subjects of the commits listed, the newest first.
        *out = S("");
        for (u32 i = 0; i < rv->log_count; i++)
            *out = str_fmt(arena, "%.*s%s%.*s", STR_ARG(*out), i ? " | " : "",
                           STR_ARG(rv->log[i].subject));
    } else if (str_eq(name, S("review.commit"))) {
        // The subject of the commit shown alone, empty with all the changes.
        *out = str_dup(arena, str_from_cstr(rv->commit[0] ? rv->commit_subject : ""));
    } else if (str_eq(name, S("review.discussion"))) {
        // What the Discussion lists, "open" or "resolved", then each thread: "path:LINE text".
        *out = rv->page_resolved ? S("resolved") : S("open");
        for (usize i = 0; i < rv->store.comments.len; i++) {
            const ReviewComment *c = &rv->store.comments.items[i];
            if (!thread_listed(rv, c)) continue;
            *out = str_fmt(arena, "%.*s | %.*s:%u %.*s", STR_ARG(*out), STR_ARG(c->path),
                           c->last + 1, STR_ARG(c->text));
        }
    } else if (str_eq(name, S("review.conversation"))) {
        // The comments on the pull request itself: "author: text", the oldest first.
        *out = S("");
        Str who, said;
        i64 when;
        for (u32 k = 0; hosting_review_note(app, rv->spec, k, &who, &said, &when); k++)
            *out = str_fmt(arena, "%.*s%s%.*s: %.*s", STR_ARG(*out), k ? " | " : "", STR_ARG(who),
                           STR_ARG(said));
    } else if (str_eq(name, S("review.selected"))) {
        // The commit or thread of a page the keys are on, from 1; 0 on the changes.
        *out = str_fmt(arena, "%u", rv->section == SEC_CHANGES ? 0 : rv->page_sel + 1);
    } else if (str_eq(name, S("review.state"))) {
        *out = rv->listing || !rv->listed ? S("listing") : rv->error[0] ? S("error") : S("ready");
    } else {
        *error = str_fmt(arena, "unknown query \"%.*s\"", STR_ARG(name));
        return false;
    }
    return true;
}

bool review_target(App *app, Str name, RectF *out) {
    Review *rv = rv_of(review_tab(app));
    if (!rv) return false;
    static const struct {
        const char *name;
        usize offset;
    } k_parts[] = {
        {"branch", offsetof(Review, newer_button)},
        {"base", offsetof(Review, older_button)},
        {"guide", offsetof(Review, tab_guide)},
        {"diff", offsetof(Review, tab_diff)},
        {"tab-changes", offsetof(Review, sec_tab[SEC_CHANGES])},
        {"tab-commits", offsetof(Review, sec_tab[SEC_COMMITS])},
        {"tab-discussion", offsetof(Review, sec_tab[SEC_DISCUSSION])},
        {"filter-unreviewed", offsetof(Review, filter_tab[FILTER_UNREVIEWED])},
        {"filter-reviewed", offsetof(Review, filter_tab[FILTER_REVIEWED])},
        {"filter-all", offsetof(Review, filter_tab[FILTER_ALL])},
        {"unchanged", offsetof(Review, full_button)},
        {"all-changes", offsetof(Review, all_button)},
        {"more", offsetof(Review, more_button)},
        {"agent", offsetof(Review, agent_button)},
        {"comment-explain", offsetof(Review, c_explain)},
        {"comment-ask", offsetof(Review, c_ask)},
        {"comment-review", offsetof(Review, c_review)},
        {"checks", offsetof(Review, checks_button)},
        {"submit", offsetof(Review, submit_button)},
        {"older-side", offsetof(Review, left_area)},
        {"newer-side", offsetof(Review, main_area)},
    };
    // "plus:N", "older-plus:N": the + of the gutter on display row N, from 1, of the newer
    // side or of the split layout's older side.
    bool older = str_starts_with(name, S("older-plus:"));
    if (older || str_starts_with(name, S("plus:"))) {
        Tab *t = review_tab(app);
        EditorView *view = older ? &rv->l_view : &t->view;
        u32 n = 0;
        for (usize i = str_find_char(name, ':') + 1; i < name.len; i++) {
            if (name.ptr[i] < '0' || name.ptr[i] > '9') return false;
            n = n * 10 + (u32)(name.ptr[i] - '0');
        }
        if ((older && !rv->split_on) || n < 1 || n > dmap_row_count(editor_display(t->ed)))
            return false;
        f32 y = view->area.y + (f32)(eview_row_y(view, n - 1) - floor(view->scroll_y));
        f32 d = MIN(view->line_h - px(app, 2), px(app, 18));
        *out = (RectF){view->area.x + px(app, 3), y + roundf((view->line_h - d) * 0.5f), d, d};
        return y >= view->area.y && y + view->line_h <= view->area.y + view->area.h;
    }
    // Of a page: "commit:N" a commit of the Commits; of the Discussion "thread:N" a thread
    // listed and "thread-reply:N", "thread-resolve:N", "thread-copy:N" its buttons, N from 1;
    // "threads-open", "threads-resolved" and "page-checks".
    static const struct {
        const char *name;
        u8 what;
        bool counted;
    } k_hits[] = {
        {"commit:", HIT_COMMIT, true},
        {"thread:", HIT_THREAD, true},
        {"thread-reply:", HIT_REPLY, true},
        {"thread-resolve:", HIT_RESOLVE, true},
        {"thread-copy:", HIT_COPY, true},
        {"threads-open", HIT_OPEN, false},
        {"threads-resolved", HIT_RESOLVED, false},
        {"page-checks", HIT_CHECKS, false},
        {"page-comment", HIT_NOTE, false},
    };
    for (usize k = 0; k < ARRAY_LEN(k_hits); k++) {
        Str prefix = str_from_cstr(k_hits[k].name);
        if (k_hits[k].counted ? !str_starts_with(name, prefix) : !str_eq(name, prefix)) continue;
        if (rv->section == SEC_CHANGES) return false;
        u32 n = 0;
        for (usize i = prefix.len; i < name.len && i < prefix.len + 6; i++) {
            if (name.ptr[i] < '0' || name.ptr[i] > '9') return false;
            n = n * 10 + (u32)(name.ptr[i] - '0');
        }
        if (k_hits[k].counted && !n) return false;
        // The buttons of the Nth thread are those noted with its place in the store.
        u32 index = n ? n - 1 : 0;
        if (k_hits[k].counted && k_hits[k].what != HIT_COMMIT) {
            ReviewComment *c = page_thread(rv, n - 1);
            if (!c) return false;
            index = (u32)(c - rv->store.comments.items);
        }
        for (usize i = rv->hits.len; i-- > 0;) {
            const PageHit *h = &rv->hits.items[i];
            if (h->what != k_hits[k].what || h->index != index) continue;
            *out = h->r;
            // A card is clicked where it has no button: its upper left.
            if (h->what == HIT_THREAD) *out = (RectF){h->r.x, h->r.y, px(app, 40), px(app, 24)};
            return rect_contains(rv->view_area, out->x + out->w * 0.5f, out->y + out->h * 0.5f);
        }
        return false;
    }
    // "hunk:N", "hunk-revert:N": the mark and the Revert of the Nth change shown, from 1.
    bool revert = str_starts_with(name, S("hunk-revert:"));
    if (revert || str_starts_with(name, S("hunk:"))) {
        Tab *t = review_tab(app);
        EditorView *view = &t->view;
        u32 n = 0, seen = 0;
        for (usize i = str_find_char(name, ':') + 1; i < name.len; i++) {
            if (name.ptr[i] < '0' || name.ptr[i] > '9') return false;
            n = n * 10 + (u32)(name.ptr[i] - '0');
        }
        if (rv->section != SEC_CHANGES) return false;
        for (usize p = 0; n && p < rv->parts.len; p++) {
            u32 first = rv->parts.items[p].row;
            if (first == UINT32_MAX) continue;
            Excerpt e = multi_excerpt(rv->od->multi, (u32)p);
            for (u32 k = 0; first < rv->rows.len && k < rv->rows.items[first].count; k++) {
                const Row *row = &rv->rows.items[first + k];
                if (row->kind != ROW_HUNK || ++seen != n) continue;
                DisplayPoint at =
                    dmap_offset_to_point(editor_display(t->ed), e.start + k, BIAS_LEFT);
                f32 y = view->area.y + (f32)(eview_row_y(view, at.row) - floor(view->scroll_y));
                EditorView *across = rv->split_on ? &rv->wide : view;
                HunkLayout h =
                    hunk_layout(rv, row, (RectF){across->area.x, y, across->area.w, view->line_h});
                *out = revert ? h.revert : h.check;
                return out->w > 0 && y >= view->area.y &&
                       y + view->line_h <= view->area.y + view->area.h;
            }
        }
        return false;
    }
    // "proposal-accept:N", "proposal-discuss:N", "proposal-dismiss:N": a button of proposal N
    // under its lines.
    static const char *const k_verbs[] = {
        "proposal-accept:", "proposal-discuss:", "proposal-dismiss:"};
    for (int v = 0; v < 3; v++) {
        Str prefix = str_from_cstr(k_verbs[v]);
        if (!str_starts_with(name, prefix)) continue;
        u64 n = 0;
        for (usize i = prefix.len; i < name.len && i < prefix.len + 9; i++) {
            if (name.ptr[i] < '0' || name.ptr[i] > '9') return false;
            n = n * 10 + (u64)(name.ptr[i] - '0');
        }
        Tab *t = review_tab(app);
        EditorView *view = &t->view;
        for (usize p = 0; n && p < rv->parts.len; p++) {
            u32 r = rv->parts.items[p].row;
            const Row *row = r < rv->rows.len ? &rv->rows.items[r] : NULL;
            if (!row || row->kind != ROW_THREAD || row->sub != LINE_AUTHOR ||
                row->id != PROPOSAL_MARK + n)
                continue;
            Excerpt e = multi_excerpt(rv->od->multi, (u32)p);
            DisplayPoint at = dmap_offset_to_point(editor_display(t->ed), e.start, BIAS_LEFT);
            f32 y = view->area.y + (f32)(eview_row_y(view, at.row) - floor(view->scroll_y));
            ThreadButtons b = thread_buttons(rv, card_box(rv, view), y, view->line_h, true);
            *out = v == 0 ? b.resolve : v == 1 ? b.reply : b.del;
            return y >= view->area.y && y + view->line_h <= view->area.y + view->area.h;
        }
        return false;
    }
    for (usize i = 0; i < ARRAY_LEN(k_parts); i++) {
        if (!str_eq(name, str_from_cstr(k_parts[i].name))) continue;
        *out = *(const RectF *)(const void *)((const char *)rv + k_parts[i].offset);
        return out->w > 0;
    }
    return false;
}

// --- previews -------------------------------------------------------------------------------
//
// A Markdown file, a picture or a PDF of the review is shown as it is on the side the cursor is
// on (the newer one, or the older one for a deleted file or a removed line). The working tree's
// file is opened where it is; a revision is copied under the data folder, in a folder named by
// its content, so that the viewer reads a file of the same name.

static bool is_markdown_path(Str path) {
    return str_ends_with(path, S(".md")) || str_ends_with(path, S(".markdown")) ||
           str_ends_with(path, S(".mdx"));
}

static bool previewable(Str path, Arena *arena) {
    return is_markdown_path(path) || str_ends_with(path, S(".svg")) || pcb_is_board_file(path) ||
           preview_is_image(str_cstr(arena, path));
}

// Shows a file of the disk as a picture: an SVG or a circuit board is drawn rather than
// shown as text.
static void preview_path(App *app, const char *path) {
    Tab *t = app_open_path(app, path);
    if (t && t->kind == TAB_TEXT && preview_is_drawn(t->od)) {
        t->kind = TAB_IMAGE;
        t->zoom = 0; // fit
        t->pan_x = t->pan_y = 0;
    }
    app->win->focus = FOCUS_EDITOR;
}

typedef struct PreviewJob {
    App *app;
    u64 serial;
    Arena *arena;
    char top[4096];
    ReviewSides sides;
    bool old_side;
    Str path, data_dir;
    Str written; // the copy, empty when the revision could not be read or written
} PreviewJob;

static void preview_posted(void *arg) {
    PreviewJob *j = arg;
    if (review_by_serial(j->app, j->serial)) {
        if (j->written.len)
            preview_path(j->app, str_cstr(j->arena, j->written));
        else
            app_set_status(j->app, "%.*s cannot be read from git", STR_ARG(j->path));
    }
    arena_free(j->arena);
    free(j);
}

static void preview_work(void *arg) {
    PreviewJob *j = arg;
    Str data;
    if (review_read_side(j->arena, j->top, &j->sides, j->old_side, j->path, &data)) {
        char key[33];
        review_hunk_key(j->path, data, S(""), key);
        Str dir = str_fmt(j->arena, "%.*s/review-preview/%.16s", STR_ARG(j->data_dir), key);
        Str file = str_fmt(j->arena, "%.*s/%.*s", STR_ARG(dir), STR_ARG(base_name(j->path)));
        char *d =
            str_cstr(j->arena, str_fmt(j->arena, "%.*s/review-preview", STR_ARG(j->data_dir)));
        if (os_make_dir(d) && os_make_dir(str_cstr(j->arena, dir)) &&
            os_write_file(str_cstr(j->arena, file), data))
            j->written = file;
    }
    pool_post_main(j->app->pool, preview_posted, j);
}

static void preview_file(Review *rv, u32 fi, bool old_side) {
    App *app = rv->app;
    RvFile *f = &rv->files.items[fi];
    ArenaMark scratch = scratch_begin(NULL);
    Str path = old_side && f->f.from.len ? f->f.from : f->f.path;
    if (!previewable(path, scratch.arena)) {
        app_set_status(app, "only Markdown files, pictures, SVG and PDF files have a preview");
        scratch_end(scratch);
        return;
    }
    // A deleted file has only its older side, an added one only its newer.
    if (f->f.status == 'D') old_side = true;
    if (f->f.status == 'A') old_side = false;
    if (is_markdown_path(path) && (old_side ? f->before : f->after)) {
        // The side's document, as the review has it (the working tree's own when it is live),
        // rendered in a tab of its own.
        Tab *t = app_show_doc(app, old_side ? f->before : f->after);
        t->kind = TAB_MARKDOWN;
    } else if (!old_side && f->live) {
        preview_path(app, str_cstr(scratch.arena,
                                   str_fmt(scratch.arena, "%s/%.*s", rv->top, STR_ARG(path))));
    } else {
        PreviewJob *j = calloc(1, sizeof *j);
        ASSERT(j);
        j->app = app;
        j->serial = rv->serial;
        j->arena = arena_new(0);
        snprintf(j->top, sizeof j->top, "%s", rv->top);
        j->sides = rv->sides;
        j->old_side = old_side;
        j->path = str_dup(j->arena, path);
        j->data_dir = str_dup(j->arena, config_data_dir(scratch.arena));
        pool_submit_named(app->pool, "Review", preview_work, j);
    }
    scratch_end(scratch);
}

// --- for the hosting service (hosting.c) ----------------------------------------------------

const char *review_spec(App *app) {
    Review *rv = rv_of(review_tab(app));
    return rv && rv->listed && !rv->listing ? rv->spec : NULL;
}

u64 review_marks_serial(App *app) {
    Review *rv = rv_of(review_tab(app));
    return rv ? rv->marks_serial : 0;
}

u32 review_file_count(App *app) {
    Review *rv = rv_of(review_tab(app));
    // One commit alone says nothing of the files of the whole change.
    return rv && !rv->commit[0] ? (u32)rv->files.len : 0;
}

Str review_file_state(App *app, u32 index, bool *reviewed) {
    Review *rv = rv_of(review_tab(app));
    if (!rv || index >= rv->files.len) return S("");
    *reviewed = file_reviewed(rv, &rv->files.items[index]);
    return rv->files.items[index].f.path;
}

void review_mark_path_reviewed(App *app, Str path, bool on) {
    Review *rv = rv_of(review_tab(app));
    u32 fi = rv && !rv->commit[0] ? file_index(rv, path) : UINT32_MAX;
    if (fi == UINT32_MAX || file_reviewed(rv, &rv->files.items[fi]) == on) return;
    set_file_reviewed(rv, &rv->files.items[fi], on);
}

u32 review_set_host_threads(App *app, const ReviewComment *threads, u32 count) {
    Review *rv = rv_of(review_tab(app));
    if (!rv) return 0;
    // The lines of the comments written here as they are now, before all are placed again.
    comments_sync(rv);
    if (rv->composing && rv->c_reply) {
        ReviewComment *c = review_find_comment(&rv->store, rv->c_reply);
        if (c && c->host) composer_close(rv);
    }
    review_remove_host_comments(&rv->store);
    u32 shown = 0;
    for (u32 i = 0; i < count; i++) {
        ReviewComment c = threads[i];
        u32 fi = file_index(rv, c.path);
        if (fi == UINT32_MAX) continue;
        const RvFile *f = &rv->files.items[fi];
        if (!(c.old_side ? f->before : f->after)) continue;
        c.object = str_from_cstr(c.old_side ? rv->sides.old_rev : rv->sides.new_rev);
        review_add_comment(&rv->store, &c);
        shown++;
    }
    place_comments(rv);
    count_comments(rv);
    rv->build_due = true;
    app->dirty = true;
    return shown;
}

u32 review_drafts(App *app, Arena *arena, ReviewComment **out) {
    Review *rv = rv_of(review_tab(app));
    if (!rv) return 0;
    comments_sync(rv);
    ReviewComment *list = arena_alloc_n(arena, ReviewComment, rv->store.comments.len + 1);
    u32 n = 0;
    for (usize i = 0; i < rv->store.comments.len; i++) {
        const ReviewComment *c = &rv->store.comments.items[i];
        if (c->host || c->resolved) continue;
        list[n] = *c;
        list[n].path = str_dup(arena, c->path);
        list[n].text = str_dup(arena, c->text);
        list[n].replies = NULL;
        list[n++].reply_count = 0;
    }
    *out = list;
    return n;
}

void review_drafts_sent(App *app, const u64 *ids, u32 count) {
    Review *rv = rv_of(review_tab(app));
    if (!rv) return;
    for (u32 i = 0; i < count; i++) {
        ReviewComment *c = review_find_comment(&rv->store, ids[i]);
        if (c && !c->host) comment_delete(rv, ids[i]);
    }
}

// --- actions --------------------------------------------------------------------------------

// Whether a part of the view shows lines of a change: added or removed lines, or in the split
// layout the blank rows beside lines only the older side has.
static bool part_changed(Review *rv, u32 p) {
    Excerpt ex = multi_excerpt(rv->od->multi, p);
    if (ex.kind == EXCERPT_ADDED || ex.kind == EXCERPT_DELETED) return true;
    return p < rv->parts.len && rv->parts.items[p].hunk >= 0;
}

bool review_enabled(App *app, const char *action) {
    Review *rv = active_review(app);
    if ((!strncmp(action, "review-open", 11) && strcmp(action, "review-open-file") != 0) ||
        !strcmp(action, "review-compare"))
        return app->git.repo;
    if (!strcmp(action, "review-choose-branch") || !strcmp(action, "review-choose-base"))
        return rv_of(review_tab(app)) != NULL;
    if (!rv) return false;
    if (!strcmp(action, "review-regenerate-guide")) return rv->mode == MODE_GUIDE && !rv->call;
    if (!strcmp(action, "review-send-comments") || !strcmp(action, "review-export-comments"))
        return rv->store.comments.len > 0;
    if (!strcmp(action, "review-preview-file")) {
        u32 fi = current_file(rv);
        ArenaMark scratch = scratch_begin(NULL);
        bool ok = fi != UINT32_MAX && previewable(rv->files.items[fi].f.path, scratch.arena);
        scratch_end(scratch);
        return ok;
    }
    if (!strcmp(action, "review-stage-file") || !strcmp(action, "review-revert-file"))
        return !rv->sides.new_rev[0] && current_file(rv) != UINT32_MAX;
    return true;
}

static void comments_text(Review *rv, bool unresolved, ByteBuf *out) {
    comments_sync(rv);
    char title[300];
    snprintf(title, sizeof title, "%s against %s",
             rv->sides.new_rev[0] ? rv->spec
                                  : (review_branch(rv).len ? "the working tree" : "HEAD"),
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
        // The current branch against the default one, with what is not committed; the two
        // sides in the bar then change either.
        open_default(app, "merge-base");
        return;
    }
    if (what == REVIEW_CHOOSE_NEWER || what == REVIEW_CHOOSE_OLDER) {
        if (!rv_of(review_tab(app))) {
            app_set_status(app, "open a review first (Git > Compare Branches)");
            return;
        }
        app_reveal_tab(app, review_tab(app));
        ask_start(app, what == REVIEW_CHOOSE_NEWER ? ASK_NEWER : ASK_OLDER);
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
        if (app->win->focus == FOCUS_REVIEW && rv->focus == FOCUS_LIST) {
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
            if (!part_changed(rv, (u32)p)) continue;
            // The start of a run of changed lines, not its middle.
            if (p > 0 && step > 0 && part_changed(rv, (u32)p - 1) && p - 1 != here) continue;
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
        } else if (!c->host) {
            comment_delete(rv, c->id);
            app_set_status(app, "comment deleted");
        } else {
            comment_delete(rv, c->id);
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
        set_section(rv, SEC_CHANGES);
        set_mode(rv, MODE_GUIDE);
        break;
    case REVIEW_SECTION:
        set_section(rv, (u8)b);
        break;
    case REVIEW_FILTER:
        set_section(rv, SEC_CHANGES);
        set_filter(rv, (u8)b);
        break;
    case REVIEW_TOGGLE_UNCHANGED:
        rv->full = !rv->full;
        rv->build_due = true;
        break;
    case REVIEW_TOGGLE_HUNK: {
        // The change the cursor is in, or the first one below a header it is on.
        Tab *tab = tab_of(app, rv);
        u32 offset = tab ? sel_head(editor_primary(tab->ed)) : 0;
        i32 part = tab ? multi_excerpt_at(rv->od->multi, offset) : -1;
        for (i32 p = part; p >= 0 && (usize)p < rv->parts.len; p--) {
            u32 ri = rv->parts.items[p].row;
            Row *row = ri < rv->rows.len ? &rv->rows.items[ri] : NULL;
            if (row && row->kind == ROW_FILE) break;
            if (!row || row->kind != ROW_HUNK || row->file >= rv->files.len) continue;
            RvFile *f = &rv->files.items[row->file];
            set_hunks_reviewed(rv, f, row->h0, row->h1, !hunks_reviewed(rv, f, row->h0, row->h1));
            break;
        }
        break;
    }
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
    case REVIEW_LAYOUT_UNIFIED:
    case REVIEW_LAYOUT_SPLIT:
    case REVIEW_TOGGLE_LAYOUT:
        rv->split = what == REVIEW_TOGGLE_LAYOUT ? !rv->split : what == REVIEW_LAYOUT_SPLIT;
        if (rv->split && rv->mode != MODE_DIFF) set_mode(rv, MODE_DIFF);
        rv->build_due = true;
        if (rv->split && rv->view_area.w > 0 && rv->view_area.w < px(app, SPLIT_MIN_PT))
            app_set_status(app, "review: the tab is too narrow for two sides; widen it");
        break;
    case REVIEW_TOGGLE_FILES:
        rv->show_files = !rv->show_files;
        if (rv->mode != MODE_DIFF) set_mode(rv, MODE_DIFF);
        break;
    case REVIEW_FOCUS_FILES:
        if (rv->mode != MODE_DIFF) set_mode(rv, MODE_DIFF);
        rv->show_files = true;
        rv->focus = FOCUS_FILTER;
        app->win->focus = FOCUS_REVIEW;
        editor_select_all(rv->f_ed);
        break;
    case REVIEW_LIST_UP:
    case REVIEW_LIST_DOWN:
        if (rv->section != SEC_CHANGES) {
            u32 n = page_items(rv);
            if (what == REVIEW_LIST_UP && rv->page_sel > 0) rv->page_sel--;
            if (what == REVIEW_LIST_DOWN && rv->page_sel + 1 < n) rv->page_sel++;
            rv->page_reveal = true;
        } else if (rv->list.len) {
            i32 d = what == REVIEW_LIST_UP ? -1 : 1;
            i64 i = (i64)rv->list_sel + d;
            while (i >= 0 && i < (i64)rv->list.len && rv->list.items[i].file == UINT32_MAX) i += d;
            if (i >= 0 && i < (i64)rv->list.len) rv->list_sel = (u32)i;
        }
        break;
    case REVIEW_LIST_OPEN:
        if (rv->section == SEC_COMMITS) {
            commit_open(rv, rv->page_sel);
            break;
        }
        if (rv->section == SEC_DISCUSSION) {
            ReviewComment *c = page_thread(rv, rv->page_sel);
            if (c) thread_show(rv, c->id, false);
            break;
        }
        if (rv->focus == FOCUS_FILTER) {
            rv->focus = FOCUS_LIST;
            for (usize i = 0; i < rv->list.len; i++)
                if (rv->list.items[i].file != UINT32_MAX) {
                    rv->list_sel = (u32)i;
                    break;
                }
        }
        list_open(rv, rv->list_sel);
        app->win->focus = FOCUS_EDITOR; // the file opened takes the keys
        break;
    case REVIEW_LIST_LEAVE:
        if (rv->section != SEC_CHANGES) {
            set_section(rv, SEC_CHANGES);
        } else if (rv->focus == FOCUS_FILTER && buf_len(rv->f_buf)) {
            editor_select_all(rv->f_ed);
            editor_insert(rv->f_ed, S(""));
        } else {
            app->win->focus = FOCUS_EDITOR;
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
    case REVIEW_PREVIEW_FILE:
        if (fi != UINT32_MAX) {
            // The older side when the cursor is on a removed line.
            u32 at = 0;
            OpenDoc *src = t ? multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at) : NULL;
            preview_file(rv, fi, src && src == rv->files.items[fi].before);
        }
        break;
    default:
        break;
    }
}

// --- for the agent (review_agent.c) ---------------------------------------------------------

void review_set_proposals(App *app, const char *spec, const ReviewProposal *list, u32 count) {
    Review *rv = rv_of(review_tab(app));
    if (!rv || strcmp(rv->spec, spec) != 0) return;
    // The same as shown: nothing to build again.
    bool same = rv->proposals.len == count;
    for (u32 i = 0; same && i < count; i++) {
        const RvProposal *o = &rv->proposals.items[i];
        same = o->number == list[i].number && o->left == list[i].left &&
               o->first + 1 == list[i].first && o->last + 1 == list[i].last &&
               o->rewritten == list[i].rewritten && str_eq(str_from_cstr(o->path), list[i].path) &&
               str_eq(str_from_cstr(o->text), list[i].text);
    }
    if (same) return;
    comments_sync(rv);
    proposals_free(rv);
    for (u32 i = 0; i < count; i++) {
        const ReviewProposal *p = &list[i];
        if (!p->first || p->first > p->last) continue;
        RvProposal made = {.number = p->number,
                           .path = strndup(p->path.ptr, p->path.len),
                           .text = strndup(p->text.ptr, p->text.len),
                           .left = p->left,
                           .rewritten = p->rewritten,
                           .first = p->first - 1,
                           .last = p->last - 1};
        ASSERT(made.path && made.text);
        array_push(&rv->proposals, made);
    }
    place_comments(rv);
    rv->build_due = true;
    app->dirty = true;
}

// Whether rows [first, last] of a side of a file are lines of its diff, as a hosting service
// counts them: a change and the three lines on either side of it.
static bool in_diff(const RvFile *f, bool left, u32 first, u32 last) {
    for (usize h = 0; h < f->hunks.len; h++) {
        const RvHunk *x = &f->hunks.items[h];
        u32 start = left ? x->old_start : x->new_start, count = left ? x->old_count : x->new_count;
        u32 lo = start > 3 ? start - 3 : 0, hi = start + count + 3;
        if (first >= lo && last < hi) return true;
    }
    return false;
}

bool review_accept_proposal(App *app, const ReviewProposal *p, Arena *arena, Str *why) {
    Review *rv = rv_of(review_tab(app));
    if (!rv) {
        *why = S("the review is not open");
        return false;
    }
    u32 fi = file_index(rv, p->path);
    OpenDoc *od = fi == UINT32_MAX ? NULL
                  : p->left        ? rv->files.items[fi].before
                                   : rv->files.items[fi].after;
    if (!od) {
        *why = str_fmt(arena, "the review does not show %.*s%s", STR_ARG(p->path),
                       p->left ? " as it was" : "");
        return false;
    }
    if (!p->first || p->first > p->last || p->last > content_rows(od->doc->buf)) {
        *why = str_fmt(arena, "%.*s has no line %u", STR_ARG(p->path), p->last);
        return false;
    }
    char pull[32], checks[96];
    if (hosting_review_bar(app, rv->spec, pull, sizeof pull, checks, sizeof checks) &&
        !in_diff(&rv->files.items[fi], p->left, p->first - 1, p->last - 1)) {
        *why = str_fmt(arena, "lines %u-%u of %.*s are not in the diff of %s", p->first, p->last,
                       STR_ARG(p->path), pull);
        return false;
    }
    comments_sync(rv);
    ReviewComment *c = comment_add(rv, fi, od, p->first - 1, p->last - 1, p->text, (i64)time(NULL));
    // Shown as a comment from now on, not as a proposal.
    for (usize i = 0; i < rv->proposals.len; i++) {
        if (rv->proposals.items[i].number != p->number) continue;
        free(rv->proposals.items[i].path);
        free(rv->proposals.items[i].text);
        array_remove(&rv->proposals, i);
        break;
    }
    place_comments(rv);
    count_comments(rv);
    rv->build_due = true;
    app->dirty = true;
    return c != NULL;
}

// One file's changes as a unified diff, with three lines around each change.
static void file_diff(Review *rv, const RvFile *f, Arena *arena, ByteBuf *out) {
    ArenaMark scratch = scratch_begin(arena);
    Str old_text = f->old_text, new_text = after_text(f, scratch.arena);
    Str head = str_fmt(scratch.arena, "--- a/%.*s\n+++ b/%.*s\n",
                       STR_ARG(f->f.from.len ? f->f.from : f->f.path), STR_ARG(f->f.path));
    array_append(out, (const u8 *)head.ptr, head.len);
    if (f->binary || f->too_big) {
        Str note = f->binary ? S("(a binary file)\n") : S("(too big to show)\n");
        array_append(out, (const u8 *)note.ptr, note.len);
    }
    for (usize h = 0; h < f->hunks.len; h++) {
        const RvHunk *x = &f->hunks.items[h];
        u32 before = MIN(3, MIN(x->old_start, x->new_start)), after = 3;
        u32 o0 = x->old_start - before, n0 = x->new_start - before;
        Str at = str_fmt(scratch.arena, "@@ -%u,%u +%u,%u @@\n", o0 + 1, x->old_count + before,
                         n0 + 1, x->new_count + before);
        array_append(out, (const u8 *)at.ptr, at.len);
        Str parts[4] = {lines_of(new_text, n0, before),
                        lines_of(old_text, x->old_start, x->old_count),
                        lines_of(new_text, x->new_start, x->new_count),
                        lines_of(new_text, x->new_start + x->new_count, after)};
        const char marks[4] = {' ', '-', '+', ' '};
        for (int k = 0; k < 4; k++) {
            Str rest = parts[k];
            while (rest.len) {
                usize nl = str_find_char(rest, '\n');
                Str line = str_sub(rest, 0, nl == STR_NPOS ? rest.len : nl);
                rest = str_sub(rest, nl == STR_NPOS ? rest.len : nl + 1, rest.len);
                array_push(out, (u8)marks[k]);
                array_append(out, (const u8 *)line.ptr, line.len);
                array_push(out, '\n');
            }
        }
    }
    scratch_end(scratch);
}

Str review_agent_context(App *app, Arena *arena, usize budget, bool *cut) {
    Review *rv = rv_of(review_tab(app));
    *cut = false;
    if (!rv) return S("");
    Str newer, older, detail;
    side_names(rv, arena, &newer, &older, &detail);
    u32 added, removed;
    totals(rv, &added, &removed);
    ByteBuf out = {0};
    Str head =
        str_fmt(arena,
                "The review compares %.*s%s with %.*s%s%.*s (the base \"%s\"): %zu files, "
                "+%u -%u.\n\nFiles:\n",
                STR_ARG(newer), rv->sides.new_rev[0] ? "" : " (the working tree)", STR_ARG(older),
                detail.len ? " " : "", STR_ARG(detail), rv->spec, rv->files.len, added, removed);
    array_append(&out, (const u8 *)head.ptr, head.len);
    for (usize i = 0; i < rv->files.len; i++) {
        const RvFile *f = &rv->files.items[i];
        Str line = str_fmt(arena, "- %c %.*s +%u -%u\n", f->f.status, STR_ARG(f->f.path), f->added,
                           f->removed);
        array_append(&out, (const u8 *)line.ptr, line.len);
    }
    Str fence = S("\nThe diff:\n\n```diff\n");
    array_append(&out, (const u8 *)fence.ptr, fence.len);
    usize diff_start = out.len;
    for (usize i = 0; i < rv->files.len; i++) {
        usize before = out.len;
        file_diff(rv, &rv->files.items[i], arena, &out);
        if (out.len - diff_start > budget) {
            out.len = before;
            *cut = true;
            Str more = str_fmt(arena, "(%zu more files, left out: read them with your tools)\n",
                               rv->files.len - i);
            array_append(&out, (const u8 *)more.ptr, more.len);
            break;
        }
    }
    Str close = S("```\n");
    array_append(&out, (const u8 *)close.ptr, close.len);
    // What was written so far, so that the agent does not propose it again.
    comments_sync(rv);
    bool any = false;
    for (usize i = 0; i < rv->store.comments.len; i++) {
        const ReviewComment *c = &rv->store.comments.items[i];
        if (c->resolved) continue;
        if (!any) {
            Str t = S("\nComments already written on the review:\n");
            array_append(&out, (const u8 *)t.ptr, t.len);
            any = true;
        }
        Str line = str_fmt(arena, "- %.*s:%u%s, %.*s: %.*s\n", STR_ARG(c->path), c->last + 1,
                           c->old_side ? " (removed lines)" : "",
                           STR_ARG(c->author.len ? c->author : S("someone")), STR_ARG(c->text));
        array_append(&out, (const u8 *)line.ptr, line.len);
    }
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return result;
}

Str review_comment_draft(App *app, Arena *arena) {
    Review *rv = active_review(app);
    if (!rv || !rv->composing || rv->c_reply || !rv->c_buf) return S("");
    return str_trim(rope_to_str(buf_text(rv->c_buf), arena));
}

void review_comment_drop(App *app) {
    Review *rv = active_review(app);
    if (rv && rv->composing) composer_close(rv);
}

u32 review_proposal_here(App *app) {
    Tab *t = review_tab(app);
    Review *rv = rv_of(t);
    if (!rv || t != app_active_tab(app)) return 0;
    Row *row = cursor_row(rv, t);
    RvProposal *p = row && row->kind == ROW_THREAD ? proposal_of(rv, row->id) : NULL;
    return p ? p->number : 0;
}

bool review_selection(App *app, Arena *arena, Str *where, Str *lines) {
    Review *rv = active_review(app);
    Tab *t = rv ? tab_of(app, rv) : NULL;
    if (!t) return false;
    u32 file, first, last;
    OpenDoc *od;
    const char *why;
    // A comment being written on lines: those lines, whatever the cursor is on.
    bool composing = rv->composing && !rv->c_reply && rv->c_od && rv->c_file < rv->files.len;
    if (composing) {
        const Buffer *b = rv->c_od->doc->buf;
        const Rope *rope = buf_text(b);
        file = rv->c_file;
        od = rv->c_od;
        first = rope_offset_to_point(rope, buf_anchor_offset(b, rv->c_start)).row;
        last = MAX(rope_offset_to_point(rope, buf_anchor_offset(b, rv->c_end)).row, first);
    }
    if (composing || selected_lines(rv, &file, &od, &first, &last, &why)) {
        RvFile *f = &rv->files.items[file];
        bool old = od == f->before;
        *where = first == last
                     ? str_fmt(arena, "%.*s:%u", STR_ARG(f->f.path), first + 1)
                     : str_fmt(arena, "%.*s:%u-%u", STR_ARG(f->f.path), first + 1, last + 1);
        if (old) *where = str_fmt(arena, "%.*s (removed lines, as they were)", STR_ARG(*where));
        // Each line with its number and whether the change added or removed it.
        ByteBuf out = {0};
        array_append(&out, (const u8 *)"```diff\n", 8);
        for (u32 r = first; r <= last; r++) {
            bool changed = false;
            for (usize h = 0; h < f->hunks.len && !changed; h++) {
                const RvHunk *x = &f->hunks.items[h];
                u32 start = old ? x->old_start : x->new_start,
                    count = old ? x->old_count : x->new_count;
                changed = r >= start && r < start + count;
            }
            Str text = line_text(od->doc->buf, r, arena);
            Str line = str_fmt(arena, "%c%.*s\n", changed ? (old ? '-' : '+') : ' ', STR_ARG(text));
            array_append(&out, (const u8 *)line.ptr, line.len);
        }
        array_append(&out, (const u8 *)"```\n", 4);
        *lines = str_dup(arena, (Str){(const char *)out.items, out.len});
        array_free(&out);
        return true;
    }
    // On a file's header, or a row of it that is not a line: the file's changes.
    Row *row = row_at(rv, sel_head(editor_primary(t->ed)), NULL);
    if (row && row->file < rv->files.len) {
        RvFile *f = &rv->files.items[row->file];
        ByteBuf out = {0};
        array_append(&out, (const u8 *)"```diff\n", 8);
        file_diff(rv, f, arena, &out);
        array_append(&out, (const u8 *)"```\n", 4);
        *where = str_fmt(arena, "%.*s (the whole file's changes)", STR_ARG(f->f.path));
        *lines = str_dup(arena, (Str){(const char *)out.items, out.len});
        array_free(&out);
        return true;
    }
    *where = S("the whole change");
    *lines = S("");
    return true;
}
