#include "predict/prompt.h"

#include "base/array.h"
#include "base/grapheme.h"
#include "base/utf8.h"
#include "text/diff.h"

#include <stdio.h>
#include <string.h>

static const char *const k_sweep_tokens[] = {"<|file_sep|>", "<|endoftext|>", "<|im_start|>",
                                             "<|im_end|>"};
static const char *const k_zeta_tokens[] = {"<[fim-suffix]>", "<[fim-prefix]>", "<[fim-middle]>",
                                            "<|marker_",      "<|user_cursor|>", "<filename>",
                                            "<[begin"};
#define ZETA_CURSOR "<|user_cursor|>"

bool predict_format_parse(Str name, PredictFormat *out) {
    if (str_eq(name, S("sweep"))) {
        *out = PREDICT_SWEEP;
        return true;
    }
    if (str_eq(name, S("zeta2_1"))) {
        *out = PREDICT_ZETA2_1;
        return true;
    }
    return false;
}

const char *predict_format_name(PredictFormat f) {
    return f == PREDICT_SWEEP ? "sweep" : "zeta2_1";
}

const char *predict_verdict_name(PredictVerdict v) {
    static const char *const names[] = {"ok",           "cut short",     "not UTF-8",
                                        "special token", "bad format",    "no change",
                                        "only blanks",   "undoes typing", "too many lines"};
    return (usize)v < ARRAY_LEN(names) ? names[v] : "?";
}

static bool has_token(PredictFormat f, Str s) {
    const char *const *tokens = f == PREDICT_SWEEP ? k_sweep_tokens : k_zeta_tokens;
    usize count = f == PREDICT_SWEEP ? ARRAY_LEN(k_sweep_tokens) : ARRAY_LEN(k_zeta_tokens);
    if (str_find_char(s, '<') == STR_NPOS) return false;
    for (usize i = 0; i < count; i++)
        if (str_find(s, str_from_cstr(tokens[i])) != STR_NPOS) return true;
    return false;
}

bool predict_window(const Rope *text, u32 cursor, PredictWindow *out) {
    u32 lines = rope_line_count(text);
    u32 row = rope_offset_to_point(text, MIN(cursor, rope_len(text))).row;
    u32 first = row > PREDICT_WINDOW_ROWS ? row - PREDICT_WINDOW_ROWS : 0;
    u32 last = MIN(row + PREDICT_WINDOW_ROWS, lines - 1);
    for (;;) {
        u32 start = rope_line_start(text, first), end = rope_line_end(text, last);
        if (end - start <= PREDICT_WINDOW_BYTES) {
            *out = (PredictWindow){start, end, first, last - first + 1};
            return true;
        }
        if (last > row && last - row >= row - first)
            last--;
        else if (first < row)
            first++;
        else
            return false;
    }
}

u32 predict_excerpt_start(u32 cursor_row) {
    u32 half = PREDICT_EXCERPT_ROWS / 2;
    return (cursor_row > half ? cursor_row - half : 0) / PREDICT_EXCERPT_STEP *
           PREDICT_EXCERPT_STEP;
}

// --- writing the prompt -------------------------------------------------------------------

static void put(ByteBuf *b, Str s) {
    if (s.len) array_append(b, (const u8 *)s.ptr, s.len);
}

static void puts_(ByteBuf *b, const char *s) {
    array_append(b, (const u8 *)s, strlen(s));
}

// Lines as diff_lines counts them: a last line without a line end is a line, an empty text
// has none.
typedef Array(Str) Lines;

static void split_lines(Str s, Lines *out) {
    for (usize at = 0; at < s.len;) {
        usize eol = at;
        while (eol < s.len && s.ptr[eol] != '\n') eol++;
        array_push(out, str_sub(s, at, eol));
        at = eol + 1;
    }
}

// Cuts a text after its last whole line within `room` bytes.
static Str head_lines(Str s, usize room) {
    if (s.len <= room) return s;
    usize cut = room;
    while (cut > 0 && s.ptr[cut - 1] != '\n') cut--;
    return str_sub(s, 0, cut ? cut - 1 : 0);
}

