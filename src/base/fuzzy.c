#include "base/fuzzy.h"

#include <stdlib.h>

enum {
    SCORE_MATCH = 16,
    BONUS_EXACT_CASE = 1,
    BONUS_CAMEL = 10,    // lower -> Upper, letter -> digit
    BONUS_WORD = 12,     // after _ - . space, or at offset 0
    BONUS_SEGMENT = 14,  // after /
    BONUS_BASENAME = 10, // on top of the above, first byte of the basename
    // More than any word-start bonus, so a contiguous run beats scattered hits.
    BONUS_CONSECUTIVE = 15,
    // A gap of g bytes between two matches costs min(GAP_OPEN + g, GAP_MAX):
    // capped so that jumping over a long directory is not ruinous.
    GAP_OPEN = 2,
    GAP_MAX = 10,
    // One point per this many unmatched candidate bytes.
    LENGTH_DIVISOR = 4,

    OPTIMAL_MAX_LEN = 1024,
    STACK_CELLS = 2048,
};

// Low enough to mean "impossible", high enough that adding bonuses and
// subtracting penalties cannot overflow.
#define NO_SCORE (INT32_MIN / 2)
#define REACHABLE(s) ((s) > NO_SCORE / 2)

static bool is_lower(u8 c) {
    return c >= 'a' && c <= 'z';
}

static bool is_upper(u8 c) {
    return c >= 'A' && c <= 'Z';
}

static bool is_digit(u8 c) {
    return c >= '0' && c <= '9';
}

// Smart case: a lowercase pattern byte matches both cases, anything else
// (uppercase, digits, punctuation, UTF-8 bytes) only itself.
static bool byte_matches(u8 p, u8 c) {
    return p == c || (is_lower(p) && c == p - ('a' - 'A'));
}

static i32 position_bonus(Str cand, usize j, usize basename) {
    u8 c = (u8)cand.ptr[j];
    i32 bonus = 0;
    if (j == 0) {
        bonus = BONUS_WORD;
    } else {
        u8 prev = (u8)cand.ptr[j - 1];
        if (prev == '/')
            bonus = BONUS_SEGMENT;
        else if (prev == '_' || prev == '-' || prev == '.' || prev == ' ')
            bonus = BONUS_WORD;
        else if (is_lower(prev) && is_upper(c))
            bonus = BONUS_CAMEL;
        else if ((is_lower(prev) || is_upper(prev)) && is_digit(c))
            bonus = BONUS_CAMEL;
    }
    if (j == basename) bonus += BONUS_BASENAME;
    return bonus;
}

static i32 match_score(Str pattern, Str cand, usize i, usize j, usize basename) {
    i32 s = SCORE_MATCH + position_bonus(cand, j, basename);
    if (pattern.ptr[i] == cand.ptr[j]) s += BONUS_EXACT_CASE;
    return s;
}

// Value of reaching column j when the previous pattern byte matched at column
// k < j with score prev.
static i32 after_gap(i32 prev, usize k, usize j) {
    usize gap = j - k - 1;
    if (gap == 0) return prev + BONUS_CONSECUTIVE;
    return prev - (i32)MIN(GAP_OPEN + gap, (usize)GAP_MAX);
}

static i32 length_penalty(Str pattern, Str cand) {
    return (i32)((cand.len - pattern.len) / LENGTH_DIVISOR);
}

// Scores a given alignment with the same rules as the optimal search.
static i32 score_positions(Str pattern, Str cand, const u32 *pos, usize basename) {
    i32 total = 0;
    for (usize i = 0; i < pattern.len; i++) {
        if (i > 0) total = after_gap(total, pos[i - 1], pos[i]);
        total += match_score(pattern, cand, i, pos[i], basename);
    }
    return total - length_penalty(pattern, cand);
}

