// text/multibuffer: one text made of excerpts from several buffers.
//
// The excerpts are laid out in a buffer of their own, so an editor works on it
// like on any other. An edit there is passed on to the buffer the excerpt
// comes from; a change made elsewhere arrives with multi_sync. Between the
// excerpts are empty lines for headers, which cannot be edited.
#ifndef WYE_MULTIBUFFER_H
#define WYE_MULTIBUFFER_H

#include "text/buffer.h"

typedef struct MultiBuffer MultiBuffer;

typedef enum ExcerptGap {
    GAP_FILE,   // the first excerpt of a file: a blank line and a header line
    GAP_PART,   // another part of it: a separator line
    GAP_JOINED, // directly below the previous excerpt
} ExcerptGap;

typedef enum ExcerptKind {
    EXCERPT_TEXT,
    EXCERPT_ADDED,   // lines the diff view shows as new
    EXCERPT_DELETED, // text that is no longer in the source: cannot be edited
} ExcerptKind;

typedef struct Excerpt {
    Buffer *source;
    void *owner; // whatever the caller gave
    ExcerptGap gap;
    ExcerptKind kind;
    u32 start, end;   // in the multibuffer
    u32 source_start; // where `start` is in the source (deleted text: where it was)
} Excerpt;

MultiBuffer *multi_new(void);
void multi_free(MultiBuffer *m);
Buffer *multi_buffer(const MultiBuffer *m);
// Appends rows [first_row, last_row] of source. The source must outlive m.
void multi_add(MultiBuffer *m, Buffer *source, void *owner, u32 first_row, u32 last_row,
               ExcerptGap gap, ExcerptKind kind);
// Appends text that was removed from the source before `row`.
void multi_add_deleted(MultiBuffer *m, Buffer *source, void *owner, u32 row, Str text,
                       ExcerptGap gap);
void multi_clear(MultiBuffer *m);

u32 multi_count(const MultiBuffer *m);
Excerpt multi_excerpt(const MultiBuffer *m, u32 index);
// The excerpt that holds an offset, or whose header lines do. -1 when empty.
i32 multi_excerpt_at(const MultiBuffer *m, u32 offset);
// The place in the source an offset stands for: false on a header.
bool multi_to_source(const MultiBuffer *m, u32 offset, Excerpt *excerpt, u32 *source_offset);
// Where a place of a source is shown, if it is.
bool multi_from_source(const MultiBuffer *m, const Buffer *source, u32 offset, u32 *out);
// Shows more lines of the source above and below the excerpt at offset.
void multi_expand(MultiBuffer *m, u32 offset, u32 lines);

// Brings in what changed in the sources. True when something did; *first
// (may be NULL) is where.
bool multi_sync(MultiBuffer *m, u32 *first);
// Undoes the last edit made through the multibuffer, in every source it
// touched and that was not edited elsewhere since. Returns how many.
u32 multi_undo(MultiBuffer *m, bool redo);
bool multi_can_undo(const MultiBuffer *m, bool redo);
// An edit was refused since the last call: it touched a header, or text of
// more than one excerpt.
bool multi_refused(MultiBuffer *m);

void multi_check(MultiBuffer *m);

#endif
