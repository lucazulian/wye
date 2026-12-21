// text/buffer: the CRDT text buffer.
//
// A buffer is one replica of a document. Every edit, local or remote, is an
// Operation: local edits produce one, remote ones are applied with buf_apply.
// Replicas that have applied the same set of operations hold the same text,
// whatever the order of delivery.
//
// Model:
//  - Text is a sequence of fragments. A fragment is a slice of one insertion,
//    identified by the insertion's id and an offset inside it. Deleting text
//    hides fragments instead of removing them; hidden text moves to a second
//    rope so it can come back on undo.
//  - Operation ids are Lamport timestamps (replica, value), totally ordered by
//    value then replica. Each operation carries the version vector its author
//    had seen; it is applied only once those dependencies are present.
//  - An edit addresses its range in the "full" coordinate space of its
//    version: visible and hidden text of every fragment that version knew.
//    That space never shrinks, so the range means the same on every replica.
//  - Positions that must survive edits are Anchors, never offsets.
#ifndef WYE_BUFFER_H
#define WYE_BUFFER_H

#include "base/array.h"
#include "base/base.h"
#include "base/str.h"
#include "text/rope.h"
#include "text/tree.h"

#define REPLICA_MAX 65535u

// Lamport timestamp. Replica 0 / value 0 is the base text every replica of a
// document starts from; real replicas use ids >= 1.
typedef struct OpId {
    u32 replica;
    u32 value;
} OpId;

static inline u64 opid_key(OpId id) {
    return ((u64)id.value << 32) | id.replica;
}
static inline bool opid_eq(OpId a, OpId b) {
    return a.replica == b.replica && a.value == b.value;
}

// Version vector: for each replica, the largest Lamport value seen from it.
typedef struct Version {
    u32 *values; // indexed by replica id
    u32 len;
    u32 cap;
} Version;

void version_free(Version *v);
Version version_clone(const Version *v);
bool version_observed(const Version *v, OpId id);
void version_observe(Version *v, OpId id);
// True when a has seen everything b has.
bool version_includes(const Version *a, const Version *b);
bool version_eq(const Version *a, const Version *b);

typedef enum Bias { BIAS_LEFT = 0, BIAS_RIGHT = 1 } Bias;

// A position attached to a character of an insertion: it stays put relative
// to that text as the document changes around it. With BIAS_LEFT the anchor
// follows the character before it, with BIAS_RIGHT the one after.
typedef struct Anchor {
    OpId ins;
    u32 offset;
    u32 bias;
} Anchor;

#define ANCHOR_MIN ((Anchor){{UINT32_MAX, 0}, 0, BIAS_LEFT})  // always the start
#define ANCHOR_MAX ((Anchor){{UINT32_MAX, 1}, 0, BIAS_RIGHT}) // always the end

typedef struct Selection {
    Anchor start;
    Anchor end;
    u32 reversed; // the cursor is at start rather than end
} Selection;

typedef struct UndoCount {
    OpId edit;
    u32 count; // odd: undone, even: (re)done
} UndoCount;

typedef enum OpKind { OP_EDIT = 1, OP_UNDO = 2, OP_SELECTIONS = 3 } OpKind;

typedef struct Operation {
    OpKind kind;
    OpId id;
    Version version; // what the author had seen before this operation
    // OP_EDIT: replace [start, end) (full offsets relative to `version`) with text.
    u32 start, end;
    char *text;
    u32 text_len;
    // OP_UNDO: new undo counts for a set of edits.
    UndoCount *counts;
    u32 count_len;
    // OP_SELECTIONS: the author's current selections.
    Selection *selections;
    u32 selection_len;
} Operation;

Operation *op_clone(const Operation *op);
void op_free(Operation *op);
// Binary wire format (text/op_codec.c).
void op_encode(const Operation *op, ByteBuf *out);
// Decodes one operation from data; NULL when malformed. *consumed gets its size.
Operation *op_decode(const u8 *data, usize len, usize *consumed);
bool op_eq(const Operation *a, const Operation *b);

// Immutable view of a buffer at one moment. Cheap to take (three reference
// count bumps and a small copy) and safe to read from another thread.
typedef struct BufferSnapshot {
    Rope text;
    Tree fragments;
    Tree index;
    Version version;
} BufferSnapshot;

void snapshot_free(BufferSnapshot *snap);
Anchor snapshot_anchor_at(const BufferSnapshot *snap, u32 offset, Bias bias);
// Resolves an anchor to an offset. Returns false (and the end of the text)
// when the anchor refers to an insertion this snapshot has not seen.
bool snapshot_anchor_resolve(const BufferSnapshot *snap, Anchor anchor, u32 *offset);
// The first stretch of the visible range [from, end) that was inserted by operations `seen`
// does not include: what was typed since a snapshot of that version was taken. False when
// there is none.
bool snapshot_next_unseen(const BufferSnapshot *snap, const Version *seen, u32 from, u32 end,
                          u32 *start, u32 *stop);

typedef struct Buffer Buffer;

typedef enum ApplyResult {
    APPLY_OK,
    APPLY_DEFERRED,  // waiting for operations it depends on
    APPLY_DUPLICATE, // already applied
    APPLY_INVALID,   // malformed; ignored
} ApplyResult;

Buffer *buf_new(u32 replica, Str base_text);
// Moves the base text of `from`, a buffer just made by buf_new, into `buf`, an empty buffer
// nothing was ever written to, as if `buf` had been made with it: this is how a file read on
// another thread reaches the buffer its views already show. Logs one text edit, the insertion
// of the whole text, for what follows the buffer; `buf` keeps its replica, version, selections,
// filter and listener. False (and nothing done) when either buffer is not in that state.
// `from` is left empty, to be freed.
bool buf_adopt_base(Buffer *buf, Buffer *from);
void buf_free(Buffer *buf);

