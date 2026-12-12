#include "text/diff.h"

#include <stdlib.h>
#include <string.h>

// The middle snake search gives up after this many edits from each end, which
// bounds the work on unrelated inputs and the size of the two V arrays.
#define DIFF_MAX_HALF_EDITS 10000

// No furthest point known on a diagonal.
#define NONE (-1)

typedef Array(Str) Lines;

static void split_lines(Str text, Lines *out) {
    usize pos = 0;
    while (pos < text.len) {
        const char *nl = memchr(text.ptr + pos, '\n', text.len - pos);
        usize end = nl ? (usize)(nl - text.ptr) : text.len;
        array_push(out, ((Str){text.ptr + pos, end - pos}));
        pos = end + 1;
    }
}

// Maps each distinct line to a small integer, so the diff itself compares
// integers. Lines are told apart by hash first and by content on a hash match.
typedef struct Interner {
    u32 *slots; // index + 1 into lines, 0 = empty
    usize mask;
    Array(Str) lines;
    Array(u64) hashes;
} Interner;

static u32 intern(Interner *in, Str line) {
    u64 hash = str_hash(line);
    for (usize i = hash & in->mask;; i = (i + 1) & in->mask) {
        u32 slot = in->slots[i];
        if (!slot) {
            array_push(&in->lines, line);
            array_push(&in->hashes, hash);
            in->slots[i] = (u32)in->lines.len;
            return (u32)in->lines.len - 1;
        }
        if (in->hashes.items[slot - 1] == hash && str_eq(in->lines.items[slot - 1], line))
            return slot - 1;
    }
}

typedef struct Differ {
    const u32 *a, *b;          // interned lines of both sides
    u8 *a_changed, *b_changed; // one flag per line
    // Furthest x per diagonal for the forward and the backward search,
    // indexed by diagonal, valid for [-(max_d + 1), max_d + 1].
    i32 *vf, *vb;
} Differ;

// Furthest point on diagonal k after one more edit, given the neighbouring
// diagonals of the previous round. Points outside the n x m box do not exist:
// following them would report overlaps that are not there.
static i32 step(const i32 *v, i64 k, i64 n, i64 m) {
    i32 best = NONE;
    i32 right = v[k - 1]; // one step in x from diagonal k - 1
    if (right != NONE && right + 1 <= n) best = right + 1;
    i32 down = v[k + 1]; // one step in y from diagonal k + 1, x unchanged
    if (down != NONE && down - k <= m && down > best) best = down;
    return best;
}

// Finds a point (*sx, *sy), relative to the box, that lies on a shortest edit
// path and splits it roughly in half, by searching from both corners until
// the two searches meet (Myers, section 4b). Needs only O(D) memory. The box
// must have no common prefix or suffix. Returns false when the search was
// cut off.
static bool middle_point(Differ *df, u32 a0, u32 a1, u32 b0, u32 b1, u32 *sx, u32 *sy) {
    const u32 *a = df->a + a0, *b = df->b + b0;
    i64 n = a1 - a0, m = b1 - b0, delta = n - m;
    bool odd = delta & 1;
    i64 max_d = MIN((n + m + 1) / 2, DIFF_MAX_HALF_EDITS);
    i32 *vf = df->vf, *vb = df->vb;
    vf[0] = vb[0] = 0; // nothing to slide along: the ends were trimmed
    for (i64 d = 1; d <= max_d; d++) {
        // Diagonals just outside the previous round were never reached.
        vf[-d - 1] = vf[d + 1] = vb[-d - 1] = vb[d + 1] = NONE;
        for (i64 k = -d; k <= d; k += 2) {
            i32 x = step(vf, k, n, m);
            if (x != NONE) {
                i64 y = x - k;
                while (x < n && y < m && a[x] == b[y]) x++, y++;
            }
            vf[k] = x;
            // The backward search is one round behind and on diagonals of the
            // other parity, so the two can only meet here when delta is odd.
            i64 kb = delta - k;
            if (odd && x != NONE && kb > -d && kb < d && vb[kb] != NONE && x + vb[kb] >= n) {
                *sx = (u32)x;
                *sy = (u32)(x - k);
                return true;
            }
        }
        // Same search from the far corner; x and y count lines from the end.
        for (i64 k = -d; k <= d; k += 2) {
            i32 x = step(vb, k, n, m);
            if (x != NONE) {
                i64 y = x - k;
                while (x < n && y < m && a[n - 1 - x] == b[m - 1 - y]) x++, y++;
            }
            vb[k] = x;
            i64 kf = delta - k;
            if (!odd && x != NONE && kf >= -d && kf <= d && vf[kf] != NONE && x + vf[kf] >= n) {
                *sx = (u32)(n - x);
                *sy = (u32)(m - (x - k));
                return true;
            }
        }
    }
    return false;
}

