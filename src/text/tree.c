#include "text/tree.h"

#include <stdatomic.h>
#include <stdlib.h>

// Node memory layout (S = summary_size, I = item_size):
//   header (8 bytes) | summary (S) | leaf:     items (CAP * I) | item summaries (CAP * S)
//                                  | internal: children (CAP pointers)
struct TreeNode {
    atomic_uint refs;
    u8 height; // 0 for leaves
    u8 count;
    u16 pad;
};

#define HDR sizeof(TreeNode)

static _Alignas(8) const u8 k_zero_summary[TREE_MAX_SUMMARY];

static inline void *n_summary(TreeNode *n) {
    return (u8 *)n + HDR;
}
static inline u8 *n_item(const TreeOps *ops, TreeNode *n, u32 i) {
    return (u8 *)n + HDR + ops->summary_size + (usize)i * ops->item_size;
}
static inline u8 *n_isum(const TreeOps *ops, TreeNode *n, u32 i) {
    return (u8 *)n + HDR + ops->summary_size + (usize)TREE_CAP * ops->item_size +
           (usize)i * ops->summary_size;
}
static inline TreeNode **n_children(const TreeOps *ops, TreeNode *n) {
    return (TreeNode **)((u8 *)n + HDR + ops->summary_size);
}

static usize node_size(const TreeOps *ops, u8 height) {
    if (height == 0)
        return HDR + ops->summary_size + (usize)TREE_CAP * (ops->item_size + ops->summary_size);
    return HDR + ops->summary_size + (usize)TREE_CAP * sizeof(TreeNode *);
}

static TreeNode *node_alloc(const TreeOps *ops, u8 height) {
    TreeNode *n = malloc(node_size(ops, height));
    ASSERT(n != NULL);
    atomic_init(&n->refs, 1);
    n->height = height;
    n->count = 0;
    n->pad = 0;
    memset(n_summary(n), 0, ops->summary_size);
    return n;
}

static TreeNode *node_retain(TreeNode *n) {
    atomic_fetch_add_explicit(&n->refs, 1, memory_order_relaxed);
    return n;
}

static void node_release(const TreeOps *ops, TreeNode *n) {
    if (!n) return;
    if (atomic_fetch_sub_explicit(&n->refs, 1, memory_order_acq_rel) != 1) return;
    if (n->height > 0) {
        TreeNode **ch = n_children(ops, n);
        for (u32 i = 0; i < n->count; i++) node_release(ops, ch[i]);
    }
    free(n);
}

static void node_recompute(const TreeOps *ops, TreeNode *n) {
    void *sum = n_summary(n);
    memset(sum, 0, ops->summary_size);
    if (n->height == 0) {
        for (u32 i = 0; i < n->count; i++) ops->add(sum, n_isum(ops, n, i));
    } else {
        TreeNode **ch = n_children(ops, n);
        for (u32 i = 0; i < n->count; i++) ops->add(sum, n_summary(ch[i]));
    }
}

// Ensures *slot is uniquely owned, cloning the node if it is shared. A node
// with a single reference can only be reached through the tree being mutated,
// so changing it in place is invisible to every snapshot.
static TreeNode *node_make_mut(const TreeOps *ops, TreeNode **slot) {
    TreeNode *n = *slot;
    if (atomic_load_explicit(&n->refs, memory_order_acquire) == 1) return n;
    TreeNode *copy = malloc(node_size(ops, n->height));
    ASSERT(copy != NULL);
    atomic_init(&copy->refs, 1);
    copy->height = n->height;
    copy->count = n->count;
    copy->pad = 0;
    memcpy((u8 *)copy + HDR, (u8 *)n + HDR, node_size(ops, n->height) - HDR);
    if (n->height > 0) {
        TreeNode **ch = n_children(ops, copy);
        for (u32 i = 0; i < copy->count; i++) node_retain(ch[i]);
    }
    node_release(ops, n);
    *slot = copy;
    return copy;
}

static void leaf_set(const TreeOps *ops, TreeNode *n, u32 i, const void *item) {
    memcpy(n_item(ops, n, i), item, ops->item_size);
    ops->summarize(item, n_isum(ops, n, i));
}

