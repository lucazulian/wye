#include "text/rope.h"

#include "base/utf8.h"

typedef struct Chunk {
    u8 len;
    char data[ROPE_CHUNK_MAX];
} Chunk;

_Static_assert(sizeof(Chunk) == 128, "chunk size");
_Static_assert(sizeof(TextSummary) == 24, "summary size");

TextSummary text_summarize(Str s) {
    TextSummary t = {0};
    t.bytes = (u32)s.len;
    for (usize i = 0; i < s.len; i++) {
        u8 b = (u8)s.ptr[i];
        if (b == '\n') {
            t.lines++;
            t.last_line_bytes = 0;
            t.last_line_utf16 = 0;
            t.chars++;
            t.utf16++;
            continue;
        }
        u32 units = (u32)utf8_is_boundary(b) + (b >= 0xF0);
        t.chars += utf8_is_boundary(b);
        t.utf16 += units;
        t.last_line_bytes++;
        t.last_line_utf16 += units;
    }
    return t;
}

void text_summary_add(TextSummary *acc, const TextSummary *s) {
    acc->bytes += s->bytes;
    acc->chars += s->chars;
    acc->utf16 += s->utf16;
    if (s->lines) {
        acc->last_line_bytes = s->last_line_bytes;
        acc->last_line_utf16 = s->last_line_utf16;
    } else {
        acc->last_line_bytes += s->last_line_bytes;
        acc->last_line_utf16 += s->last_line_utf16;
    }
    acc->lines += s->lines;
}

static void chunk_summarize(const void *item, void *out) {
    const Chunk *c = item;
    TextSummary t = text_summarize((Str){c->data, c->len});
    memcpy(out, &t, sizeof t);
}

static void chunk_add(void *acc, const void *s) {
    text_summary_add(acc, s);
}

static const TreeOps k_rope_ops = {sizeof(Chunk), sizeof(TextSummary), chunk_summarize, chunk_add};

Rope rope_new(void) {
    return (Rope){tree_new(&k_rope_ops)};
}

Rope rope_clone(const Rope *rope) {
    return (Rope){tree_clone(&rope->tree)};
}

void rope_free(Rope *rope) {
    tree_free(&rope->tree);
}

TextSummary rope_summary(const Rope *rope) {
    return *(const TextSummary *)tree_summary(&rope->tree);
}

u32 rope_len(const Rope *rope) {
    return rope_summary(rope).bytes;
}

u32 rope_line_count(const Rope *rope) {
    return rope_summary(rope).lines + 1;
}

// Largest n <= max such that s[0..n) does not end inside a code point.
static usize cut_len(Str s, usize max) {
    if (s.len <= max) return s.len;
    usize n = max;
    while (n > 0 && max - n < 3 && !utf8_is_boundary((u8)s.ptr[n])) n--;
    // Not valid UTF-8 (or max too small to hold the code point): cut anywhere.
    if (n == 0 || !utf8_is_boundary((u8)s.ptr[n])) n = max;
    return n;
}

void rope_append(Rope *rope, Str s) {
    if (s.len == 0) return;
    // Top up the last chunk first so small appends do not fragment the rope.
    const Chunk *last = tree_last(&rope->tree);
    if (last && last->len < ROPE_CHUNK_MAX) {
        usize room = ROPE_CHUNK_MAX - last->len;
        usize n = s.len <= room ? s.len : cut_len(s, room);
        // cut_len falls back to `room` for an oversized code point; only take
        // a clean cut here, a fresh chunk will hold the rest.
        if (n > 0 && (n == s.len || utf8_is_boundary((u8)s.ptr[n]))) {
            Chunk c = *last;
            memcpy(c.data + c.len, s.ptr, n);
            c.len = (u8)(c.len + n);
            memset(c.data + c.len, 0, ROPE_CHUNK_MAX - c.len);
            tree_set_last(&rope->tree, &c);
            s.ptr += n;
            s.len -= n;
        }
    }
    while (s.len > 0) {
        usize n = cut_len(s, ROPE_CHUNK_MAX);
        Chunk c = {0};
        memcpy(c.data, s.ptr, n);
        c.len = (u8)n;
        tree_push(&rope->tree, &c);
        s.ptr += n;
        s.len -= n;
    }
}