// d[i * n + j]: best score of an alignment of pattern[0..i] whose last byte
// matches cand[j], or NO_SCORE. Fills positions (when not NULL) by walking
// back from the best final cell.
static i32 optimal(Str pattern, Str cand, usize basename, i32 *d, u32 *positions) {
    usize m = pattern.len, n = cand.len;
    for (usize i = 0; i < m; i++) {
        i32 *row = d + i * n;
        const i32 *up = i > 0 ? row - n : NULL;
        // Best way to arrive at column j from a match of pattern[i-1] at a
        // column <= j-2: `near` pays per skipped byte, `far` pays the capped
        // price. Their maximum is the min() in after_gap.
        i32 near = NO_SCORE, far = NO_SCORE;
        for (usize j = 0; j < n; j++) {
            i32 arrive = i == 0 ? 0 : NO_SCORE;
            if (i > 0 && j > 0) {
                if (j >= 2 && REACHABLE(up[j - 2])) {
                    near = MAX(near, up[j - 2] - GAP_OPEN);
                    far = MAX(far, up[j - 2] - GAP_MAX);
                }
                if (REACHABLE(near)) near -= 1;
                arrive = MAX(near, far);
                if (REACHABLE(up[j - 1])) arrive = MAX(arrive, up[j - 1] + BONUS_CONSECUTIVE);
            }
            bool hit = REACHABLE(arrive) && byte_matches((u8)pattern.ptr[i], (u8)cand.ptr[j]);
            row[j] = hit ? arrive + match_score(pattern, cand, i, j, basename) : NO_SCORE;
        }
    }

    // On ties prefer the rightmost end: in a path that is the file name.
    const i32 *last = d + (m - 1) * n;
    usize end = 0;
    for (usize j = 0; j < n; j++)
        if (last[j] >= last[end]) end = j;
    ASSERT(REACHABLE(last[end]));
    if (positions) {
        usize j = end;
        for (usize i = m; i-- > 0;) {
            positions[i] = (u32)j;
            if (i == 0) break;
            const i32 *up = d + (i - 1) * n;
            i32 want = d[i * n + j] - match_score(pattern, cand, i, j, basename);
            usize k = j;
            // Some earlier column reproduces the score; take the nearest.
            while (k-- > 0)
                if (REACHABLE(up[k]) && after_gap(up[k], k, j) == want) break;
            ASSERT(k < j);
            j = k;
        }
    }
    return last[end] - length_penalty(pattern, cand);
}

bool fuzzy_match(Str pattern, Str candidate, i32 *score, u32 *positions) {
    usize m = pattern.len, n = candidate.len;
    if (score) *score = 0;
    if (m == 0) return true;
    if (m > n) return false;

    // Leftmost alignment: decides whether there is a match at all, cheaply,
    // before any table is built.
    usize basename = 0, matched = 0;
    for (usize j = 0; j < n; j++) {
        if (candidate.ptr[j] == '/') basename = j + 1;
        if (matched < m && byte_matches((u8)pattern.ptr[matched], (u8)candidate.ptr[j])) matched++;
    }
    if (matched < m) return false;
    if (!score && !positions) return true;

    if (n > OPTIMAL_MAX_LEN) {
        u32 *pos = positions ? positions : malloc(m * sizeof *pos);
        ASSERT(pos);
        for (usize i = 0, j = 0; i < m; j++)
            if (byte_matches((u8)pattern.ptr[i], (u8)candidate.ptr[j])) pos[i++] = (u32)j;
        if (score) *score = score_positions(pattern, candidate, pos, basename);
        if (!positions) free(pos);
        return true;
    }

    // Most candidates are short paths: keep their table off the heap.
    i32 stack_cells[STACK_CELLS];
    i32 *cells = m * n <= STACK_CELLS ? stack_cells : malloc(m * n * sizeof *cells);
    ASSERT(cells);
    i32 best = optimal(pattern, candidate, basename, cells, positions);
    if (score) *score = best;
    if (cells != stack_cells) free(cells);
    return true;
}
