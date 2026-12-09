// predict/history: what the person changed lately, for the model that predicts the next
// edit. Headless.
//
// Local edits are grouped in bursts: one stretch of typing in one place. A burst starts
// with the text as it was and ends after a second without typing, when the typing moves
// more than eight lines away or to another file, or when history_break says that
// something else changed the text (a remote edit, a reload, formatting). The last eight
// bursts are kept, each as the lines before and after with two lines around them.
#ifndef WYE_PREDICT_HISTORY_H
#define WYE_PREDICT_HISTORY_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"
#include "text/rope.h"

#define HISTORY_MAX 8
#define HISTORY_IDLE_MS 1000
#define HISTORY_FAR_ROWS 8
#define HISTORY_CONTEXT_ROWS 2
#define HISTORY_MAX_BYTES KB(2)

typedef struct HistoryEdit {
    Str path;
    Str before, after; // whole lines, the last without its line end
    u32 row;           // of the first of those lines, in both texts
} HistoryEdit;

typedef struct History History;

History *history_new(void);
void history_free(History *h);

// A local edit. `before` and `after` are the whole text around it; rows first to last of
// `after` hold everything that changed (for a deletion, the row it happened on).
void history_edit(History *h, Str path, const Rope *before, const Rope *after, u32 first_row,
                  u32 last_row, u64 now_ms);
// Ends the burst being typed, if any.
void history_break(History *h);
// Ends it once the typing has paused.
void history_tick(History *h, u64 now_ms);
// Forgets a file's open burst (the file was closed).
void history_forget(History *h, Str path);

// The bursts, oldest first, the one being typed last; those that came to nothing or are
// too long are left out. Strings are in the arena. Returns how many.
u32 history_edits(const History *h, Arena *arena, HistoryEdit *out, u32 max);
// The text of a file before the burst being typed in it, or NULL when there is none.
const Rope *history_before(const History *h, Str path);

#endif
