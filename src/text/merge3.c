#include "text/merge3.h"

#include "base/array.h"
#include "text/diff.h"

#include <stdlib.h>
#include <string.h>

// --- lines ------------------------------------------------------------------------------------

// Where the lines of text start, with one more offset after the last line (see merge3.h).
static u32 *index_lines(Str text, Arena *arena, u32 *count) {
    u32 n = 0;
    for (usize pos = 0; pos < text.len; n++) {
        const char *nl = memchr(text.ptr + pos, '\n', text.len - pos);
        pos = nl ? (usize)(nl - text.ptr) + 1 : text.len;
    }
    u32 *start = arena_alloc_n(arena, u32, (usize)n + 1);
    usize pos = 0;
    for (u32 i = 0; i < n; i++) {
        start[i] = (u32)pos;
        const char *nl = memchr(text.ptr + pos, '\n', text.len - pos);
        pos = nl ? (usize)(nl - text.ptr) + 1 : text.len + 1;
    }
    start[n] = (u32)pos;
    *count = n;
    return start;
}

// A line without its newline.
static Str line_at(const Merge3 *m, Merge3Side side, u32 i) {
    const u32 *start = m->line_start[side];
    return (Str){m->text[side].ptr + start[i], start[i + 1] - 1 - start[i]};
}

Str merge3_lines(const Merge3 *m, Merge3Side side, Merge3Range range) {
    u32 n = m->line_count[side];
    u32 first = MIN(range.start, n), last = MIN(range.count, n - first) + first;
    const u32 *start = m->line_start[side];
    return str_sub(m->text[side], start[first], start[last]);
}

// Whether the last line of a range is its text's last line and has no newline.
static bool open_ended(const Merge3 *m, Merge3Side side, Merge3Range range) {
    u32 n = m->line_count[side];
    return range.count && range.start + range.count == n &&
           m->line_start[side][n] > m->text[side].len;
}

// Gives every distinct line of the three texts a number, so that lines compare as integers.
static void intern_lines(const Merge3 *m, u32 *ids[3]) {
    usize total = (usize)m->line_count[0] + m->line_count[1] + m->line_count[2];
    usize slot_count = 16;
    while (slot_count < 2 * total) slot_count *= 2;
    // Each slot is 0 or one more than the index, in `first`, of the line it stands for.
    u32 *slots = calloc(slot_count, sizeof *slots);
    Array(Str) first = {0};
    ASSERT(slots);
    for (int s = 0; s < 3; s++) {
        for (u32 i = 0; i < m->line_count[s]; i++) {
            Str line = line_at(m, (Merge3Side)s, i);
            usize at = str_hash(line) & (slot_count - 1);
            while (slots[at] && !str_eq(first.items[slots[at] - 1], line))
                at = (at + 1) & (slot_count - 1);
            if (!slots[at]) {
                array_push(&first, line);
                slots[at] = (u32)first.len;
            }
            ids[s][i] = slots[at] - 1;
        }
    }
    array_free(&first);
    free(slots);
}

// --- the diff of one side, with its changes where git puts them -----------------------------

// One text of a pair being compared: its lines and which of them are changed. `changed` has
// an unchanged entry before the first line and one after the last.
typedef struct File {
    const u32 *id;
    u8 *changed;
    i64 count;
} File;

// A run of changed lines [start, end), possibly empty, between two unchanged lines. The i-th
// group of one text and the i-th group of the other are the two halves of one change.
typedef struct Group {
    i64 start, end;
} Group;

static void group_first(const File *f, Group *g) {
    g->start = g->end = 0;
    while (f->changed[g->end]) g->end++;
}

static bool group_next(const File *f, Group *g) {
    if (g->end == f->count) return false;
    g->start = g->end + 1;
    for (g->end = g->start; f->changed[g->end]; g->end++) {
    }
    return true;
}

static bool group_previous(const File *f, Group *g) {
    if (g->start == 0) return false;
    g->end = g->start - 1;
    for (g->start = g->end; f->changed[g->start - 1]; g->start--) {
    }
    return true;
}