u32 buf_replica(const Buffer *buf);
const Rope *buf_text(const Buffer *buf);
u32 buf_len(const Buffer *buf);
const Version *buf_version(const Buffer *buf);
// The same without the operations that only move cursors: what the text is made of.
const Version *buf_edit_version(const Buffer *buf);
// The text the buffer was created with: base text plus every operation (below)
// rebuilds the buffer anywhere.
Str buf_base_text(const Buffer *buf);
BufferSnapshot buf_snapshot(const Buffer *buf);

// Replaces the visible range [start, end) with text. Offsets are clamped and
// moved to code point boundaries; text must be valid UTF-8. Returns the
// operation to broadcast (owned by the buffer), or NULL when nothing changed.
const Operation *buf_edit(Buffer *buf, u32 start, u32 end, Str text);

// Edits made between begin and end undo as one step. Calls nest.
void buf_transaction_begin(Buffer *buf);
void buf_transaction_end(Buffer *buf);
// Undo / redo the replica's own last transaction. The returned operation
// must be broadcast like any other. NULL when there is nothing to undo.
const Operation *buf_undo(Buffer *buf);
const Operation *buf_redo(Buffer *buf);

// The next transaction (or lone edit) joins the previous undo step instead of
// starting a new one. The editor uses it to group a burst of typing.
void buf_merge_next_transaction(Buffer *buf, bool merge);
bool buf_can_undo(const Buffer *buf);
bool buf_can_redo(const Buffer *buf);
// Identifies the transaction that undo (or redo) would revert next; 0 when
// there is none. It stays the same while the transaction goes from one stack
// to the other.
u64 buf_undo_id(const Buffer *buf);
u64 buf_redo_id(const Buffer *buf);

// The undo and redo stacks, so that a buffer rebuilt elsewhere from its base text and its
// operations (text/undo_file, after a restart) undoes as this one does. A step is the edits one
// undo reverts; steps are counted from the bottom of the stack.
u32 buf_history_steps(const Buffer *buf, bool redo);
const OpId *buf_history_step(const Buffer *buf, bool redo, u32 index, u32 *len);
// Puts a step on top of the undo (or redo) stack. False, with nothing changed, when it is empty,
// when a transaction is open, or when it names an operation the buffer has not applied.
bool buf_history_push(Buffer *buf, bool redo, const OpId *edits, u32 len);

// One elementary change to the visible text, in the coordinates of the text
// at the moment it happened. Everything that mirrors the text (display map,
// syntax tree, language servers) follows the buffer by replaying this log.
typedef struct TextEdit {
    u32 start;
    u32 row, col;             // position of start (the same before and after the change)
    u32 old_len, new_len;     // bytes removed and inserted at start
    u32 old_lines, new_lines; // newlines removed and inserted
    u32 old_tail, new_tail;   // bytes after the last newline of the removed / inserted text
} TextEdit;

// Number of entries ever logged, and the entries from index `from` on.
usize buf_text_edit_count(const Buffer *buf);
const TextEdit *buf_text_edits(const Buffer *buf, usize from, usize *count);

// A replacement of [start, end), for callers that prepare several at once.
typedef struct Replacement {
    u32 start, end;
    Str text;
} Replacement;

// Asked before every buf_edit, with the final range: false refuses the edit.
// Undo, redo and remote operations do not go through it.
typedef bool (*EditFilter)(void *user, u32 start, u32 end, Str text);
void buf_set_edit_filter(Buffer *buf, EditFilter filter, void *user);
// Whether the next edit would join the last undo step instead of starting one.
bool buf_joins_transaction(const Buffer *buf);

// Called with every operation this replica creates (edits, undos, selection
// changes), right after it was applied locally: the hook for the network.
typedef void (*OpListener)(void *user, const Operation *op);
void buf_set_op_listener(Buffer *buf, OpListener listener, void *user);

// Applies a remote operation (the buffer keeps its own copy).
ApplyResult buf_apply(Buffer *buf, const Operation *op);
usize buf_deferred_count(const Buffer *buf);

Anchor buf_anchor_at(const Buffer *buf, u32 offset, Bias bias);
u32 buf_anchor_offset(const Buffer *buf, Anchor anchor);

// Publishes this replica's selections; returns the operation to broadcast,
// valid until the next call. Selection operations are not kept in the log.
const Operation *buf_set_selections(Buffer *buf, const Selection *selections, u32 count);
// Latest selections of any replica (including remote ones).
const Selection *buf_selections(const Buffer *buf, u32 replica, u32 *count);

// Every edit and undo operation applied so far, in application order.
usize buf_op_count(const Buffer *buf);
const Operation *buf_op(const Buffer *buf, usize index);

// About how many bytes the buffer holds: its text, the text it hides, the history of its edits
// and undo, and the pieces that track them. An estimate for the performance panel: the nodes of
// its trees are counted by their contents, not by what the allocator adds.
usize buf_memory(const Buffer *buf);

// Verifies every internal invariant; aborts on violation. Slow: tests only.
void buf_check(const Buffer *buf);
// Test hooks: shrink the locator space so relabelling happens often.
void buf_debug_set_locator_space(Buffer *buf, u64 max, u64 step);
u32 buf_debug_relabel_count(const Buffer *buf);
u32 buf_debug_fragment_count(const Buffer *buf);

#endif
