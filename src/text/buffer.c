#include "text/buffer.h"

#include "base/map.h"
#include "base/utf8.h"

#include <stdlib.h>

// ---------------------------------------------------------------------------
// Locators
//
// A locator is a 128-bit key that orders fragments inside one replica. It is
// never sent over the network. New fragments get a key between their
// neighbours; when a gap runs low the whole buffer is relabelled with evenly
// spaced keys at the start of the next operation.

typedef struct Locator {
    u64 hi, lo;
} Locator;

static inline u128 loc_u(Locator l) {
    return ((u128)l.hi << 64) | l.lo;
}
static inline Locator loc_from(u128 v) {
    return (Locator){(u64)(v >> 64), (u64)v};
}

// Smallest gap an operation may start with. One operation allocates at most a
// handful of keys inside the same gap, each halving it.
#define LOC_LOW 256

// ---------------------------------------------------------------------------
// Tree items

typedef struct Fragment {
    Locator loc;
    OpId ins;       // insertion this text came from
    u32 ins_offset; // where this slice starts inside the insertion
    u32 len;
    u32 del_head; // list of edits that deleted this fragment (index into dels)
    u32 visible;
} Fragment;

typedef struct FragSummary {
    u32 visible; // bytes
    u32 deleted; // bytes
    u32 max_lamport;
    u32 count;
    Locator max_loc;
} FragSummary;

// Index entry: one per fragment, sorted by (insertion, offset). It maps a
// position inside an insertion to the fragment that currently holds it.
typedef struct Piece {
    OpId ins;
    u32 offset;
    u32 len;
    Locator loc;
} Piece;

typedef struct PieceSummary {
    u64 end_key; // (insertion, offset + len) of the last piece
    u32 end_off;
    u32 count;
} PieceSummary;

_Static_assert(sizeof(Fragment) == 40, "fragment layout");
_Static_assert(sizeof(FragSummary) == 32, "fragment summary layout");
_Static_assert(sizeof(Piece) == 32, "piece layout");
_Static_assert(sizeof(PieceSummary) == 16, "piece summary layout");

static void frag_summarize(const void *item, void *out) {
    const Fragment *f = item;
    FragSummary s = {0};
    s.visible = f->visible ? f->len : 0;
    s.deleted = f->visible ? 0 : f->len;
    s.max_lamport = f->ins.value;
    s.count = 1;
    s.max_loc = f->loc;
    memcpy(out, &s, sizeof s);
}

static void frag_add(void *acc_, const void *s_) {
    FragSummary *acc = acc_;
    const FragSummary *s = s_;
    acc->visible += s->visible;
    acc->deleted += s->deleted;
    acc->max_lamport = MAX(acc->max_lamport, s->max_lamport);
    if (s->count) acc->max_loc = s->max_loc;
    acc->count += s->count;
}

static void piece_summarize(const void *item, void *out) {
    const Piece *p = item;
    PieceSummary s = {opid_key(p->ins), p->offset + p->len, 1};
    memcpy(out, &s, sizeof s);
}

static void piece_add(void *acc_, const void *s_) {
    PieceSummary *acc = acc_;
    const PieceSummary *s = s_;
    if (s->count) {
        acc->end_key = s->end_key;
        acc->end_off = s->end_off;
    }
    acc->count += s->count;
}

static const TreeOps k_frag_ops = {sizeof(Fragment), sizeof(FragSummary), frag_summarize, frag_add};
static const TreeOps k_piece_ops = {sizeof(Piece), sizeof(PieceSummary), piece_summarize,
                                    piece_add};

static const FragSummary *frags_summary(const Tree *t) {
    return tree_summary(t);
}

// ---------------------------------------------------------------------------
// Versions and operations

void version_free(Version *v) {
    free(v->values);
    *v = (Version){0};
}

Version version_clone(const Version *v) {
    Version c = {0};
    if (v->len) {
        c.values = malloc(v->len * sizeof(u32));
        ASSERT(c.values);
        memcpy(c.values, v->values, v->len * sizeof(u32));
        c.len = c.cap = v->len;
    }
    return c;
}

static u32 version_get(const Version *v, u32 replica) {
    return replica < v->len ? v->values[replica] : 0;
}

bool version_observed(const Version *v, OpId id) {
    return version_get(v, id.replica) >= id.value;
}

void version_observe(Version *v, OpId id) {
    ASSERT(id.replica <= REPLICA_MAX);
    if (id.replica >= v->len) {
        u32 need = id.replica + 1;
        if (need > v->cap) {
            u32 cap = MAX(need, v->cap * 2);
            v->values = realloc(v->values, cap * sizeof(u32));
            ASSERT(v->values);
            v->cap = cap;
        }
        memset(v->values + v->len, 0, (need - v->len) * sizeof(u32));
        v->len = need;
    }
    if (id.value > v->values[id.replica]) v->values[id.replica] = id.value;
}

bool version_includes(const Version *a, const Version *b) {
    for (u32 i = 0; i < b->len; i++)
        if (b->values[i] > version_get(a, i)) return false;
    return true;
}

bool version_eq(const Version *a, const Version *b) {
    return version_includes(a, b) && version_includes(b, a);
}

static void *dup_mem(const void *src, usize size) {
    if (size == 0) return NULL;
    void *p = malloc(size);
    ASSERT(p);
    memcpy(p, src, size);
    return p;
}

Operation *op_clone(const Operation *op) {
    Operation *c = malloc(sizeof *c);
    ASSERT(c);
    *c = *op;
    c->version = version_clone(&op->version);
    c->text = dup_mem(op->text, op->text_len);
    c->counts = dup_mem(op->counts, op->count_len * sizeof(UndoCount));
    c->selections = dup_mem(op->selections, op->selection_len * sizeof(Selection));
    return c;
}

void op_free(Operation *op) {
    if (!op) return;
    version_free(&op->version);
    free(op->text);
    free(op->counts);
    free(op->selections);
    free(op);
}

static bool anchor_eq(Anchor a, Anchor b) {
    return opid_eq(a.ins, b.ins) && a.offset == b.offset && a.bias == b.bias;
}

