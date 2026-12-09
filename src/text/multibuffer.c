#include "text/multibuffer.h"

#include "base/utf8.h"

#include <stdlib.h>
#include <string.h>

typedef struct Part {
    u32 source; // index into sources
    ExcerptGap gap;
    ExcerptKind kind;
    Anchor start, end; // lean outwards, so text typed at either end is inside
    u32 len;           // bytes shown
    bool ranged;       // the text is the range [start, end] of the source
} Part;

typedef struct Source {
    Buffer *buf;
    void *owner;
    usize seen;   // text edits already reflected
    bool touched; // edited through us: other excerpts may overlap
    bool protect; // edits through us are refused
} Source;

typedef struct GroupPart {
    Buffer *buf;
    u64 undo_id;
} GroupPart;
typedef Array(GroupPart) Group; // what one edit changed

struct MultiBuffer {
    Buffer *buf;
    Array(Part) parts;
    Array(Source) sources;
    Array(Group) undo, redo;
    bool own_edit; // we are changing the text ourselves
    bool refused;
};

static u32 gap_len(const MultiBuffer *m, usize i) {
    ExcerptGap g = m->parts.items[i].gap;
    // Before the first excerpt there is no line to end.
    return (g == GAP_FILE ? 3 : g == GAP_PART ? 2 : 1) - (i == 0 ? (g == GAP_FILE ? 2 : 1) : 0);
}

static u32 source_offset(const MultiBuffer *m, const Part *p) {
    return buf_anchor_offset(m->sources.items[p->source].buf, p->start);
}

// Passes an edit of the multibuffer on to the source it belongs to.
static bool on_edit(void *user, u32 start, u32 end, Str text) {
    MultiBuffer *m = user;
    if (m->own_edit) return true;
    u32 at = 0;
    for (usize i = 0; i < m->parts.len; i++) {
        Part *p = &m->parts.items[i];
        at += gap_len(m, i);
        if (start >= at && end <= at + p->len) {
            Source *s = &m->sources.items[p->source];
            if (p->kind == EXCERPT_DELETED || p->kind == EXCERPT_SPACE || s->protect ||
                buf_text_edit_count(s->buf) != s->seen)
                break;
            if (!buf_joins_transaction(m->buf) || !m->undo.len) {
                Group fresh = {0};
                array_push(&m->undo, fresh);
            }
            for (usize k = 0; k < m->redo.len; k++) array_free(&m->redo.items[k]);
            array_clear(&m->redo);
            // One undo step per source and user action.
            Group *g = &array_last(&m->undo);
            usize part = 0;
            while (part < g->len && g->items[part].buf != s->buf) part++;
            bool join = part < g->len && buf_undo_id(s->buf) == g->items[part].undo_id;
            buf_merge_next_transaction(s->buf, join);
            u32 base = source_offset(m, p);
            buf_edit(s->buf, base + start - at, base + end - at, text);
            buf_merge_next_transaction(s->buf, false);
            GroupPart done = {s->buf, buf_undo_id(s->buf)};
            if (part < g->len)
                g->items[part] = done;
            else
                array_push(g, done);
            p->len = p->len - (end - start) + (u32)text.len;
            s->seen = buf_text_edit_count(s->buf);
            s->touched = true;
            return true;
        }
        if (at > end) break;
        at += p->len;
    }
    m->refused = true;
    return false;
}

MultiBuffer *multi_new(void) {
    MultiBuffer *m = calloc(1, sizeof *m);
    ASSERT(m);
    m->buf = buf_new(1, S(""));
    buf_set_edit_filter(m->buf, on_edit, m);
    return m;
}

static void free_groups(MultiBuffer *m) {
    for (usize i = 0; i < m->undo.len; i++) array_free(&m->undo.items[i]);
    for (usize i = 0; i < m->redo.len; i++) array_free(&m->redo.items[i]);
    array_clear(&m->undo);
    array_clear(&m->redo);
}

