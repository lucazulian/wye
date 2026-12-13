// workspace/rebase: the todo list of `git rebase -i`, as git writes it in
// .git/rebase-merge/git-rebase-todo and hands it to GIT_SEQUENCE_EDITOR.
//
//   pick 8b7f1d9 # Add the parser          (git before 2.50 has no "# ")
//   squash b488fab # Fix a typo
//   exec make test
//   # a comment
//
// rebase_parse reads the text into entries, the functions below change them, rebase_serialize
// writes the text git reads back. Nothing here runs git.
//
// The lines that pick a commit (pick, reword, edit, squash, fixup, drop, or their first
// letters, followed by a hash) can be given another action and moved. Every other command
// (exec, break, label, reset, merge, update-ref, noop, `fixup -C`, a pick of something that is
// not a hash, a line git itself would refuse) is kept as it is: it cannot be changed or moved,
// though commits can be moved past it, and it is written back unchanged. Comments (the first
// character that is not a blank is '#') and blank lines are dropped; a comment character set
// with core.commentChar is not known here.
//
// The text is untrusted: subjects are other people's words. Entries point into the text
// parsed, which must outlive them.
#ifndef WYE_REBASE_H
#define WYE_REBASE_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"

// A todo larger than this, or with more entries, is not read.
#define REBASE_MAX_BYTES ((usize)16 * 1024 * 1024)
#define REBASE_MAX_ENTRIES 100000

typedef enum RebaseAction {
    REBASE_PICK,
    REBASE_REWORD,
    REBASE_EDIT,
    REBASE_SQUASH,
    REBASE_FIXUP,
    REBASE_DROP,
    REBASE_OTHER, // a line kept as it is
} RebaseAction;

typedef struct RebaseEntry {
    RebaseAction action;
    Str hash;    // as abbreviated in the text: 4 to 64 hexadecimal digits; empty for REBASE_OTHER
    Str subject; // the commit's subject, without git's "# "; empty for REBASE_OTHER
    // For a commit, what follows the hash; for REBASE_OTHER the whole line. Without the blanks
    // around it or its line break.
    Str text;
} RebaseEntry;

typedef Array(RebaseEntry) RebaseTodo;

// The entries of text, in order; `out` is cleared first, and freed with array_free. Returns
// false, with no entry, when the text is beyond the limits above.
bool rebase_parse(Str text, RebaseTodo *out);

// The word git writes for an action ("pick"); empty for REBASE_OTHER.
Str rebase_action_name(RebaseAction action);

// Gives a commit another action. False when index is not an entry, the entry is REBASE_OTHER
// or the action is.
bool rebase_set_action(RebaseTodo *todo, u32 index, RebaseAction action);

// Moves a commit so that it becomes entry `to`; the entries between the two places shift by
// one. Up is rebase_move(todo, i, i - 1), down i + 1. False, with nothing changed, when either
// is not an entry or the entry moved is REBASE_OTHER.
bool rebase_move(RebaseTodo *todo, u32 from, u32 to);

typedef enum RebaseProblem {
    REBASE_OK,
    // No entry does anything: the list is empty, or holds nothing but drops and noops. git
    // takes a list of drops (the commits are gone) and aborts on an empty one; the
    // application asks first.
    REBASE_NOTHING_TO_DO,
    // A squash or fixup with nothing before it to meld into: git refuses the list. *index is
    // the entry.
    REBASE_NO_PREVIOUS_COMMIT,
} RebaseProblem;

// Why the list cannot be run as it is. As in git, a squash or fixup is in order after any
// entry other than a drop or a noop, an exec or a label included. index may be NULL; it is set
// to 0 when there is no entry to name.
RebaseProblem rebase_validate(const RebaseTodo *todo, u32 *index);
// A sentence for the person; empty for REBASE_OK.
Str rebase_problem_text(RebaseProblem problem);

// The text for git, in arena: one entry per line, each with its newline, actions as whole
// words. Parsed again it gives the same entries.
Str rebase_serialize(const RebaseTodo *todo, Arena *arena);

#endif