Rope rope_from_str(Str s) {
    Rope r = rope_new();
    rope_append(&r, s);
    return r;
}

void rope_append_rope(Rope *rope, Rope other) {
    tree_append(&rope->tree, other.tree);
}

typedef struct ByteSeek {
    u32 target;
    u32 pos;
} ByteSeek;

// Steps over chunks that end at or before the target.
static bool seek_bytes(void *ctx, const void *summary, const void *item) {
    UNUSED(item);
    ByteSeek *s = ctx;
    u32 bytes = ((const TextSummary *)summary)->bytes;
    if (s->pos + bytes > s->target) return false;
    s->pos += bytes;
    return true;
}

void rope_split(Rope *rope, u32 offset, Rope *left, Rope *right) {
    ByteSeek seek = {MIN(offset, rope_len(rope)), 0};
    Tree l, r;
    tree_split(&rope->tree, seek_bytes, &seek, &l, &r);
    Rope lr = {l}, rr = {r};
    if (seek.pos < seek.target) {
        // The offset falls inside the first chunk of the right side: cut it.
        Chunk c;
        tree_pop_first(&rr.tree, &c);
        u32 k = seek.target - seek.pos;
        rope_append(&lr, (Str){c.data, k});
        Rope tail = rope_from_str((Str){c.data + k, c.len - k});
        rope_append_rope(&tail, rr);
        rr = tail;
    }
    *left = lr;
    *right = rr;
}

void rope_insert_rope(Rope *rope, u32 offset, Rope piece) {
    Rope l, r;
    rope_split(rope, offset, &l, &r);
    rope_append_rope(&l, piece);
    rope_append_rope(&l, r);
    *rope = l;
}

Rope rope_remove(Rope *rope, u32 start, u32 end) {
    ASSERT(start <= end);
    Rope l, mid, r;
    rope_split(rope, start, &l, &mid);
    rope_split(&mid, end - start, &mid, &r);
    rope_append_rope(&l, r);
    *rope = l;
    return mid;
}

void rope_replace(Rope *rope, u32 start, u32 end, Str s) {
    ASSERT(start <= end);
    Rope l, mid, r;
    rope_split(rope, start, &l, &mid);
    rope_split(&mid, end - start, &mid, &r);
    rope_free(&mid);
    rope_append(&l, s);
    rope_append_rope(&l, r);
    *rope = l;
}

Rope rope_slice(const Rope *rope, u32 start, u32 end) {
    ASSERT(start <= end);
    Rope copy = rope_clone(rope);
    Rope l, mid, r;
    rope_split(&copy, start, &l, &mid);
    rope_split(&mid, end - start, &mid, &r);
    rope_free(&l);
    rope_free(&r);
    return mid;
}

void rope_iter_init(RopeIter *it, const Rope *rope, u32 start, u32 end) {
    u32 len = rope_len(rope);
    end = MIN(end, len);
    start = MIN(start, end);
    cursor_init(&it->cursor, &rope->tree);
    ByteSeek seek = {start, 0};
    cursor_seek(&it->cursor, seek_bytes, &seek);
    it->chunk_start = seek.pos;
    it->pos = start;
    it->end = end;
}

bool rope_iter_next(RopeIter *it, Str *chunk) {
    if (it->pos >= it->end) return false;
    const Chunk *c = cursor_item(&it->cursor);
    if (!c) return false;
    u32 from = it->pos - it->chunk_start;
    u32 to = MIN((u32)c->len, it->end - it->chunk_start);
    *chunk = (Str){c->data + from, to - from};
    it->pos = it->chunk_start + to;
    if (to == c->len) {
        it->chunk_start += c->len;
        cursor_next(&it->cursor);
    }
    return true;
}