void multi_free(MultiBuffer *m) {
    if (!m) return;
    free_groups(m);
    array_free(&m->undo);
    array_free(&m->redo);
    array_free(&m->parts);
    array_free(&m->sources);
    buf_free(m->buf);
    free(m);
}

Buffer *multi_buffer(const MultiBuffer *m) {
    return m->buf;
}

static void own_edit(MultiBuffer *m, u32 start, u32 end, Str text) {
    m->own_edit = true;
    buf_edit(m->buf, start, end, text);
    m->own_edit = false;
}

void multi_clear(MultiBuffer *m) {
    free_groups(m);
    array_clear(&m->parts);
    array_clear(&m->sources);
    own_edit(m, 0, buf_len(m->buf), S(""));
}

static void append(MultiBuffer *m, Part p, Buffer *buf, void *owner, Str text) {
    usize s = 0;
    while (s < m->sources.len && m->sources.items[s].buf != buf) s++;
    if (s == m->sources.len) {
        Source fresh = {buf, owner, buf_text_edit_count(buf), false, false};
        array_push(&m->sources, fresh);
    }
    p.source = (u32)s;
    p.len = (u32)text.len;
    array_push(&m->parts, p);
    u32 end = buf_len(m->buf);
    own_edit(m, end, end, str_sub(S("\n\n\n"), 0, gap_len(m, m->parts.len - 1)));
    own_edit(m, buf_len(m->buf), buf_len(m->buf), text);
}

static Str read_range(const Rope *rope, Arena *arena, u32 start, u32 end) {
    char *p = arena_push(arena, (usize)(end - start) + 1, 1);
    return (Str){p, rope_read(rope, start, end, p)};
}

void multi_add(MultiBuffer *m, Buffer *buf, void *owner, u32 first, u32 last, ExcerptGap gap,
               ExcerptKind kind) {
    const Rope *rope = buf_text(buf);
    u32 start = rope_line_start(rope, first);
    u32 end = rope_line_end(rope, MIN(last, rope_line_count(rope) - 1));
    end = MAX(start, end);
    Part p = {.gap = gap,
              .kind = kind,
              .start = buf_anchor_at(buf, start, BIAS_LEFT),
              .end = buf_anchor_at(buf, end, BIAS_RIGHT),
              .ranged = true};
    ArenaMark scratch = scratch_begin(NULL);
    append(m, p, buf, owner, read_range(rope, scratch.arena, start, end));
    scratch_end(scratch);
}

void multi_add_deleted(MultiBuffer *m, Buffer *buf, void *owner, u32 row, Str text,
                       ExcerptGap gap) {
    Anchor at = buf_anchor_at(buf, rope_line_start(buf_text(buf), row), BIAS_RIGHT);
    append(m, (Part){.gap = gap, .kind = EXCERPT_DELETED, .start = at, .end = at}, buf, owner,
           text);
}

void multi_protect(MultiBuffer *m, const Buffer *source) {
    for (usize s = 0; s < m->sources.len; s++)
        if (m->sources.items[s].buf == source) m->sources.items[s].protect = true;
}

void multi_add_space(MultiBuffer *m, Buffer *buf, void *owner, u32 rows, ExcerptGap gap) {
    Anchor at = buf_anchor_at(buf, 0, BIAS_LEFT);
    Part p = {.gap = gap, .kind = EXCERPT_SPACE, .start = at, .end = at};
    ArenaMark scratch = scratch_begin(NULL);
    rows = MAX(rows, 1);
    char *text = arena_push(scratch.arena, rows, 1);
    memset(text, '\n', rows - 1);
    append(m, p, buf, owner, (Str){text, rows - 1});
    scratch_end(scratch);
}

u32 multi_count(const MultiBuffer *m) {
    return (u32)m->parts.len;
}

static Excerpt excerpt_of(const MultiBuffer *m, usize i, u32 start) {
    const Part *p = &m->parts.items[i];
    const Source *s = &m->sources.items[p->source];
    return (Excerpt){s->buf,     s->owner,          p->gap, p->kind, start, start + p->len,
                     source_offset(m, p), p->ranged};
}