// The same from the other end: whole lines at the end of a text.
static Str tail_lines(Str s, usize room) {
    if (s.len <= room) return s;
    usize cut = s.len - room;
    while (cut < s.len && s.ptr[cut - 1] != '\n') cut++;
    return str_sub(s, cut, s.len);
}

static usize sweep_edit_size(const HistoryEdit *e) {
    return e->path.len + e->before.len + e->after.len + 48;
}

static bool sweep_prompt(Arena *arena, const PredictInput *in, PredictPrompt *out) {
    usize budget = (usize)in->max_tokens * 3;
    usize fixed = in->window.len + in->original.len + 4 * in->path.len + 96;
    if (fixed > budget) return false;
    usize room = budget - fixed;
    // The newest edits first; what is left goes to the excerpt.
    u32 first_edit = in->edit_count;
    while (first_edit > 0) {
        const HistoryEdit *e = &in->edits[first_edit - 1];
        usize size = sweep_edit_size(e);
        if (size > room) break;
        room -= size;
        first_edit--;
    }
    Str excerpt = head_lines(in->excerpt, room);
    ByteBuf b = {0};
    if (excerpt.len) {
        puts_(&b, "<|file_sep|>");
        put(&b, in->path);
        puts_(&b, "\n");
        put(&b, excerpt);
        puts_(&b, "\n");
    }
    for (u32 i = first_edit; i < in->edit_count; i++) {
        const HistoryEdit *e = &in->edits[i];
        if (has_token(PREDICT_SWEEP, e->before) || has_token(PREDICT_SWEEP, e->after) ||
            has_token(PREDICT_SWEEP, e->path))
            continue;
        puts_(&b, "<|file_sep|>");
        put(&b, e->path);
        puts_(&b, ".diff\noriginal:\n");
        put(&b, e->before);
        puts_(&b, "\nupdated:\n");
        put(&b, e->after);
        puts_(&b, "\n");
    }
    puts_(&b, "<|file_sep|>original/");
    put(&b, in->path);
    puts_(&b, "\n");
    put(&b, in->original);
    puts_(&b, "\n<|file_sep|>current/");
    put(&b, in->path);
    puts_(&b, "\n");
    put(&b, in->window);
    puts_(&b, "\n<|file_sep|>updated/");
    put(&b, in->path);
    puts_(&b, "\n");
    out->text = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    out->stops[0] = "<|file_sep|>";
    out->stops[1] = "<|endoftext|>";
    out->stops[2] = "</s>";
    out->stop_count = 3;
    return true;
}

// An edit as a unified diff with its lines of context.
static void zeta_edit(ByteBuf *b, const HistoryEdit *e) {
    Lines old = {0}, new = {0};
    DiffHunks hunks = {0};
    split_lines(e->before, &old);
    split_lines(e->after, &new);
    diff_lines(e->before, e->after, &hunks);
    char head[96];
    puts_(b, "--- a/");
    put(b, e->path);
    puts_(b, "\n+++ b/");
    put(b, e->path);
    snprintf(head, sizeof head, "\n@@ -%u,%zu +%u,%zu @@\n", e->row + 1, old.len, e->row + 1,
             new.len);
    puts_(b, head);
    u32 at = 0; // in the old lines
    for (usize i = 0; i <= hunks.len; i++) {
        u32 until = i < hunks.len ? hunks.items[i].old_start : (u32)old.len;
        for (; at < until && at < old.len; at++) {
            puts_(b, " ");
            put(b, old.items[at]);
            puts_(b, "\n");
        }
        if (i == hunks.len) break;
        const DiffHunk *h = &hunks.items[i];
        for (u32 k = 0; k < h->old_count && h->old_start + k < old.len; k++) {
            puts_(b, "-");
            put(b, old.items[h->old_start + k]);
            puts_(b, "\n");
        }
        for (u32 k = 0; k < h->new_count && h->new_start + k < new.len; k++) {
            puts_(b, "+");
            put(b, new.items[h->new_start + k]);
            puts_(b, "\n");
        }
        at = h->old_start + h->old_count;
    }
    array_free(&old);
    array_free(&new);
    array_free(&hunks);
}

