// editor: editing commands on a buffer, with no window and no drawing.
//
// An Editor owns the selections (as anchors), the display map and the
// find state of one view of a buffer. Everything the keyboard and mouse can
// do is a function here, so it can be tested headless and bound to actions.
#ifndef WYE_EDITOR_H
#define WYE_EDITOR_H

#include "base/arena.h"
#include "base/base.h"
#include "display/display_map.h"
#include "editor/transform.h"
#include "language/language.h"
#include "language/snippet.h"
#include "text/buffer.h"
#include "text/search.h"

typedef enum Motion {
    MOVE_LEFT,
    MOVE_RIGHT,
    MOVE_UP,
    MOVE_DOWN,
    MOVE_WORD_LEFT,
    MOVE_WORD_RIGHT,
    MOVE_LINE_START, // first non-blank, then column 0
    MOVE_LINE_END,
    MOVE_PAGE_UP,
    MOVE_PAGE_DOWN,
    MOVE_DOC_START,
    MOVE_DOC_END,
} Motion;

// A selection as offsets. The cursor (head) is at `start` when reversed.
typedef struct SelRange {
    u32 start, end;
    bool reversed;
} SelRange;

static inline u32 sel_head(SelRange s) {
    return s.reversed ? s.start : s.end;
}
static inline u32 sel_tail(SelRange s) {
    return s.reversed ? s.end : s.start;
}

typedef struct Editor Editor;

Editor *editor_new(Buffer *buf);
void editor_free(Editor *ed);
Buffer *editor_buffer(const Editor *ed);
// The map is synced with the buffer whenever the editor is used.
DisplayMap *editor_display(Editor *ed);
// Changes whenever text, selections or find results change: redraw when it does.
u64 editor_revision(const Editor *ed);
// Time of the current input event; used to group typing into undo steps.
void editor_set_time(Editor *ed, u64 now_ms);
void editor_set_indent(Editor *ed, u32 width, bool use_tabs);
// The columns of one level of indentation, as last set.
u32 editor_indent_width(const Editor *ed);
// Whether a level of indentation is a tab, as last set.
bool editor_indent_tabs(const Editor *ed);
void editor_set_page_rows(Editor *ed, u32 rows);
// When set, every selection change is published through the buffer.
void editor_set_publish_selections(Editor *ed, bool publish);
// The openers that typing closes, among ( [ { " ' and `: typing one writes its closer after
// the cursor, wraps a selection in the pair, and Backspace between an empty pair deletes both;
// typing a closer of one of them that is already there steps over it. Others are ignored.
#define EDITOR_DEFAULT_PAIRS "([{\"'"
void editor_set_pairs(Editor *ed, Str openers);

// The buffer's syntax tree, when it has one (not owned; may be NULL). With it,
// new lines indent by the syntax, folds follow blocks, and the selection can
// grow and shrink by syntax node.
void editor_set_syntax(Editor *ed, Syntax *syntax);
// The tree given to editor_set_syntax, or NULL.
Syntax *editor_syntax(const Editor *ed);

