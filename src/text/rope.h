// text/rope: text stored as the leaves of a metric tree.
//
// Offsets are bytes of UTF-8. Chunk boundaries always fall between code
// points, and a rope clone is an O(1) immutable snapshot.
#ifndef WYE_ROPE_H
#define WYE_ROPE_H

#include "base/base.h"
#include "base/str.h"
#include "text/tree.h"

#define ROPE_CHUNK_MAX 127

// Aggregated text metrics. Sizes are 32-bit: a rope holds at most 4 GiB.
typedef struct TextSummary {
    u32 bytes;
    u32 chars;           // code points
    u32 utf16;           // UTF-16 code units
    u32 lines;           // number of '\n'
    u32 last_line_bytes; // bytes after the last '\n'
    u32 last_line_utf16;
} TextSummary;

// Row and column, both zero-based. Column is in bytes.
typedef struct TextPoint {
    u32 row;
    u32 col;
} TextPoint;

// Row and column in UTF-16 code units (what the Language Server Protocol uses).
typedef struct TextPointUtf16 {
    u32 row;
    u32 col;
} TextPointUtf16;

typedef struct Rope {
    Tree tree;
} Rope;

TextSummary text_summarize(Str s);
void text_summary_add(TextSummary *acc, const TextSummary *s);

Rope rope_new(void);
Rope rope_from_str(Str s);
Rope rope_clone(const Rope *rope);
void rope_free(Rope *rope);

u32 rope_len(const Rope *rope);
TextSummary rope_summary(const Rope *rope);
// Number of rows: newlines + 1.
u32 rope_line_count(const Rope *rope);

void rope_append(Rope *rope, Str s);
// Concatenates `other` after rope; takes ownership of other.
void rope_append_rope(Rope *rope, Rope other);
// Splits at a byte offset (clamped). Consumes `rope`.
void rope_split(Rope *rope, u32 offset, Rope *left, Rope *right);
// Replaces [start, end) with s.
void rope_replace(Rope *rope, u32 start, u32 end, Str s);
// Inserts `piece` at offset; takes ownership of piece.
void rope_insert_rope(Rope *rope, u32 offset, Rope piece);
// Removes [start, end) and returns it as a rope.
Rope rope_remove(Rope *rope, u32 start, u32 end);
Rope rope_slice(const Rope *rope, u32 start, u32 end);

// Copies [start, end) into out (which must hold end - start bytes).
u32 rope_read(const Rope *rope, u32 start, u32 end, char *out);
// The stored run of bytes that starts at offset (empty at the end of the text).
// The pointer stays valid as long as this rope, or any clone of it, is alive.
Str rope_chunk_at(const Rope *rope, u32 offset);
// Whole text as a NUL-terminated arena string.
Str rope_to_str(const Rope *rope, Arena *arena);
bool rope_eq(const Rope *a, const Rope *b);

// Summary of the prefix [0, offset).
TextSummary rope_summary_at(const Rope *rope, u32 offset);
TextPoint rope_offset_to_point(const Rope *rope, u32 offset);
TextPointUtf16 rope_offset_to_point_utf16(const Rope *rope, u32 offset);
// Out-of-range rows map to the end of the text, columns clamp to the line.
u32 rope_point_to_offset(const Rope *rope, TextPoint point);
u32 rope_point_utf16_to_offset(const Rope *rope, TextPointUtf16 point);
// The byte offset with `units` UTF-16 code units (rope_offset_of_chars: code points) of the
// text before it, in O(log n). Past the end it is the end; inside a surrogate pair it is the
// start of the pair's code point. The other way is rope_summary_at(...).utf16 or .chars.
u32 rope_offset_of_utf16(const Rope *rope, u32 units);
u32 rope_offset_of_chars(const Rope *rope, u32 chars);
// Offset of the first byte of a row, and of its end (before the '\n').
u32 rope_line_start(const Rope *rope, u32 row);
u32 rope_line_end(const Rope *rope, u32 row);
// Moves an offset down (or up, when round_up) to a code point boundary.
u32 rope_clip(const Rope *rope, u32 offset, bool round_up);

// Iterates the chunks covering [start, end).
typedef struct RopeIter {
    TreeCursor cursor;
    u32 pos; // offset of the next byte to yield
    u32 end;
    u32 chunk_start;
} RopeIter;

void rope_iter_init(RopeIter *it, const Rope *rope, u32 start, u32 end);
bool rope_iter_next(RopeIter *it, Str *chunk);

void rope_check(const Rope *rope);

#endif
