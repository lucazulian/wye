// app/app_git: part of app.h, which includes it at its end: the functions of git, merges and
// conflicts, reviews and the hosting services, comparing files, local history.
// Include app/app.h, not this file.
#ifndef WYE_APP_APP_GIT_H
#define WYE_APP_APP_GIT_H

#include "app/app.h"

// git.c
void git_tick(App *app);
// Something may have changed: look again shortly.
void git_refresh(App *app);
// Asks whether to trust the folder, when git is not run in it for want of that (the query
// `git.trust` says why). False when git is run.
bool git_ask_trust(App *app);
// The folder git looks at: the project's own, or one added to it (see Git.root).
const char *git_folder(const App *app);
bool git_on_project(const App *app); // that folder is the project's own
void git_doc_free(OpenDoc *od);
GitMark git_mark_at(const OpenDoc *od, u32 row);
// The blame column. Whether a document has one to show (its file is committed and who wrote
// it is known), and a row's cell: false for a row that shows nothing, which is one written by
// the same commit as the row above.
bool git_blame_shown(const OpenDoc *od);
bool git_blame_cell(const OpenDoc *od, u32 row, char *out, usize cap);
// How long ago a row was written; one not committed yet is of today. False when not known.
bool git_blame_age(const OpenDoc *od, u32 row, GitAge *out);
// A click in the blame column shows the commit of the row. False when it was not there.
bool git_blame_click(App *app, Tab *t, f32 x, f32 y);
// The changes since the last commit, in order of their rows; none when git does not know the file.
const GitHunk *git_hunks_of(const OpenDoc *od, usize *count);
// The marks an editor's scroll bar shows (editor_view.c); none when it cannot scroll.
usize eview_scrollbar_git(EditorView *view, GitScrollMark *out, usize max);
// The matches of the find bar and the diagnostics marked on the scroll bar, as the settings
// "scrollbar.search_results" and "scrollbar.diagnostics" ask: matches first, then diagnostics,
// each in the order of the text.
usize eview_scrollbar_marks(EditorView *view, ScrollMark *out, usize max);
// What the minimap shows, for tests: false without one; else the rows of the text, the
// first and last row in the strip and the first and last row on screen, all from 1.
bool eview_minimap(EditorView *view, u32 *rows, u32 *first, u32 *last, u32 *top, u32 *bottom);
bool git_hunk_here(App *app);
typedef struct GitPeek {
    GitHunk hunk;
    Str old;      // the lines it replaces
    bool waiting; // the text changed and has not been compared yet
} GitPeek;
// The change that holds a row.
bool git_peek(const OpenDoc *od, u32 row, GitPeek *out);
// A click on a change's bar or on what it opened; false when it is elsewhere.
bool git_peek_click(App *app, Tab *t, f32 x, f32 y);
// The pointer moved: true when it went onto a button of an opened change, or off one, so the
// frame is drawn again.
bool git_peek_hover(App *app, f32 x, f32 y);
// The button of an opened change under the pointer ("stage", "revert", "close"), or "".
const char *git_peek_hovered(App *app);
void git_panel_draw(App *app, RectF area);
void git_panel_click(App *app, f32 x, f32 y, u32 clicks);
// The color of a file's or a folder's name, from its absolute path: changed, added, in conflict.
Color git_tree_color(App *app, Str abs, bool is_dir, Color normal);
// Adds what changed in a document to a tab of excerpts: around each hunk a few
// lines as they are, the lines of `old` it replaces, and the new ones. `rows`
// is where the lines of the document end. Returns the number of hunks. The
// agent's review uses it too.
u32 git_add_changes(MultiBuffer *m, OpenDoc *od, Str old, const GitHunk *hunks, usize count,
                    u32 rows);