// New reference to a node holding entries [lo, hi) of `n`.
static TreeNode *node_from_range(const TreeOps *ops, TreeNode *n, u32 lo, u32 hi) {
    if (lo >= hi) return NULL;
    if (lo == 0 && hi == n->count) return node_retain(n);
    u32 count = hi - lo;
    if (n->height == 0) {
        TreeNode *leaf = node_alloc(ops, 0);
        memcpy(n_item(ops, leaf, 0), n_item(ops, n, lo), (usize)count * ops->item_size);
        memcpy(n_isum(ops, leaf, 0), n_isum(ops, n, lo), (usize)count * ops->summary_size);
        leaf->count = (u8)count;
        node_recompute(ops, leaf);
        return leaf;
    }
    TreeNode **ch = n_children(ops, n);
    if (count == 1) return node_retain(ch[lo]);
    TreeNode *in = node_alloc(ops, n->height);
    TreeNode **dst = n_children(ops, in);
    for (u32 i = 0; i < count; i++) dst[i] = node_retain(ch[lo + i]);
    in->count = (u8)count;
    node_recompute(ops, in);
    return in;
}

// Appends `other` (height <= the node's) at the right edge of *slot. Returns a
// node split off to the right when *slot overflows, else NULL. Consumes other.
static TreeNode *push_rec(const TreeOps *ops, TreeNode **slot, TreeNode *other) {
    TreeNode *n = node_make_mut(ops, slot);
    if (n->height == 0) {
        ASSERT(other->height == 0);
        u32 total = (u32)n->count + other->count;
        TreeNode *right = NULL;
        if (total <= TREE_CAP) {
            memcpy(n_item(ops, n, n->count), n_item(ops, other, 0),
                   (usize)other->count * ops->item_size);
            memcpy(n_isum(ops, n, n->count), n_isum(ops, other, 0),
                   (usize)other->count * ops->summary_size);
            n->count = (u8)total;
        } else {
            u32 left_count = (total + 1) / 2;
            right = node_alloc(ops, 0);
            // Fill the right node first: it reads from n before n is rewritten.
            for (u32 i = left_count; i < total; i++) {
                TreeNode *src = i < n->count ? n : other;
                u32 si = i < n->count ? i : i - n->count;
                u32 di = i - left_count;
                memcpy(n_item(ops, right, di), n_item(ops, src, si), ops->item_size);
                memcpy(n_isum(ops, right, di), n_isum(ops, src, si), ops->summary_size);
            }
            right->count = (u8)(total - left_count);
            for (u32 i = n->count; i < left_count; i++) {
                u32 si = i - n->count;
                memcpy(n_item(ops, n, i), n_item(ops, other, si), ops->item_size);
                memcpy(n_isum(ops, n, i), n_isum(ops, other, si), ops->summary_size);
            }
            n->count = (u8)left_count;
            node_recompute(ops, right);
        }
        node_recompute(ops, n);
        node_release(ops, other);
        return right;
    }

    ASSERT(other->height <= n->height);
    TreeNode *extra[TREE_CAP];
    u32 extra_count = 0;
    u32 delta = (u32)n->height - other->height;
    if (delta == 0) {
        TreeNode **och = n_children(ops, other);
        for (u32 i = 0; i < other->count; i++) extra[extra_count++] = node_retain(och[i]);
        node_release(ops, other);
    } else if (delta == 1 && other->count >= TREE_MIN) {
        extra[extra_count++] = other;
    } else {
        TreeNode **ch = n_children(ops, n);
        TreeNode *split = push_rec(ops, &ch[n->count - 1], other);
        if (split) extra[extra_count++] = split;
    }

    TreeNode **ch = n_children(ops, n);
    u32 total = (u32)n->count + extra_count;
    TreeNode *right = NULL;
    if (total <= TREE_CAP) {
        for (u32 i = 0; i < extra_count; i++) ch[n->count + i] = extra[i];
        n->count = (u8)total;
    } else {
        u32 left_count = (total + 1) / 2;
        right = node_alloc(ops, n->height);
        TreeNode **rch = n_children(ops, right);
        for (u32 i = left_count; i < total; i++)
            rch[i - left_count] = i < n->count ? ch[i] : extra[i - n->count];
        right->count = (u8)(total - left_count);
        for (u32 i = n->count; i < left_count; i++) ch[i] = extra[i - n->count];
        n->count = (u8)left_count;
        node_recompute(ops, right);
    }
    node_recompute(ops, n);
    return right;
}

