// text/tree: the metric tree.
//
// A B-tree whose leaves hold fixed-size items and whose nodes cache a summary
// of everything below them. Summaries form a monoid: the zero summary is all
// zero bytes and `add` is associative (it does not need to commute). Seeking
// along any dimension derived from a summary is O(log n).
//
// Nodes are immutable once shared and reference counted atomically, so
// tree_clone is O(1) and a clone can be read from another thread while the
// original keeps changing: mutation copies only the nodes that are shared.
//
// The rope, the CRDT fragment tree and the insertion index are all instances.
#ifndef WYE_TREE_H
#define WYE_TREE_H

#include "base/base.h"

#define TREE_CAP 16 // max children / items per node
#define TREE_MIN 8
#define TREE_MAX_SUMMARY 48
#define TREE_MAX_DEPTH 24

typedef struct TreeOps {
    u32 item_size;    // multiple of 8
    u32 summary_size; // multiple of 8, <= TREE_MAX_SUMMARY
    // Writes the summary of one item; must initialise every byte of out.
    void (*summarize)(const void *item, void *out);
    // acc = acc + summary
    void (*add)(void *acc, const void *summary);
} TreeOps;

typedef struct TreeNode TreeNode;

typedef struct Tree {
    const TreeOps *ops;
    TreeNode *root; // NULL when empty
} Tree;

// Seek callback. It is offered, left to right, the summary of a subtree
// (item == NULL) or of a single item. Return true to step over it, false to
// descend into the subtree / stop at the item. The callback keeps its own
// position in ctx and must only advance it when it returns true. Returning
// false for a subtree is always safe: its children are offered next.
typedef bool (*TreeSeekFn)(void *ctx, const void *summary, const void *item);

Tree tree_new(const TreeOps *ops);
// O(1) snapshot sharing all nodes.
Tree tree_clone(const Tree *tree);
void tree_free(Tree *tree);

static inline bool tree_is_empty(const Tree *tree) {
    return tree->root == NULL;
}
// Summary of the whole tree (the zero summary when empty).
const void *tree_summary(const Tree *tree);
const void *tree_first(const Tree *tree);
const void *tree_last(const Tree *tree);

void tree_push(Tree *tree, const void *item);
// Concatenates `other` after `tree`; takes ownership of other.
void tree_append(Tree *tree, Tree other);
// Replaces the last item.
void tree_set_last(Tree *tree, const void *item);
// Splits at the first item the callback does not step over: everything before
// goes to *left, that item and everything after to *right. Consumes `tree`.
void tree_split(Tree *tree, TreeSeekFn fn, void *ctx, Tree *left, Tree *right);
// Removes the first item into *out (tree must not be empty).
void tree_pop_first(Tree *tree, void *out);

// Read-only cursor. The tree must outlive it and not change meanwhile.
typedef struct TreeCursor {
    const TreeOps *ops;
    struct {
        TreeNode *node;
        u32 idx;
    } stack[TREE_MAX_DEPTH];
    u32 depth;
    _Alignas(8) u8 start[TREE_MAX_SUMMARY];
} TreeCursor;

// Positions the cursor on the first item.
void cursor_init(TreeCursor *c, const Tree *tree);
// Moves forward past everything the callback steps over. Returns false when
// the end is reached.
bool cursor_seek(TreeCursor *c, TreeSeekFn fn, void *ctx);
// Current item, NULL at the end.
const void *cursor_item(const TreeCursor *c);
const void *cursor_item_summary(const TreeCursor *c);
// Summary of every item before the current one.
static inline const void *cursor_start(const TreeCursor *c) {
    return c->start;
}
void cursor_next(TreeCursor *c);

// Verifies structural invariants; aborts on violation. For tests and fuzzers.
void tree_check(const Tree *tree);
u32 tree_height(const Tree *tree);

#endif
