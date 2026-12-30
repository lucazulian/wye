// display/display_map: from buffer text to rows and columns on screen.
//
// The display map answers "what is on display row N" and converts between
// buffer offsets and display points. It applies, in this order:
//   folds   - hidden runs of lines
//   inlays  - text shown inside a line that is not in the buffer
//   tabs    - expanded to the next tab stop
//   wrap    - long lines broken into several display rows
//
// Columns are cells of a monospace grid: a cluster takes one cell, or two
// for wide characters and emoji. A metric tree with one item per buffer line
// (its number of display rows) makes row lookups O(log n); the map follows
// the buffer by replaying its text-edit log, so only edited lines are redone.
#ifndef WYE_DISPLAY_MAP_H
#define WYE_DISPLAY_MAP_H

#include "base/arena.h"
#include "base/base.h"
#include "text/buffer.h"

// Bytes of a line that are laid out; the rest of a longer line is not shown.
#define DMAP_MAX_LINE 16384

typedef struct DisplayPoint {
    u32 row;
    u32 col;
} DisplayPoint;

typedef enum ClusterKind { CLUSTER_TEXT, CLUSTER_TAB, CLUSTER_INLAY } ClusterKind;

// One grapheme cluster placed on a display row.
typedef struct DisplayCluster {
    u32 offset; // buffer offset (for inlays: where the inlay is attached)
    u32 len;    // buffer bytes covered; 0 for inlays
    u32 col;
    u8 width; // cells
    u8 kind;
    u32 segment; // which display row of the line this cluster is on
    Str text;    // bytes to draw (empty for tabs)
} DisplayCluster;

typedef struct DisplayRow {
    u32 buffer_row;
    u32 segment;      // 0 for the first display row of a line
    u32 start, end;   // buffer offsets covered by this row
    bool line_end;    // the row ends its buffer line
    bool fold_marker; // lines after this one are folded away
    const DisplayCluster *clusters;
    u32 count;
    u32 width; // cells used
} DisplayRow;

typedef struct InlaySpec {
    u32 offset;
    Str text; // no newlines
} InlaySpec;

typedef struct DisplayMap DisplayMap;

DisplayMap *dmap_new(Buffer *buf);
void dmap_free(DisplayMap *dm);

void dmap_set_tab_width(DisplayMap *dm, u32 columns);
// 0 disables wrapping.
void dmap_set_wrap_width(DisplayMap *dm, u32 columns);
u32 dmap_wrap_width(const DisplayMap *dm);

// Catches up with the buffer. Call after edits and before any query below.
void dmap_sync(DisplayMap *dm);

u32 dmap_row_count(const DisplayMap *dm);
// Lays out one display row. Cluster data lives in the arena.
bool dmap_row(const DisplayMap *dm, u32 display_row, Arena *arena, DisplayRow *out);
// Lays out up to `count` rows from `first` on, each line once, and returns how many there were:
// for many rows of which only the beginning is looked at. Without wrapping, no more than the
// first `max_bytes` bytes of a line are laid out, and its row ends there.
u32 dmap_row_starts(const DisplayMap *dm, u32 first, u32 count, u32 max_bytes, Arena *arena,
                    DisplayRow *out);
// With BIAS_LEFT an offset at a wrap point belongs to the end of the upper
// row, with BIAS_RIGHT to the start of the lower one.
DisplayPoint dmap_offset_to_point(const DisplayMap *dm, u32 offset, Bias bias);
// Columns past the end of a row clamp to its end; a column inside a wide
// cluster maps to its start.
u32 dmap_point_to_offset(const DisplayMap *dm, DisplayPoint point);
// First display row of a buffer row (for a folded row: the row of its fold).
u32 dmap_buffer_row_to_display(const DisplayMap *dm, u32 buffer_row);

// Folds hide the lines after start_row up to and including end_row.
bool dmap_fold(DisplayMap *dm, u32 start_row, u32 end_row);
// Removes the folds that hide or start at this buffer row. True if any did.
bool dmap_unfold(DisplayMap *dm, u32 buffer_row);
bool dmap_is_fold_start(const DisplayMap *dm, u32 buffer_row);
// Buffer rows of a fold: the first one shows, the others are hidden.
typedef struct FoldRows {
    u32 first, last;
} FoldRows;
// The outermost fold that starts at or hides this buffer row.
bool dmap_fold_range(const DisplayMap *dm, u32 buffer_row, FoldRows *out);
// The folds lying wholly within rows first to last, nested ones included.
FoldRows *dmap_folds_in(const DisplayMap *dm, u32 first, u32 last, Arena *arena, usize *count);
// Removes those folds and shows their lines again.
void dmap_unfold_range(DisplayMap *dm, u32 first, u32 last);
bool dmap_is_hidden(const DisplayMap *dm, u32 buffer_row);

// Replaces the set of inlays (the map copies the text and anchors each one).
void dmap_set_inlays(DisplayMap *dm, const InlaySpec *inlays, u32 count);
// The same for one owner's inlays, leaving those of the others: hints from a language
// server and a predicted edit do not erase each other. dmap_set_inlays is owner 0.
// DMAP_INLAYS_SWATCH: the room an editor leaves before a color for a square of it.
enum { DMAP_INLAYS_HINTS, DMAP_INLAYS_PREDICTION, DMAP_INLAYS_SWATCH, DMAP_INLAY_OWNERS };
void dmap_set_inlays_of(DisplayMap *dm, u32 owner, const InlaySpec *inlays, u32 count);

void dmap_check(const DisplayMap *dm);

#endif