Tree tree_new(const TreeOps *ops) {
    ASSERT(ops->item_size % 8 == 0 && ops->summary_size % 8 == 0);
    ASSERT(ops->summary_size <= TREE_MAX_SUMMARY);
    return (Tree){ops, NULL};
}

Tree tree_clone(const Tree *tree) {
    return (Tree){tree->ops, tree->root ? node_retain(tree->root) : NULL};
}

void tree_free(Tree *tree) {
    node_release(tree->ops, tree->root);
    tree->root = NULL;
}

const void *tree_summary(const Tree *tree) {
    return tree->root ? n_summary(tree->root) : (const void *)k_zero_summary;
}

const void *tree_first(const Tree *tree) {
    TreeNode *n = tree->root;
    if (!n) return NULL;
    while (n->height > 0) n = n_children(tree->ops, n)[0];
    return n_item(tree->ops, n, 0);
}

const void *tree_last(const Tree *tree) {
    TreeNode *n = tree->root;
    if (!n) return NULL;
    while (n->height > 0) n = n_children(tree->ops, n)[n->count - 1];
    return n_item(tree->ops, n, n->count - 1u);
}

void tree_append(Tree *tree, Tree other) {
    const TreeOps *ops = tree->ops;
    ASSERT(ops == other.ops);
    if (!other.root) return;
    if (!tree->root) {
        tree->root = other.root;
        return;
    }
    if (tree->root->height < other.root->height) {
        TreeNode **och = n_children(ops, other.root);
        for (u32 i = 0; i < other.root->count; i++)
            tree_append(tree, (Tree){ops, node_retain(och[i])});
        node_release(ops, other.root);
        return;
    }
    TreeNode *split = push_rec(ops, &tree->root, other.root);
    if (split) {
        TreeNode *root = node_alloc(ops, (u8)(tree->root->height + 1));
        TreeNode **ch = n_children(ops, root);
        ch[0] = tree->root;
        ch[1] = split;
        root->count = 2;
        node_recompute(ops, root);
        tree->root = root;
    }
}

void tree_push(Tree *tree, const void *item) {
    TreeNode *leaf = node_alloc(tree->ops, 0);
    leaf_set(tree->ops, leaf, 0, item);
    leaf->count = 1;
    node_recompute(tree->ops, leaf);
    tree_append(tree, (Tree){tree->ops, leaf});
}

static void set_last_rec(const TreeOps *ops, TreeNode **slot, const void *item) {
    TreeNode *n = node_make_mut(ops, slot);
    if (n->height == 0)
        leaf_set(ops, n, n->count - 1u, item);
    else
        set_last_rec(ops, &n_children(ops, n)[n->count - 1], item);
    node_recompute(ops, n);
}

void tree_set_last(Tree *tree, const void *item) {
    ASSERT(tree->root != NULL);
    set_last_rec(tree->ops, &tree->root, item);
}

void cursor_init(TreeCursor *c, const Tree *tree) {
    c->ops = tree->ops;
    c->depth = 0;
    memset(c->start, 0, sizeof c->start);
    if (tree->root) {
        c->stack[0].node = tree->root;
        c->stack[0].idx = 0;
        c->depth = 1;
        cursor_seek(c, NULL, NULL);
    }
}

bool cursor_seek(TreeCursor *c, TreeSeekFn fn, void *ctx) {
    const TreeOps *ops = c->ops;
    while (c->depth > 0) {
        TreeNode *n = c->stack[c->depth - 1].node;
        u32 idx = c->stack[c->depth - 1].idx;
        if (idx >= n->count) {
            // Subtree exhausted: continue with the parent's next child.
            c->depth--;
            if (c->depth > 0) c->stack[c->depth - 1].idx++;
            continue;
        }
        if (n->height == 0) {
            const void *sum = n_isum(ops, n, idx);
            if (fn && fn(ctx, sum, n_item(ops, n, idx))) {
                ops->add(c->start, sum);
                c->stack[c->depth - 1].idx++;
                continue;
            }
            return true;
        }
        TreeNode *child = n_children(ops, n)[idx];
        if (fn && fn(ctx, n_summary(child), NULL)) {
            ops->add(c->start, n_summary(child));
            c->stack[c->depth - 1].idx++;
            continue;
        }
        ASSERT(c->depth < TREE_MAX_DEPTH);
        c->stack[c->depth].node = child;
        c->stack[c->depth].idx = 0;
        c->depth++;
    }
    return false;
}

