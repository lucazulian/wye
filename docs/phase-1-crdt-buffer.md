# Phase 1: CRDT buffer

The text buffer, headless. A buffer is one replica of a document: it works alone, and it works
the same way when other replicas exist. Code lives in `src/text`.

**Exit criterion** (from [PROMPT.md](PROMPT.md)): the convergence fuzz test with 5 replicas runs
for hours with no divergence and no sanitizer errors.

- Met: a run of 1 hour 58 minutes with 5 replicas, 73,723 scripts, no divergence and no
  sanitizer report. See [Verification](#verification). CI repeats 45 minutes every night.

The design follows Zed's `text` crate, with simplifications noted below.

| File | Step | Contents |
| --- | --- | --- |
| `tree.[ch]` | 1 | Metric tree: generic B-tree with summaries, immutable shared nodes |
| `rope.[ch]` | 2 | Text as tree leaves; offset, line/column and UTF-16 conversions |
| `buffer.[ch]` | 3-5 | Fragments, operations, version vectors, anchors, selections, undo |
| `op_codec.c` | 4 | Binary format for operations |
| `document.[ch]` | - | Load, save, line endings, dirty state, changes on disk |

## Step 1: metric tree

A B-tree (up to 16 entries per node) whose leaves hold fixed-size items and whose nodes cache a
*summary* of everything below. A tree is described by a `TreeOps`: item size, summary size,
`summarize(item)` and `add(acc, summary)`. Summaries form a monoid: the zero summary is all zero
bytes and `add` is associative; it does not have to commute, which is what lets the rope track
"bytes after the last newline".

Seeking is one callback, `TreeSeekFn(ctx, summary, item)`. It is offered subtrees and items
left to right and answers "step over it" or "stop / descend". The callback keeps its own
position, so any dimension derived from a summary can be searched in O(log n): bytes, lines,
visible bytes, locators, or offsets as seen by a given version. Answering "descend" for a
subtree is always allowed, which the CRDT uses when a summary alone cannot decide.

All mutation is built from two operations, `tree_split` (at the first item the callback does
not step over) and `tree_append` (concatenate trees of any heights).

Nodes carry an atomic reference count. A node with one reference can only be reached through
the tree being changed, so it is edited in place; a shared node is copied first. Hence:

- `tree_clone` is O(1): one increment of the root's count.
- A clone is an immutable snapshot that another thread can read while the original changes.
  `tree_snapshot_read_from_threads` checks this under TSan.

## Step 2: rope

A tree of chunks of up to 127 bytes. Chunk boundaries always fall between code points. The
summary of a chunk is a `TextSummary`: bytes, code points, UTF-16 units, newlines, and the bytes
and UTF-16 units after the last newline. From those:

| Conversion | Function |
| --- | --- |
| offset to row/column (bytes) | `rope_offset_to_point` |
| offset to row/column (UTF-16, for LSP) | `rope_offset_to_point_utf16` |
| row/column to offset | `rope_point_to_offset`, `rope_point_utf16_to_offset` |
| row to offset | `rope_line_start`, `rope_line_end` |

`rope_replace`, `rope_remove`, `rope_insert_rope`, `rope_slice` and `rope_split` edit;
`RopeIter` walks chunks; `rope_clone` is the O(1) snapshot. Sizes are 32-bit: a rope holds at
most 4 GiB.

## Step 3: fragments

The buffer's text is a sequence of **fragments**. A fragment is a slice of one insertion,
named by the insertion's id and an offset inside it. Deleting never removes a fragment: it
marks it hidden.

```
Buffer
  visible rope      the text the user sees
  deleted rope      hidden text, in fragment order (it comes back on undo)
  fragment tree     fragments in document order
                    summary: visible bytes, hidden bytes, max Lamport value, last locator
  insertion index   (insertion id, offset) -> fragment, sorted by insertion
```

The fragment tree does not store text. The text of a fragment is found by summing the visible
(or hidden) bytes before it and reading that range of the matching rope.

**Locators.** Finding the fragment that holds "byte 12 of insertion X" needs a key that orders
fragments and survives edits. Each fragment has a 128-bit *locator*, strictly increasing in
document order and private to the replica. A new fragment gets a locator between its
neighbours. When a gap runs low, every fragment is relabelled with evenly spaced locators at
the start of the next operation. The insertion index maps a position in an insertion to a
locator, and the fragment tree is searched by locator through its summary.

## Step 4: multiple replicas

**Identifiers.** Every operation has an `OpId`: a Lamport timestamp `(replica, value)`, ordered
by value and then replica. Replica 0 / value 0 is the base text all replicas start from; real
replicas use ids from 1.

**Versions.** A version vector holds, per replica, the largest value seen from it. Every
operation records the version its author had seen. `buf_apply` applies an operation only when
the buffer has seen all of that; otherwise it is **deferred** and retried after each later
operation. An operation already seen is ignored, so delivery can be out of order and repeated.

**Edits.** An edit says "replace `[start, end)` with this text", with the range expressed in
the *full* coordinates of its version: visible and hidden bytes of every fragment that version
knew. Hidden text is never removed, so that range means the same thing on every replica,
whatever else has happened there. To apply it, the tree is searched with a callback that
counts a fragment's full length if the edit's version had seen its insertion and zero
otherwise.

**Concurrent insertions at the same position** are ordered by id: among the insertions the
edit's author had not seen, those with a larger id stay before the new text. Later typing
after an insertion always has a larger id than it, so a run typed by one replica stays
together.

**Deletions** hide only the fragments in range that were visible to the author at its version.
Text inserted concurrently inside a deleted range survives.

**Wire format** (`op_codec.c`). All integers are unsigned LEB128 varints.

```
operation  := kind:u8 id version body
id         := replica value
version    := count value*              index = replica id
edit       := start end text_len bytes
undo       := count (id undo_count)*
selections := count (anchor anchor reversed:u8)*
anchor     := id offset bias:u8
```

`op_decode` bounds every count by the bytes left in the input, and `buf_apply` rejects
operations that are malformed (reserved replica, inverted range, invalid UTF-8, a version that
is not older than the operation). Ranges past the end are clamped. `fuzz_ops` feeds both with
arbitrary bytes.

## Step 5: anchors, selections, undo

**Anchors.** An `Anchor` is `(insertion id, offset, bias)`: a position attached to a character
rather than to a number. With `BIAS_LEFT` it follows the character before it, with
`BIAS_RIGHT` the one after, which decides where it ends up when text is typed exactly there.
`buf_anchor_at` creates one, `buf_anchor_offset` resolves it through the insertion index. If
its text is hidden, the anchor resolves to where that text would be. `ANCHOR_MIN` and
`ANCHOR_MAX` are always the start and the end.

**Selections** are pairs of anchors. `buf_set_selections` publishes a replica's selections as
an operation; `buf_selections(buf, replica)` returns the latest set of any replica, so remote
cursors are available to the editor view in phase 3. The newest set wins.

**Undo** is an operation too. It carries, for each edit of the undone transaction, a new undo
count; an edit is undone when its count is odd, and concurrent counts merge by maximum. A
fragment is visible when its insertion is not undone and every edit that deleted it is. So:

- Undo only reverts the replica's own transactions, and leaves later edits by others alone.
- Undo propagates and converges like any other operation.
- `buf_transaction_begin` / `end` group edits into one undo step; `buf_redo` is an undo of the undo.

**Snapshots.** `buf_snapshot` clones the visible rope, the fragment tree and the insertion
index: three reference count increments and a copy of the version vector. Background work
receives snapshots, never the live buffer; a snapshot can read text and resolve anchors.

**Text-edit log.** Besides operations, the buffer logs every elementary change to the visible
text (`TextEdit`: offset, row, bytes and newlines removed and inserted), whether it came from a
local edit, a remote one or an undo. Whatever mirrors the text replays this log instead of
diffing: the display map today, the syntax tree and language servers later. `buf_set_op_listener`
is the matching hook for outgoing operations.

## Documents

`document.[ch]` binds a buffer to a file. In memory, text is always valid UTF-8 with `\n`.

- **Load**: strips and remembers a byte order mark, replaces invalid UTF-8 with U+FFFD (and
  sets `lossy`), detects the line ending from the first line break, normalises to `\n`.
- **Save**: restores the byte order mark and the line endings, writes atomically.
- **Dirty**: the buffer's version differs from the version last saved.
- **Changes on disk**: `doc_disk_state` compares size and modification time with what was
  seen at load or save; `doc_reload` replaces the contents as one undoable edit.

## Verification

**Convergence** (`fuzz/fuzz_converge.c`). A script of random bytes drives 2 to 5 in-memory
replicas: edits with multi-byte text, undo, redo, transactions, selection changes. Operations
travel through the wire format into per-replica inboxes and are delivered in random order,
sometimes twice. Some replicas get a tiny locator space so relabelling happens constantly. At
the end every message is delivered and the test requires:

- identical text and version on all replicas, nothing left deferred;
- `buf_check` on each: tree invariants, locators increasing, index and fragments in one-to-one
  correspondence, visibility flags matching the undo state, and the text of every fragment
  equal to what its insertion originally contained;
- anchors and published selections resolving to the same offsets everywhere.

It runs in three places: 80 scripts in the unit tests, coverage-guided under libFuzzer in CI,
and for as long as asked with `make converge`.

Longest run so far, on the development machine (optimised build, ASan + UBSan), made after
the buffer changes of phase 3:

```
$ build/sanopt/fuzz_converge --seconds 7100 --replicas 5
fuzz_converge: 73723 inputs in 7100.0 s (seed 467099087290000), no failures
```

That is just under two hours with 5 replicas, no divergence and no sanitizer report.

**Other tests.** One replica against a plain string through 400 random edits, undos and redos
per round; rope and tree against flat arrays; position conversions against a naive scan at
every offset; snapshots read from four threads while the buffer is edited (TSan); every
truncation of every encoded operation rejected.

## Differences from Zed, and limits

- An edit operation carries one range. A multi-cursor edit is several operations in one
  transaction.
- Locators are fixed 128-bit keys with relabelling, instead of variable-length keys.
- Fragments are never merged back together, and hidden text and the operation log are kept
  forever: memory grows with history.
- Applying an edit that is concurrent with many recent insertions descends into every subtree
  that contains one of them; the common case of no concurrency is O(log n).
- Undo grouping is explicit only. Grouping keystrokes by time belongs to the editor view.
- Not measured yet: edit throughput on large files.
