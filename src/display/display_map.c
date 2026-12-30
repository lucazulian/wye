#include "display/display_map.h"

#include "base/array.h"
#include "base/grapheme.h"
#include "text/tree.h"

#include <stdlib.h>

enum { LINE_DIRTY = 1, LINE_HIDDEN = 2 };

// One item per buffer line.
typedef struct LineItem {
    u32 rows; // display rows; 0 when hidden by a fold
    u32 flags;
} LineItem;

typedef struct LineSummary {
    u32 lines;
    u32 rows;
    u32 dirty;
    u32 pad;
} LineSummary;

static void line_summarize(const void *item, void *out) {
    const LineItem *l = item;
    LineSummary s = {1, l->rows, (l->flags & LINE_DIRTY) ? 1 : 0, 0};
    memcpy(out, &s, sizeof s);
}

static void line_add(void *acc_, const void *s_) {
    LineSummary *acc = acc_;
    const LineSummary *s = s_;
    acc->lines += s->lines;
    acc->rows += s->rows;
    acc->dirty += s->dirty;
}

static const TreeOps k_line_ops = {sizeof(LineItem), sizeof(LineSummary), line_summarize, line_add};

typedef struct Fold {
    Anchor start, end; // in the first and the last line of the fold
} Fold;

typedef struct Inlay {
    Anchor at;
    u32 offset; // resolved at the last sync
    char *text;
    u32 len;
    u32 owner; // whose set it belongs to (see dmap_set_inlays_of)
} Inlay;

struct DisplayMap {
    Buffer *buf;
    Tree lines;
    usize edits_seen;
    u32 tab_width;
    u32 wrap_width;
    Array(Fold) folds;
    Array(Inlay) inlays; // sorted by offset
};

// --- tree helpers -------------------------------------------------------------

typedef struct LineSeek {
    u32 target, pos;
} LineSeek;

static bool seek_line(void *ctx, const void *summary, const void *item) {
    UNUSED(item);
    LineSeek *s = ctx;
    u32 n = ((const LineSummary *)summary)->lines;
    if (s->pos + n > s->target) return false;
    s->pos += n;
    return true;
}

static bool seek_row(void *ctx, const void *summary, const void *item) {
    UNUSED(item);
    LineSeek *s = ctx;
    u32 n = ((const LineSummary *)summary)->rows;
    if (s->pos + n > s->target) return false;
    s->pos += n;
    return true;
}

static bool seek_dirty(void *ctx, const void *summary, const void *item) {
    UNUSED(ctx);
    UNUSED(item);
    return ((const LineSummary *)summary)->dirty == 0;
}

static const LineSummary *lines_summary(const DisplayMap *dm) {
    return tree_summary(&dm->lines);
}

static bool needs_layout(const DisplayMap *dm) {
    return dm->wrap_width > 0;
}

// Appends n copies of item. The copies share their nodes, made by doubling a tree that holds
// one, so millions of lines (a large file arriving at once) take microseconds, not a second;
// an edit later copies only the nodes on its path.
static void push_lines(Tree *t, LineItem item, u32 n) {
    if (n < 64) { // mutate: ignore (either way gives the same lines; this is only faster)
        for (u32 i = 0; i < n; i++) tree_push(t, &item);
        return;
    }
    Tree unit = tree_new(&k_line_ops);
    tree_push(&unit, &item);
    while (n) {
        if (n & 1) tree_append(t, tree_clone(&unit));
        n >>= 1;
        if (n) tree_append(&unit, tree_clone(&unit));
    }
    tree_free(&unit); // mutate: ignore (a leak, which LeakSanitizer reports on Linux only)
}

// Replaces `old_count` items starting at `line` with `new_count` copies of item.
static void replace_lines(DisplayMap *dm, u32 line, u32 old_count, u32 new_count, LineItem item) {
    LineSeek s1 = {line, 0};
    Tree left, mid, right;
    tree_split(&dm->lines, seek_line, &s1, &left, &mid);
    LineSeek s2 = {old_count, 0};
    tree_split(&mid, seek_line, &s2, &mid, &right);
    tree_free(&mid);
    push_lines(&left, item, new_count);
    tree_append(&left, right);
    dm->lines = left;
}

static LineItem line_item(const DisplayMap *dm, u32 line, u32 *rows_before) {
    LineSeek s = {line, 0};
    TreeCursor c;
    cursor_init(&c, &dm->lines);
    cursor_seek(&c, seek_line, &s);
    const LineItem *item = cursor_item(&c);
    if (rows_before) *rows_before = ((const LineSummary *)cursor_start(&c))->rows;
    return item ? *item : (LineItem){0, 0};
}