const void *cursor_item(const TreeCursor *c) {
    if (c->depth == 0) return NULL;
    return n_item(c->ops, c->stack[c->depth - 1].node, c->stack[c->depth - 1].idx);
}

const void *cursor_item_summary(const TreeCursor *c) {
    if (c->depth == 0) return NULL;
    return n_isum(c->ops, c->stack[c->depth - 1].node, c->stack[c->depth - 1].idx);
}

void cursor_next(TreeCursor *c) {
    if (c->depth == 0) return;
    c->ops->add(c->start, cursor_item_summary(c));
    c->stack[c->depth - 1].idx++;
    cursor_seek(c, NULL, NULL);
}

void tree_split(Tree *tree, TreeSeekFn fn, void *ctx, Tree *left, Tree *right) {
    const TreeOps *ops = tree->ops;
    Tree l = tree_new(ops), r = tree_new(ops);
    TreeCursor c;
    cursor_init(&c, tree);
    cursor_seek(&c, fn, ctx);
    if (c.depth == 0) {
        l.root = tree->root;
        tree->root = NULL;
    } else {
        // The stack is the path to the split item. Left takes what precedes
        // the path at each level (top-down), right what follows it (bottom-up).
        for (u32 d = 0; d < c.depth; d++) {
            TreeNode *part = node_from_range(ops, c.stack[d].node, 0, c.stack[d].idx);
            tree_append(&l, (Tree){ops, part});
        }
        for (u32 d = c.depth; d-- > 0;) {
            TreeNode *n = c.stack[d].node;
            u32 lo = d == c.depth - 1 ? c.stack[d].idx : c.stack[d].idx + 1;
            tree_append(&r, (Tree){ops, node_from_range(ops, n, lo, n->count)});
        }
        node_release(ops, tree->root);
        tree->root = NULL;
    }
    *left = l;
    *right = r;
}

static bool skip_one(void *ctx, const void *summary, const void *item) {
    UNUSED(summary);
    bool *done = ctx;
    if (!item || *done) return false;
    *done = true;
    return true;
}

void tree_pop_first(Tree *tree, void *out) {
    ASSERT(tree->root != NULL);
    memcpy(out, tree_first(tree), tree->ops->item_size);
    bool done = false;
    Tree first, rest;
    tree_split(tree, skip_one, &done, &first, &rest);
    tree_free(&first);
    *tree = rest;
}

static void check_rec(const TreeOps *ops, TreeNode *n, bool is_root) {
    ASSERT(atomic_load(&n->refs) >= 1);
    ASSERT(n->count >= 1 && n->count <= TREE_CAP);
    _Alignas(8) u8 sum[TREE_MAX_SUMMARY] = {0};
    if (n->height == 0) {
        for (u32 i = 0; i < n->count; i++) {
            _Alignas(8) u8 isum[TREE_MAX_SUMMARY] = {0};
            ops->summarize(n_item(ops, n, i), isum);
            ASSERT(memcmp(isum, n_isum(ops, n, i), ops->summary_size) == 0);
            ops->add(sum, isum);
        }
    } else {
        ASSERT(is_root ? n->count >= 2 : n->count >= 1);
        TreeNode **ch = n_children(ops, n);
        for (u32 i = 0; i < n->count; i++) {
            ASSERT(ch[i]->height == n->height - 1);
            check_rec(ops, ch[i], false);
            ops->add(sum, n_summary(ch[i]));
        }
    }
    ASSERT(memcmp(sum, n_summary(n), ops->summary_size) == 0);
}

void tree_check(const Tree *tree) {
    if (tree->root) check_rec(tree->ops, tree->root, true);
}

u32 tree_height(const Tree *tree) {
    return tree->root ? tree->root->height + 1u : 0;
}