Excerpt multi_excerpt(const MultiBuffer *m, u32 index) {
    u32 at = 0;
    for (usize i = 0; i < index; i++) at += gap_len(m, i) + m->parts.items[i].len;
    return excerpt_of(m, index, at + gap_len(m, index));
}

i32 multi_excerpt_at(const MultiBuffer *m, u32 offset) {
    u32 at = 0;
    for (usize i = 0; i < m->parts.len; i++) {
        at += gap_len(m, i) + m->parts.items[i].len;
        if (offset <= at) return (i32)i;
    }
    return (i32)m->parts.len - 1;
}

bool multi_to_source(const MultiBuffer *m, u32 offset, Excerpt *ex, u32 *out) {
    i32 i = multi_excerpt_at(m, offset);
    if (i < 0) return false;
    *ex = multi_excerpt(m, (u32)i);
    *out = ex->source_start;
    if (offset < ex->start || ex->kind == EXCERPT_SPACE) return false;
    if (ex->kind != EXCERPT_DELETED || ex->source_text) *out += offset - ex->start;
    *out = MIN(*out, buf_len(ex->source));
    return true;
}

bool multi_from_source(const MultiBuffer *m, const Buffer *source, u32 offset, u32 *out) {
    u32 at = 0;
    for (usize i = 0; i < m->parts.len; i++) {
        const Part *p = &m->parts.items[i];
        at += gap_len(m, i);
        if (m->sources.items[p->source].buf == source && p->kind != EXCERPT_DELETED &&
            p->kind != EXCERPT_SPACE) {
            u32 base = source_offset(m, p);
            if (offset >= base && offset <= base + p->len) {
                *out = at + offset - base;
                return true;
            }
        }
        at += p->len;
    }
    return false;
}

// Makes the text of part i, which starts at `at`, that of the source again,
// changing as little as possible.
static bool refresh(MultiBuffer *m, usize i, u32 at) {
    Part *p = &m->parts.items[i];
    if (p->kind == EXCERPT_DELETED || p->kind == EXCERPT_SPACE) return false;
    Buffer *src = m->sources.items[p->source].buf;
    u32 start = source_offset(m, p), end = MAX(start, buf_anchor_offset(src, p->end));
    ArenaMark scratch = scratch_begin(NULL);
    Str now = read_range(buf_text(src), scratch.arena, start, end);
    Str old = read_range(buf_text(m->buf), scratch.arena, at, at + p->len);
    usize pre = 0, post = 0, n = MIN(now.len, old.len);
    while (pre < n && now.ptr[pre] == old.ptr[pre]) pre++;
    while (pre > 0 && ((pre < now.len && !utf8_is_boundary((u8)now.ptr[pre])) ||
                       (pre < old.len && !utf8_is_boundary((u8)old.ptr[pre]))))
        pre--;
    while (post < n - pre && now.ptr[now.len - 1 - post] == old.ptr[old.len - 1 - post]) post++;
    while (post > 0 && !utf8_is_boundary((u8)now.ptr[now.len - post])) post--;
    bool changed = pre + post < now.len || pre + post < old.len;
    if (changed) {
        p->len = (u32)now.len;
        own_edit(m, at + (u32)pre, at + (u32)(old.len - post), str_sub(now, pre, now.len - post));
    }
    scratch_end(scratch);
    return changed;
}

bool multi_sync(MultiBuffer *m, u32 *first) {
    bool any = false, changed = false;
    for (usize s = 0; s < m->sources.len; s++) {
        Source *src = &m->sources.items[s];
        src->touched |= buf_text_edit_count(src->buf) != src->seen;
        src->seen = buf_text_edit_count(src->buf);
        any |= src->touched;
    }
    if (!any) return false;
    u32 at = 0;
    for (usize i = 0; i < m->parts.len; i++) {
        at += gap_len(m, i);
        if (m->sources.items[m->parts.items[i].source].touched && refresh(m, i, at)) {
            if (!changed && first) *first = at;
            changed = true;
        }
        at += m->parts.items[i].len;
    }
    for (usize s = 0; s < m->sources.len; s++) m->sources.items[s].touched = false;
    return changed;
}

