// app/review: what review.c, review_cards.c, review_draw.c, review_pages.c and review_api.c
// share, and nothing else includes.
//
// The review's state (Review, one per review tab), its files, rows and marks, and the helpers the
// files call in each other: review.c lists the files and takes input, review_cards.c builds the
// cards, review_draw.c draws them, review_pages.c is the Commits and Discussion pages, review_api.c
// answers the rest of the application (tests, previews, the hosting service, actions, the agent).
#ifndef WYE_APP_REVIEW_H
#define WYE_APP_REVIEW_H

#include "app/app.h"

#include "ai/provider.h"
#include "base/utf8.h"
#include "pcb/pcb.h"
#include "platform/os.h"
#include "text/diff.h"
#include "workspace/review.h"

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
// The changes of the review in order, for the guide.
typedef struct HunkRef {
    u32 file, hunk;
} HunkRef;
typedef struct HeaderLayout {
    RectF row, fold, check, menu, name;
    f32 counts_x;
} HeaderLayout;
typedef struct ThreadButtons {
    RectF resolve, reply, del;
} ThreadButtons;
typedef struct ComposerLayout {
    RectF box, text, save, cancel;
    // The agent's, about the lines commented, empty without an agent: Explain while nothing is
    // written, else Ask Agent (what is written is the question); Review.
    RectF agent, review;
    bool ask;
} ComposerLayout;
typedef struct HunkLayout {
    RectF check, mark, revert; // the box, the box with its label, "Revert"
    bool armed;
} HunkLayout;
typedef struct StepLayout {
    f32 y, h;
    RectF check;
    RectF files[32];
    u32 file_ids[32];
    u32 file_count;
} StepLayout;
enum { ASK_BASE, ASK_NEWER, ASK_OLDER };

// review_cards.c
// How far the older side's rows are from the newer side's at a row of the newer side that
// did not change: what the changes above it added and removed.
i64 review_old_shift(const RvFile *f, u32 new_row);
// Whether the two sides are shown side by side: asked for, in the Diff, in a tab wide enough
// for two columns of text.
bool review_split_wanted(const Review *rv);

// review.c
// Whether the bar's filter shows a change with this key.
bool review_key_shown(const Review *rv, const char *key);
// The mark of a comment, and the row of the text it starts or ends on.
RvMark *review_mark_of(Review *rv, u64 id);
u32 review_mark_row(const RvMark *m, bool last);
// Where the caret goes on a card: its first line of text, past the rows before it (a fold, a
// note), never over the name of the file. A card with no text keeps it on the header.
u32 review_card_caret(Review *rv, u32 card);
Review *review_active_review(App *app);
Str review_after_text(const RvFile *f, Arena *arena);
void review_ago(i64 t, char *out, usize cap);
void review_ask_start(App *app, u8 what);
Str review_base_name(Str path);
Str review_branch(const Review *rv);
Review *review_by_serial(App *app, u64 serial);
i32 review_card_at(Review *rv, u32 offset);
u32 review_card_file(Review *rv, u32 card);
bool review_click_row(Review *rv, Tab *t, Row *row, u32 offset, f32 x, f32 y, f32 row_y);
ReviewComment *review_comment_add(Review *rv, u32 file, OpenDoc *od, u32 first, u32 last, Str text,
                                  i64 now);
void review_comment_delete(Review *rv, u64 id);
void review_comment_here(Review *rv);
void review_comment_resolve(Review *rv, ReviewComment *c);
void review_comments_sync(Review *rv);
void review_composer_close(Review *rv);
void review_composer_open(Review *rv, u32 file, OpenDoc *od, u32 first, u32 last, u64 reply);
void review_composer_save(Review *rv);
u32 review_content_rows(const Buffer *b);
void review_count_comments(Review *rv);
i32 review_current_card(Review *rv);
u32 review_current_file(Review *rv);
Row *review_cursor_row(Review *rv, Tab *t);
u32 review_draft_count(const Review *rv);
void review_expand(Review *rv, Row *row, int how);
u32 review_file_index(const Review *rv, Str path);
void review_file_menu(Review *rv, f32 x, f32 y);
bool review_file_reviewed(const Review *rv, const RvFile *f);
bool review_file_shown(const Review *rv, const RvFile *f);
bool review_file_stale(const Review *rv, const RvFile *f);
u32 review_files_reviewed(const Review *rv);
bool review_find_key(Review *rv, const char *key, HunkRef *out);
Str review_folder_of(Str path);
void review_go_to_card(Review *rv, u32 card);
void review_go_to_file(Review *rv, u32 fi);
void review_guide_hunks(Review *rv, Arena *arena);
void review_guide_prepare(Review *rv, bool again);
void review_gutter_press(Review *rv, Tab *t, f32 y, bool left);
bool review_hunks_reviewed(const Review *rv, const RvFile *f, u32 h0, u32 h1);
Str review_line_text(const Buffer *b, u32 row, Arena *arena);
Str review_lines_of(Str text, u32 start, u32 count);
void review_list_open(Review *rv, u32 index);
void review_list_start(Review *rv);
f32 review_offset_y(Tab *t, u32 offset);
u32 review_open_comments(const Review *rv);
void review_open_default(App *app, const char *spec);
void review_place_comments(Review *rv);
RvProposal *review_proposal_of(Review *rv, u64 id);
void review_proposals_free(Review *rv);
void review_rebuild(Review *rv);
bool review_resolved_open(const Review *rv, u64 id);
void review_resolved_show(Review *rv, const Row *row);
Row *review_row_at(Review *rv, u32 offset, i32 *part);
Row review_row_of(u8 kind, u32 file);
Review *review_rv_of(const Tab *t);
bool review_selected_lines(Review *rv, u32 *file, OpenDoc **od, u32 *first, u32 *last,
                           const char **why);