// Flags the changed lines of a[a0, a1) against b[b0, b1). Each split halves
// the number of edits, so the recursion is only about log2(edits) deep.
static void diff_box(Differ *df, u32 a0, u32 a1, u32 b0, u32 b1) {
    while (a0 < a1 && b0 < b1 && df->a[a0] == df->b[b0]) a0++, b0++;
    while (a0 < a1 && b0 < b1 && df->a[a1 - 1] == df->b[b1 - 1]) a1--, b1--;
    u32 x = 0, y = 0;
    bool split = a0 < a1 && b0 < b1 && middle_point(df, a0, a1, b0, b1, &x, &y);
    // A split at a corner would recurse on the same box. It cannot happen
    // with two or more edits, which trimming guarantees, but a coarse answer
    // beats a hang if that reasoning is ever broken.
    if (split && ((x == 0 && y == 0) || (x == a1 - a0 && y == b1 - b0))) split = false;
    if (!split) {
        // One side is empty, or the search gave up: everything left differs.
        if (a1 > a0) memset(df->a_changed + a0, 1, a1 - a0);
        if (b1 > b0) memset(df->b_changed + b0, 1, b1 - b0);
        return;
    }
    diff_box(df, a0, a0 + x, b0, b0 + y);
    diff_box(df, a0 + x, a1, b0 + y, b1);
}

void diff_lines(Str old_text, Str new_text, DiffHunks *out) {
    Lines old_lines = {0}, new_lines = {0};
    split_lines(old_text, &old_lines);
    split_lines(new_text, &new_lines);
    // Line numbers are u32 and the search keeps them in i32.
    ASSERT(old_lines.len < INT32_MAX && new_lines.len < INT32_MAX);

    // Edits are usually local, so most lines drop out here and never get
    // hashed.
    usize prefix = 0, shorter = MIN(old_lines.len, new_lines.len);
    while (prefix < shorter && str_eq(old_lines.items[prefix], new_lines.items[prefix])) prefix++;
    usize suffix = 0;
    while (suffix < shorter - prefix && str_eq(old_lines.items[old_lines.len - 1 - suffix],
                                               new_lines.items[new_lines.len - 1 - suffix]))
        suffix++;
    u32 n = (u32)(old_lines.len - prefix - suffix), m = (u32)(new_lines.len - prefix - suffix);

    if (n == 0 || m == 0) {
        if (n || m) array_push(out, ((DiffHunk){(u32)prefix, n, (u32)prefix, m}));
        array_free(&old_lines);
        array_free(&new_lines);
        return;
    }

    Interner in = {0};
    usize slot_count = 16;
    while (slot_count < 2 * ((usize)n + m)) slot_count *= 2;
    in.slots = calloc(slot_count, sizeof *in.slots);
    ASSERT(in.slots);
    in.mask = slot_count - 1;
    u32 *ids = malloc(((usize)n + m) * sizeof *ids);
    u8 *changed = calloc((usize)n + m, 1);
    ASSERT(ids && changed);
    for (u32 i = 0; i < n; i++) ids[i] = intern(&in, old_lines.items[prefix + i]);
    for (u32 j = 0; j < m; j++) ids[n + j] = intern(&in, new_lines.items[prefix + j]);

    usize max_d = MIN(((usize)n + m + 1) / 2, DIFF_MAX_HALF_EDITS);
    usize v_len = 2 * (max_d + 1) + 1;
    i32 *v = malloc(2 * v_len * sizeof *v);
    ASSERT(v);
    Differ df = {
        .a = ids,
        .b = ids + n,
        .a_changed = changed,
        .b_changed = changed + n,
        .vf = v + max_d + 1,
        .vb = v + v_len + max_d + 1,
    };
    diff_box(&df, 0, n, 0, m);

    // Unchanged lines pair up in order, so walking both sides together turns
    // the flags into hunks.
    u32 i = 0, j = 0;
    while (i < n || j < m) {
        if (i < n && j < m && !df.a_changed[i] && !df.b_changed[j]) {
            i++, j++;
            continue;
        }
        u32 i0 = i, j0 = j;
        while (i < n && df.a_changed[i]) i++;
        while (j < m && df.b_changed[j]) j++;
        ASSERT(i > i0 || j > j0);
        array_push(out, ((DiffHunk){(u32)prefix + i0, i - i0, (u32)prefix + j0, j - j0}));
    }

    free(v);
    free(changed);
    free(ids);
    free(in.slots);
    array_free(&in.lines);
    array_free(&in.hashes);
    array_free(&old_lines);
    array_free(&new_lines);
}