// Moves a group one line down when the line after it equals its first line: the same change,
// told one line later. A group it then touches becomes part of it.
static bool group_slide_down(const File *f, Group *g) {
    if (g->end == f->count || f->id[g->start] != f->id[g->end]) return false;
    f->changed[g->start++] = 0;
    f->changed[g->end++] = 1;
    while (f->changed[g->end]) g->end++;
    return true;
}

static bool group_slide_up(const File *f, Group *g) {
    if (g->start == 0 || f->id[g->start - 1] != f->id[g->end - 1]) return false;
    f->changed[--g->start] = 1;
    f->changed[--g->end] = 0;
    while (f->changed[g->start - 1]) g->start--;
    return true;
}

// Puts every group of f that can move where git's xdl_change_compact leaves it, without its
// indent heuristic, which `git merge-file` does not use: as far down as it goes; or, when on
// the way it can be next to changed lines of the other text, at the lowest such place, so that
// lines removed and lines added at one place stay one change.
static void compact(const File *f, const File *other) {
    Group g, go;
    bool in_step;
    group_first(f, &g);
    group_first(other, &go);
    for (;;) {
        if (g.end != g.start) {
            i64 size, highest_end, end_with_other;
            do {
                size = g.end - g.start;
                end_with_other = -1;
                while (group_slide_up(f, &g)) {
                    in_step = group_previous(other, &go);
                    ASSERT(in_step);
                }
                highest_end = g.end;
                if (go.end > go.start) end_with_other = g.end;
                while (group_slide_down(f, &g)) {
                    in_step = group_next(other, &go);
                    ASSERT(in_step);
                    if (go.end > go.start) end_with_other = g.end;
                }
            } while (size != g.end - g.start); // it met another group: try again as one
            if (g.end != highest_end && end_with_other != -1) {
                while (go.end == go.start) {
                    in_step = group_slide_up(f, &g) && group_previous(other, &go);
                    ASSERT(in_step);
                }
            }
        }
        if (!group_next(f, &g)) break;
        in_step = group_next(other, &go);
        ASSERT(in_step);
    }
}

// The changes from the base to one side, in order.
static void diff_side(const Merge3 *m, u32 *ids[3], Merge3Side side, DiffHunks *out) {
    DiffHunks hunks = {0};
    diff_lines(m->text[MERGE3_BASE], m->text[side], &hunks);
    i64 n = m->line_count[MERGE3_BASE], k = m->line_count[side];
    u8 *flags = calloc((usize)(n + k) + 4, 1);
    ASSERT(flags);
    File a = {ids[MERGE3_BASE], flags + 1, n}, b = {ids[side], flags + n + 3, k};
    for (usize h = 0; h < hunks.len; h++) {
        DiffHunk hunk = hunks.items[h];
        if (hunk.old_count) memset(a.changed + hunk.old_start, 1, hunk.old_count);
        if (hunk.new_count) memset(b.changed + hunk.new_start, 1, hunk.new_count);
    }
    array_free(&hunks);
    compact(&a, &b);
    compact(&b, &a);
    // Unchanged lines pair up in order.
    i64 i = 0, j = 0;
    while (i < n || j < k) {
        if (i < n && j < k && !a.changed[i] && !b.changed[j]) {
            i++, j++;
            continue;
        }
        i64 i0 = i, j0 = j;
        while (a.changed[i]) i++;
        while (b.changed[j]) j++;
        ASSERT(i > i0 || j > j0);
        array_push(out, ((DiffHunk){(u32)i0, (u32)(i - i0), (u32)j0, (u32)(j - j0)}));
    }
    free(flags);
}

// --- the merge --------------------------------------------------------------------------------

static bool same_change(u32 *ids[3], DiffHunk a, DiffHunk b) {
    if (a.old_start != b.old_start || a.old_count != b.old_count || a.new_count != b.new_count)
        return false;
    return !a.new_count || !memcmp(ids[MERGE3_OURS] + a.new_start, ids[MERGE3_THEIRS] + b.new_start,
                                   a.new_count * sizeof(u32));
}

typedef Array(Merge3Chunk) Chunks;