void review_set_file_reviewed(Review *rv, RvFile *f, bool on);
void review_set_filter(Review *rv, u8 filter);
void review_set_hunks_reviewed(Review *rv, RvFile *f, u32 h0, u32 h1, bool on);
void review_set_mode(Review *rv, u8 mode);
void review_set_section(Review *rv, u8 section);
const ReviewSettings *review_settings(const App *app);
Tab *review_tab(App *app);
Tab *review_tab_of(App *app, Review *rv);
void review_toggle_fold(Review *rv, u32 fi);
void review_toggle_reviewed(Review *rv, u32 fi);
void review_toggle_step(Review *rv, u32 s);
void review_unit_counts(const Review *rv, u32 *total, u32 *unreviewed);
Str review_wrap_next(FontSet *fonts, Str *text, f32 width);

// review_draw.c
f32 review_bar_row_h(App *app);
u32 review_bar_rows(const Review *rv);
RectF review_card_box(Review *rv, EditorView *view);
bool review_changed_coverage(Review *rv, const RvFile *f, char *out, usize cap, bool *all);
ComposerLayout review_composer_layout(Review *rv, EditorView *view, f32 top, u32 rows);
void review_draw_bar(Review *rv);
void review_draw_file_header(Review *rv, RvFile *f, RectF row, bool sticky);
void review_draw_files(Review *rv);
void review_draw_guide_side(Review *rv, Tab *t);
void review_draw_row(Review *rv, EditorView *view, Renderer *r, FontSet *fonts, Row *row, f32 y);
Str review_expander_context(const RvFile *f, const Row *row, Arena *arena);
u32 review_file_of_before(const Review *rv, const OpenDoc *od);
f32 review_filter_tab(App *app, f32 x, RectF row, const char *label, i64 count, bool on,
                      RectF *out);
HeaderLayout review_header_layout(App *app, RectF row);
void review_hint_bar(Review *rv);
bool review_hook_gap_row(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                         f32 y);
u32 review_hook_words(void *user, EditorView *view, u32 row_start, u32 row_end, u32 *starts,
                      u32 *ends, u32 cap);
HunkLayout review_hunk_layout(Review *rv, const Row *row, RectF full);
bool review_hunk_revertable(const Review *rv, const RvFile *f);
bool review_left_gap_row(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                         f32 y);
u32 review_left_words(void *user, EditorView *view, u32 row_start, u32 row_end, u32 *starts,
                      u32 *ends, u32 cap);
bool review_level_row(Review *rv, u32 left_offset, Excerpt *ex, Row **row);
f32 review_list_row_h(App *app);
bool review_pull_page(const Review *rv, HostingPull *pull);
void review_side_names(const Review *rv, Arena *arena, Str *newer, Str *older, Str *detail);
bool review_step_place(Review *rv, Tab *t, u32 s, f32 *out_y, StepLayout *out);
ThreadButtons review_thread_buttons(Review *rv, RectF box, f32 y, f32 h, bool proposal);
void review_totals(Review *rv, u32 *added, u32 *removed);

// review_pages.c
void review_commit_open(Review *rv, u32 index);
void review_draw_page(Review *rv, bool focused);
u32 review_page_items(const Review *rv);
ReviewComment *review_page_thread(Review *rv, u32 nth);
bool review_thread_listed(const Review *rv, const ReviewComment *c);
void review_thread_show(Review *rv, u64 id, bool reply);

#endif