// Nothing new is started from here on.
void git_closing(App *app);
void git_shutdown(App *app);
enum {
    GIT_PANEL,
    GIT_UP,
    GIT_DOWN,
    GIT_TOGGLE,
    GIT_OPEN,
    GIT_MESSAGE,
    GIT_STAGE_ALL,
    GIT_UNSTAGE_ALL,
    GIT_COMMIT,
    GIT_DIFF,
    GIT_STAGE_HUNK,
    GIT_UNSTAGE_HUNK,
    GIT_REVERT_HUNK,
    GIT_SHOW_HUNK,
    GIT_NEXT_HUNK,
    GIT_PREVIOUS_HUNK,
    GIT_BRANCH,
    GIT_PUSH,
    GIT_PULL,
    GIT_FETCH,
    GIT_HISTORY,
    GIT_RESTORE,
    GIT_IGNORE,
    GIT_AMEND,              // the staged changes and the message, into the last commit
    GIT_STAGE_LINES,        // the changed lines of the selection
    GIT_UNSTAGE_LINES,      // the staged changes of the selection's lines
    GIT_STASH,              // every change, untracked files included, into a new stash
    GIT_STASH_POP,          // a stash chosen from a list: applied, then dropped
    GIT_STASH_APPLY,        // applied, and kept
    GIT_STASH_DROP,         // dropped, after asking
    GIT_MARK_RESOLVED,      // the file of a merge conflict, staged once its markers are gone
    GIT_CONTINUE,           // the merge, rebase, cherry-pick or revert under way
    GIT_ABORT,              // the same, given up after asking
    GIT_LOG,                // the history with its graph, in a tab
    GIT_LOG_SHOW,           // in the log: the commit of the cursor's line, in the review
    GIT_LOG_CHERRY_PICK,    // in the log: that commit, onto the branch checked out
    GIT_LOG_COPY_HASH,      // in the log: its hash, to the clipboard
    GIT_PUSH_FORCE,         // push --force-with-lease, asked first
    GIT_PULL_BY_REBASE,     // pull, with the local commits again on top
    GIT_PULL_BY_MERGE,      // pull, with a merge commit
    GIT_GENERATE_MESSAGE,   // the commit message, asked of the model
    GIT_REBASE_INTERACTIVE, // the list of an interactive rebase, from a commit chosen
    GIT_REBASE_SET,         // b: the RebaseAction the cursor's commit gets
    GIT_REBASE_MOVE,        // b: -1 up, 1 down
    GIT_REBASE_START,       // run the rebase with the list as it is
    GIT_LOG_SEARCH,         // the log again, with only the commits a search finds
    GIT_LOG_COMPARE,        // in the log: the two ends of the selection, compared in a review
    GIT_LINE_HISTORY,       // git log -L of the selected lines, in a terminal
    GIT_MERGE_BRANCH,       // merge a branch chosen from a list into this one
    GIT_REBASE_BRANCH,      // rebase this branch onto one chosen from a list
    GIT_LINE_COMMIT,        // the commit that last changed the cursor's line, in a review
    GIT_TOGGLE_BLAME,       // the blame column, on or off until the settings are read again
};
void act_git(App *app, int what, int b);
// Whether a git action can run now, for the menus.
bool git_enabled(App *app, const char *action);
// The tab of the interactive rebase's list.
bool git_is_rebase(App *app, const OpenDoc *od);
// A document is being closed: what git.c kept about it goes.
void git_doc_closing(App *app, OpenDoc *od);
// The model was asked for a commit message and has not answered yet.
bool git_writing_message(const App *app);
// merge.c: the merge editor, the two sides of a file in conflict beside the file.
enum { MERGE_TOGGLE, MERGE_RESET };
void act_merge(App *app, int what, int b);
bool merge_enabled(App *app, const char *action);
void merge_tab_free(App *app, Tab *t);
// The part of a tab's content the file itself takes: all of it without the editor.
RectF merge_layout(App *app, Tab *t, RectF content);
void merge_draw(App *app, Tab *t);
bool merge_scroll(App *app, Tab *t, const Event *ev);
bool merge_mouse_down(App *app, Tab *t, const Event *ev);
bool merge_query(App *app, Str name, Arena *arena, Str *out);
// The queries "git.message", "git.pull"...: false when the name is not one of them.
bool git_query(App *app, Str name, Str arg, Arena *arena, Str *out);
// The tab is the history of git_log: a context of its own for keys and its menu.
bool git_is_log(App *app, const OpenDoc *od);
// A command that changes the repository, run after the ones before it; `done` is said when it
// worked. The arguments end with NULL.
void git_run_change(App *app, const char *const *args, const char *done);
// Shows the history of a file of the repository in a terminal.
void git_show_history(App *app, Str rel);