u32 rope_read(const Rope *rope, u32 start, u32 end, char *out) {
    RopeIter it;
    rope_iter_init(&it, rope, start, end);
    Str chunk;
    u32 n = 0;
    while (rope_iter_next(&it, &chunk)) {
        memcpy(out + n, chunk.ptr, chunk.len);
        n += (u32)chunk.len;
    }
    return n;
}

Str rope_chunk_at(const Rope *rope, u32 offset) {
    if (offset >= rope_len(rope)) return (Str){0};
    TreeCursor c;
    cursor_init(&c, &rope->tree);
    ByteSeek seek = {offset, 0};
    cursor_seek(&c, seek_bytes, &seek);
    const Chunk *chunk = cursor_item(&c);
    if (!chunk) return (Str){0};
    u32 skip = offset - seek.pos;
    return (Str){chunk->data + skip, chunk->len - skip};
}

Str rope_to_str(const Rope *rope, Arena *arena) {
    u32 len = rope_len(rope);
    char *p = arena_push(arena, (usize)len + 1, 1);
    rope_read(rope, 0, len, p);
    p[len] = 0;
    return (Str){p, len};
}

bool rope_eq(const Rope *a, const Rope *b) {
    u32 len = rope_len(a);
    if (len != rope_len(b)) return false;
    RopeIter ia, ib;
    rope_iter_init(&ia, a, 0, len);
    rope_iter_init(&ib, b, 0, len);
    Str ca = {0}, cb = {0};
    for (;;) {
        if (ca.len == 0 && !rope_iter_next(&ia, &ca)) return true;
        if (cb.len == 0 && !rope_iter_next(&ib, &cb)) return true;
        usize n = MIN(ca.len, cb.len);
        if (memcmp(ca.ptr, cb.ptr, n) != 0) return false;
        ca.ptr += n, ca.len -= n;
        cb.ptr += n, cb.len -= n;
    }
}

TextSummary rope_summary_at(const Rope *rope, u32 offset) {
    u32 len = rope_len(rope);
    if (offset >= len) return rope_summary(rope);
    TreeCursor c;
    cursor_init(&c, &rope->tree);
    ByteSeek seek = {offset, 0};
    cursor_seek(&c, seek_bytes, &seek);
    TextSummary sum = *(const TextSummary *)cursor_start(&c);
    const Chunk *chunk = cursor_item(&c);
    if (chunk && offset > seek.pos) {
        TextSummary part = text_summarize((Str){chunk->data, offset - seek.pos});
        text_summary_add(&sum, &part);
    }
    return sum;
}

TextPoint rope_offset_to_point(const Rope *rope, u32 offset) {
    TextSummary s = rope_summary_at(rope, offset);
    return (TextPoint){s.lines, s.last_line_bytes};
}

TextPointUtf16 rope_offset_to_point_utf16(const Rope *rope, u32 offset) {
    TextSummary s = rope_summary_at(rope, offset);
    return (TextPointUtf16){s.lines, s.last_line_utf16};
}

typedef struct LineSeek {
    u32 target; // 1-based index of the newline to find
    u32 lines;
} LineSeek;

// Steps over chunks that do not contain the target-th newline.
static bool seek_lines(void *ctx, const void *summary, const void *item) {
    UNUSED(item);
    LineSeek *s = ctx;
    u32 lines = ((const TextSummary *)summary)->lines;
    if (s->lines + lines >= s->target) return false;
    s->lines += lines;
    return true;
}

u32 rope_line_start(const Rope *rope, u32 row) {
    if (row == 0) return 0;
    TextSummary total = rope_summary(rope);
    if (row > total.lines) return total.bytes;
    TreeCursor c;
    cursor_init(&c, &rope->tree);
    LineSeek seek = {row, 0};
    cursor_seek(&c, seek_lines, &seek);
    const Chunk *chunk = cursor_item(&c);
    ASSERT(chunk != NULL);
    u32 base = ((const TextSummary *)cursor_start(&c))->bytes;
    u32 want = row - seek.lines;
    for (u32 i = 0; i < chunk->len; i++) {
        if (chunk->data[i] == '\n' && --want == 0) return base + i + 1;
    }
    ASSERT(!"newline not found in chunk");
    return total.bytes;
}