bool op_eq(const Operation *a, const Operation *b) {
    if (a->kind != b->kind || !opid_eq(a->id, b->id) || !version_eq(&a->version, &b->version))
        return false;
    switch (a->kind) {
    case OP_EDIT:
        return a->start == b->start && a->end == b->end && a->text_len == b->text_len &&
               (a->text_len == 0 || memcmp(a->text, b->text, a->text_len) == 0);
    case OP_UNDO:
        if (a->count_len != b->count_len) return false;
        for (u32 i = 0; i < a->count_len; i++)
            if (!opid_eq(a->counts[i].edit, b->counts[i].edit) ||
                a->counts[i].count != b->counts[i].count)
                return false;
        return true;
    case OP_SELECTIONS:
        if (a->selection_len != b->selection_len) return false;
        for (u32 i = 0; i < a->selection_len; i++)
            if (!anchor_eq(a->selections[i].start, b->selections[i].start) ||
                !anchor_eq(a->selections[i].end, b->selections[i].end) ||
                a->selections[i].reversed != b->selections[i].reversed)
                return false;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Buffer state

typedef struct DelNode {
    OpId edit;
    u32 next;
} DelNode;

// Text an edit hid, as ranges of the insertions it belonged to. Fragment
// boundaries only ever get finer, so the ranges stay addressable forever.
typedef struct DelRange {
    OpId ins;
    u32 start, end;
} DelRange;

typedef Array(DelRange) DelRanges;

typedef struct UndoEntry {
    OpId undo;
    u32 count;
    u32 next;
} UndoEntry;

typedef struct Transaction {
    OpId *edits;
    u32 len, cap;
} Transaction;

typedef struct SelectionSet {
    u32 replica;
    OpId stamp;
    Selection *items;
    u32 count;
} SelectionSet;

struct Buffer {
    u32 replica;
    u32 lamport;
    BufferSnapshot cur; // visible text, fragments, index, version
    // The version without selections: what operations are stamped with.
    // Selections are not logged, so one lost with a connection is never sent
    // again, and nothing may wait for it.
    Version edits;
    Rope deleted; // hidden text, in fragment order

    Array(DelNode) dels; // persistent lists; index 0 is the empty list
    Map edit_ranges;     // edit id -> index into ranges
    Array(DelRanges) ranges;
    Map undo_heads; // edit id -> index into undo_entries
    Array(UndoEntry) undo_entries;

    Array(Operation *) log;
    Array(Operation *) deferred;

    Array(Transaction) undo_stack;
    Array(Transaction) redo_stack;
    u32 txn_depth;
    bool txn_open;

    Array(SelectionSet) selections;
    Operation *last_selection_op; // selection operations are not logged
    bool merge_next;
    Array(TextEdit) text_edits;
    EditFilter filter;
    void *filter_user;
    OpListener listener;
    void *listener_user;

    char *base;
    u32 base_len;

    u128 loc_max;
    u128 loc_step;
    bool needs_relabel;
    u32 relabel_count;
};

static Locator loc_between(Buffer *b, Locator l, Locator r) {
    u128 lv = loc_u(l), rv = loc_u(r);
    ASSERT(rv > lv && rv - lv >= 2);
    u128 gap = rv - lv;
    u128 mid = gap / 2 > b->loc_step ? lv + b->loc_step : lv + gap / 2;
    if (mid - lv < LOC_LOW || rv - mid < LOC_LOW) b->needs_relabel = true;
    return loc_from(mid);
}

// Locator of the last fragment in t, or the low sentinel.
static Locator frags_max_loc(const Tree *t) {
    return tree_is_empty(t) ? (Locator){0, 0} : frags_summary(t)->max_loc;
}

// Locator of the first fragment in t, or the high sentinel.
static Locator frags_min_loc(const Buffer *b, const Tree *t) {
    const Fragment *f = tree_first(t);
    return f ? f->loc : loc_from(b->loc_max);
}

// --- undo bookkeeping ---

static u32 undo_count(const Buffer *b, OpId edit) {
    u64 head;
    u32 count = 0;
    if (!map_get(&b->undo_heads, opid_key(edit), &head)) return 0;
    for (u32 i = (u32)head; i; i = b->undo_entries.items[i].next)
        count = MAX(count, b->undo_entries.items[i].count);
    return count;
}

static bool is_undone(const Buffer *b, OpId edit) {
    return undo_count(b, edit) & 1;
}

// Whether `edit` was undone as far as `v` knew.
static bool was_undone(const Buffer *b, OpId edit, const Version *v) {
    u64 head;
    u32 count = 0;
    if (!map_get(&b->undo_heads, opid_key(edit), &head)) return false;
    for (u32 i = (u32)head; i; i = b->undo_entries.items[i].next) {
        const UndoEntry *e = &b->undo_entries.items[i];
        if (version_observed(v, e->undo)) count = MAX(count, e->count);
    }
    return count & 1;
}

static bool frag_is_visible(const Buffer *b, const Fragment *f) {
    if (is_undone(b, f->ins)) return false;
    for (u32 i = f->del_head; i; i = b->dels.items[i].next)
        if (!is_undone(b, b->dels.items[i].edit)) return false;
    return true;
}

// Whether the fragment was visible to a replica at version v.
static bool frag_was_visible(const Buffer *b, const Fragment *f, const Version *v) {
    if (!version_observed(v, f->ins) || was_undone(b, f->ins, v)) return false;
    for (u32 i = f->del_head; i; i = b->dels.items[i].next) {
        OpId d = b->dels.items[i].edit;
        if (version_observed(v, d) && !was_undone(b, d, v)) return false;
    }
    return true;
}

// --- index maintenance ---

typedef struct PieceSeek {
    u64 key;
    u32 off;
    bool strict; // step over pieces ending strictly before (key, off)
} PieceSeek;

static bool seek_piece(void *ctx, const void *summary, const void *item) {
    UNUSED(item);
    const PieceSeek *s = ctx;
    const PieceSummary *ps = summary;
    if (ps->end_key != s->key) return ps->end_key < s->key;
    return s->strict ? ps->end_off < s->off : ps->end_off <= s->off;
}

static void index_insert(Tree *index, Piece p) {
    PieceSeek seek = {opid_key(p.ins), p.offset, false};
    Tree l, r;
    tree_split(index, seek_piece, &seek, &l, &r);
    tree_push(&l, &p);
    tree_append(&l, r);
    *index = l;
}

// Replaces the piece starting at (a.ins, a.offset) by a followed by c.
static void index_split_piece(Tree *index, Piece a, Piece c) {
    PieceSeek seek = {opid_key(a.ins), a.offset, false};
    Tree l, r;
    tree_split(index, seek_piece, &seek, &l, &r);
    Piece old;
    tree_pop_first(&r, &old);
    ASSERT(opid_eq(old.ins, a.ins) && old.offset == a.offset && old.len == a.len + c.len);
    tree_push(&l, &a);
    tree_push(&l, &c);
    tree_append(&l, r);
    *index = l;
}

static Piece piece_of(const Fragment *f) {
    return (Piece){f->ins, f->ins_offset, f->len, f->loc};
}

// Splits f at k bytes. The prefix gets a new locator after prev_loc; the
// suffix keeps the original one.
static void frag_split(Buffer *b, Locator prev_loc, const Fragment *f, u32 k, Fragment *prefix,
                       Fragment *suffix) {
    ASSERT(k > 0 && k < f->len);
    *prefix = *f;
    prefix->len = k;
    prefix->loc = loc_between(b, prev_loc, f->loc);
    *suffix = *f;
    suffix->ins_offset += k;
    suffix->len -= k;
    index_split_piece(&b->cur.index, piece_of(prefix), piece_of(suffix));
}

static void frags_prepend(Tree *t, const Fragment *f) {
    Tree head = tree_new(&k_frag_ops);
    tree_push(&head, f);
    tree_append(&head, *t);
    *t = head;
}

static int piece_cmp(const void *a_, const void *b_) {
    const Piece *a = a_, *b = b_;
    u64 ka = opid_key(a->ins), kb = opid_key(b->ins);
    if (ka != kb) return ka < kb ? -1 : 1;
    return a->offset < b->offset ? -1 : a->offset > b->offset;
}

// Reassigns evenly spaced locators to every fragment.
static void relabel(Buffer *b) {
    b->needs_relabel = false;
    u32 n = frags_summary(&b->cur.fragments)->count;
    if (n == 0) return;
    while (b->loc_max / ((u128)n + 1) < 4 * LOC_LOW) b->loc_max *= 2;
    u128 spacing = b->loc_max / ((u128)n + 1);
    Piece *pieces = malloc(n * sizeof(Piece));
    ASSERT(pieces);
    Tree frags = tree_new(&k_frag_ops);
    TreeCursor c;
    cursor_init(&c, &b->cur.fragments);
    u32 i = 0;
    for (const Fragment *f; (f = cursor_item(&c)) != NULL; cursor_next(&c), i++) {
        Fragment g = *f;
        g.loc = loc_from(spacing * (i + 1));
        tree_push(&frags, &g);
        pieces[i] = piece_of(&g);
    }
    ASSERT(i == n);
    qsort(pieces, n, sizeof(Piece), piece_cmp);
    Tree index = tree_new(&k_piece_ops);
    for (i = 0; i < n; i++) tree_push(&index, &pieces[i]);
    free(pieces);
    tree_free(&b->cur.fragments);
    tree_free(&b->cur.index);
    b->cur.fragments = frags;
    b->cur.index = index;
    b->relabel_count++;
}

// ---------------------------------------------------------------------------
// Applying edits

// Seeks in the coordinate space of a version: a fragment counts for its full
// length when the version had seen its insertion and for nothing otherwise.
typedef struct VersionSeek {
    const Version *version;
    bool all;      // the version has seen every fragment in the tree
    u32 threshold; // fragments with Lamport value <= threshold were seen
    u32 target;
    u32 pos;
    bool inclusive; // items: also step over a fragment that ends exactly at target
} VersionSeek;

static bool seek_version(void *ctx, const void *summary, const void *item) {
    VersionSeek *s = ctx;
    if (!item) {
        const FragSummary *fs = summary;
        // A subtree can be measured only when every fragment in it is known
        // to be seen; otherwise descend.
        if (!s->all && fs->max_lamport > s->threshold) return false;
        u32 len = fs->visible + fs->deleted;
        if (s->pos + len >= s->target) return false;
        s->pos += len;
        return true;
    }
    const Fragment *f = item;
    u32 len = (s->all || version_observed(s->version, f->ins)) ? f->len : 0;
    bool skip = s->inclusive ? (s->pos < s->target && s->pos + len <= s->target)
                             : (s->pos + len < s->target);
    if (skip) s->pos += len;
    return skip;
}

typedef struct ConcurrentSeek {
    const Version *version;
    u64 key;
} ConcurrentSeek;

// Steps over insertions the edit's author had not seen and that order before
// the edit: among concurrent insertions at one position, larger ids go first.
static bool seek_concurrent(void *ctx, const void *summary, const void *item) {
    UNUSED(summary);
    const ConcurrentSeek *s = ctx;
    const Fragment *f = item;
    if (!f) return false;
    return !version_observed(s->version, f->ins) && opid_key(f->ins) > s->key;
}

static u32 del_push(Buffer *b, u32 head, OpId edit) {
    DelNode node = {edit, head};
    array_push(&b->dels, node);
    return (u32)b->dels.len - 1;
}

static void ranges_add(DelRanges *ranges, const Fragment *f) {
    if (ranges->len) {
        DelRange *last = &array_last(ranges);
        if (opid_eq(last->ins, f->ins) && last->end == f->ins_offset) {
            last->end += f->len;
            return;
        }
    }
    DelRange r = {f->ins, f->ins_offset, f->ins_offset + f->len};
    array_push(ranges, r);
}

static void log_text_edit(Buffer *b, u32 start, u32 old_len, u32 new_len, u32 old_lines,
                          u32 new_lines, u32 old_tail, u32 new_tail) {
    TextPoint p = rope_offset_to_point(&b->cur.text, start);
    TextEdit e = {start, p.row, p.col, old_len, new_len, old_lines, new_lines, old_tail, new_tail};
    array_push(&b->text_edits, e);
}

// Moves a fragment's text from the visible rope to the hidden one or back.
static void move_text(Buffer *b, bool show, u32 vis, u32 del, u32 len) {
    Rope *from = show ? &b->deleted : &b->cur.text;
    Rope *to = show ? &b->cur.text : &b->deleted;
    u32 from_at = show ? del : vis, to_at = show ? vis : del;
    Rope text = rope_remove(from, from_at, from_at + len);
    TextSummary sum = rope_summary(&text);
    rope_insert_rope(to, to_at, text);
    if (show)
        log_text_edit(b, vis, 0, len, 0, sum.lines, 0, sum.last_line_bytes);
    else
        log_text_edit(b, vis, len, 0, sum.lines, 0, sum.last_line_bytes, 0);
}

// A seek in the coordinates of a version: the text its author had seen.
static VersionSeek version_seek(const Buffer *b, const Version *v) {
    VersionSeek seek = {.version = v, .threshold = UINT32_MAX};
    seek.all = version_includes(v, &b->edits);
    for (u32 r = 0; r < b->edits.len; r++) {
        u32 seen = version_get(v, r);
        if (seen < b->edits.values[r]) seek.threshold = MIN(seek.threshold, seen);
    }
    return seek;
}

// Whether an offset of a version's text is between two characters. Fragments begin and end
// between characters, so only an offset inside one has to be looked at; the bytes of an
// insertion are the same on every replica, and so is the answer.
static bool on_character(const Buffer *b, const Version *v, u32 at) {
    VersionSeek seek = version_seek(b, v);
    seek.target = at;
    TreeCursor c;
    cursor_init(&c, &b->cur.fragments);
    cursor_seek(&c, seek_version, &seek);
    const Fragment *f = cursor_item(&c);
    if (!f || !(seek.all || version_observed(v, f->ins))) return true;
    if (seek.pos >= at || seek.pos + f->len <= at) return true;
    const FragSummary *before = cursor_start(&c);
    u32 where = (f->visible ? before->visible : before->deleted) + (at - seek.pos);
    char byte = 0;
    rope_read(f->visible ? &b->cur.text : &b->deleted, where, where + 1, &byte);
    return ((u8)byte & 0xC0) != 0x80;
}

// An edit whose range cuts a character would leave text that is not UTF-8. No replica makes
// one (buf_edit clips), so one that arrives is refused, by everyone alike.
static bool edit_on_characters(const Buffer *b, const Operation *op) {
    if (op->kind != OP_EDIT) return true;
    return on_character(b, &op->version, op->start) &&
           (op->end == op->start || on_character(b, &op->version, op->end));
}

static void apply_edit(Buffer *b, const Operation *op) {
    if (b->needs_relabel) relabel(b);

    const Version *v = &op->version;
    VersionSeek seek = version_seek(b, v);
#define OBSERVED(f) (seek.all || version_observed(v, (f)->ins))

    // 1. Split the fragments at the start of the range. `left` receives every
    //    fragment that ends before it, in the version's coordinates.
    Tree left, right;
    seek.target = op->start;
    tree_split(&b->cur.fragments, seek_version, &seek, &left, &right);
    const Fragment *first = tree_first(&right);
    if (first && OBSERVED(first) && seek.pos < op->start) {
        Fragment f;
        tree_pop_first(&right, &f);
        if (seek.pos + f.len <= op->start) {
            // Ends exactly at the start (or the range was clamped): keep whole.
            tree_push(&left, &f);
        } else {
            Fragment prefix, suffix;
            frag_split(b, frags_max_loc(&left), &f, op->start - seek.pos, &prefix, &suffix);
            tree_push(&left, &prefix);
            frags_prepend(&right, &suffix);
        }
    }

    // 2. Order against concurrent insertions at the same position.
    ConcurrentSeek cseek = {v, opid_key(op->id)};
    Tree concurrent;
    tree_split(&right, seek_concurrent, &cseek, &concurrent, &right);
    tree_append(&left, concurrent);

    // 3. Insert the new text.
    if (op->text_len) {
        Fragment nf = {0};
        nf.loc = loc_between(b, frags_max_loc(&left), frags_min_loc(b, &right));
        nf.ins = op->id;
        nf.len = op->text_len;
        nf.visible = 1;
        u32 at = frags_summary(&left)->visible;
        rope_replace(&b->cur.text, at, at, (Str){op->text, op->text_len});
        TextSummary ins = text_summarize((Str){op->text, op->text_len});
        log_text_edit(b, at, 0, op->text_len, 0, ins.lines, 0, ins.last_line_bytes);
        tree_push(&left, &nf);
        index_insert(&b->cur.index, piece_of(&nf));
    }

    // 4. Hide the fragments in the range that the author could see.
    if (op->end > op->start) {
        Tree mid, rest;
        seek.target = op->end - op->start;
        seek.pos = 0;
        seek.inclusive = true;
        tree_split(&right, seek_version, &seek, &mid, &rest);
        first = tree_first(&rest);
        if (first && OBSERVED(first) && seek.pos < seek.target) {
            // The range ends inside this fragment.
            Fragment f, prefix, suffix;
            tree_pop_first(&rest, &f);
            Locator prev = tree_is_empty(&mid) ? frags_max_loc(&left) : frags_max_loc(&mid);
            frag_split(b, prev, &f, seek.target - seek.pos, &prefix, &suffix);
            tree_push(&mid, &prefix);
            frags_prepend(&rest, &suffix);
        }

        DelRanges ranges = {0};
        u32 vis = frags_summary(&left)->visible;
        u32 del = frags_summary(&left)->deleted;
        TreeCursor c;
        cursor_init(&c, &mid);
        for (const Fragment *f; (f = cursor_item(&c)) != NULL; cursor_next(&c)) {
            Fragment g = *f;
            if (OBSERVED(f) && frag_was_visible(b, f, v)) {
                g.del_head = del_push(b, f->del_head, op->id);
                ranges_add(&ranges, f);
                if (f->visible) {
                    move_text(b, false, vis, del, f->len);
                    g.visible = 0;
                }
                del += f->len;
            } else if (f->visible) {
                vis += f->len;
            } else {
                del += f->len;
            }
            tree_push(&left, &g);
        }
        tree_free(&mid);
        right = rest;
        if (ranges.len) {
            array_push(&b->ranges, ranges);
            map_put(&b->edit_ranges, opid_key(op->id), b->ranges.len - 1);
        }
    }
#undef OBSERVED

    tree_append(&left, right);
    b->cur.fragments = left;
}

// ---------------------------------------------------------------------------
// Applying undo

typedef Array(Locator) Locators;

static bool seek_loc(void *ctx, const void *summary, const void *item) {
    UNUSED(item);
    const FragSummary *fs = summary;
    return loc_u(fs->max_loc) < loc_u(*(const Locator *)ctx);
}

// Collects the fragments holding [start, end) of an insertion.
static void collect_pieces(const Buffer *b, OpId ins, u32 start, u32 end, Locators *out) {
    PieceSeek seek = {opid_key(ins), start, false};
    TreeCursor c;
    cursor_init(&c, &b->cur.index);
    cursor_seek(&c, seek_piece, &seek);
    for (const Piece *p; (p = cursor_item(&c)) != NULL; cursor_next(&c)) {
        if (!opid_eq(p->ins, ins) || p->offset >= end) break;
        array_push(out, p->loc);
    }
}

// Recomputes one fragment's visibility and moves its text between the ropes.
static void frag_refresh(Buffer *b, Locator loc) {
    Tree left, right;
    tree_split(&b->cur.fragments, seek_loc, &loc, &left, &right);
    Fragment f;
    tree_pop_first(&right, &f);
    ASSERT(loc_u(f.loc) == loc_u(loc));
    u32 visible = frag_is_visible(b, &f);
    if (visible != f.visible) {
        u32 vis = frags_summary(&left)->visible;
        u32 del = frags_summary(&left)->deleted;
        move_text(b, visible, vis, del, f.len);
        f.visible = visible;
    }
    tree_push(&left, &f);
    tree_append(&left, right);
    b->cur.fragments = left;
}

static void apply_undo(Buffer *b, const Operation *op) {
    Locators locs = {0};
    for (u32 i = 0; i < op->count_len; i++) {
        OpId edit = op->counts[i].edit;
        u64 head = 0;
        map_get(&b->undo_heads, opid_key(edit), &head);
        UndoEntry entry = {op->id, op->counts[i].count, (u32)head};
        array_push(&b->undo_entries, entry);
        map_put(&b->undo_heads, opid_key(edit), b->undo_entries.len - 1);

        // Affected fragments: the text the edit inserted and the text it hid.
        collect_pieces(b, edit, 0, UINT32_MAX, &locs);
        u64 idx;
        if (map_get(&b->edit_ranges, opid_key(edit), &idx)) {
            const DelRanges *ranges = &b->ranges.items[idx];
            for (usize r = 0; r < ranges->len; r++)
                collect_pieces(b, ranges->items[r].ins, ranges->items[r].start,
                               ranges->items[r].end, &locs);
        }
    }
    for (usize i = 0; i < locs.len; i++) frag_refresh(b, locs.items[i]);
    array_free(&locs);
}

static void apply_selections(Buffer *b, const Operation *op) {
    SelectionSet *set = NULL;
    for (usize i = 0; i < b->selections.len; i++)
        if (b->selections.items[i].replica == op->id.replica) set = &b->selections.items[i];
    if (!set) {
        SelectionSet fresh = {.replica = op->id.replica};
        array_push(&b->selections, fresh);
        set = &array_last(&b->selections);
    }
    if (opid_key(op->id) <= opid_key(set->stamp)) return; // older than what we have
    free(set->items);
    set->items = dup_mem(op->selections, op->selection_len * sizeof(Selection));
    set->count = op->selection_len;
    set->stamp = op->id;
}

// Applies an operation whose dependencies are met; takes ownership of op.
static void apply_op(Buffer *b, Operation *op) {
    switch (op->kind) {
    case OP_EDIT:
        apply_edit(b, op);
        break;
    case OP_UNDO:
        apply_undo(b, op);
        break;
    case OP_SELECTIONS:
        apply_selections(b, op);
        break;
    }
    b->lamport = MAX(b->lamport, op->id.value);
    version_observe(&b->cur.version, op->id);
    if (op->kind != OP_SELECTIONS) version_observe(&b->edits, op->id);
    if (op->kind == OP_SELECTIONS) {
        // Cursor movement is frequent and only the latest matters: keep the
        // replica's own last one (to hand to the network) and nothing else.
        if (op->id.replica == b->replica) {
            op_free(b->last_selection_op);
            b->last_selection_op = op;
        } else {
            op_free(op);
        }
    } else {
        array_push(&b->log, op);
    }
}

static bool op_valid(const Operation *op) {
    if (op->id.replica == 0 || op->id.replica > REPLICA_MAX || op->id.value == 0) return false;
    // The last number would leave none for the operation after it: this replica's next one
    // would be numbered 0, which every other refuses.
    if (op->id.value == UINT32_MAX) return false;
    if (op->version.len > REPLICA_MAX + 1) return false;
    // An operation always follows everything its author had seen.
    for (u32 i = 0; i < op->version.len; i++)
        if (op->version.values[i] >= op->id.value) return false;
    switch (op->kind) {
    case OP_EDIT:
        if (op->start > op->end) return false;
        if (op->start == op->end && op->text_len == 0) return false;
        return utf8_valid((Str){op->text, op->text_len});
    case OP_UNDO:
        for (u32 i = 0; i < op->count_len; i++) {
            if (!version_observed(&op->version, op->counts[i].edit)) return false;
            // As for the id: the count after the last one would be 0.
            if (op->counts[i].count == UINT32_MAX) return false;
        }
        return true;
    case OP_SELECTIONS:
        return true;
    }
    return false;
}

// Whether the operation was applied before. Selections wait for no other
// selection, so a later edit of their author may come first: they are known
// by what the author's set holds, not by the version.
static bool seen_before(const Buffer *b, const Operation *op) {
    if (op->kind != OP_SELECTIONS) return version_observed(&b->edits, op->id);
    for (usize i = 0; i < b->selections.len; i++)
        if (b->selections.items[i].replica == op->id.replica)
            return opid_key(op->id) <= opid_key(b->selections.items[i].stamp);
    return false;
}

ApplyResult buf_apply(Buffer *b, const Operation *op) {
    if (!op_valid(op)) return APPLY_INVALID;
    if (seen_before(b, op)) return APPLY_DUPLICATE;
    if (!version_includes(&b->cur.version, &op->version)) {
        array_push(&b->deferred, op_clone(op));
        return APPLY_DEFERRED;
    }
    if (!edit_on_characters(b, op)) return APPLY_INVALID;
    apply_op(b, op_clone(op));
    // Applying one operation may unblock others.
    bool progress = b->deferred.len > 0;
    while (progress) {
        progress = false;
        for (usize i = 0; i < b->deferred.len;) {
            Operation *d = b->deferred.items[i];
            if (seen_before(b, d)) {
                op_free(d);
                array_remove(&b->deferred, i);
            } else if (version_includes(&b->cur.version, &d->version)) {
                array_remove(&b->deferred, i);
                if (!edit_on_characters(b, d)) {
                    op_free(d); // what it waited for has come, and shows it cuts a character
                    continue;
                }
                apply_op(b, d);
                progress = true;
            } else {
                i++;
            }
        }
    }
    return APPLY_OK;
}

usize buf_deferred_count(const Buffer *b) {
    return b->deferred.len;
}

// ---------------------------------------------------------------------------
// Local editing

typedef struct VisibleSeek {
    u32 target;
    u32 pos;
    bool range_end;
} VisibleSeek;

static bool seek_visible(void *ctx, const void *summary, const void *item) {
    VisibleSeek *s = ctx;
    u32 len = ((const FragSummary *)summary)->visible;
    bool skip;
    if (!s->range_end) {
        // Past everything that ends at or before the target, hidden fragments included.
        skip = s->pos + len <= s->target;
    } else if (item) {
        // Past every fragment that starts before the target and ends by it.
        skip = s->pos < s->target && s->pos + len <= s->target;
    } else {
        skip = s->pos + len < s->target;
    }
    if (skip) s->pos += len;
    return skip;
}

// Converts a visible offset to a full offset (visible + hidden bytes before it).
static u32 full_offset(const Buffer *b, u32 offset, bool range_end) {
    VisibleSeek seek = {offset, 0, range_end};
    TreeCursor c;
    cursor_init(&c, &b->cur.fragments);
    cursor_seek(&c, seek_visible, &seek);
    return offset + ((const FragSummary *)cursor_start(&c))->deleted;
}

static Operation *op_new(Buffer *b, OpKind kind) {
    Operation *op = calloc(1, sizeof *op);
    ASSERT(op);
    op->kind = kind;
    op->version = version_clone(&b->edits);
    op->id = (OpId){b->replica, b->lamport + 1};
    return op;
}

static void transaction_free(Transaction *t) {
    free(t->edits);
    *t = (Transaction){0};
}

static void history_record(Buffer *b, OpId edit) {
    if (!(b->txn_depth > 0 && b->txn_open)) {
        if (!(b->merge_next && b->undo_stack.len > 0)) {
            Transaction t = {0};
            array_push(&b->undo_stack, t);
        }
        b->merge_next = false;
        b->txn_open = b->txn_depth > 0;
    }
    Transaction *t = &array_last(&b->undo_stack);
    if (t->len == t->cap) {
        t->cap = t->cap ? t->cap * 2 : 4;
        t->edits = realloc(t->edits, t->cap * sizeof(OpId));
        ASSERT(t->edits);
    }
    t->edits[t->len++] = edit;
    for (usize i = 0; i < b->redo_stack.len; i++) transaction_free(&b->redo_stack.items[i]);
    array_clear(&b->redo_stack);
}

const Operation *buf_edit(Buffer *b, u32 start, u32 end, Str text) {
    u32 len = rope_len(&b->cur.text);
    end = MIN(end, len);
    start = MIN(start, end);
    bool empty = start == end;
    start = rope_clip(&b->cur.text, start, false);
    end = empty ? start : rope_clip(&b->cur.text, end, true);
    if (start == end && text.len == 0) return NULL;
    ASSERT(utf8_valid(text));
    ASSERT(text.len <= UINT32_MAX - len);
    if (b->filter && !b->filter(b->filter_user, start, end, text)) return NULL;
    if (b->needs_relabel) relabel(b);

    Operation *op = op_new(b, OP_EDIT);
    op->start = full_offset(b, start, false);
    op->end = end > start ? full_offset(b, end, true) : op->start;
    op->text = dup_mem(text.ptr, text.len);
    op->text_len = (u32)text.len;
    apply_op(b, op);
    history_record(b, op->id);
    if (b->listener) b->listener(b->listener_user, op);
    return op;
}

void buf_set_op_listener(Buffer *b, OpListener listener, void *user) {
    b->listener = listener;
    b->listener_user = user;
}

void buf_set_edit_filter(Buffer *b, EditFilter filter, void *user) {
    b->filter = filter;
    b->filter_user = user;
}

bool buf_joins_transaction(const Buffer *b) {
    return (b->txn_depth > 0 && b->txn_open) || (b->merge_next && b->undo_stack.len > 0);
}

void buf_merge_next_transaction(Buffer *b, bool merge) {
    b->merge_next = merge;
}
bool buf_can_undo(const Buffer *b) {
    return b->undo_stack.len > 0;
}
bool buf_can_redo(const Buffer *b) {
    return b->redo_stack.len > 0;
}
u64 buf_undo_id(const Buffer *b) {
    return b->undo_stack.len ? opid_key(array_last(&b->undo_stack).edits[0]) : 0;
}
u64 buf_redo_id(const Buffer *b) {
    return b->redo_stack.len ? opid_key(array_last(&b->redo_stack).edits[0]) : 0;
}

u32 buf_history_steps(const Buffer *b, bool redo) {
    return (u32)(redo ? b->redo_stack.len : b->undo_stack.len);
}

const OpId *buf_history_step(const Buffer *b, bool redo, u32 index, u32 *len) {
    ASSERT(index < buf_history_steps(b, redo));
    const Transaction *t = redo ? &b->redo_stack.items[index] : &b->undo_stack.items[index];
    *len = t->len;
    return t->edits;
}

bool buf_history_push(Buffer *b, bool redo, const OpId *edits, u32 len) {
    if (len == 0 || b->txn_depth > 0) return false;
    for (u32 i = 0; i < len; i++)
        if (edits[i].replica == 0 || edits[i].replica > REPLICA_MAX ||
            !version_observed(&b->edits, edits[i]))
            return false;
    Transaction t = {dup_mem(edits, len * sizeof *edits), len, len};
    if (redo)
        array_push(&b->redo_stack, t);
    else
        array_push(&b->undo_stack, t);
    return true;
}
usize buf_text_edit_count(const Buffer *b) {
    return b->text_edits.len;
}
const TextEdit *buf_text_edits(const Buffer *b, usize from, usize *count) {
    from = MIN(from, b->text_edits.len);
    *count = b->text_edits.len - from;
    return *count ? b->text_edits.items + from : NULL; // NULL + 0 is undefined in C11
}

void buf_transaction_begin(Buffer *b) {
    if (b->txn_depth++ == 0) b->txn_open = false;
}

void buf_transaction_end(Buffer *b) {
    ASSERT(b->txn_depth > 0);
    if (--b->txn_depth == 0) b->txn_open = false;
}

static const Operation *undo_transaction(Buffer *b, const Transaction *t) {
    Operation *op = op_new(b, OP_UNDO);
    op->counts = malloc(t->len * sizeof(UndoCount));
    ASSERT(op->counts);
    op->count_len = t->len;
    for (u32 i = 0; i < t->len; i++)
        op->counts[i] = (UndoCount){t->edits[i], undo_count(b, t->edits[i]) + 1};
    apply_op(b, op);
    if (b->listener) b->listener(b->listener_user, op);
    return op;
}

const Operation *buf_undo(Buffer *b) {
    if (b->undo_stack.len == 0 || b->txn_depth > 0) return NULL;
    Transaction t = array_pop(&b->undo_stack);
    const Operation *op = undo_transaction(b, &t);
    array_push(&b->redo_stack, t);
    return op;
}

const Operation *buf_redo(Buffer *b) {
    if (b->redo_stack.len == 0 || b->txn_depth > 0) return NULL;
    Transaction t = array_pop(&b->redo_stack);
    const Operation *op = undo_transaction(b, &t);
    array_push(&b->undo_stack, t);
    return op;
}

const Operation *buf_set_selections(Buffer *b, const Selection *selections, u32 count) {
    Operation *op = op_new(b, OP_SELECTIONS);
    op->selections = dup_mem(selections, count * sizeof(Selection));
    op->selection_len = count;
    apply_op(b, op);
    if (b->listener) b->listener(b->listener_user, op);
    return op;
}

const Selection *buf_selections(const Buffer *b, u32 replica, u32 *count) {
    for (usize i = 0; i < b->selections.len; i++) {
        if (b->selections.items[i].replica == replica) {
            *count = b->selections.items[i].count;
            return b->selections.items[i].items;
        }
    }
    *count = 0;
    return NULL;
}

// ---------------------------------------------------------------------------
// Anchors

Anchor snapshot_anchor_at(const BufferSnapshot *snap, u32 offset, Bias bias) {
    u32 len = frags_summary(&snap->fragments)->visible;
    offset = MIN(offset, len);
    if (bias == BIAS_LEFT && offset == 0) return ANCHOR_MIN;
    if (bias == BIAS_RIGHT && offset == len) return ANCHOR_MAX;
    // BIAS_LEFT stops at the visible fragment that contains or ends at the
    // offset, BIAS_RIGHT at the one that contains or starts at it.
    VisibleSeek seek = {bias == BIAS_LEFT ? offset - 1 : offset, 0, false};
    TreeCursor c;
    cursor_init(&c, &snap->fragments);
    cursor_seek(&c, seek_visible, &seek);
    const Fragment *f = cursor_item(&c);
    ASSERT(f && f->visible);
    return (Anchor){f->ins, f->ins_offset + (offset - seek.pos), bias};
}

bool snapshot_anchor_resolve(const BufferSnapshot *snap, Anchor a, u32 *offset) {
    u32 len = frags_summary(&snap->fragments)->visible;
    *offset = len;
    if (a.ins.replica == UINT32_MAX) {
        if (a.ins.value == 0) *offset = 0;
        return a.ins.value <= 1;
    }
    PieceSeek pseek = {opid_key(a.ins), a.offset, a.bias == BIAS_LEFT && a.offset > 0};
    TreeCursor pc;
    cursor_init(&pc, &snap->index);
    cursor_seek(&pc, seek_piece, &pseek);
    const Piece *p = cursor_item(&pc);
    if (!p || !opid_eq(p->ins, a.ins) || a.offset < p->offset || a.offset > p->offset + p->len)
        return false;
    Locator loc = p->loc;
    TreeCursor fc;
    cursor_init(&fc, &snap->fragments);
    cursor_seek(&fc, seek_loc, &loc);
    const Fragment *f = cursor_item(&fc);
    ASSERT(f && loc_u(f->loc) == loc_u(loc));
    u32 base = ((const FragSummary *)cursor_start(&fc))->visible;
    *offset = base + (f->visible ? a.offset - f->ins_offset : 0);
    return true;
}

bool snapshot_next_unseen(const BufferSnapshot *snap, const Version *seen, u32 from, u32 end,
                          u32 *start, u32 *stop) {
    end = MIN(end, frags_summary(&snap->fragments)->visible);
    if (from >= end) return false;
    VisibleSeek seek = {from, 0, false};
    TreeCursor c;
    cursor_init(&c, &snap->fragments);
    cursor_seek(&c, seek_visible, &seek);
    u32 pos = seek.pos;
    bool found = false;
    for (const Fragment *f; pos < end && (f = cursor_item(&c)) != NULL; cursor_next(&c)) {
        if (!f->visible) continue;
        bool unseen = !version_observed(seen, f->ins);
        if (found && !unseen) break;
        if (unseen && !found) *start = MAX(pos, from), found = true;
        pos += f->len;
        if (found) *stop = MIN(pos, end);
    }
    return found;
}

Anchor buf_anchor_at(const Buffer *b, u32 offset, Bias bias) {
    return snapshot_anchor_at(&b->cur, offset, bias);
}

u32 buf_anchor_offset(const Buffer *b, Anchor anchor) {
    u32 offset;
    snapshot_anchor_resolve(&b->cur, anchor, &offset);
    return offset;
}

// ---------------------------------------------------------------------------
// Lifecycle and accessors

Buffer *buf_new(u32 replica, Str base_text) {
    ASSERT(replica >= 1 && replica <= REPLICA_MAX);
    ASSERT(utf8_valid(base_text));
    Buffer *b = calloc(1, sizeof *b);
    ASSERT(b);
    b->replica = replica;
    b->loc_max = ~(u128)0;
    b->loc_step = (u128)1 << 64;
    b->cur.text = rope_from_str(base_text);
    b->cur.fragments = tree_new(&k_frag_ops);
    b->cur.index = tree_new(&k_piece_ops);
    b->deleted = rope_new();
    b->base = dup_mem(base_text.ptr, base_text.len);
    b->base_len = (u32)base_text.len;
    DelNode none = {0};
    array_push(&b->dels, none);
    UndoEntry no_entry = {0};
    array_push(&b->undo_entries, no_entry);
    if (base_text.len) {
        Fragment f = {0};
        f.loc = loc_between(b, (Locator){0, 0}, loc_from(b->loc_max));
        f.len = (u32)base_text.len;
        f.visible = 1;
        tree_push(&b->cur.fragments, &f);
        index_insert(&b->cur.index, piece_of(&f));
    }
    return b;
}

bool buf_adopt_base(Buffer *b, Buffer *from) {
    // Only an empty buffer nothing was written to takes a base text, and only from a buffer
    // that is nothing but one: anything else would need operations to reach the other replicas.
    // Text, even hidden, means fragments; every edit, undo and remote operation is logged.
    if (b->log.len || b->deferred.len || !tree_is_empty(&b->cur.fragments) || from->log.len ||
        from->deferred.len)
        return false;
    Rope text = b->cur.text;
    b->cur.text = from->cur.text;
    from->cur.text = text;
    Tree t = b->cur.fragments;
    b->cur.fragments = from->cur.fragments;
    from->cur.fragments = t;
    t = b->cur.index; // mutate: ignore (empty: what `from` gets back is only freed)
    b->cur.index = from->cur.index;
    from->cur.index = t;
    char *base = b->base;
    b->base = from->base;
    from->base = base;
    b->base_len = from->base_len;
    from->base_len = 0; // mutate: ignore (`from` is only freed)
    // The fragments' locators: both buffers are fresh, with the same scale, and a base text is
    // one fragment, so nothing needs relabelling.
    // What follows the text sees the whole of it arrive at once.
    TextSummary sum = rope_summary(&b->cur.text);
    if (sum.bytes) log_text_edit(b, 0, 0, sum.bytes, 0, sum.lines, 0, sum.last_line_bytes);
    return true;
}

void snapshot_free(BufferSnapshot *snap) {
    rope_free(&snap->text);
    tree_free(&snap->fragments);
    tree_free(&snap->index);
    version_free(&snap->version);
}

void buf_free(Buffer *b) {
    if (!b) return;
    snapshot_free(&b->cur);
    version_free(&b->edits);
    rope_free(&b->deleted);
    array_free(&b->dels);
    map_free(&b->edit_ranges);
    for (usize i = 0; i < b->ranges.len; i++) array_free(&b->ranges.items[i]);
    array_free(&b->ranges);
    map_free(&b->undo_heads);
    array_free(&b->undo_entries);
    for (usize i = 0; i < b->log.len; i++) op_free(b->log.items[i]);
    array_free(&b->log);
    for (usize i = 0; i < b->deferred.len; i++) op_free(b->deferred.items[i]);
    array_free(&b->deferred);
    for (usize i = 0; i < b->undo_stack.len; i++) transaction_free(&b->undo_stack.items[i]);
    array_free(&b->undo_stack);
    for (usize i = 0; i < b->redo_stack.len; i++) transaction_free(&b->redo_stack.items[i]);
    array_free(&b->redo_stack);
    for (usize i = 0; i < b->selections.len; i++) free(b->selections.items[i].items);
    array_free(&b->selections);
    op_free(b->last_selection_op);
    array_free(&b->text_edits);
    free(b->base);
    free(b);
}

u32 buf_replica(const Buffer *b) {
    return b->replica;
}
const Rope *buf_text(const Buffer *b) {
    return &b->cur.text;
}
u32 buf_len(const Buffer *b) {
    return rope_len(&b->cur.text);
}
Str buf_base_text(const Buffer *b) {
    return (Str){b->base, b->base_len};
}
const Version *buf_version(const Buffer *b) {
    return &b->cur.version;
}

const Version *buf_edit_version(const Buffer *b) {
    return &b->edits;
}

BufferSnapshot buf_snapshot(const Buffer *b) {
    BufferSnapshot s;
    s.text = rope_clone(&b->cur.text);
    s.fragments = tree_clone(&b->cur.fragments);
    s.index = tree_clone(&b->cur.index);
    s.version = version_clone(&b->cur.version);
    return s;
}

usize buf_op_count(const Buffer *b) {
    return b->log.len;
}
const Operation *buf_op(const Buffer *b, usize index) {
    return b->log.items[index];
}

void buf_debug_set_locator_space(Buffer *b, u64 max, u64 step) {
    b->loc_max = max;
    b->loc_step = step;
    relabel(b);
}
u32 buf_debug_relabel_count(const Buffer *b) {
    return b->relabel_count;
}
u32 buf_debug_fragment_count(const Buffer *b) {
    return frags_summary(&b->cur.fragments)->count;
}

// Estimates: the text is pinned by tests, the bookkeeping around it (a few bytes an entry) is
// not, so its lines are left out of mutation testing.
static usize op_memory(const Operation *op) {
    usize n = sizeof *op + op->text_len;
    n += op->count_len * sizeof *op->counts;         // mutate: ignore (estimate)
    n += op->selection_len * sizeof *op->selections; // mutate: ignore (estimate)
    n += op->version.cap * sizeof(u32);              // mutate: ignore (estimate)
    return n;
}

// Undo or redo steps: an edit id for each edit they hold.
static usize steps_memory(const Transaction *steps, usize count) {
    usize n = count * sizeof *steps;                                    // mutate: ignore (estimate)
    for (usize i = 0; i < count; i++) n += steps[i].cap * sizeof(OpId); // mutate: ignore (estimate)
    return n;                                                           // mutate: ignore (estimate)
}

usize buf_memory(const Buffer *b) {
    usize n = sizeof *b + rope_len(&b->cur.text) + rope_len(&b->deleted) + b->base_len;
    // A fragment sits in two trees: in order, and in the index by insertion.
    usize fragments = frags_summary(&b->cur.fragments)->count;
    n += fragments * (sizeof(Fragment) + sizeof(FragSummary)) * 2;      // mutate: ignore (estimate)
    n += b->dels.cap * sizeof *b->dels.items;                           // mutate: ignore (estimate)
    n += b->ranges.cap * sizeof *b->ranges.items;                       // mutate: ignore (estimate)
    n += b->undo_entries.cap * sizeof *b->undo_entries.items;           // mutate: ignore (estimate)
    n += b->text_edits.cap * sizeof *b->text_edits.items;               // mutate: ignore (estimate)
    n += b->selections.cap * sizeof *b->selections.items;               // mutate: ignore (estimate)
    for (usize i = 0; i < b->ranges.len; i++)                           // mutate: ignore (estimate)
        n += b->ranges.items[i].cap * sizeof *b->ranges.items[i].items; // mutate: ignore (estimate)
    for (usize i = 0; i < b->log.len; i++) n += sizeof(Operation *) + op_memory(b->log.items[i]);
    // Operations waiting for one they depend on: only from another replica.
    for (usize i = 0; i < b->deferred.len; i++)                     // mutate: ignore (estimate)
        n += sizeof(Operation *) + op_memory(b->deferred.items[i]); // mutate: ignore (estimate)
    n += steps_memory(b->undo_stack.items, b->undo_stack.len);      // mutate: ignore (estimate)
    n += steps_memory(b->redo_stack.items, b->redo_stack.len);      // mutate: ignore (estimate)
    return n;
}

// ---------------------------------------------------------------------------
// Invariants

void buf_check(const Buffer *b) {
    tree_check(&b->cur.fragments);
    tree_check(&b->cur.index);
    rope_check(&b->cur.text);
    rope_check(&b->deleted);
    const FragSummary *total = frags_summary(&b->cur.fragments);
    ASSERT(total->visible == rope_len(&b->cur.text));
    ASSERT(total->deleted == rope_len(&b->deleted));

    // Insertion id -> the text it inserted, from the operation log.
    Map texts = {0};
    for (usize i = 0; i < b->log.len; i++)
        if (b->log.items[i]->kind == OP_EDIT) map_put(&texts, opid_key(b->log.items[i]->id), i);

    ByteBuf scratch = {0};
    TreeCursor c;
    cursor_init(&c, &b->cur.fragments);
    u128 prev = 0;
    u32 count = 0;
    for (const Fragment *f; (f = cursor_item(&c)) != NULL; cursor_next(&c), count++) {
        const FragSummary *before = cursor_start(&c);
        ASSERT(f->len > 0);
        ASSERT(loc_u(f->loc) > prev && loc_u(f->loc) - prev >= 2);
        ASSERT(b->loc_max - loc_u(f->loc) >= 2);
        prev = loc_u(f->loc);
        ASSERT(f->visible == (u32)frag_is_visible(b, f));

        // The index knows this fragment.
        PieceSeek seek = {opid_key(f->ins), f->ins_offset, false};
        TreeCursor pc;
        cursor_init(&pc, &b->cur.index);
        cursor_seek(&pc, seek_piece, &seek);
        const Piece *p = cursor_item(&pc);
        ASSERT(p && opid_eq(p->ins, f->ins) && p->offset == f->ins_offset && p->len == f->len);
        ASSERT(loc_u(p->loc) == loc_u(f->loc));

        // The rope holds exactly the text that insertion put there.
        const char *src;
        u32 src_len;
        u64 idx;
        if (opid_key(f->ins) == 0) {
            src = b->base;
            src_len = b->base_len;
        } else {
            ASSERT(map_get(&texts, opid_key(f->ins), &idx));
            src = b->log.items[idx]->text;
            src_len = b->log.items[idx]->text_len;
        }
        ASSERT(f->ins_offset + f->len <= src_len);
        array_reserve(&scratch, f->len);
        if (f->visible)
            rope_read(&b->cur.text, before->visible, before->visible + f->len,
                      (char *)scratch.items);
        else
            rope_read(&b->deleted, before->deleted, before->deleted + f->len,
                      (char *)scratch.items);
        ASSERT(memcmp(scratch.items, src + f->ins_offset, f->len) == 0);
    }
    ASSERT(count == total->count);
    ASSERT(((const PieceSummary *)tree_summary(&b->cur.index))->count == count);

    // The index is sorted and tiles each insertion without gaps.
    TreeCursor pc;
    cursor_init(&pc, &b->cur.index);
    Piece last = {0};
    bool have = false;
    for (const Piece *p; (p = cursor_item(&pc)) != NULL; cursor_next(&pc)) {
        if (have && opid_eq(last.ins, p->ins))
            ASSERT(p->offset == last.offset + last.len);
        else {
            ASSERT(!have || opid_key(p->ins) > opid_key(last.ins));
            ASSERT(p->offset == 0);
        }
        last = *p;
        have = true;
    }
    array_free(&scratch);
    map_free(&texts);
}