// --- ignoring blanks ------------------------------------------------------------------------

static bool blank(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v';
}

// The text with every blank character left out, line by line: as many lines as before.
static char *without_blanks(Str s, usize *len) {
    char *out = malloc(s.len + 1);
    ASSERT(out);
    usize n = 0;
    for (usize i = 0; i < s.len; i++)
        if (!blank(s.ptr[i])) out[n++] = s.ptr[i];
    *len = n;
    return out;
}

void diff_lines_ignoring_space(Str old_text, Str new_text, DiffHunks *out) {
    usize a_len, b_len;
    char *a = without_blanks(old_text, &a_len), *b = without_blanks(new_text, &b_len);
    diff_lines((Str){a, a_len}, (Str){b, b_len}, out);
    free(a);
    free(b);
}

// --- words ------------------------------------------------------------------------------------

typedef struct Token {
    u32 start, end;
} Token;

static bool word_byte(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c >= 0x80;
}

static u32 tokenize(Str s, Token *out, u32 cap) {
    u32 n = 0;
    usize i = 0;
    while (i < s.len) {
        if (n == cap) return cap + 1;
        usize j = i + 1;
        u8 c = (u8)s.ptr[i];
        if (word_byte(c))
            while (j < s.len && word_byte((u8)s.ptr[j])) j++;
        else if (blank((char)c))
            while (j < s.len && blank(s.ptr[j])) j++;
        out[n++] = (Token){(u32)i, (u32)j};
        i = j;
    }
    return n;
}

static bool same_token(Str a, Token x, Str b, Token y) {
    return x.end - x.start == y.end - y.start &&
           memcmp(a.ptr + x.start, b.ptr + y.start, x.end - x.start) == 0;
}

static bool blank_token(Str s, Token t) {
    return blank(s.ptr[t.start]);
}

// Changed tokens become spans; blanks between two changed tokens join them.
static void spans_of(Str s, const Token *t, const u8 *changed, u32 n, DiffSpans *out) {
    u32 i = 0;
    while (i < n) {
        if (!changed[i]) {
            i++;
            continue;
        }
        u32 start = t[i].start, end = t[i].end;
        i++;
        while (i < n) {
            if (changed[i]) {
                end = t[i++].end;
                continue;
            }
            u32 k = i;
            while (k < n && !changed[k] && blank_token(s, t[k])) k++;
            if (k == n || !changed[k]) break;
            i = k;
        }
        array_push(out, ((DiffSpan){start, end}));
    }
}

bool diff_words(Str a, Str b, DiffSpans *old_out, DiffSpans *new_out) {
    if (a.len > DIFF_WORDS_MAX_BYTES || b.len > DIFF_WORDS_MAX_BYTES) return false;
    Token ta[DIFF_WORDS_MAX_TOKENS], tb[DIFF_WORDS_MAX_TOKENS];
    u32 n = tokenize(a, ta, DIFF_WORDS_MAX_TOKENS), m = tokenize(b, tb, DIFF_WORDS_MAX_TOKENS);
    if (n > DIFF_WORDS_MAX_TOKENS || m > DIFF_WORDS_MAX_TOKENS) return false;
    // The longest common subsequence of tokens, by the table of its lengths.
    u16 *lcs = calloc((usize)(n + 1) * (m + 1), sizeof *lcs);
    ASSERT(lcs);
#define AT(i, j) lcs[(usize)(i) * (m + 1) + (j)]
    for (u32 i = n; i-- > 0;)
        for (u32 j = m; j-- > 0;)
            AT(i, j) = same_token(a, ta[i], b, tb[j]) ? (u16)(AT(i + 1, j + 1) + 1)
                                                      : MAX(AT(i + 1, j), AT(i, j + 1));
    u8 ca[DIFF_WORDS_MAX_TOKENS], cb[DIFF_WORDS_MAX_TOKENS];
    memset(ca, 1, n);
    memset(cb, 1, m);
    u32 i = 0, j = 0;
    while (i < n && j < m) {
        if (same_token(a, ta[i], b, tb[j]) && AT(i, j) == AT(i + 1, j + 1) + 1) {
            ca[i] = cb[j] = 0;
            i++, j++;
        } else if (AT(i + 1, j) >= AT(i, j + 1)) {
            i++;
        } else {
            j++;
        }
    }
#undef AT
    free(lcs);
    // Lines that keep less than a third of their words, not counting blanks, are
    // shown as changed as a whole.
    u32 words = 0, same_words = 0;
    for (u32 k = 0; k < n; k++)
        if (!blank_token(a, ta[k])) words++, same_words += !ca[k];
    for (u32 k = 0; k < m; k++)
        if (!blank_token(b, tb[k])) words++, same_words += !cb[k];
    if (words && same_words * 3 < words) return false;
    spans_of(a, ta, ca, n, old_out);
    spans_of(b, tb, cb, m, new_out);
    return true;
}