static bool zeta_prompt(Arena *arena, const PredictInput *in, PredictPrompt *out) {
    usize budget = (usize)in->max_tokens * 3;
    // Where the markers stand: the start, every few lines, the end.
    out->marker_count = 0;
    out->markers[out->marker_count++] = 0;
    u32 row = 0, rows = 1;
    for (usize i = 0; i < in->window.len; i++) rows += in->window.ptr[i] == '\n';
    for (usize i = 0; i < in->window.len; i++) {
        if (in->window.ptr[i] != '\n') continue;
        row++;
        if (row % PREDICT_MARK_ROWS == 0 && rows - row >= PREDICT_MARK_ROWS / 2 &&
            out->marker_count < PREDICT_MAX_MARKERS - 1)
            out->markers[out->marker_count++] = (u32)i + 1;
    }
    out->markers[out->marker_count++] = (u32)in->window.len;

    usize fixed = in->window.len + in->path.len + 32 * out->marker_count + 96;
    if (fixed > budget) return false;
    usize room = budget - fixed;
    ByteBuf edits = {0};
    u32 first_edit = in->edit_count;
    while (first_edit > 0) {
        const HistoryEdit *e = &in->edits[first_edit - 1];
        usize size = 2 * e->path.len + e->before.len + e->after.len + 64;
        if (size > room) break;
        room -= size;
        first_edit--;
    }
    for (u32 i = first_edit; i < in->edit_count; i++) {
        const HistoryEdit *e = &in->edits[i];
        if (has_token(PREDICT_ZETA2_1, e->before) || has_token(PREDICT_ZETA2_1, e->after) ||
            has_token(PREDICT_ZETA2_1, e->path))
            continue;
        zeta_edit(&edits, e);
    }
    // What is above the cursor matters more than what is below.
    Str after = head_lines(in->after, MIN(room / 4, in->after.len));
    Str before = tail_lines(in->before, room - after.len);

    ByteBuf b = {0};
    puts_(&b, "<[fim-suffix]>\n");
    put(&b, after);
    if (after.len && after.ptr[after.len - 1] != '\n') puts_(&b, "\n");
    puts_(&b, "<[fim-prefix]>");
    if (edits.len) {
        puts_(&b, "<filename>edit_history\n");
        array_append(&b, edits.items, edits.len);
        puts_(&b, "\n");
    }
    puts_(&b, "<filename>");
    put(&b, in->path);
    puts_(&b, "\n");
    put(&b, before);
    if (before.len && before.ptr[before.len - 1] != '\n') puts_(&b, "\n");
    u32 cursor = MIN(in->cursor, (u32)in->window.len);
    for (u32 m = 0; m + 1 < out->marker_count; m++) {
        char mark[32];
        snprintf(mark, sizeof mark, "<|marker_%u|>", m + 1);
        puts_(&b, mark);
        u32 from = out->markers[m], to = out->markers[m + 1];
        // The cursor is in one part only: at a marker, in the part that starts there.
        if (cursor >= from && (cursor < to || m + 2 == out->marker_count)) {
            put(&b, str_sub(in->window, from, cursor));
            puts_(&b, ZETA_CURSOR);
            put(&b, str_sub(in->window, cursor, to));
        } else {
            put(&b, str_sub(in->window, from, to));
        }
    }
    char mark[32];
    snprintf(mark, sizeof mark, "<|marker_%u|>", out->marker_count);
    puts_(&b, mark);
    puts_(&b, "\n<[fim-middle]>");
    out->text = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    array_free(&edits);
    out->stops[0] = "<[fim-";
    out->stops[1] = "<|endoftext|>";
    out->stops[2] = "<filename>";
    out->stop_count = 3;
    return true;
}

bool predict_prompt(Arena *arena, const PredictInput *in, PredictPrompt *out) {
    *out = (PredictPrompt){0};
    if (has_token(in->format, in->window) || has_token(in->format, in->original) ||
        has_token(in->format, in->excerpt) || has_token(in->format, in->before) ||
        has_token(in->format, in->after) || has_token(in->format, in->path) ||
        str_find_char(in->path, '\n') != STR_NPOS)
        return false;
    return in->format == PREDICT_SWEEP ? sweep_prompt(arena, in, out) : zeta_prompt(arena, in, out);
}

// --- reading the answer -------------------------------------------------------------------