bool merge3(Str base, Str ours, Str theirs, Arena *arena, Merge3 *out) {
    *out = (Merge3){0};
    if (base.len > MERGE3_MAX_BYTES || ours.len > MERGE3_MAX_BYTES || theirs.len > MERGE3_MAX_BYTES)
        return false;
    Merge3 *m = out;
    m->text[MERGE3_BASE] = base;
    m->text[MERGE3_OURS] = ours;
    m->text[MERGE3_THEIRS] = theirs;
    u32 *ids[3];
    for (int s = 0; s < 3; s++) {
        m->line_start[s] = index_lines(m->text[s], arena, &m->line_count[s]);
        ids[s] = malloc(((usize)m->line_count[s] + 1) * sizeof(u32));
        ASSERT(ids[s]);
    }
    intern_lines(m, ids);
    DiffHunks a = {0}, b = {0};
    diff_side(m, ids, MERGE3_OURS, &a);
    diff_side(m, ids, MERGE3_THEIRS, &b);

    Chunks chunks = {0};
    usize ia = 0, ib = 0;
    // The base line reached, and how far ahead of it each side is after the changes so far.
    u32 pos = 0;
    i64 ahead_a = 0, ahead_b = 0;
    while (ia < a.len || ib < b.len) {
        // A change, and every change of either side that overlaps or touches what is
        // gathered: base lines [lo, hi).
        usize a0 = ia, b0 = ib;
        // When both start at one line either may open: the other touches it and joins.
        bool a_first = ib == b.len || (ia < a.len && a.items[ia].old_start < b.items[ib].old_start);
        u32 lo = a_first ? a.items[ia].old_start : b.items[ib].old_start, hi = lo;
        i64 grow_a = 0, grow_b = 0;
        for (;;) {
            if (ia < a.len && a.items[ia].old_start <= hi) {
                DiffHunk h = a.items[ia++];
                hi = MAX(hi, h.old_start + h.old_count);
                grow_a += (i64)h.new_count - h.old_count;
            } else if (ib < b.len && b.items[ib].old_start <= hi) {
                DiffHunk h = b.items[ib++];
                hi = MAX(hi, h.old_start + h.old_count);
                grow_b += (i64)h.new_count - h.old_count;
            } else {
                break;
            }
        }
        Merge3Kind kind = MERGE3_CONFLICT;
        if (ib == b0)
            kind = MERGE3_CHANGED_OURS;
        else if (ia == a0)
            kind = MERGE3_CHANGED_THEIRS;
        else if (ia - a0 == 1 && ib - b0 == 1 && same_change(ids, a.items[a0], b.items[b0]))
            kind = MERGE3_CHANGED_SAME;
        if (lo > pos) {
            u32 n = lo - pos;
            Merge3Chunk same = {MERGE3_UNCHANGED,
                                {{pos, n}, {(u32)(pos + ahead_a), n}, {(u32)(pos + ahead_b), n}}};
            array_push(&chunks, same);
        }
        Merge3Chunk c = {kind,
                         {{lo, hi - lo},
                          {(u32)(lo + ahead_a), (u32)(hi - lo + grow_a)},
                          {(u32)(lo + ahead_b), (u32)(hi - lo + grow_b)}}};
        array_push(&chunks, c);
        m->conflict_count += kind == MERGE3_CONFLICT;
        ahead_a += grow_a;
        ahead_b += grow_b;
        pos = hi;
    }
    if (pos < m->line_count[MERGE3_BASE]) {
        u32 n = m->line_count[MERGE3_BASE] - pos;
        Merge3Chunk same = {MERGE3_UNCHANGED,
                            {{pos, n}, {(u32)(pos + ahead_a), n}, {(u32)(pos + ahead_b), n}}};
        array_push(&chunks, same);
    }
    m->chunk_count = (u32)chunks.len;
    m->chunks = arena_alloc_n(arena, Merge3Chunk, chunks.len + 1);
    if (chunks.len) memcpy(m->chunks, chunks.items, chunks.len * sizeof *chunks.items);
    array_free(&chunks);
    array_free(&a);
    array_free(&b);
    for (int s = 0; s < 3; s++) free(ids[s]);
    return true;
}

// --- the result -------------------------------------------------------------------------------

typedef struct Writer {
    const Merge3 *m;
    ByteBuf out;
    bool open_end; // the last line written has no newline where it comes from
    Str eol;       // of marker lines
} Writer;