// --- line layout --------------------------------------------------------------

typedef struct LineLayout {
    DisplayCluster *clusters;
    u32 count;
    u32 segments;
    u32 start, end; // buffer offsets of the line (end is capped at DMAP_MAX_LINE)
} LineLayout;

typedef struct Layouter {
    const DisplayMap *dm;
    DisplayCluster *clusters;
    u32 count;
    u32 col, segment;
    u32 segment_first; // index of the first cluster of the current segment
    u32 break_at;      // index after the last space in the current segment
} Layouter;

static void emit(Layouter *l, DisplayCluster c, bool is_space) {
    u32 wrap = l->dm->wrap_width;
    u32 tab = l->dm->tab_width;
    if (c.kind == CLUSTER_TAB) c.width = (u8)(tab - l->col % tab);
    if (wrap && l->col > 0 && l->col + c.width > wrap) {
        // Break after the last space when there is one, so words stay whole.
        u32 from = l->break_at > l->segment_first ? l->break_at : l->count;
        l->segment++;
        l->col = 0;
        for (u32 i = from; i < l->count; i++) {
            DisplayCluster *moved = &l->clusters[i];
            if (moved->kind == CLUSTER_TAB) moved->width = (u8)(tab - l->col % tab);
            moved->segment = l->segment;
            moved->col = l->col;
            l->col += moved->width;
        }
        l->segment_first = from;
        l->break_at = from;
        if (c.kind == CLUSTER_TAB) c.width = (u8)(tab - l->col % tab);
    }
    c.col = l->col;
    c.segment = l->segment;
    l->clusters[l->count++] = c;
    l->col += c.width;
    if (is_space) l->break_at = l->count;
}