// The largest grapheme boundary of s that is not after `at`.
static usize boundary_floor(Str s, usize at) {
    usize b = 0;
    for (usize next; b < at && (next = grapheme_next(s, b)) <= at; b = next) {
        if (next == b) break;
    }
    return b;
}

// The smallest one that is not before `at`.
static usize boundary_ceil(Str s, usize at) {
    usize b = 0;
    while (b < at && b < s.len) {
        usize next = grapheme_next(s, b);
        if (next == b) break;
        b = next;
    }
    return MIN(b, s.len);
}

void predict_diff(Arena *arena, Str old_text, Str new_text, Replacement **out, u32 *count) {
    // With a line end added to both, every line has one, and a change is a range of bytes.
    Str o = str_concat(arena, old_text, S("\n")), n = str_concat(arena, new_text, S("\n"));
    DiffHunks hunks = {0};
    diff_lines(o, n, &hunks);
    Array(u32) oo = {0}, no = {0};
    array_push(&oo, 0);
    for (usize i = 0; i < o.len; i++)
        if (o.ptr[i] == '\n') array_push(&oo, (u32)i + 1);
    array_push(&no, 0);
    for (usize i = 0; i < n.len; i++)
        if (n.ptr[i] == '\n') array_push(&no, (u32)i + 1);
    // Lines changed into as many lines are changed one by one: a rename on two lines that
    // follow each other is two small changes, not one that spans both.
    typedef struct Part {
        u32 old_start, old_count, new_start, new_count;
    } Part;
    Array(Part) parts = {0};
    for (usize i = 0; i < hunks.len; i++) {
        const DiffHunk *h = &hunks.items[i];
        if (h->old_start + h->old_count >= oo.len || h->new_start + h->new_count >= no.len)
            continue;
        if (h->old_count == h->new_count && h->old_count > 1) {
            for (u32 k = 0; k < h->old_count; k++)
                array_push(&parts, ((Part){h->old_start + k, 1, h->new_start + k, 1}));
        } else {
            array_push(&parts, ((Part){h->old_start, h->old_count, h->new_start, h->new_count}));
        }
    }
    Replacement *edits = arena_alloc_n(arena, Replacement, parts.len + 1);
    u32 made = 0;
    for (usize i = 0; i < parts.len; i++) {
        const Part *h = &parts.items[i];
        u32 s = oo.items[h->old_start], e = oo.items[h->old_start + h->old_count];
        Str a = str_sub(o, s, e);
        Str b = str_sub(n, no.items[h->new_start], no.items[h->new_start + h->new_count]);
        // What the two sides share at their ends is not part of the change.
        usize p = 0;
        while (p < a.len && p < b.len && a.ptr[p] == b.ptr[p]) p++;
        p = boundary_floor(a, p);
        p = boundary_floor(b, p);
        p = boundary_floor(a, p);
        usize q = 0;
        while (q < a.len - p && q < b.len - p && a.ptr[a.len - 1 - q] == b.ptr[b.len - 1 - q]) q++;
        q = a.len - boundary_ceil(a, a.len - q);
        q = MIN(q, b.len - boundary_ceil(b, b.len - q));
        q = MIN(q, a.len - boundary_ceil(a, a.len - q));
        s += (u32)p;
        e -= (u32)q;
        Str text = str_sub(b, p, b.len - q);
        // The added line end is not there to change: say the same thing one byte earlier.
        u32 real = (u32)old_text.len;
        if (e > real) {
            if (text.len && text.ptr[text.len - 1] == '\n' && s < e) {
                e--;
                text.len--;
            } else if (s > 0) {
                if (text.len) text = str_concat(arena, S("\n"), str_sub(text, 0, text.len - 1));
                s--;
                e--;
            } else {
                e = real;
                if (text.len && text.ptr[text.len - 1] == '\n') text.len--;
            }
        }
        if (s == e && text.len == 0) continue;
        edits[made++] = (Replacement){s, e, str_dup(arena, text)};
    }
    array_free(&oo);
    array_free(&no);
    array_free(&hunks);
    array_free(&parts);
    *out = edits;
    *count = made;
}

static Str rstrip(Str s) {
    while (s.len && (s.ptr[s.len - 1] == ' ' || s.ptr[s.len - 1] == '\t' ||
                     s.ptr[s.len - 1] == '\r'))
        s.len--;
    return s;
}