// conflicts.c: the regions a merge left in a file, each with a band of buttons above it.
typedef enum ConflictAct {
    CONFLICT_ACT_OURS, // CONFLICT_OURS...CONFLICT_BASE: the same numbers
    CONFLICT_ACT_THEIRS,
    CONFLICT_ACT_BOTH,
    CONFLICT_ACT_BASE,
    CONFLICT_ACT_AGENT, // a thread of the agent is asked to resolve it
    CONFLICT_ACT_NEXT,
    CONFLICT_ACT_PREVIOUS,
    CONFLICT_ACT_NONE, // the rest of a band: nothing
} ConflictAct;
// The conflicts of a document's text as it is now; NULL and 0 for none, and for documents made
// of excerpts.
const ConflictRegion *conflicts_of(OpenDoc *od, u32 *count);
// The band above a conflict, at y, its buttons recorded in view->buttons.
void conflict_draw_band(EditorView *view, Renderer *r, u32 index, f32 y);
// What the band of a conflict of the active text tab says, for app_query: "Use HEAD, env/prod,
// Both, Base | Resolve with Agent | Conflict 1 of 2"; "" when there is no such conflict.
Str conflict_band_text(App *app, u32 index, Arena *arena);
// The color behind a row of a conflict, or false when the offset is in none.
bool conflict_row_color(const ConflictRegion *regions, u32 count, u32 offset, Color *out);
// A click on a band; false when it is elsewhere.
bool conflict_click(App *app, Tab *t, f32 x, f32 y);
// The pointer moved: true when it went onto a button of a band, or off one, so the frame is
// drawn again.
bool conflict_hover(App *app, f32 x, f32 y);
// The button of a band under the pointer ("ours", "theirs", "both", "base", "agent"), or "".
const char *conflict_hovered(App *app);
// What names a marker line of a conflict, drawn after its text, and its color; NULL for
// any other line.
const char *conflict_note(const ConflictRegion *regions, u32 count, u32 offset, Color *color);
// Whether an offset is inside a conflict: what a server says about it is not drawn.
bool conflict_holds(const ConflictRegion *regions, u32 count, u32 offset);
// Whether the cursor is in a conflict, or (for the next and previous) the file has one.
bool conflict_enabled(App *app, const char *action);
void act_conflict(App *app, int what, int b);
// The number of conflicts in the active text tab, for app_query.
u32 conflict_count(App *app);

// review.c: a change read file by file against a base, with comments and a guide.
typedef struct Review Review;
// Opens the review tab against a base ("head", "main", "A..B"...), or asks for one when spec is
// NULL. `jump` (may be empty) is a file, relative to the repository, to go to.
void review_open(App *app, const char *spec, Str jump);
void review_tick(App *app);
void review_doc_free(App *app, OpenDoc *od);
// Whether the tab is a review, and then where its text view goes inside the pane.
bool review_is(const Tab *t);
RectF review_layout(App *app, Tab *t, RectF content);
void review_draw(App *app, Tab *t, bool focused);
bool review_mouse_down(App *app, Tab *t, const Event *ev);
// The button let go: a press on the + of the gutter starts its comment.
void review_mouse_up(App *app, Tab *t);
bool review_scroll(App *app, Tab *t, const Event *ev);
// Text typed while a review has the keyboard; true when it was the review's.
bool review_type(App *app, Str text);
Editor *review_editor(App *app);
// The keymap context of FOCUS_REVIEW: "review-comment" or "review-list".
const char *review_context(App *app);
bool review_enabled(App *app, const char *action);
// An edit was refused in the review's excerpts: says why.
bool review_refused(App *app, OpenDoc *od);
// What the review holds, for application tests: the queries named "review.*" (query.c).
bool review_query(App *app, Str name, Str arg, Arena *arena, Str *out, Str *error);
// Where a part of the review's bar is drawn: "branch", "base", "guide", "diff", "files",
// "comments", "unified", "split", "older-side", "newer-side". False when there is no review,
// or it does not show that part.
bool review_target(App *app, Str name, RectF *out);
// For hosting.c. The base of the review as its tab names it, NULL until its files are listed;
// a number that moves whenever a change is marked as read or not; the files and whether each
// is wholly read; a file marked from outside.
const char *review_spec(App *app);
const char *review_top(App *app); // the open review's repository; NULL without a review
u64 review_marks_serial(App *app);
u32 review_file_count(App *app);
Str review_file_state(App *app, u32 index, bool *reviewed);
void review_mark_path_reviewed(App *app, Str path, bool on);
// The service's threads (ReviewComment.host set, rows from 0), in place of those given before;
// returns how many are on files and sides the review has.
u32 review_set_host_threads(App *app, const ReviewComment *threads, u32 count);
// The comments written here and not resolved, copied; and those that were sent, dropped.
u32 review_drafts(App *app, Arena *arena, ReviewComment **out);
void review_drafts_sent(App *app, const u64 *ids, u32 count);