static void write_lines(Writer *w, Merge3Side side, Merge3Range range) {
    if (!range.count) return;
    Str lines = merge3_lines(w->m, side, range);
    array_append(&w->out, lines.ptr, lines.len);
    w->open_end = open_ended(w->m, side, range);
    if (w->open_end) array_push(&w->out, '\n');
}

static void write_marker(Writer *w, const char *marker, Str label) {
    array_append(&w->out, marker, 7);
    for (usize i = 0; i < label.len; i++) {
        if (label.ptr[i] == '\n' || label.ptr[i] == '\r') break;
        if (!i) array_push(&w->out, ' ');
        array_push(&w->out, (u8)label.ptr[i]);
    }
    array_append(&w->out, w->eol.ptr, w->eol.len);
    w->open_end = false;
}

Str merge3_result(const Merge3 *m, const Merge3Choice *choices, u32 choice_count,
                  const Merge3Labels *labels, Arena *arena) {
    Merge3Labels none = {0};
    if (!labels) labels = &none;
    Writer w = {.m = m, .eol = S("\n")};
    static const Merge3Side k_first[] = {MERGE3_OURS, MERGE3_THEIRS, MERGE3_BASE};
    for (usize i = 0; i < ARRAY_LEN(k_first); i++) {
        if (!m->line_count[k_first[i]]) continue;
        if (str_ends_with(line_at(m, k_first[i], 0), S("\r"))) w.eol = S("\r\n");
        break;
    }
    u32 conflict = 0;
    for (u32 i = 0; i < m->chunk_count; i++) {
        const Merge3Chunk *c = &m->chunks[i];
        Merge3Range base = c->side[MERGE3_BASE], ours = c->side[MERGE3_OURS];
        Merge3Range theirs = c->side[MERGE3_THEIRS];
        switch (c->kind) {
        case MERGE3_UNCHANGED: {
            write_lines(&w, MERGE3_OURS, ours);
            // The lines are the same in the three texts, but one may end the text without a
            // newline where another does not: the side that differs from the base wins.
            bool in_ours = open_ended(m, MERGE3_OURS, ours);
            bool in_theirs = open_ended(m, MERGE3_THEIRS, theirs);
            w.open_end = in_ours == open_ended(m, MERGE3_BASE, base) ? in_theirs : in_ours;
            break;
        }
        case MERGE3_CHANGED_OURS:
            write_lines(&w, MERGE3_OURS, ours);
            break;
        case MERGE3_CHANGED_THEIRS:
            write_lines(&w, MERGE3_THEIRS, theirs);
            break;
        case MERGE3_CHANGED_SAME:
            write_lines(&w, MERGE3_OURS, ours);
            if (ours.count) w.open_end = w.open_end && open_ended(m, MERGE3_THEIRS, theirs);
            break;
        case MERGE3_CONFLICT: {
            Merge3Choice choice =
                conflict < choice_count && choices ? choices[conflict] : MERGE3_UNRESOLVED;
            conflict++;
            switch (choice) {
            case MERGE3_TAKE_OURS:
                write_lines(&w, MERGE3_OURS, ours);
                break;
            case MERGE3_TAKE_THEIRS:
                write_lines(&w, MERGE3_THEIRS, theirs);
                break;
            case MERGE3_TAKE_BOTH:
                write_lines(&w, MERGE3_OURS, ours);
                write_lines(&w, MERGE3_THEIRS, theirs);
                break;
            case MERGE3_TAKE_BASE:
                write_lines(&w, MERGE3_BASE, base);
                break;
            default:
                write_marker(&w, "<<<<<<<", labels->ours);
                write_lines(&w, MERGE3_OURS, ours);
                write_marker(&w, "|||||||", labels->base);
                write_lines(&w, MERGE3_BASE, base);
                write_marker(&w, "=======", S(""));
                write_lines(&w, MERGE3_THEIRS, theirs);
                write_marker(&w, ">>>>>>>", labels->theirs);
            }
            break;
        }
        }
    }
    if (w.open_end) w.out.len--;
    Str text = str_dup(arena, (Str){(const char *)w.out.items, w.out.len});
    array_free(&w.out);
    return text;
}