// First inlay at or after an offset.
static u32 inlay_lower_bound(const DisplayMap *dm, u32 offset) {
    u32 lo = 0, hi = (u32)dm->inlays.len;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (dm->inlays.items[mid].offset < offset)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

// Lays out the first `max_bytes` bytes of a line.
static void layout_line(const DisplayMap *dm, u32 row, u32 max_bytes, Arena *arena,
                        LineLayout *out) {
    const Rope *rope = buf_text(dm->buf);
    u32 start = rope_line_start(rope, row);
    u32 end = rope_line_end(rope, row);
    if (end - start > max_bytes) end = rope_clip(rope, start + max_bytes, false);
    u32 len = end - start;
    char *text = arena_push(arena, (usize)len + 1, 1);
    rope_read(rope, start, end, text);
    Str line = {text, len};

    u32 inlay = inlay_lower_bound(dm, start);
    usize inlay_bytes = 0;
    for (u32 i = inlay; i < dm->inlays.len && dm->inlays.items[i].offset <= end; i++)
        inlay_bytes += dm->inlays.items[i].len;

    Layouter l = {.dm = dm};
    l.clusters = arena_push(arena, (len + inlay_bytes + 1) * sizeof(DisplayCluster),
                            _Alignof(DisplayCluster));
    usize pos = 0;
    for (;;) {
        // Inlays attached at this offset come before the character there.
        while (inlay < dm->inlays.len && dm->inlays.items[inlay].offset <= start + pos) {
            Str it = {dm->inlays.items[inlay].text, dm->inlays.items[inlay].len};
            for (usize p = 0; p < it.len;) {
                usize next = grapheme_next(it, p);
                Str g = str_sub(it, p, next);
                DisplayCluster c = {(u32)(start + pos), 0, 0, (u8)grapheme_width(g),
                                    CLUSTER_INLAY,      0, g};
                emit(&l, c, false);
                p = next;
            }
            inlay++;
        }
        if (pos >= len) break;
        usize next = grapheme_next(line, pos);
        Str g = str_sub(line, pos, next);
        DisplayCluster c = {(u32)(start + pos), (u32)(next - pos), 0, 1, CLUSTER_TEXT, 0, g};
        bool space = false;
        if (g.len == 1 && g.ptr[0] == '\t') {
            c.kind = CLUSTER_TAB;
            c.text = (Str){0};
            space = true;
        } else {
            c.width = (u8)grapheme_width(g);
            space = g.len == 1 && g.ptr[0] == ' ';
        }
        emit(&l, c, space);
        pos = next;
    }
    out->clusters = l.clusters;
    out->count = l.count;
    out->segments = l.segment + 1;
    out->start = start;
    out->end = end;
}

// Range of clusters of one segment, looked for from cluster `from` on.
static void segment_range(const LineLayout *l, u32 segment, u32 from, u32 *first, u32 *last) {
    u32 a = from;
    while (a < l->count && l->clusters[a].segment < segment) a++;
    u32 b = a;
    while (b < l->count && l->clusters[b].segment == segment) b++;
    *first = a;
    *last = b;
}

// --- sync ---------------------------------------------------------------------

static void rebuild_all(DisplayMap *dm) {
    const Rope *rope = buf_text(dm->buf);
    u32 count = rope_line_count(rope);
    // Keep which lines are hidden: folds are re-applied by the caller.
    Tree fresh = tree_new(&k_line_ops);
    if (!needs_layout(dm)) {
        push_lines(&fresh, (LineItem){1, 0}, count); // without wrapping a line is one row
    } else {
        ArenaMark scratch = scratch_begin(NULL);
        for (u32 row = 0; row < count; row++) {
            ArenaMark m = arena_mark(scratch.arena);
            LineLayout l;
            layout_line(dm, row, DMAP_MAX_LINE, scratch.arena, &l);
            arena_reset_to(m);
            tree_push(&fresh, &(LineItem){l.segments, 0});
        }
        scratch_end(scratch); // mutate: ignore (scratch memory kept, not visible)
    }
    tree_free(&dm->lines);
    dm->lines = fresh;
}

static void set_hidden(DisplayMap *dm, u32 first, u32 last, bool hidden) {
    if (last < first) return;
    LineItem item =
        hidden ? (LineItem){0, LINE_HIDDEN} : (LineItem){1, needs_layout(dm) ? LINE_DIRTY : 0};
    replace_lines(dm, first, last - first + 1, last - first + 1, item);
}

static void fold_rows(const DisplayMap *dm, const Fold *f, u32 *first, u32 *last) {
    const Rope *rope = buf_text(dm->buf);
    *first = rope_offset_to_point(rope, buf_anchor_offset(dm->buf, f->start)).row;
    *last = rope_offset_to_point(rope, buf_anchor_offset(dm->buf, f->end)).row;
}

static void resolve_dirty(DisplayMap *dm) {
    ArenaMark scratch = scratch_begin(NULL);
    while (lines_summary(dm)->dirty > 0) {
        TreeCursor c;
        cursor_init(&c, &dm->lines);
        cursor_seek(&c, seek_dirty, NULL);
        u32 row = ((const LineSummary *)cursor_start(&c))->lines;
        ArenaMark m = arena_mark(scratch.arena);
        LineLayout l;
        layout_line(dm, row, DMAP_MAX_LINE, scratch.arena, &l);
        arena_reset_to(m);
        replace_lines(dm, row, 1, 1, (LineItem){l.segments, 0});
    }
    scratch_end(scratch);
}

static void reapply_folds(DisplayMap *dm) {
    for (usize i = 0; i < dm->folds.len;) {
        u32 a, b;
        fold_rows(dm, &dm->folds.items[i], &a, &b);
        if (b <= a) { // its lines were joined or deleted
            array_remove(&dm->folds, i);
            continue;
        }
        set_hidden(dm, a + 1, b, true);
        i++;
    }
}

static int inlay_cmp(const void *a, const void *b) {
    const Inlay *p = a, *q = b;
    if (p->offset != q->offset) return p->offset < q->offset ? -1 : 1;
    return p->owner < q->owner ? -1 : p->owner > q->owner;
}

void dmap_sync(DisplayMap *dm) {
    usize count;
    const TextEdit *edits = buf_text_edits(dm->buf, dm->edits_seen, &count);
    if (count == 0) return;
    dm->edits_seen += count;
    for (usize i = 0; i < count; i++) {
        const TextEdit *e = &edits[i];
        // The lines touched by the edit are replaced by as many fresh ones as
        // it leaves behind; their row counts are worked out afterwards. They
        // start visible: the folds below hide again what is still in them, and
        // lines added after the end of a fold stay out of it.
        LineItem item = {1, needs_layout(dm) ? LINE_DIRTY : 0};
        replace_lines(dm, e->row, e->old_lines + 1, e->new_lines + 1, item);
    }
    if (dm->inlays.len) {
        for (usize i = 0; i < dm->inlays.len; i++)
            dm->inlays.items[i].offset = buf_anchor_offset(dm->buf, dm->inlays.items[i].at);
        qsort(dm->inlays.items, dm->inlays.len, sizeof(Inlay), inlay_cmp);
    }
    reapply_folds(dm);
    resolve_dirty(dm);
}

static void relayout_everything(DisplayMap *dm) {
    dmap_sync(dm);
    rebuild_all(dm);
    reapply_folds(dm);
}

// --- public -------------------------------------------------------------------

DisplayMap *dmap_new(Buffer *buf) {
    DisplayMap *dm = calloc(1, sizeof *dm);
    ASSERT(dm);
    dm->buf = buf;
    dm->tab_width = 4;
    dm->lines = tree_new(&k_line_ops);
    dm->edits_seen = buf_text_edit_count(buf);
    rebuild_all(dm);
    return dm;
}

void dmap_free(DisplayMap *dm) {
    if (!dm) return;
    tree_free(&dm->lines);
    array_free(&dm->folds);
    for (usize i = 0; i < dm->inlays.len; i++) free(dm->inlays.items[i].text);
    array_free(&dm->inlays);
    free(dm);
}

void dmap_set_tab_width(DisplayMap *dm, u32 columns) {
    columns = CLAMP(columns, 1, 16);
    if (columns == dm->tab_width) return;
    dm->tab_width = columns;
    relayout_everything(dm);
}

void dmap_set_wrap_width(DisplayMap *dm, u32 columns) {
    if (columns != 0 && columns < 8) columns = 8;
    if (columns == dm->wrap_width) return;
    dm->wrap_width = columns;
    relayout_everything(dm);
}

u32 dmap_wrap_width(const DisplayMap *dm) {
    return dm->wrap_width;
}

u32 dmap_row_count(const DisplayMap *dm) {
    return lines_summary(dm)->rows;
}

// A segment of a line as a display row; `from` is a cluster at or before its first.
static void row_of_segment(const DisplayMap *dm, u32 row, const LineLayout *l, u32 segment,
                           u32 from, DisplayRow *out) {
    u32 first, last;
    segment_range(l, segment, from, &first, &last);
    out->buffer_row = row;
    out->segment = segment;
    out->clusters = l->clusters + first;
    out->count = last - first;
    out->line_end = segment + 1 == l->segments;
    out->start = first < l->count ? l->clusters[first].offset : l->end;
    if (segment == 0) out->start = l->start;
    out->end = last < l->count ? l->clusters[last].offset : l->end;
    out->width = last > first ? l->clusters[last - 1].col + l->clusters[last - 1].width : 0;
    out->fold_marker = out->line_end && dmap_is_hidden(dm, row + 1);
}

// The buffer line a display row is on and which of the line's rows it is.
static bool seek_display_row(const DisplayMap *dm, u32 display_row, u32 *row, u32 *segment) {
    LineSeek s = {display_row, 0};
    TreeCursor c;
    cursor_init(&c, &dm->lines);
    if (!cursor_seek(&c, seek_row, &s)) return false;
    *row = ((const LineSummary *)cursor_start(&c))->lines;
    *segment = display_row - s.pos;
    return true;
}

bool dmap_row(const DisplayMap *dm, u32 display_row, Arena *arena, DisplayRow *out) {
    u32 row, segment;
    if (!seek_display_row(dm, display_row, &row, &segment)) return false;
    LineLayout l;
    layout_line(dm, row, DMAP_MAX_LINE, arena, &l);
    row_of_segment(dm, row, &l, MIN(segment, l.segments - 1), 0, out);
    return true;
}

u32 dmap_row_starts(const DisplayMap *dm, u32 first, u32 count, u32 max_bytes, Arena *arena,
                    DisplayRow *out) {
    // A wrapped line's rows are known only once all of it is laid out.
    u32 bytes = dm->wrap_width ? DMAP_MAX_LINE : MIN(max_bytes, DMAP_MAX_LINE);
    u32 n = 0, row, segment;
    while (n < count && seek_display_row(dm, first + n, &row, &segment)) {
        LineLayout l;
        layout_line(dm, row, bytes, arena, &l);
        u32 from = 0;
        for (segment = MIN(segment, l.segments - 1); segment < l.segments && n < count; segment++) {
            row_of_segment(dm, row, &l, segment, from, &out[n]);
            // The next segment begins here: only saves looking for it from the line's start.
            from = (u32)(out[n].clusters - l.clusters) + out[n].count; // mutate: ignore
            n++;
        }
    }
    return n;
}

DisplayPoint dmap_offset_to_point(const DisplayMap *dm, u32 offset, Bias bias) {
    const Rope *rope = buf_text(dm->buf);
    offset = MIN(offset, rope_len(rope));
    u32 row = rope_offset_to_point(rope, offset).row;
    u32 rows_before;
    LineItem item = line_item(dm, row, &rows_before);
    ArenaMark scratch = scratch_begin(NULL);
    DisplayPoint p = {rows_before, 0};
    if (item.flags & LINE_HIDDEN) {
        // Inside a fold: the end of the line that carries the fold marker.
        DisplayRow r;
        if (rows_before > 0 && dmap_row(dm, rows_before - 1, scratch.arena, &r))
            p = (DisplayPoint){rows_before - 1, r.width};
        scratch_end(scratch);
        return p;
    }
    LineLayout l;
    layout_line(dm, row, DMAP_MAX_LINE, scratch.arena, &l);
    u32 i = 0;
    while (i < l.count) {
        const DisplayCluster *c = &l.clusters[i];
        if (c->kind == CLUSTER_INLAY ? c->offset >= offset : c->offset + c->len > offset) break;
        i++;
    }
    if (i < l.count) {
        const DisplayCluster *c = &l.clusters[i];
        p.row += c->segment;
        p.col = c->col;
        bool at_wrap = i > 0 && l.clusters[i - 1].segment != c->segment && c->offset == offset;
        if (at_wrap && bias == BIAS_LEFT) {
            p.row -= 1;
            p.col = l.clusters[i - 1].col + l.clusters[i - 1].width;
        }
    } else if (l.count > 0) {
        const DisplayCluster *c = &l.clusters[l.count - 1];
        p.row += c->segment;
        p.col = c->col + c->width;
    }
    scratch_end(scratch);
    return p;
}

u32 dmap_point_to_offset(const DisplayMap *dm, DisplayPoint point) {
    u32 rows = dmap_row_count(dm);
    if (rows == 0) return 0;
    if (point.row >= rows) return rope_len(buf_text(dm->buf));
    ArenaMark scratch = scratch_begin(NULL);
    DisplayRow r;
    u32 offset = 0;
    if (dmap_row(dm, point.row, scratch.arena, &r)) {
        offset = r.end;
        for (u32 i = 0; i < r.count; i++) {
            const DisplayCluster *c = &r.clusters[i];
            if (point.col < c->col + c->width) {
                offset = c->offset;
                break;
            }
        }
    }
    scratch_end(scratch);
    return offset;
}

u32 dmap_buffer_row_to_display(const DisplayMap *dm, u32 buffer_row) {
    u32 rows_before;
    LineItem item = line_item(dm, buffer_row, &rows_before);
    if ((item.flags & LINE_HIDDEN) && rows_before > 0) return rows_before - 1;
    return rows_before;
}

bool dmap_is_hidden(const DisplayMap *dm, u32 buffer_row) {
    if (buffer_row >= lines_summary(dm)->lines) return false;
    return (line_item(dm, buffer_row, NULL).flags & LINE_HIDDEN) != 0;
}

bool dmap_fold(DisplayMap *dm, u32 start_row, u32 end_row) {
    dmap_sync(dm);
    const Rope *rope = buf_text(dm->buf);
    u32 last = rope_line_count(rope) - 1;
    end_row = MIN(end_row, last);
    if (start_row >= end_row || dmap_is_hidden(dm, start_row)) return false;
    Fold f;
    f.start = buf_anchor_at(dm->buf, rope_line_start(rope, start_row), BIAS_RIGHT);
    f.end = buf_anchor_at(dm->buf, rope_line_end(rope, end_row), BIAS_LEFT);
    array_push(&dm->folds, f);
    set_hidden(dm, start_row + 1, end_row, true);
    return true;
}

bool dmap_unfold(DisplayMap *dm, u32 buffer_row) {
    dmap_sync(dm);
    bool any = false;
    for (usize i = 0; i < dm->folds.len;) {
        u32 a, b;
        fold_rows(dm, &dm->folds.items[i], &a, &b);
        if (buffer_row < a || buffer_row > b) {
            i++;
            continue;
        }
        set_hidden(dm, a + 1, b, false);
        array_remove(&dm->folds, i);
        any = true;
    }
    if (any) {
        reapply_folds(dm); // folds nested inside the removed one stay folded
        resolve_dirty(dm);
    }
    return any;
}

bool dmap_is_fold_start(const DisplayMap *dm, u32 buffer_row) {
    for (usize i = 0; i < dm->folds.len; i++) {
        u32 a, b;
        fold_rows(dm, &dm->folds.items[i], &a, &b);
        if (a == buffer_row && b > a) return true;
    }
    return false;
}

bool dmap_fold_range(const DisplayMap *dm, u32 buffer_row, FoldRows *out) {
    bool found = false;
    for (usize i = 0; i < dm->folds.len; i++) {
        u32 a, b;
        fold_rows(dm, &dm->folds.items[i], &a, &b);
        if (b <= a || buffer_row < a || buffer_row > b) continue;
        if (!found || a < out->first || b > out->last) *out = (FoldRows){a, b};
        found = true;
    }
    return found;
}

FoldRows *dmap_folds_in(const DisplayMap *dm, u32 first, u32 last, Arena *arena, usize *count) {
    FoldRows *out = arena_alloc_n(arena, FoldRows, MAX(dm->folds.len, 1));
    *count = 0;
    for (usize i = 0; i < dm->folds.len; i++) {
        u32 a, b;
        fold_rows(dm, &dm->folds.items[i], &a, &b);
        if (b > a && a >= first && b <= last) out[(*count)++] = (FoldRows){a, b};
    }
    return out;
}

void dmap_unfold_range(DisplayMap *dm, u32 first, u32 last) {
    dmap_sync(dm);
    bool any = false;
    for (usize i = 0; i < dm->folds.len;) {
        u32 a, b;
        fold_rows(dm, &dm->folds.items[i], &a, &b);
        if (b > a && (a < first || b > last)) {
            i++;
            continue;
        }
        if (b > a) set_hidden(dm, a + 1, b, false);
        array_remove(&dm->folds, i);
        any = true;
    }
    if (any) {
        reapply_folds(dm); // folds around the range stay closed
        resolve_dirty(dm);
    }
}

void dmap_set_inlays_of(DisplayMap *dm, u32 owner, const InlaySpec *inlays, u32 count) {
    dmap_sync(dm);
    usize kept = 0, had = 0;
    for (usize i = 0; i < dm->inlays.len; i++) {
        if (dm->inlays.items[i].owner == owner) {
            free(dm->inlays.items[i].text);
            had++;
        } else {
            dm->inlays.items[kept++] = dm->inlays.items[i];
        }
    }
    if (count == 0 && had == 0) return;
    dm->inlays.len = kept;
    u32 len = buf_len(dm->buf);
    for (u32 i = 0; i < count; i++) {
        Inlay in = {0};
        in.owner = owner;
        in.offset = MIN(inlays[i].offset, len);
        in.at = buf_anchor_at(dm->buf, in.offset, BIAS_RIGHT);
        in.len = (u32)inlays[i].text.len;
        in.text = malloc(in.len + 1);
        ASSERT(in.text);
        if (in.len) memcpy(in.text, inlays[i].text.ptr, in.len);
        array_push(&dm->inlays, in);
    }
    if (dm->inlays.len) qsort(dm->inlays.items, dm->inlays.len, sizeof(Inlay), inlay_cmp);
    if (needs_layout(dm)) {
        rebuild_all(dm);
        reapply_folds(dm);
    }
}

void dmap_set_inlays(DisplayMap *dm, const InlaySpec *inlays, u32 count) {
    dmap_set_inlays_of(dm, DMAP_INLAYS_HINTS, inlays, count);
}

void dmap_check(const DisplayMap *dm) {
    tree_check(&dm->lines);
    const Rope *rope = buf_text(dm->buf);
    ASSERT(dm->edits_seen == buf_text_edit_count(dm->buf));
    ASSERT(lines_summary(dm)->lines == rope_line_count(rope));
    ASSERT(lines_summary(dm)->dirty == 0);
    ArenaMark scratch = scratch_begin(NULL);
    TreeCursor c;
    cursor_init(&c, &dm->lines);
    u32 row = 0;
    for (const LineItem *item; (item = cursor_item(&c)) != NULL; cursor_next(&c), row++) {
        if (item->flags & LINE_HIDDEN) {
            ASSERT(item->rows == 0);
            continue;
        }
        ArenaMark m = arena_mark(scratch.arena);
        LineLayout l;
        layout_line(dm, row, DMAP_MAX_LINE, scratch.arena, &l);
        ASSERT(item->rows == (needs_layout(dm) ? l.segments : 1));
        arena_reset_to(m);
    }
    scratch_end(scratch);
}