// For review_agent.c. A comment the agent proposes, as the review shows it under its lines.
typedef struct ReviewProposal {
    u32 number;
    Str path;
    bool left;       // on removed lines, numbered as in the older side
    u32 first, last; // lines from 1
    Str text;
    bool rewritten;
} ReviewProposal;
// The proposals still waiting for the person, of the agent's thread about the review open with
// this base, in place of those given before. Copied.
void review_set_proposals(App *app, const char *spec, const ReviewProposal *list, u32 count);
// Makes a proposal a comment of the person's on its lines. False, with why, when the review
// does not show that file, side or lines; for a pull request, lines its diff does not have.
bool review_accept_proposal(App *app, const ReviewProposal *p, Arena *arena, Str *why);
// What the agent is told about the review: what is compared, the files and the diff, at most
// `budget` bytes of it (*cut says whether more was left out); the comments written so far.
Str review_agent_context(App *app, Arena *arena, usize budget, bool *cut);
// What the cursor or the selection of the review is on, for the agent: where (a file and its
// lines, a file, the whole change) and the lines themselves as a diff. False when the review
// is not the active tab.
bool review_selection(App *app, Arena *arena, Str *where, Str *lines);
// What is written in the review's comment on lines being written (empty for none, or for a
// reply), and the comment closed without being added.
Str review_comment_draft(App *app, Arena *arena);
void review_comment_drop(App *app);
// The number of the agent's proposal the review's cursor is on, 0 for none.
u32 review_proposal_here(App *app);

struct Transcript;
// review_agent.c: talking with the agent about the review open. A thread of the agent panel
// belongs to the review's base; its first message carries the diff, the comments the agent
// proposes (ai/proposal.h) show as cards in the panel and under their lines in the review.
// The text a message of a thread about review `spec` is sent as: the first one also tells the
// agent what it is reviewing.
Str review_agent_wrap(App *app, const char *spec, const struct Transcript *t, Str text,
                      Arena *arena);
// An answer of the agent in that thread, as the panel lays it out: its proposals as cards
// with their buttons (links "wye-proposal:VERB:N"). `streaming`: the answer is still coming.
Str review_agent_markdown(App *app, const char *thread, u32 note, Str text, bool streaming,
                          Arena *arena);
// Moves when what the cards show changes other than with the transcript.
u64 review_agent_revision(App *app);
// A card's button was pressed.
void review_agent_link(App *app, const char *spec, const char *thread, Str href);
void review_agent_shutdown(App *app);
// Every frame: the review open gets the proposals waiting of its thread.
void review_agent_tick(App *app);
// "review-proposal-VERB:N" (accept, discuss, dismiss, restore, copy, summary).
bool review_agent_proposal_action(App *app, const char *name);
enum {
    REVIEW_AGENT_OPEN,    // the thread about the review open
    REVIEW_AGENT_REVIEW,  // asks it for a review
    REVIEW_AGENT_EXPLAIN, // asks it to explain the change
    REVIEW_AGENT_EXPLAIN_SELECTION,
    REVIEW_AGENT_ASK_SELECTION,
    REVIEW_AGENT_REVIEW_SELECTION, // a review of the selection, the file or the change
    REVIEW_AGENT_PROPOSAL,         // b: 0 accept, 1 discuss, 2 dismiss the proposal at the cursor
};
void act_review_agent(App *app, int what, int b);
bool review_agent_enabled(App *app, const char *action);

// hosting.c: the pull requests of the service the repository is hosted on, their review
// threads, viewed marks and checks. Nothing is asked unless git.hosting names a service.
enum {
    HOSTING_PULLS,
    HOSTING_REFRESH,
    HOSTING_SUBMIT,
    HOSTING_CHECKS,
    HOSTING_RERUN,
    HOSTING_OPEN_LOG_LINE,
    HOSTING_MENU,    // what can be done with the pull request under review
    HOSTING_COMMENT, // a comment on the pull request itself, asked for and sent
};
void act_hosting(App *app, int what, int b);
bool hosting_enabled(App *app, const char *action);
void hosting_tick(App *app);
void hosting_shutdown(App *app);
// A request is out, or an answer has something left to apply (the tests wait for it).
bool hosting_busy(const App *app);
// The review listed its files for the first time: if it is a pull request's, its viewed marks
// and threads are applied.
void hosting_review_listed(App *app);
// What the review's bar says when `spec` is the pull request under review: "#15" and its
// checks in a few words (empty until they are known). False when it is not.
bool hosting_review_bar(App *app, const char *spec, char *pull, usize pull_cap, char *checks,
                        usize checks_cap);