static bool only_blanks_differ(Str a, Str b) {
    Lines la = {0}, lb = {0};
    split_lines(a, &la);
    split_lines(b, &lb);
    // Empty lines at the end are blanks too.
    while (la.len && rstrip(la.items[la.len - 1]).len == 0) la.len--;
    while (lb.len && rstrip(lb.items[lb.len - 1]).len == 0) lb.len--;
    bool same = la.len == lb.len;
    for (usize i = 0; same && i < la.len; i++) same = str_eq(rstrip(la.items[i]), rstrip(lb.items[i]));
    array_free(&la);
    array_free(&lb);
    return same;
}

// "<|marker_N|>" at s[at]: the number and where it ends, or 0.
static u32 marker_at(Str s, usize at, usize *end) {
    Str head = S("<|marker_");
    if (at + head.len >= s.len || memcmp(s.ptr + at, head.ptr, head.len) != 0) return 0;
    usize i = at + head.len;
    u32 n = 0;
    while (i < s.len && s.ptr[i] >= '0' && s.ptr[i] <= '9' && n < 1000) n = n * 10 + (u32)(s.ptr[i++] - '0');
    if (i + 1 >= s.len || s.ptr[i] != '|' || s.ptr[i + 1] != '>') return 0;
    *end = i + 2;
    return n;
}

PredictVerdict predict_parse(Arena *arena, const PredictInput *in, const PredictPrompt *prompt,
                             Str answer, bool cut_short, PredictResult *out) {
    *out = (PredictResult){.cursor = PREDICT_NO_CURSOR};
    if (cut_short) return PREDICT_CUT;
    if (!utf8_valid(answer)) return PREDICT_UTF8;
    for (usize i = 0; i < answer.len; i++)
        if (answer.ptr[i] == 0) return PREDICT_UTF8;
    Str window;
    if (in->format == PREDICT_SWEEP) {
        if (answer.len && answer.ptr[answer.len - 1] == '\n') answer.len--;
        if (has_token(PREDICT_SWEEP, answer)) return PREDICT_TOKEN;
        window = answer;
    } else {
        while (answer.len && (answer.ptr[answer.len - 1] == '\n' ||
                              answer.ptr[answer.len - 1] == ' '))
            answer.len--;
        usize from, to = 0;
        u32 first = marker_at(answer, 0, &from), last = 0;
        usize tail = answer.len;
        while (tail > from && answer.ptr[tail - 1] != '<') tail--;
        if (first && tail > from) last = marker_at(answer, tail - 1, &to);
        if (!first || !last || to != answer.len || first >= last || last > prompt->marker_count)
            return PREDICT_FORMAT;
        Str body = str_sub(answer, from, tail - 1);
        usize cur = str_find(body, S(ZETA_CURSOR));
        if (cur != STR_NPOS)
            body = str_concat(arena, str_sub(body, 0, cur),
                              str_sub(body, cur + strlen(ZETA_CURSOR), body.len));
        if (has_token(PREDICT_ZETA2_1, body)) return PREDICT_TOKEN;
        u32 a = prompt->markers[first - 1], b = prompt->markers[last - 1];
        if (cur != STR_NPOS) out->cursor = a + (u32)cur;
        window = str_concat(arena, str_concat(arena, str_sub(in->window, 0, a), body),
                            str_sub(in->window, b, in->window.len));
    }
    out->window = str_dup(arena, window);
    predict_diff(arena, in->window, out->window, &out->edits, &out->count);
    if (out->count == 0) return PREDICT_SAME;
    if (only_blanks_differ(in->window, out->window)) return PREDICT_BLANKS;
    if (str_eq(out->window, in->original) && !str_eq(in->original, in->window)) return PREDICT_UNDO;
    usize old_rows = 0, new_rows = 0;
    for (usize i = 0; i < in->window.len; i++) old_rows += in->window.ptr[i] == '\n';
    for (usize i = 0; i < out->window.len; i++) new_rows += out->window.ptr[i] == '\n';
    if (new_rows > old_rows + PREDICT_MAX_ADDED_ROWS) return PREDICT_LONG;
    return PREDICT_OK;
}