// --- layout of a comparison -----------------------------------------------------------------

typedef struct RowSpan {
    u32 a, b;
} RowSpan;
typedef Array(RowSpan) RowSpans;

// Spans with the same start may come in either order: the merge below keeps the larger end.
// Answering 0 for "less" still sorts two or three spans with the system's qsort, so that
// mutant is not seen either.
static int row_span_cmp(const void *x, const void *y) {
    const RowSpan *a = x, *b = y;
    return a->a < b->a ? -1 : a->a > b->a; // mutate: ignore, see above
}

static void push_block(DiffBlocks *out, DiffBlock b) {
    if (b.old_count || b.new_count) array_push(out, b);
}

// The blocks of one run of unchanged lines, [os, os + len) old and [ns, ns + len) new.
static void layout_run(u32 os, u32 ns, u32 len, bool before, bool after, u32 context,
                       const u32 *reveal, u32 reveal_count, DiffBlocks *out) {
    if (!len) return;
    RowSpans shown = {0};
    if (before) array_push(&shown, ((RowSpan){0, MIN(context, len)}));
    if (after) array_push(&shown, ((RowSpan){len - MIN(context, len), len}));
    for (u32 i = 0; i + 1 < reveal_count; i += 2) {
        u32 a = MAX(reveal[i], ns), b = MIN(reveal[i + 1], ns + len);
        if (b > a) array_push(&shown, ((RowSpan){a - ns, b - ns}));
    }
    qsort(shown.items, shown.len, sizeof *shown.items, row_span_cmp);
    u8 place = !before ? DIFF_FOLD_ABOVE : !after ? DIFF_FOLD_BELOW : DIFF_FOLD_BETWEEN;
    u32 at = 0;
    for (usize i = 0; i < shown.len; i++) {
        RowSpan s = shown.items[i];
        // An empty span or fold left by `<` for `<=` here is dropped by push_block.
        if (s.b <= at) continue; // mutate: ignore, inside what is already shown
        if (s.a > at)            // mutate: ignore, see above
            push_block(out, (DiffBlock){DIFF_FOLD, place, 0, os + at, s.a - at, ns + at, s.a - at});
        u32 from = MAX(s.a, at);
        // Spans that overlap or touch become one block.
        u32 to = s.b;
        // Reading one span past the length lands inside the array's capacity, unseen by ASan.
        while (i + 1 < shown.len && shown.items[i + 1].a <= to) { // mutate: ignore
            i++;
            to = MAX(to, shown.items[i].b);
        }
        push_block(out, (DiffBlock){DIFF_SAME, 0, 0, os + from, to - from, ns + from, to - from});
        at = to;
    }
    if (at < len) // mutate: ignore, an empty fold is dropped by push_block
        push_block(out, (DiffBlock){DIFF_FOLD, place, 0, os + at, len - at, ns + at, len - at});
    array_free(&shown); // mutate: ignore, a leak: LeakSanitizer is not in Apple's clang
}

void diff_layout(const DiffHunk *hunks, u32 hunk_count, u32 old_rows, u32 new_rows, u32 context,
                 const u32 *reveal, u32 reveal_count, DiffBlocks *out) {
    if (!hunk_count) return;
    u32 old_at = 0, new_at = 0;
    for (u32 h = 0; h <= hunk_count; h++) {
        // The unchanged lines before hunk h (after the last one when h == hunk_count). Both
        // sides have as many; the smaller count keeps a block inside both texts if not.
        u32 old_end = h < hunk_count ? hunks[h].old_start : old_rows;
        u32 new_end = h < hunk_count ? hunks[h].new_start : new_rows;
        u32 len =
            MIN(old_end > old_at ? old_end - old_at : 0, new_end > new_at ? new_end - new_at : 0);
        layout_run(old_at, new_at, len, h > 0, h < hunk_count, context, reveal, reveal_count, out);
        if (h == hunk_count) break;
        DiffHunk k = hunks[h];
        push_block(out, (DiffBlock){DIFF_CHANGE, 0, h, k.old_start, k.old_count, k.new_start,
                                    k.new_count});
        old_at = k.old_start + k.old_count;
        new_at = k.new_start + k.new_count;
    }
}