// The branch the bar names as the newer side when `spec` is that pull request: its head branch
// on the service, rather than the commit it is compared by.
bool hosting_review_branch(App *app, const char *spec, char *out, usize cap);
// The pull request under review with this base, as the review's header shows it. The strings
// are the hosting state's own: valid until the next answer of the service.
typedef struct HostingPull {
    u32 number;
    const char *title, *author, *head, *base, *checks;
    bool draft;
    bool linked; // found for a branch under review, not opened from the list
    bool mine;   // written by the person signed in
} HostingPull;
bool hosting_review_pull(App *app, const char *spec, HostingPull *out);
// The review tab's title when `spec` is that pull request: "Review: #15 Its title".
bool hosting_review_title(App *app, const char *spec, char *out, usize cap);
// What Submit Review proposes as the summary of the pull request `spec`, in place of the last;
// false when `spec` is not the pull request reviewed.
bool hosting_set_summary(App *app, const char *spec, Str text);
// The description of the pull request `spec`, empty when not known.
Str hosting_review_body(App *app, const char *spec);
// A comment of the pull request's conversation, the oldest first; false past the last.
bool hosting_review_note(App *app, const char *spec, u32 index, Str *author, Str *body, i64 *time);
// A reply to, and the resolved state of, a thread of the service shown in the review.
void hosting_thread_reply(App *app, u64 thread, Str text);
void hosting_thread_resolve(App *app, u64 thread, bool resolved);
// Whether the tab's document is a check's log.
bool hosting_is_log(App *app, const OpenDoc *od);
void hosting_doc_closing(App *app, OpenDoc *od);
// The queries named "hosting.*" (query.c).
bool hosting_query(App *app, Str name, Str arg, Arena *arena, Str *out);

enum {
    REVIEW_OPEN,
    REVIEW_COMPARE,
    REVIEW_REFRESH,
    REVIEW_NEXT_FILE,
    REVIEW_PREVIOUS_FILE,
    REVIEW_NEXT_UNREVIEWED,
    REVIEW_TOGGLE_REVIEWED,
    REVIEW_COLLAPSE_ALL,
    REVIEW_EXPAND_ALL,
    REVIEW_TOGGLE_FILE,
    REVIEW_NEXT_CHANGE,
    REVIEW_PREVIOUS_CHANGE,
    REVIEW_COMMENT,
    REVIEW_COMMENT_SAVE,
    REVIEW_COMMENT_CANCEL,
    REVIEW_NEXT_COMMENT,
    REVIEW_EXPORT_COMMENTS,
    REVIEW_SEND_COMMENTS,
    REVIEW_GUIDE,
    REVIEW_DIFF,
    REVIEW_REGENERATE_GUIDE,
    REVIEW_NEXT_STEP,
    REVIEW_PREVIOUS_STEP,
    REVIEW_TOGGLE_FILES,
    REVIEW_FOCUS_FILES,
    REVIEW_LIST_UP,
    REVIEW_LIST_DOWN,
    REVIEW_LIST_OPEN,
    REVIEW_LIST_LEAVE,
    REVIEW_OPEN_FILE,
    REVIEW_COPY_PATH,
    REVIEW_STAGE_FILE,
    REVIEW_REVERT_FILE,
    REVIEW_FILE_HISTORY,
    REVIEW_PREVIEW_FILE,
    REVIEW_COMMENT_RESOLVE,
    REVIEW_COMMENT_REPLY,
    REVIEW_COMMENT_DELETE,
    REVIEW_SHOW_HIDDEN,
    REVIEW_TOGGLE_STEP,
    REVIEW_CHOOSE_NEWER,
    REVIEW_CHOOSE_OLDER,
    REVIEW_LAYOUT_UNIFIED,
    REVIEW_LAYOUT_SPLIT,
    REVIEW_TOGGLE_LAYOUT,
    REVIEW_SECTION,          // b: 0 the changes, 1 the commits, 2 the discussion
    REVIEW_FILTER,           // b: 0 unreviewed, 1 reviewed, 2 all
    REVIEW_TOGGLE_UNCHANGED, // every unchanged line, or only those around the changes
    REVIEW_TOGGLE_HUNK,      // the change the cursor is in: reviewed, or not
};
void act_review(App *app, int what, int b);

