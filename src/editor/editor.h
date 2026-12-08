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
void editor_set_page_rows(Editor *ed, u32 rows);
// When set, every selection change is published through the buffer.
void editor_set_publish_selections(Editor *ed, bool publish);

// The buffer's syntax tree, when it has one (not owned; may be NULL). With it,
// new lines indent by the syntax, folds follow blocks, and the selection can
// grow and shrink by syntax node.
void editor_set_syntax(Editor *ed, Syntax *syntax);

// --- selections ---
u32 editor_sel_count(const Editor *ed);
SelRange editor_sel(const Editor *ed, u32 index);
// The selection that was added last; it is the one the view follows.
SelRange editor_primary(const Editor *ed);
void editor_set_cursor(Editor *ed, u32 offset);
// Selects from tail to head (in either order).
void editor_select(Editor *ed, u32 tail, u32 head);
void editor_add_selection(Editor *ed, u32 tail, u32 head);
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
// Selects the word under the cursor, then each next occurrence of it.
void editor_select_next_occurrence(Editor *ed);

void editor_move(Editor *ed, Motion motion, bool extend);

// --- editing ---
// Typed text: replaces the selections, closes brackets, steps over closers.
void editor_type(Editor *ed, Str text);
// Inserts text as is at every selection.
void editor_insert(Editor *ed, Str text);
void editor_newline(Editor *ed);
void editor_tab(Editor *ed);
void editor_indent_lines(Editor *ed, bool outdent);
// Deletes the selections, or from each cursor along the motion.
void editor_delete(Editor *ed, Motion motion);
void editor_undo(Editor *ed);
void editor_redo(Editor *ed);

// Applies replacements prepared elsewhere (sorted, not overlapping) as one
// undo step. Selections stay on the text they were on.
void editor_apply(Editor *ed, const Replacement *edits, u32 count);

// Accepts a completion: replaces `before` bytes before the primary cursor and
// `after` bytes after it with the snippet's text, at every cursor preceded by
// the same text. With a single cursor the snippet's tab stops become active.
void editor_complete(Editor *ed, u32 before, u32 after, const Snippet *snippet);
// Expands source at the indentation of the primary cursor's line.
Snippet editor_expand_snippet(Editor *ed, Arena *arena, Str source);
// Moves to the next (or previous) tab stop. False when no snippet is active.
bool editor_snippet_next(Editor *ed, bool backward);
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