// --- selections ---
u32 editor_sel_count(const Editor *ed);
SelRange editor_sel(const Editor *ed, u32 index);
// The selection that was added last; it is the one the view follows.
SelRange editor_primary(const Editor *ed);
void editor_set_cursor(Editor *ed, u32 offset);
// Selects from tail to head (in either order).
void editor_select(Editor *ed, u32 tail, u32 head);
void editor_add_selection(Editor *ed, u32 tail, u32 head);
// Replaces every selection at once (merged where they overlap); ranges[primary] is the primary.
void editor_set_selections(Editor *ed, const SelRange *ranges, u32 count, u32 primary);
// The index of the primary selection among editor_sel's, which are in the order of the text.
u32 editor_primary_index(const Editor *ed);
// Moves the head of the primary selection (mouse drag, shift-click).
void editor_extend_to(Editor *ed, u32 head);
void editor_select_all(Editor *ed);
void editor_select_word_at(Editor *ed, u32 offset, bool add);
void editor_select_line_at(Editor *ed, u32 offset, bool add);
// Drags by whole words/lines: extends the primary from its original word or line.
void editor_extend_by_word(Editor *ed, u32 offset);
void editor_extend_by_line(Editor *ed, u32 offset);
// Leaves only the primary selection, or collapses it when it is alone.
void editor_collapse(Editor *ed);
void editor_add_cursor_vertical(Editor *ed, int direction);
// Grows the primary selection to the syntax node around it, and back.
void editor_select_larger_node(Editor *ed);
void editor_select_smaller_node(Editor *ed);
// Each selection grows to whole lines, with their line break; one line further when it is
// whole lines already.
void editor_expand_to_line(Editor *ed);
// Each selection grows to the inside of the brackets around it, ( [ or {, and to the brackets
// themselves when it is their inside already; again to the next brackets out. With a syntax
// tree, brackets in strings and comments do not count. False when no selection grew.
bool editor_expand_to_brackets(Editor *ed);
// Each selection grows to the lines around it indented at least as deep as its least indented
// line (blank lines between them too), then to those of the level around. False when none grew.
bool editor_expand_to_indentation(Editor *ed);
// HTML, XML or JSX (see editor/html_tags.h): each selection grows to the inside of the element
// around it, then to the element with its tags, then to the next element out.
bool editor_expand_to_tag(Editor *ed, bool jsx, bool xml);
// Selects the word under the cursor, then each next occurrence of it.
void editor_select_next_occurrence(Editor *ed);
// Like editor_select_next_occurrence, but the primary selection is dropped as the next
// occurrence is selected: an occurrence that should stay as it is is skipped.
void editor_skip_occurrence(Editor *ed);
// At most this many selections are made by the commands below.
#define EDITOR_MAX_SELECTIONS 10000
// A selection on every occurrence of the primary selection's text, or of the word under the
// cursor as a whole word. The primary stays on the occurrence it was on. Returns how many.
u32 editor_select_all_occurrences(Editor *ed);
// A selection on every match of the search (editor_find_set). Returns how many.
u32 editor_find_select_all(Editor *ed);
// A column (rectangular) selection: one selection per display row from tail to head, between
// their columns. Rows that end before the left column are left out, unless the rectangle has
// no width. Columns past the end of a row are kept as the selections' goal, so moving on
// keeps the column.
void editor_select_columns(Editor *ed, DisplayPoint tail, DisplayPoint head);
// Grows the column selection by one row or one column (MOVE_UP, MOVE_DOWN, MOVE_LEFT,
// MOVE_RIGHT), starting from the primary selection when there is no column selection.
void editor_extend_columns(Editor *ed, Motion motion);

void editor_move(Editor *ed, Motion motion, bool extend);

// --- editing ---
// Typed text: replaces the selections, closes brackets, steps over closers.
void editor_type(Editor *ed, Str text);
// Inserts text as is at every selection.
void editor_insert(Editor *ed, Str text);
void editor_newline(Editor *ed);
void editor_tab(Editor *ed);
void editor_indent_lines(Editor *ed, bool outdent);
// Comments or uncomments the lines of the selections with a line comment
// marker ("//", "#"), as one edit. When every line that is not blank starts
// with the marker it is taken away, with one space after it. Otherwise it goes
// at the smallest indentation of those lines, followed by a space, and blank
// lines are left alone (unless every line is blank).
void editor_toggle_line_comment(Editor *ed, Str marker);
// Line commands, each one edit for undo, with every selection's lines taken
// once (lines next to each other move together):
// moves the lines of the selections one line down or up, selections with them;
// does nothing when a block is at the end (or start) of the text.
void editor_move_lines(Editor *ed, bool down);
// Copies the lines below themselves; down puts the selections on the copy.
void editor_duplicate_lines(Editor *ed, bool down);
// Deletes the lines of the selections; cursors keep their column.
void editor_delete_lines(Editor *ed);
// Joins each selection's lines, or a cursor's line with the next: the line
// break and the next line's indentation become one space (none next to a
// blank line).
void editor_join_lines(Editor *ed);
// Opens a line below (or above) each cursor's line, with its indentation, and
// puts the cursor there.
void editor_insert_line(Editor *ed, bool above);
// Changes the case of each selection, or of the word at a cursor (see text_change_case).
void editor_change_case(Editor *ed, TextCase c);
// With cursors only: swaps the characters on either side of each one and moves past them (the
// two before it at the end of a line). With two selections or more, none empty: each takes the
// text of the one before, the first the last one's. False, changing nothing, otherwise.
bool editor_transpose(Editor *ed);
// Fills the lines of each selection, or the paragraph of each cursor (the lines around it that
// are not blank), up to the column of options (see text_wrap_paragraphs), as one edit.
void editor_wrap_paragraphs(Editor *ed, WrapOptions options);
// Sorts, reverses or removes duplicates among the lines of each selection (runs of adjacent
// lines together); the lines end up selected. A single line is left alone.
void editor_order_lines(Editor *ed, LineOrder order);
// Removes blanks at the end of lines: of every line when whole, otherwise of the lines of the
// selections. With keep_breaks, two or more spaces after text stay (a Markdown line break).
// Returns true when something changed.
bool editor_trim_trailing_whitespace(Editor *ed, bool whole, bool keep_breaks);
// Adds a line break at the end of text that does not end with one. True when it did.
bool editor_ensure_final_newline(Editor *ed);
// Wraps each selection in open and close ("/*", "*/"), or the text of its
// line for a cursor; takes them away when that text is wrapped already.
void editor_toggle_block_comment(Editor *ed, Str open, Str close);
// Deletes the selections, or from each cursor along the motion.
void editor_delete(Editor *ed, Motion motion);
void editor_undo(Editor *ed);
void editor_redo(Editor *ed);
// Soft undo goes back one change of selections (a move, a click, a search) or one undo step,
// whichever came last; soft redo goes forward again. With nothing of the kind, they are
// editor_undo and editor_redo. An undo or a redo that is not soft forgets the soft steps.
void editor_soft_undo(Editor *ed);
void editor_soft_redo(Editor *ed);
// The edits made from begin to end are one undo step, as a macro played back is. An undo
// or a redo in between closes the step so far, and the edits after it make another.
void editor_group_begin(Editor *ed);
void editor_group_end(Editor *ed);

