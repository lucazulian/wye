// predict/prompt: the text sent to a model that predicts the next edit, and what its answer
// means. Pure functions. Headless.
//
// The model sees the recent edits and rewrites a window of lines around the cursor; the
// difference between the window and its answer is the predicted edit. Two formats:
// Sweep's (the window is written again whole) and Zeta 2.1's (the window is cut by numbered
// markers and only the part between two of them is written). The answer is untrusted text.
#ifndef WYE_PREDICT_PROMPT_H
#define WYE_PREDICT_PROMPT_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"
#include "predict/history.h"
#include "text/buffer.h"

#define PREDICT_WINDOW_ROWS 10        // above and below the cursor's line
#define PREDICT_WINDOW_BYTES KB(2)
#define PREDICT_EXCERPT_ROWS 160
#define PREDICT_EXCERPT_STEP 40       // an excerpt starts at a multiple of this
#define PREDICT_MARK_ROWS 8           // Zeta: lines between two markers
#define PREDICT_MAX_MARKERS 8
#define PREDICT_MAX_ADDED_ROWS 20
#define PREDICT_NO_CURSOR UINT32_MAX

typedef enum PredictFormat { PREDICT_SWEEP, PREDICT_ZETA2_1 } PredictFormat;

// "sweep" or "zeta2_1".
bool predict_format_parse(Str name, PredictFormat *out);
const char *predict_format_name(PredictFormat f);

// The lines to rewrite: whole lines around the cursor, without the last one's line end.
typedef struct PredictWindow {
    u32 start, end;  // bytes of the text
    u32 first_row, rows;
} PredictWindow;

// False when the cursor's line alone is longer than a window may be.
bool predict_window(const Rope *text, u32 cursor, PredictWindow *out);
// The first row of the excerpt that holds a cursor's window.
u32 predict_excerpt_start(u32 cursor_row);

typedef struct PredictInput {
    PredictFormat format;
    Str path;
    Str window;
    u32 cursor;        // a byte of the window
    Str original;      // the window before the last burst of typing (the same when none)
    Str excerpt;       // Sweep: lines of the file as they were when typing began
    Str before, after; // Zeta: the file before and after the window
    const HistoryEdit *edits; // oldest first
    u32 edit_count;
    u32 max_tokens; // of the prompt, counted as bytes / 3
} PredictInput;

typedef struct PredictPrompt {
    Str text;
    const char *stops[4];
    u32 stop_count;
    // Zeta: where in the window each marker stands (marker 1 first).
    u32 markers[PREDICT_MAX_MARKERS];
    u32 marker_count;
} PredictPrompt;

// False when no prompt can be made: the text holds one of the format's own tokens, or the
// window alone is over the budget.
bool predict_prompt(Arena *arena, const PredictInput *in, PredictPrompt *out);

typedef enum PredictVerdict {
    PREDICT_OK,
    PREDICT_CUT,     // the answer stopped at the length limit
    PREDICT_UTF8,    // not valid UTF-8
    PREDICT_TOKEN,   // a special token in the text
    PREDICT_FORMAT,  // not shaped as the format says
    PREDICT_SAME,    // changes nothing
    PREDICT_BLANKS,  // changes only blanks at the ends of lines
    PREDICT_UNDO,    // takes back what was just typed
    PREDICT_LONG,    // adds too many lines
} PredictVerdict;

const char *predict_verdict_name(PredictVerdict v);

typedef struct PredictResult {
    Replacement *edits; // in bytes of the window, sorted, not overlapping
    u32 count;
    Str window;  // the window after them
    u32 cursor;  // where the model leaves the cursor in it, or PREDICT_NO_CURSOR
} PredictResult;

// `cut_short`: the server said the answer hit the length limit.
PredictVerdict predict_parse(Arena *arena, const PredictInput *in, const PredictPrompt *prompt,
                             Str answer, bool cut_short, PredictResult *out);

// The changes that turn one text into another: changed lines, each cut down to what differs
// inside it, at grapheme boundaries.
void predict_diff(Arena *arena, Str old_text, Str new_text, Replacement **out, u32 *count);

#endif