void multi_expand(MultiBuffer *m, u32 offset, u32 lines) {
    i32 index = multi_excerpt_at(m, offset);
    if (index < 0) return;
    usize i = (usize)index;
    Part *p = &m->parts.items[i];
    Buffer *src = m->sources.items[p->source].buf;
    if (p->kind == EXCERPT_DELETED || p->kind == EXCERPT_SPACE) return;
    const Rope *rope = buf_text(src);
    u32 start = source_offset(m, p), end = MAX(start, buf_anchor_offset(src, p->end));
    u32 top = rope_offset_to_point(rope, start).row, bottom = rope_offset_to_point(rope, end).row;
    u32 lo = 0, hi = rope_line_count(rope) - 1;
    // Up to the neighbours from the same source, not into them.
    for (usize k = 0; k < m->parts.len; k++) {
        const Part *q = &m->parts.items[k];
        if (k == i || q->source != p->source || q->kind == EXCERPT_SPACE) continue;
        u32 a = rope_offset_to_point(rope, source_offset(m, q)).row;
        u32 b = rope_offset_to_point(rope, buf_anchor_offset(src, q->end)).row;
        if (b < top) lo = MAX(lo, b + 1);
        if (a > bottom) hi = MIN(hi, a - 1);
    }
    if (p->gap != GAP_JOINED)
        lo = MAX(lo, top > lines ? top - lines : 0);
    else
        lo = top;
    bool joined_below = i + 1 < m->parts.len && m->parts.items[i + 1].gap == GAP_JOINED;
    hi = joined_below ? bottom : MIN(hi, bottom + lines);
    p->start = buf_anchor_at(src, rope_line_start(rope, MIN(lo, top)), BIAS_LEFT);
    p->end = buf_anchor_at(src, rope_line_end(rope, MAX(hi, bottom)), BIAS_RIGHT);
    m->sources.items[p->source].touched = true;
    multi_sync(m, NULL);
}

u32 multi_undo(MultiBuffer *m, bool redo) {
    if (redo ? !m->redo.len : !m->undo.len) return 0;
    Group g = redo ? array_pop(&m->redo) : array_pop(&m->undo);
    u32 done = 0;
    for (usize i = 0; i < g.len; i++) {
        Buffer *b = g.items[i].buf;
        if ((redo ? buf_redo_id(b) : buf_undo_id(b)) != g.items[i].undo_id) continue;
        if (redo)
            buf_redo(b);
        else
            buf_undo(b);
        done++;
    }
    if (redo)
        array_push(&m->undo, g);
    else
        array_push(&m->redo, g);
    return done;
}

bool multi_can_undo(const MultiBuffer *m, bool redo) {
    return redo ? m->redo.len > 0 : m->undo.len > 0;
}

bool multi_refused(MultiBuffer *m) {
    bool r = m->refused;
    m->refused = false;
    return r;
}

void multi_check(MultiBuffer *m) {
    u32 at = 0;
    ArenaMark scratch = scratch_begin(NULL);
    Str all = rope_to_str(buf_text(m->buf), scratch.arena);
    for (usize i = 0; i < m->parts.len; i++) {
        const Part *p = &m->parts.items[i];
        Buffer *src = m->sources.items[p->source].buf;
        for (u32 k = 0; k < gap_len(m, i); k++) ASSERT(all.ptr[at++] == '\n');
        if (p->kind == EXCERPT_SPACE) {
            for (u32 k = 0; k < p->len; k++) ASSERT(all.ptr[at + k] == '\n');
        } else if (p->kind != EXCERPT_DELETED || p->ranged) {
            u32 start = source_offset(m, p), end = MAX(start, buf_anchor_offset(src, p->end));
            ASSERT(str_eq(read_range(buf_text(src), scratch.arena, start, end),
                          str_sub(all, at, at + p->len)));
        }
        at += p->len;
    }
    ASSERT(at == all.len);
    scratch_end(scratch);
}