u32 rope_line_end(const Rope *rope, u32 row) {
    TextSummary total = rope_summary(rope);
    if (row >= total.lines) return total.bytes;
    return rope_line_start(rope, row + 1) - 1;
}

u32 rope_point_to_offset(const Rope *rope, TextPoint point) {
    TextSummary total = rope_summary(rope);
    if (point.row > total.lines) return total.bytes;
    u32 start = rope_line_start(rope, point.row);
    u32 end = rope_line_end(rope, point.row);
    return MIN(start + point.col, end);
}

u32 rope_point_utf16_to_offset(const Rope *rope, TextPointUtf16 point) {
    TextSummary total = rope_summary(rope);
    if (point.row > total.lines) return total.bytes;
    u32 start = rope_line_start(rope, point.row);
    u32 end = rope_line_end(rope, point.row);
    RopeIter it;
    rope_iter_init(&it, rope, start, end);
    Str chunk;
    u32 offset = start, units = 0;
    while (rope_iter_next(&it, &chunk)) {
        for (usize i = 0; i < chunk.len; i++) {
            u8 b = (u8)chunk.ptr[i];
            if (utf8_is_boundary(b)) {
                if (units >= point.col) return offset;
                units += 1 + (b >= 0xF0);
            }
            offset++;
        }
    }
    return end;
}

typedef struct UnitSeek {
    u32 target;
    u32 units;
    bool utf16; // else code points
} UnitSeek;

// Steps over chunks that end at or before the target unit.
static bool seek_units(void *ctx, const void *summary, const void *item) {
    UNUSED(item);
    UnitSeek *s = ctx;
    const TextSummary *t = summary;
    u32 n = s->utf16 ? t->utf16 : t->chars;
    if (s->units + n > s->target) return false;
    s->units += n;
    return true;
}

static u32 offset_of_units(const Rope *rope, u32 target, bool utf16) {
    TextSummary total = rope_summary(rope);
    if (target >= (utf16 ? total.utf16 : total.chars)) return total.bytes;
    TreeCursor c;
    cursor_init(&c, &rope->tree);
    UnitSeek seek = {target, 0, utf16};
    cursor_seek(&c, seek_units, &seek);
    const Chunk *chunk = cursor_item(&c);
    u32 offset = ((const TextSummary *)cursor_start(&c))->bytes;
    if (!chunk) return total.bytes;
    u32 units = seek.units;
    for (u32 i = 0; i < chunk->len; i++) {
        u8 b = (u8)chunk->data[i];
        if (!utf8_is_boundary(b)) continue;
        u32 n = utf16 ? 1u + (b >= 0xF0) : 1u;
        if (units + n > target) return offset + i;
        units += n;
    }
    return offset + chunk->len;
}

u32 rope_offset_of_utf16(const Rope *rope, u32 units) {
    return offset_of_units(rope, units, true);
}

u32 rope_offset_of_chars(const Rope *rope, u32 chars) {
    return offset_of_units(rope, chars, false);
}

u32 rope_clip(const Rope *rope, u32 offset, bool round_up) {
    u32 len = rope_len(rope);
    if (offset >= len) return len;
    // A code point is at most 4 bytes: look at the bytes around the offset.
    u32 lo = offset >= 3 ? offset - 3 : 0;
    u32 hi = MIN(offset + 4, len);
    char buf[8];
    rope_read(rope, lo, hi, buf);
    u32 i = offset - lo;
    if (utf8_is_boundary((u8)buf[i])) return offset;
    if (round_up) {
        while (lo + i < hi && !utf8_is_boundary((u8)buf[i])) i++;
    } else {
        while (i > 0 && !utf8_is_boundary((u8)buf[i])) i--;
    }
    return lo + i;
}

void rope_check(const Rope *rope) {
    tree_check(&rope->tree);
    TreeCursor c;
    cursor_init(&c, &rope->tree);
    for (const Chunk *ch; (ch = cursor_item(&c)) != NULL; cursor_next(&c))
        ASSERT(ch->len > 0 && ch->len <= ROPE_CHUNK_MAX);
}
