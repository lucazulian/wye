#include "base/fuzzy.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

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

// Below any score of a match with every byte found, however long the candidate.
#define TYPO_COST (1 << 20)
#define TYPO_WORD_MAX 64 // longer words are not forgiven

// The fewest mistakes (a byte changed, added or left out, two next to each other swapped)
// that turn word into a stretch of cand, when it is at most `most`; *end is where the
// stretch ends. A typo is a slip in one place, so the stretch is contiguous, unlike the bytes
// of a match without one: forgiving scattered bytes would find a short word in every long
// path.
//
// The table is read one byte of cand at a time: col[i] is the fewest mistakes for word[0..i]
// ending at that byte, prev and before the same at the two bytes before it. Any stretch may
// start anywhere, so row 0 is 0 in every column. Counts are capped at most + 1, and the rows
// past the one after prev's last under the cap are not computed (Ukkonen's cut-off): every
// way to stay under the cap, a swap too, goes through the row above in prev, so they would
// only hold the cap. That is what makes a long path cheap.
static bool typo_distance(Str word, Str cand, u32 most, u32 *distance, usize *end) {
    usize m = word.len;
    u32 cap = most + 1;
    u32 rows[3][TYPO_WORD_MAX + 2]; // mutate: ignore (a larger array holds the same)
    for (u32 r = 0; r < 3; r++)
        for (usize i = 0; i <= m; i++) rows[r][i] = (u32)MIN(i, (usize)cap);
    u32 *before = rows[0], *prev = rows[1], *col = rows[2];
    usize top_prev = m; // prev's last entry under the cap; past it, prev is read as the cap
    u32 best = cap;
    u8 c_before = 0; // mutate: ignore (no byte of a word typed is 0 or 1: nothing swaps)
    for (usize j = 0; j < cand.len; j++) {
        u8 c = (u8)cand.ptr[j];
        usize top = MIN(m, top_prev + 1);
        usize last = 0; // mutate: ignore (row 1 is always under the cap)
        for (usize i = 1; i <= top; i++) {
            u8 w = (u8)word.ptr[i - 1];
            u32 v = prev[i - 1] + !byte_matches(w, c);
            v = MIN(v, prev[i] + 1);    // a byte of cand the word does not have
            v = MIN(v, col[i - 1] + 1); // a byte of the word cand does not have
            if (i > 1 && byte_matches(w, c_before) && byte_matches((u8)word.ptr[i - 2], c))
                v = MIN(v, before[i - 2] + 1); // two bytes swapped
            col[i] = MIN(v, cap);
            if (col[i] < cap) last = i; // mutate: ignore (a later last only computes more)
        }
        // The next byte reads one entry past the top; what this row held before is stale.
        col[top + 1] = cap;
        // On a tie the later stretch, nearer the file name.
        if (top == m && col[m] <= best) {
            best = col[m];
            *end = j + 1;
        }
        c_before = c;
        u32 *t = before;
        before = prev;
        prev = col;
        col = t;
        top_prev = last; // mutate: ignore (without the cut-off, the same counts, slower)
    }
    *distance = best;
    return best <= most;
}

// One word of a query: found as fuzzy_match finds it, or with a typo or two, then scoring
// TYPO_COST less for each, and among those, better in the file name and in a short path.
static bool word_found(Str word, Str cand, i32 *score) {
    if (fuzzy_match(word, cand, score, NULL)) return true;
    if (word.len < FUZZY_TYPO_MIN || word.len > TYPO_WORD_MAX) return false;
    u32 most = word.len >= FUZZY_TYPO_TWO ? 2 : 1, distance;
    usize end;
    if (!typo_distance(word, cand, most, &distance, &end)) return false;
    // In the file name: no '/' from the stretch's last byte on.
    bool in_name = !memchr(cand.ptr + end - 1, '/', cand.len - end + 1);
    *score = -(i32)distance * TYPO_COST + (in_name ? BONUS_BASENAME : 0) -
             (i32)(cand.len / LENGTH_DIVISOR);
    return true;
}

bool fuzzy_find(Str query, Str candidate, i32 *score) {
    i32 total = 0;
    usize i = 0;
    for (;;) {
        while (i < query.len && query.ptr[i] == ' ') i++;
        if (i == query.len) break;
        usize start = i;
        while (i < query.len && query.ptr[i] != ' ') i++;
        i32 s;
        if (!word_found(str_sub(query, start, i), candidate, &s)) return false;
        total += s;
    }
    if (score) *score = total;
    return true;
}