// compare.c: two files, or a file and a text taken once, as a diff in a tab of their own.
// Opens a comparison of two files (paths absolute, relative to the project, or from ~/). False,
// with the reason in the status bar, when one of them cannot be compared.
bool compare_files(App *app, const char *old_path, const char *new_path);
// The new side is a document (a file, open or not); the old one a text taken once, titled.
void compare_with_text(App *app, Str old_text, const char *old_title, OpenDoc *new_doc);
void compare_tick(App *app);
void compare_doc_free(App *app, OpenDoc *od);
bool compare_is(const Tab *t);
// Where the text view of the tab goes inside the pane: for a comparison, below its bar (and
// right of the old column when split); for a review, review_layout; else all of it.
RectF compare_layout(App *app, Tab *t, RectF content);
void compare_draw(App *app, Tab *t, bool focused);
bool compare_mouse_down(App *app, Tab *t, const Event *ev);
// A drag that started in the split's old column; false when it is not one.
bool compare_mouse_drag(App *app, Tab *t, f32 x, f32 y);
void compare_mouse_up(App *app, Tab *t);
// The old column's editor, which has the keyboard with FOCUS_COMPARE.
Editor *compare_editor(App *app);
bool compare_enabled(App *app, const char *action);
// An edit was refused in a comparison's excerpts: says why.
bool compare_refused(App *app, OpenDoc *od);
// For app_query and app_target: "LAYOUT OLD → NEW +A -R", the number of changes, the text of
// the old column, where a row and column of it are, and the buttons of the bar.
Str compare_state(App *app, Arena *arena);
u32 compare_changes(App *app);
Str compare_left_text(App *app, Arena *arena);
bool compare_left_point(App *app, u32 row, u32 col, f32 *x, f32 *y);
bool compare_button(App *app, Str name, RectF *out);
enum {
    COMPARE_FILES,
    COMPARE_WITH_FILE,
    COMPARE_WITH_SAVED,
    COMPARE_WITH_CLIPBOARD,
    COMPARE_SELECT,
    COMPARE_WITH_SELECTED,
    COMPARE_SELECTED_FILES,
    COMPARE_SWAP,
    COMPARE_TOGGLE_LAYOUT,
    COMPARE_TOGGLE_WHITESPACE,
    COMPARE_NEXT_CHANGE,
    COMPARE_PREVIOUS_CHANGE,
    COMPARE_SHOW_ALL,
    COMPARE_COPY_PATCH,
    COMPARE_OPEN_FILE,
};
void act_compare(App *app, int what, int b);

// local_history.c: revisions of the project's files recorded at save, on a change on disk and
// at opening; labels at moments of the project; browsing, comparing and restoring them; files
// brought back; undo kept across restarts. Everything is under the data folder.
enum { LOCALHIST_SHOW, LOCALHIST_DELETED, LOCALHIST_LABEL };
void localhist_init(App *app);
void localhist_shutdown(App *app);
// Records the document's file as it is on disk now, on the thread pool, under a label ("Saved").
void localhist_record(App *app, OpenDoc *od, const char *label);
// A document changed on disk is read again when it has no unsaved changes, or marked as in
// conflict (workspace.c). True when it was read again.
bool app_follow_disk(App *app, OpenDoc *od);
// Records a file that is about to go to the Trash, as it is now.
void localhist_trashing(App *app, const char *abs);
// Marks this moment of the project: a test run, a change of an agent accepted.
void localhist_label(App *app, const char *label);
// A document just read from disk gets back the undo kept when it was last let go, when its
// text is still the one that was kept; a kept undo for another text is removed.
void localhist_restore_undo(App *app, Document *doc);
// A document just read from disk whose kept text `text` is about to come back (hot exit)
// takes the buffer the kept undo rebuilds, when that undo is the one of this text: the
// document then holds `text`, with unsaved changes, and its undo. False, and nothing done,
// when there is no such undo.
bool localhist_restore_unsaved(App *app, Document *doc, Str text);
// Keeps the undo of a document that is let go, when what it holds is what is on disk, or is
// kept for the next start (hot exit).
void localhist_doc_dropped(App *app, OpenDoc *od);
bool localhist_enabled(App *app, const char *action);
void act_local_history(App *app, int what, int b);
// Puts the open project first in the list of recent folders and saves it.
void files_recent_add(App *app);
void files_shutdown(App *app);

#endif