// Applies replacements prepared elsewhere (sorted, not overlapping) as one
// undo step. Selections stay on the text they were on.
void editor_apply(Editor *ed, const Replacement *edits, u32 count);

// Accepts a completion: replaces `before` bytes before the primary cursor and
// `after` bytes after it with the snippet's text, at every cursor preceded by
// the same text. The snippet's tab stops become active in every copy: a stop
// selects its place in each of them at once.
void editor_complete(Editor *ed, u32 before, u32 after, const Snippet *snippet);
// Expands source at the indentation of the primary cursor's line. With ctx, variables take
// their values from it, and from the primary selection: TM_SELECTED_TEXT, TM_CURRENT_LINE,
// TM_CURRENT_WORD, TM_LINE_INDEX and CURSOR_INDEX are filled in here. NULL: variables give
// their defaults.
Snippet editor_expand_snippet(Editor *ed, Arena *arena, Str source, const SnippetContext *ctx);
// Moves to the next (or previous) tab stop, after writing again the transformations of the
// stop being left (snippet_transform). False when no snippet is active.
bool editor_snippet_next(Editor *ed, bool backward);
// Whether a snippet's tab stops are being filled in.
bool editor_snippet_active(const Editor *ed);
void editor_snippet_end(Editor *ed);
// Text of a range.
Str editor_text(const Editor *ed, Arena *arena, u32 start, u32 end);
// Start of the identifier that ends at offset.
u32 editor_word_start(const Editor *ed, u32 offset);

// Text of the selections (one per line). With only empty selections, the
// whole line of each cursor. cut also deletes it.
Str editor_copy(Editor *ed, Arena *arena, bool cut);
void editor_paste(Editor *ed, Str text);

// --- find ---
// Sets the search; an empty query clears it. Returns false and sets *error
// (may be NULL) for an invalid regular expression.
bool editor_find_set(Editor *ed, Str query, u32 flags, const char **error);
u32 editor_find_count(Editor *ed);
// Matches intersecting [start, end), for highlighting. Returns how many were
// written to out (at most max).
u32 editor_find_in_range(Editor *ed, u32 start, u32 end, SelRange *out, u32 max);
// Selects the next (or previous) match from the cursor, wrapping around.
bool editor_find_next(Editor *ed, bool backward);
// Index of the match that is currently selected, or -1.
i32 editor_find_current(Editor *ed);
// Replaces the selected match and moves on, or every match ($1 stands for a
// group of a regular expression, see text/search.h). Returns the
// number of replacements.
u32 editor_replace(Editor *ed, Str replacement, bool all);

// --- brackets and folds ---
// Offsets of the bracket at the primary cursor and of its partner.
bool editor_matching_bracket(Editor *ed, u32 *open, u32 *close);
void editor_jump_to_bracket(Editor *ed);
// Folds the block that starts on the cursor's line, or unfolds it when it is
// folded. The block comes from the syntax tree, or from indentation (the
// deeper-indented lines below) when there is none.
void editor_toggle_fold(Editor *ed);

#endif
