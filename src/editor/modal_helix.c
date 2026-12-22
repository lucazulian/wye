// Helix's grammar: a motion selects, then a command acts on the selections. Every selection is
// one of the editor's; an empty one stands for the character under its cursor.
#include "editor/modal_internal.h"

#include "base/utf8.h"
#include "text/search.h"

#include <string.h>

#define SEARCH_FORWARD MODAL_CTRL('^')
#define SEARCH_BACKWARD MODAL_CTRL('_')
#define MAX_SELS 256

typedef struct Sels {
    SelRange r[MAX_SELS];
    u32 n, primary;
} Sels;

static void sels_get(Modal *m, Sels *s) {
    s->n = modal_sels(m, s->r, MAX_SELS, &s->primary);
}

static void sels_put(Modal *m, const Sels *s) {
    if (s->n) editor_set_selections(m->ed, s->r, s->n, MIN(s->primary, s->n - 1));
}

// The character a selection's cursor is on.
static u32 cursor_of(ModalText *t, SelRange r) {
    if (r.start == r.end) return r.start;
    return r.reversed ? r.start : mt_prev(t, r.end);
}

static u32 char_end(ModalText *t, u32 at) {
    return at < t->len ? mt_next(t, at) : at;
}

// What a command acts on: the selection, or the character under an empty one.
static ModalRange acted(ModalText *t, SelRange r) {
    if (r.start == r.end) return (ModalRange){r.start, char_end(t, r.start), false};
    return (ModalRange){r.start, r.end, false};
}

// From the tail's character to `ch`, both included: what a motion makes in select mode.
static SelRange extend_to(ModalText *t, SelRange r, u32 ch) {
    u32 tail = r.start == r.end ? r.start : r.reversed ? mt_prev(t, r.end) : r.start;
    if (ch >= tail) return (SelRange){tail, char_end(t, ch), false};
    return (SelRange){ch, char_end(t, tail), true};
}

// A cursor alone on a character, as h j k l leave it.
static SelRange cursor_at(u32 at) {
    return (SelRange){at, at, false};
}

// --- motions ----------------------------------------------------------------------------

static bool is_space_kind(CharKind k) {
    return k == KIND_BLANK || k == KIND_EOL;
}

static bool boundary_after(ModalText *t, u32 at, bool big) {
    u32 next = mt_next(t, at);
    return next < t->len && mt_kind(t, at, big) != mt_kind(t, next, big);
}

// The end of the word that starts at or after `from`, blanks before it included.
static u32 word_end_from(ModalText *t, u32 from, bool big) {
    u32 p = from;
    while (p < t->len && is_space_kind(mt_kind(t, p, big))) p = mt_next(t, p);
    if (p >= t->len) return t->len;
    CharKind k = mt_kind(t, p, big);
    while (mt_next(t, p) < t->len && mt_kind(t, mt_next(t, p), big) == k) p = mt_next(t, p);
    return mt_next(t, p);
}

// w e b W E B, once.
static SelRange word_motion(ModalText *t, SelRange r, u32 key, bool extend) {
    bool big = key == 'W' || key == 'E' || key == 'B';
    u32 cur = cursor_of(t, r);
    if (key == 'b' || key == 'B') {
        u32 anchor_end = char_end(t, cur);
        if (cur > 0 && mt_kind(t, mt_prev(t, cur), big) != mt_kind(t, cur, big)) anchor_end = cur;
        u32 head = mt_word_back(t, cur, big);
        if (extend) return extend_to(t, r, head);
        if (head >= anchor_end) return cursor_at(head);
        return (SelRange){head, anchor_end, true};
    }
    u32 start = boundary_after(t, cur, big) ? mt_next(t, cur) : cur;
    u32 end =
        key == 'w' || key == 'W' ? mt_word_forward(t, start, big) : word_end_from(t, start, big);
    if (end <= start) end = char_end(t, start);
    if (extend) return extend_to(t, r, end > 0 ? mt_prev(t, end) : 0);
    return (SelRange){start, end, false};
}

static u32 goal_for(Modal *m, ModalText *t, u32 i, u32 cur) {
    if (m->goals_valid && i < m->goals.len) return m->goals.items[i];
    return mt_column(t, cur);
}

static void keep_goal(Modal *m, u32 i, u32 column) {
    while (m->goals.len <= i) array_push(&m->goals, 0);
    m->goals.items[i] = column;
    m->keep_column = true;
}

static u32 rows_of_view(Modal *m) {
    return m->view_last == UINT32_MAX ? 20 : MAX(m->view_last - m->view_first + 1, 1);
}

// A motion that puts the cursor somewhere: h j k l, gh gl gg, f t... `to` for each selection.
typedef bool (*TargetFn)(Modal *m, ModalText *t, u32 i, SelRange r, u32 count, u32 arg, u32 *to);

static void move_all(Modal *m, TargetFn fn, u32 count, u32 arg, bool extend, bool jump) {
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    if (jump) modal_set_jump(m);
    for (u32 i = 0; i < s.n; i++) {
        u32 to;
        if (!fn(m, &t, i, s.r[i], count, arg, &to)) continue;
        to = MIN(to, t.len);
        s.r[i] = extend ? extend_to(&t, s.r[i], to) : cursor_at(to);
    }
    sels_put(m, &s);
}

static bool target_char(Modal *m, ModalText *t, u32 i, SelRange r, u32 count, u32 arg, u32 *to) {
    (void)m;
    (void)i;
    u32 cur = cursor_of(t, r), row = mt_row(t, cur);
    *to = cur;
    for (u32 k = 0; k < count; k++) {
        if (arg == 'h') {
            if (*to <= mt_line_start(t, row)) break;
            *to = mt_prev(t, *to);
        } else {
            if (*to >= mt_line_end(t, row)) break;
            *to = mt_next(t, *to);
        }
    }
    return true;
}

static bool target_line(Modal *m, ModalText *t, u32 i, SelRange r, u32 count, u32 arg, u32 *to) {
    u32 cur = cursor_of(t, r), row = mt_row(t, cur);
    i64 delta = arg == 'j' ? (i64)count : arg == 'k' ? -(i64)count : 0;
    u32 half = MAX(rows_of_view(m) / 2, 1), page = MAX(rows_of_view(m), 3) - 2;
    if (arg == MODAL_CTRL('d')) delta = half;
    if (arg == MODAL_CTRL('u')) delta = -(i64)half;
    if (arg == MODAL_CTRL('f')) delta = page;
    if (arg == MODAL_CTRL('b')) delta = -(i64)page;
    i64 target = CLAMP((i64)row + delta, 0, (i64)mt_rows(t) - 1);
    u32 goal = goal_for(m, t, i, cur);
    keep_goal(m, i, goal);
    *to = mt_at_column(t, (u32)target, goal);
    return true;
}

static bool target_place(Modal *m, ModalText *t, u32 i, SelRange r, u32 count, u32 arg, u32 *to) {
    (void)i;
    u32 cur = cursor_of(t, r), row = mt_row(t, cur);
    u32 last_row = mt_rows(t) - 1;
    switch (arg) {
    case 'h':
    case MODAL_KEY_HOME:
        *to = mt_line_start(t, row);
        return true;
    case 'l':
    case MODAL_KEY_END:
        *to = mt_last_char(t, row);
        return true;
    case 's':
        *to = mt_first_nonblank(t, row);
        return true;
    case 'g':
        *to = mt_line_start(t, count ? MIN(count - 1, last_row) : 0);
        return true;
    case 'G':
        *to = mt_line_start(t, count ? MIN(count - 1, last_row) : last_row);
        return true;
    case 'e':
        *to = mt_line_start(t, last_row);
        return true;
    case 't':
    case 'c':
    case 'b': {
        u32 first = m->view_first, last = MIN(m->view_last, last_row);
        if (m->view_last == UINT32_MAX) first = last = row;
        u32 target = arg == 't' ? first : arg == 'b' ? last : first + (last - first) / 2;
        *to = mt_first_nonblank(t, target);
        return true;
    }
    case 'm':
        return mt_match_bracket(t, cur, to);
    default:
        return false;
    }
}

static bool target_find(Modal *m, ModalText *t, u32 i, SelRange r, u32 count, u32 arg, u32 *to) {
    (void)i;
    u32 kind = m->sh->find_kind, ch = m->sh->find_char;
    if (arg == ',' || arg == MODAL_ALT('.')) {
        static const char from_k[] = "fFtT", to_k[] = "FfTt";
        const char *at = kind ? strchr(from_k, (int)kind) : NULL;
        if (!at) return false;
        kind = (u32)to_k[at - from_k];
    }
    if (!kind) return false;
    bool forward = kind == 'f' || kind == 't', till = kind == 't' || kind == 'T';
    bool fold = m->sh->options.smartcase_find && !(ch >= 'A' && ch <= 'Z');
    return mt_find_char(t, cursor_of(t, r), ch, forward, till, count, fold, to);
}

// f t F T select from the cursor to the character, both included.
static void find_select(Modal *m, u32 kind, u32 ch, u32 count, bool extend) {
    m->sh->find_kind = kind;
    m->sh->find_char = ch;
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    for (u32 i = 0; i < s.n; i++) {
        u32 to;
        if (!target_find(m, &t, i, s.r[i], count, 0, &to)) continue;
        u32 cur = cursor_of(&t, s.r[i]);
        if (extend)
            s.r[i] = extend_to(&t, s.r[i], to);
        else if (to >= cur)
            s.r[i] = (SelRange){cur, char_end(&t, to), false};
        else
            s.r[i] = (SelRange){to, char_end(&t, cur), true};
    }
    sels_put(m, &s);
}

static void word_all(Modal *m, u32 key, u32 count, bool extend) {
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    for (u32 i = 0; i < s.n; i++) {
        SelRange r = s.r[i];
        for (u32 k = 0; k < count; k++) {
            SelRange next = word_motion(&t, r, key, extend);
            if (extend && k > 0) next = word_motion(&t, r, key, true);
            r = next;
        }
        s.r[i] = r;
    }
    sels_put(m, &s);
}

// x: the lines of each selection, or the next line too when they are whole lines already.
static void select_lines(Modal *m, u32 count, u32 how) {
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    for (u32 i = 0; i < s.n; i++) {
        SelRange r = s.r[i];
        u32 first = mt_row(&t, r.start);
        u32 last = mt_row(&t, r.end > r.start ? mt_prev(&t, r.end) : r.end);
        bool whole = r.end > r.start && r.start == mt_line_start(&t, first) &&
                     r.end == mt_line_next(&t, last);
        if (how == MODAL_ALT('x')) {
            // Shrinks to the whole lines inside the selection.
            u32 a = r.start == mt_line_start(&t, first) ? first : first + 1;
            u32 b = r.end == mt_line_next(&t, last) ? last : (last > 0 ? last - 1 : 0);
            if (a <= b && r.end > r.start)
                s.r[i] = (SelRange){mt_line_start(&t, a), mt_line_next(&t, b), false};
            continue;
        }
        if (how == 'x' && whole)
            last = MIN(last + count, mt_rows(&t) - 1);
        else if (how == 'x')
            last = MIN(last + count - 1, mt_rows(&t) - 1);
        s.r[i] = (SelRange){mt_line_start(&t, first), mt_line_next(&t, last), false};
    }
    sels_put(m, &s);
}

// --- search and regular expressions on the selections ----------------------------------------

static void search_select(Modal *m, bool backward, u32 count, bool add) {
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    if (!s.n) return;
    SelRange p = s.r[s.primary];
    u32 from = backward ? p.start : (p.end > p.start ? mt_prev(&t, p.end) : p.end);
    u32 a, b;
    if (!modal_search_next(m, from, backward, count, &a, &b)) return;
    modal_set_jump(m);
    SelRange hit = {a, b, false};
    if (add && s.n < MAX_SELS) {
        s.r[s.n] = hit;
        s.primary = s.n++;
    } else {
        s.r[0] = hit;
        s.n = 1;
        s.primary = 0;
    }
    sels_put(m, &s);
}

// s S K Alt-K: a regular expression applied to the selections.
static void regex_selections(Modal *m, u32 kind, Str pattern) {
    if (!pattern.len) return;
    u32 flags = m->sh->options.literal_search ? 0 : FIND_REGEX;
    for (usize k = 0; k < pattern.len; k++)
        if (pattern.ptr[k] >= 'A' && pattern.ptr[k] <= 'Z') flags |= FIND_CASE;
    const char *error = NULL;
    Search *search = search_new(pattern, flags, &error);
    if (!search) {
        modal_message(m, "invalid pattern: %s", error ? error : "?");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    ModalText t;
    mt_init(&t, m->ed);
    Sels s, out = {0};
    sels_get(m, &s);
    SearchHits hits = {0};
    for (u32 i = 0; i < s.n; i++) {
        ModalRange r = acted(&t, s.r[i]);
        Str text = mt_read(&t, scratch.arena, r.start, r.end);
        array_clear(&hits);
        search_all(search, text, MAX_SELS, &hits);
        if (kind == 'K' || kind == MODAL_ALT('K')) {
            if ((hits.len > 0) == (kind == 'K') && out.n < MAX_SELS) {
                if (i == s.primary) out.primary = out.n;
                out.r[out.n++] = s.r[i];
            }
            continue;
        }
        if (kind == 's') {
            for (usize h = 0; h < hits.len && out.n < MAX_SELS; h++) {
                if (hits.items[h].end == hits.items[h].start) continue;
                out.r[out.n++] =
                    (SelRange){r.start + hits.items[h].start, r.start + hits.items[h].end, false};
            }
            continue;
        }
        // S: the pieces between the matches.
        u32 at = r.start;
        for (usize h = 0; h < hits.len && out.n < MAX_SELS; h++) {
            u32 a = r.start + hits.items[h].start, b = r.start + hits.items[h].end;
            if (a > at) out.r[out.n++] = (SelRange){at, a, false};
            at = MAX(b, at);
        }
        if (at < r.end && out.n < MAX_SELS) out.r[out.n++] = (SelRange){at, r.end, false};
    }
    array_free(&hits);
    search_free(search);
    scratch_end(scratch);
    if (!out.n) {
        modal_message(m, "no matches");
        return;
    }
    if (kind == 's' || kind == 'S') out.primary = out.n - 1;
    sels_put(m, &out);
}

// --- edits ------------------------------------------------------------------------------------

static u32 acted_all(Modal *m, ModalText *t, ModalRange *out) {
    Sels s;
    sels_get(m, &s);
    for (u32 i = 0; i < s.n; i++) out[i] = acted(t, s.r[i]);
    return s.n;
}

static void yank(Modal *m, u32 reg, bool message) {
    ArenaMark scratch = scratch_begin(NULL);
    ModalText t;
    mt_init(&t, m->ed);
    ModalRange r[MAX_SELS];
    u32 n = acted_all(m, &t, r);
    Str text = modal_join_ranges(m, scratch.arena, r, n);
    bool linewise = n == 1 && text.len && text.ptr[text.len - 1] == '\n' &&
                    r[0].start == mt_line_start(&t, mt_row(&t, r[0].start));
    modal_store(m, reg, text, linewise, true);
    if (n) modal_note_yank(m, r[0].start, r[n - 1].end);
    if (message) modal_message(m, "yanked %u selection%s", n, n == 1 ? "" : "s");
    scratch_end(scratch);
}

// d and c: the selections go, into a register unless `keep` is false (Alt-d, Alt-c).
static void delete_selections(Modal *m, u32 reg, bool to_register) {
    ModalText t;
    mt_init(&t, m->ed);
    ModalRange r[MAX_SELS];
    u32 n = acted_all(m, &t, r);
    if (to_register) {
        ArenaMark scratch = scratch_begin(NULL);
        Str text = modal_join_ranges(m, scratch.arena, r, n);
        bool linewise = n == 1 && text.len && text.ptr[text.len - 1] == '\n' &&
                        r[0].start == mt_line_start(&t, mt_row(&t, r[0].start));
        modal_store(m, reg, text, linewise, false);
        scratch_end(scratch);
    }
    Replacement reps[MAX_SELS];
    u32 cursors[MAX_SELS];
    i64 shift = 0;
    for (u32 i = 0; i < n; i++) {
        reps[i] = (Replacement){r[i].start, r[i].end, S("")};
        cursors[i] = (u32)((i64)r[i].start + shift);
        shift -= (i64)(r[i].end - r[i].start);
    }
    Sels s;
    sels_get(m, &s);
    modal_replace(m, reps, n);
    modal_set_cursors(m, cursors, n, s.primary);
    m->repeatable = true;
}

// p P: the register's text after (before) each selection, then selected.
static void paste(Modal *m, u32 reg, bool before, u32 count, bool replace) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool linewise;
    if (!modal_fetch(m, reg, scratch.arena, &text, &linewise)) {
        modal_message(m, "register %c is empty", reg ? (char)reg : '"');
        scratch_end(scratch);
        return;
    }
    if (!linewise) linewise = text.len && text.ptr[text.len - 1] == '\n';
    Str all = text;
    for (u32 i = 1; i < MAX(count, 1); i++) all = str_concat(scratch.arena, all, text);
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    Replacement reps[MAX_SELS];
    i64 shift = 0;
    Sels after = {.n = s.n, .primary = s.primary};
    for (u32 i = 0; i < s.n; i++) {
        ModalRange r = acted(&t, s.r[i]);
        u32 at;
        u32 end = r.end;
        Str piece = all;
        if (replace) {
            at = r.start;
        } else if (linewise) {
            u32 row = mt_row(&t, before ? r.start : (r.end > r.start ? r.end - 1 : r.end));
            at = before ? mt_line_start(&t, row) : mt_line_next(&t, row);
            if (!before && at == t.len && (t.len == 0 || mt_byte(&t, t.len - 1) != '\n')) {
                piece = str_concat(scratch.arena, S("\n"), str_sub(all, 0, all.len - 1));
            }
            end = at;
        } else {
            at = before ? r.start : r.end;
            end = at;
        }
        if (!replace) end = at;
        reps[i] = (Replacement){at, end, piece};
        u32 start = (u32)((i64)at + shift);
        u32 skip = piece.len && piece.ptr[0] == '\n' && all.len && all.ptr[0] != '\n' ? 1 : 0;
        after.r[i] = (SelRange){start + skip, start + (u32)piece.len, false};
        shift += (i64)piece.len - (i64)(end - at);
    }
    modal_replace(m, reps, s.n);
    sels_put(m, &after);
    m->repeatable = true;
    scratch_end(scratch);
}

static void replace_chars_with(Modal *m, u32 ch) {
    ArenaMark scratch = scratch_begin(NULL);
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    Replacement reps[MAX_SELS];
    u8 enc[4];
    u32 len = utf8_encode(ch == MODAL_KEY_ENTER ? '\n' : ch, enc);
    for (u32 i = 0; i < s.n; i++) {
        ModalRange r = acted(&t, s.r[i]);
        ByteBuf b = {0};
        for (u32 at = r.start; at < r.end; at = mt_next(&t, at)) {
            if (mt_byte(&t, at) == '\n')
                array_push(&b, (u8)'\n');
            else
                array_append(&b, enc, len);
        }
        reps[i] = (Replacement){r.start, r.end,
                                str_dup(scratch.arena, (Str){(const char *)b.items, b.len})};
        array_free(&b);
    }
    modal_replace(m, reps, s.n);
    sels_put(m, &s);
    m->repeatable = true;
    scratch_end(scratch);
}

static void rows_of(ModalText *t, SelRange r, u32 *first, u32 *last) {
    *first = mt_row(t, r.start);
    *last = mt_row(t, r.end > r.start ? mt_prev(t, r.end) : r.end);
}

static void indent(Modal *m, bool outdent, u32 count) {
    for (u32 k = 0; k < MAX(count, 1); k++) editor_indent_lines(m->ed, outdent);
    m->repeatable = true;
}

static void comment(Modal *m) {
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    if (!s.n) return;
    u32 first, last, unused;
    rows_of(&t, s.r[0], &first, &unused);
    rows_of(&t, s.r[s.n - 1], &unused, &last);
    modal_toggle_comment(m, first, last);
    m->repeatable = true;
}

// --- surround (match mode) -----------------------------------------------------------------

static void pair_of(u32 ch, u32 *open, u32 *close) {
    switch (ch) {
    case '(':
    case ')':
        *open = '(', *close = ')';
        return;
    case '[':
    case ']':
        *open = '[', *close = ']';
        return;
    case '{':
    case '}':
        *open = '{', *close = '}';
        return;
    case '<':
    case '>':
        *open = '<', *close = '>';
        return;
    default:
        *open = *close = ch;
    }
}

static void surround_add(Modal *m, u32 ch) {
    ArenaMark scratch = scratch_begin(NULL);
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    u32 open, close;
    pair_of(ch, &open, &close);
    u8 o[4], c[4];
    Str so = str_dup(scratch.arena, (Str){(const char *)o, utf8_encode(open, o)});
    Str sc = str_dup(scratch.arena, (Str){(const char *)c, utf8_encode(close, c)});
    Replacement reps[MAX_SELS * 2];
    Sels after = {.n = s.n, .primary = s.primary};
    i64 shift = 0;
    for (u32 i = 0; i < s.n; i++) {
        ModalRange r = acted(&t, s.r[i]);
        reps[2 * i] = (Replacement){r.start, r.start, so};
        reps[2 * i + 1] = (Replacement){r.end, r.end, sc};
        u32 start = (u32)((i64)r.start + shift);
        after.r[i] =
            (SelRange){start, start + (u32)so.len + (r.end - r.start) + (u32)sc.len, false};
        shift += (i64)(so.len + sc.len);
    }
    modal_replace(m, reps, s.n * 2);
    sels_put(m, &after);
    m->repeatable = true;
    scratch_end(scratch);
}

// md and mr: the pair around each cursor goes, or becomes another.
static void surround_change(Modal *m, u32 from, u32 to, bool remove) {
    ArenaMark scratch = scratch_begin(NULL);
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    u32 open, close, nopen, nclose;
    pair_of(from, &open, &close);
    pair_of(to, &nopen, &nclose);
    Replacement reps[MAX_SELS * 2];
    u32 n = 0;
    u8 o[4], c[4];
    Str so = remove ? S("") : str_dup(scratch.arena, (Str){(const char *)o, utf8_encode(nopen, o)});
    Str sc =
        remove ? S("") : str_dup(scratch.arena, (Str){(const char *)c, utf8_encode(nclose, c)});
    u32 last_end = 0;
    for (u32 i = 0; i < s.n; i++) {
        ModalRange r;
        if (!modal_text_object(m, cursor_of(&t, s.r[i]), open, false, 1, &r)) continue;
        if (r.end - r.start < 2 || r.start < last_end) continue;
        reps[n++] = (Replacement){r.start, mt_next(&t, r.start), so};
        reps[n++] = (Replacement){mt_prev(&t, r.end), r.end, sc};
        last_end = r.end;
    }
    if (!n) {
        modal_message(m, "no %c pair around the cursor", (char)open);
    } else {
        modal_replace(m, reps, n);
        m->repeatable = true;
    }
    scratch_end(scratch);
}

static void select_object(Modal *m, u32 ch, bool inner, u32 count) {
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    bool any = false;
    for (u32 i = 0; i < s.n; i++) {
        ModalRange r;
        if (!modal_text_object(m, cursor_of(&t, s.r[i]), ch, inner, count, &r)) continue;
        if (r.end <= r.start) continue;
        s.r[i] = (SelRange){r.start, r.end, false};
        any = true;
    }
    if (any) sels_put(m, &s);
}

// --- the keys -------------------------------------------------------------------------------

static void open_prompt(Modal *m, u32 kind, Str prefix) {
    m->before_command = m->mode;
    m->command_kind = kind;
    array_clear(&m->command);
    array_clear(&m->command_prefix);
    array_append(&m->command_prefix, (const u8 *)prefix.ptr, prefix.len);
    m->mode = MODAL_COMMAND;
}

static void enter_insert_at(Modal *m, u32 key) {
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    u32 cursors[MAX_SELS];
    for (u32 i = 0; i < s.n; i++) {
        SelRange r = s.r[i];
        u32 row_first = mt_row(&t, r.start);
        u32 row_last = mt_row(&t, r.end > r.start ? mt_prev(&t, r.end) : r.end);
        switch (key) {
        case 'i':
            cursors[i] = r.start;
            break;
        case 'a':
            cursors[i] = r.start == r.end ? char_end(&t, r.start) : r.end;
            break;
        case 'I':
            cursors[i] = mt_first_nonblank(&t, row_first);
            break;
        default: // A
            cursors[i] = mt_line_end(&t, row_last);
            break;
        }
    }
    modal_set_cursors(m, cursors, s.n, s.primary);
}

// Space: the pickers and the commands that act on the clipboard.
static bool space_command(Modal *m, u32 key, u32 count) {
    const char *action = NULL;
    switch (key) {
    case 'f':
    case 'F':
        action = "find-file";
        break;
    case 'b':
        action = "tab-switcher";
        break;
    case 's':
        action = "go-to-symbol";
        break;
    case 'S':
        action = "go-to-project-symbol";
        break;
    case 'd':
    case 'D':
        action = "problems";
        break;
    case 'a':
        action = "code-actions";
        break;
    case '/':
        action = "find-in-project";
        break;
    case 'k':
        action = "hover";
        break;
    case 'r':
        action = "rename";
        break;
    case 'h':
        action = "find-references";
        break;
    case 'e':
        action = "focus-file-tree";
        break;
    case '?':
        action = "command-palette";
        break;
    case 'c':
        comment(m);
        return true;
    case 'C':
        action = "toggle-block-comment";
        break;
    case 'y':
        yank(m, '+', true);
        return true;
    case 'Y': {
        Sels s;
        sels_get(m, &s);
        Sels one = {.n = 1, .primary = 0};
        one.r[0] = s.r[s.primary];
        sels_put(m, &one);
        yank(m, '+', true);
        sels_put(m, &s);
        return true;
    }
    case 'p':
    case 'P':
        paste(m, '+', key == 'P', count, false);
        return true;
    case 'R':
        paste(m, '+', false, 1, true);
        return true;
    default:
        return false;
    }
    modal_action(m, action);
    return true;
}

static bool window_command(Modal *m, u32 key) {
    const char *action = NULL;
    switch (key) {
    case 'v':
    case MODAL_CTRL('v'):
        action = "split-right";
        break;
    case 's':
    case MODAL_CTRL('s'):
        action = "split-down";
        break;
    case 'w':
    case MODAL_CTRL('w'):
    case 'h':
    case 'j':
    case 'k':
    case 'l':
        action = "focus-next-pane";
        break;
    case 'q':
    case MODAL_CTRL('q'):
        action = "close-tab";
        break;
    case 'o':
    case MODAL_CTRL('o'):
        action = "close-other-tabs";
        break;
    default:
        return false;
    }
    modal_action(m, action);
    return true;
}

static ModalParse goto_command(Modal *m, u32 key, u32 count, bool extend) {
    const char *action = NULL;
    switch (key) {
    case 'g':
    case 'e':
    case 'h':
    case 'l':
    case 's':
    case 't':
    case 'c':
    case 'b':
        move_all(m, target_place, count, key, extend, key == 'g' || key == 'e');
        return PARSE_DONE;
    case 'd':
        action = "go-to-definition";
        break;
    case 'y':
        action = "go-to-type-definition";
        break;
    case 'i':
        action = "go-to-implementation";
        break;
    case 'r':
        action = "find-references";
        break;
    case 'a':
        action = "go-back";
        break;
    case 'n':
        action = "next-tab";
        break;
    case 'p':
        action = "previous-tab";
        break;
    case '.':
        if (m->last_edit_set) {
            u32 at = buf_anchor_offset(editor_buffer(m->ed), m->last_edit);
            modal_set_cursors(m, &at, 1, 0);
        }
        return PARSE_DONE;
    default:
        return PARSE_BAD;
    }
    modal_action(m, action);
    return PARSE_DONE;
}

static ModalParse match_command(Modal *m, const u32 *k, u32 n, u32 i, u32 count, bool extend) {
    if (i >= n) return PARSE_WAIT;
    u32 key = k[i];
    switch (key) {
    case 'm':
        if (i + 1 != n) return PARSE_BAD;
        move_all(m, target_place, count, 'm', extend, true);
        return PARSE_DONE;
    case 's':
    case 'd':
    case 'i':
    case 'a':
        if (i + 1 >= n) return PARSE_WAIT;
        if (i + 2 != n || k[i + 1] == MODAL_KEY_ESCAPE) return PARSE_BAD;
        if (key == 's') surround_add(m, k[i + 1]);
        if (key == 'd') surround_change(m, k[i + 1], 0, true);
        if (key == 'i' || key == 'a') select_object(m, k[i + 1], key == 'i', count);
        return PARSE_DONE;
    case 'r':
        if (i + 2 >= n) return PARSE_WAIT;
        if (i + 3 != n || k[i + 2] == MODAL_KEY_ESCAPE) return PARSE_BAD;
        surround_change(m, k[i + 1], k[i + 2], false);
        return PARSE_DONE;
    default:
        return PARSE_BAD;
    }
}

static void macro_key(Modal *m, u32 reg, bool record) {
    if (!reg) reg = '@';
    if (record) {
        if (m->recording) {
            // The Q that stopped it is the last key recorded.
            if (m->macro.len) m->macro.len--;
            modal_set_register(m->sh, m->recording,
                               (Str){(const char *)m->macro.items, m->macro.len}, false);
            m->recording = 0;
            array_clear(&m->macro);
            return;
        }
        m->recording = reg;
        array_clear(&m->macro);
        modal_message(m, "recording @%c", (char)reg);
        return;
    }
    Str keys;
    bool lw;
    if (!modal_register(m->sh, reg, &keys, &lw)) {
        modal_message(m, "register %c is empty", (char)reg);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    modal_replay(m, str_dup(scratch.arena, keys));
    scratch_end(scratch);
}

static void rotate(Modal *m, bool forward) {
    Sels s;
    sels_get(m, &s);
    if (s.n < 2) return;
    s.primary = forward ? (s.primary + 1) % s.n : (s.primary + s.n - 1) % s.n;
    sels_put(m, &s);
}

// C and Alt-C: a selection with the same columns on the line below (above) the primary.
static void copy_selection(Modal *m, bool below, u32 count) {
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    for (u32 c = 0; c < MAX(count, 1) && s.n < MAX_SELS; c++) {
        SelRange p = s.r[s.primary];
        u32 cur = cursor_of(&t, p);
        u32 c1 = mt_column(&t, p.start),
            c2 = mt_column(&t, cursor_of(&t, (SelRange){p.start, p.end, false}));
        i64 row = (i64)mt_row(&t, cur) + (below ? 1 : -1);
        if (row < 0 || row >= (i64)mt_rows(&t)) break;
        u32 a = mt_at_column(&t, (u32)row, c1);
        u32 b = p.end > p.start ? char_end(&t, mt_at_column(&t, (u32)row, c2)) : a;
        s.r[s.n] = (SelRange){a, MIN(b, mt_line_next(&t, (u32)row)), p.reversed};
        s.primary = s.n++;
    }
    sels_put(m, &s);
}

static void trim_selections(Modal *m) {
    ModalText t;
    mt_init(&t, m->ed);
    Sels s;
    sels_get(m, &s);
    for (u32 i = 0; i < s.n; i++) {
        u32 a = s.r[i].start, b = s.r[i].end;
        while (a < b && is_space_kind(mt_kind(&t, a, false))) a++;
        while (b > a && is_space_kind(mt_kind(&t, b - 1, false))) b--;
        s.r[i] = (SelRange){a, b, s.r[i].reversed};
    }
    sels_put(m, &s);
}

static void split_lines(Modal *m) {
    ModalText t;
    mt_init(&t, m->ed);
    Sels s, out = {0};
    sels_get(m, &s);
    for (u32 i = 0; i < s.n; i++) {
        u32 a = s.r[i].start, b = s.r[i].end;
        u32 first = mt_row(&t, a), last = mt_row(&t, b > a ? b - 1 : b);
        for (u32 row = first; row <= last && out.n < MAX_SELS; row++) {
            u32 s1 = MAX(a, mt_line_start(&t, row)), e1 = MIN(b, mt_line_end(&t, row));
            out.r[out.n++] = (SelRange){s1, MAX(e1, s1), false};
        }
    }
    out.primary = out.n ? out.n - 1 : 0;
    sels_put(m, &out);
}

static ModalParse helix_run(Modal *m, const u32 *k, u32 n, u32 i, u32 count, bool has_count,
                            u32 reg) {
    u32 c = MAX(count, 1);
    bool extend = m->mode == MODAL_SELECT;
    u32 key = k[i];
    bool one = i + 1 == n;
    switch (key) {
    case 'h':
    case 'l':
    case MODAL_KEY_LEFT:
    case MODAL_KEY_RIGHT:
        if (!one) return PARSE_BAD;
        move_all(m, target_char, c, key == 'h' || key == MODAL_KEY_LEFT ? 'h' : 'l', extend, false);
        return PARSE_DONE;
    case 'j':
    case 'k':
    case MODAL_KEY_DOWN:
    case MODAL_KEY_UP:
    case MODAL_CTRL('d'):
    case MODAL_CTRL('u'):
    case MODAL_CTRL('f'):
    case MODAL_CTRL('b'):
    case MODAL_KEY_PAGE_DOWN:
    case MODAL_KEY_PAGE_UP: {
        if (!one) return PARSE_BAD;
        u32 arg = key == MODAL_KEY_DOWN        ? 'j'
                  : key == MODAL_KEY_UP        ? 'k'
                  : key == MODAL_KEY_PAGE_DOWN ? MODAL_CTRL('f')
                  : key == MODAL_KEY_PAGE_UP   ? MODAL_CTRL('b')
                                               : key;
        move_all(m, target_line, c, arg, extend, false);
        return PARSE_DONE;
    }
    case MODAL_KEY_HOME:
    case MODAL_KEY_END:
        move_all(m, target_place, c, key, extend, false);
        return PARSE_DONE;
    case 'w':
    case 'W':
    case 'b':
    case 'B':
    case 'e':
    case 'E':
        if (!one) return PARSE_BAD;
        word_all(m, key, c, extend);
        return PARSE_DONE;
    case 'f':
    case 't':
    case 'F':
    case 'T':
        if (one) return PARSE_WAIT;
        if (i + 2 != n || k[i + 1] == MODAL_KEY_ESCAPE) return PARSE_BAD;
        find_select(m, key, k[i + 1], c, extend);
        return PARSE_DONE;
    case MODAL_ALT('.'):
        move_all(m, target_find, c, 0, true, false);
        return PARSE_DONE;
    case 'G':
        move_all(m, target_place, has_count ? count : 0, 'G', extend, true);
        return PARSE_DONE;
    case 'x':
    case 'X':
    case MODAL_ALT('x'):
        select_lines(m, c, key);
        return PARSE_DONE;
    case '%': {
        u32 len = buf_len(editor_buffer(m->ed));
        editor_select(m->ed, 0, len);
        return PARSE_DONE;
    }
    case ';': {
        ModalText t;
        mt_init(&t, m->ed);
        Sels s;
        sels_get(m, &s);
        for (u32 j = 0; j < s.n; j++) s.r[j] = cursor_at(cursor_of(&t, s.r[j]));
        sels_put(m, &s);
        return PARSE_DONE;
    }
    case MODAL_ALT(';'):
    case MODAL_ALT(':'): {
        Sels s;
        sels_get(m, &s);
        for (u32 j = 0; j < s.n; j++)
            s.r[j].reversed =
                key == MODAL_ALT(';') ? !s.r[j].reversed && s.r[j].end > s.r[j].start : false;
        sels_put(m, &s);
        return PARSE_DONE;
    }
    case ',':
    case MODAL_ALT(','): {
        Sels s;
        sels_get(m, &s);
        if (key == ',') {
            s.r[0] = s.r[s.primary];
            s.n = 1;
            s.primary = 0;
        } else if (s.n > 1) {
            memmove(&s.r[s.primary], &s.r[s.primary + 1], sizeof s.r[0] * (s.n - s.primary - 1));
            s.n--;
            s.primary = s.primary ? s.primary - 1 : 0;
        }
        sels_put(m, &s);
        return PARSE_DONE;
    }
    case 'C':
    case MODAL_ALT('C'):
        copy_selection(m, key == 'C', c);
        return PARSE_DONE;
    case '(':
    case ')':
        rotate(m, key == ')');
        return PARSE_DONE;
    case '_':
        trim_selections(m);
        return PARSE_DONE;
    case MODAL_ALT('s'):
        split_lines(m);
        return PARSE_DONE;
    case MODAL_ALT('o'):
    case MODAL_ALT('i'):
        for (u32 j = 0; j < c; j++) {
            if (key == MODAL_ALT('o'))
                editor_select_larger_node(m->ed);
            else
                editor_select_smaller_node(m->ed);
        }
        return PARSE_DONE;
    case 's':
    case 'S':
    case 'K':
    case MODAL_ALT('K'):
        open_prompt(m, key, S(""));
        return PARSE_DONE;
    case '/':
    case '?':
        open_prompt(m, key, S(""));
        return PARSE_DONE;
    case SEARCH_FORWARD:
    case SEARCH_BACKWARD:
        search_select(m, key == SEARCH_BACKWARD, c, extend);
        return PARSE_DONE;
    case 'n':
    case 'N': {
        bool backward = m->sh->search_backward;
        if (key == 'N') backward = !backward;
        search_select(m, backward, c, extend);
        return PARSE_DONE;
    }
    case '*': {
        ArenaMark scratch = scratch_begin(NULL);
        ModalText t;
        mt_init(&t, m->ed);
        Sels s;
        sels_get(m, &s);
        ModalRange r = acted(&t, s.r[s.primary]);
        Str text = mt_read(&t, scratch.arena, r.start, r.end);
        Str pattern = text;
        if (!m->sh->options.literal_search) {
            ByteBuf p = {0};
            for (usize j = 0; j < text.len; j++) {
                if (strchr("\\^$.|?*+()[]{}", text.ptr[j])) array_push(&p, (u8)'\\');
                array_push(&p, (u8)text.ptr[j]);
            }
            pattern = str_dup(scratch.arena, (Str){(const char *)p.items, p.len});
            array_free(&p);
        }
        modal_search_set(m, pattern, false);
        modal_message(m, "register / set to \"%.*s\"",
                      STR_ARG(str_sub(text, 0, MIN(text.len, 40))));
        scratch_end(scratch);
        return PARSE_DONE;
    }
    case 'd':
    case MODAL_ALT('d'):
    case 'c':
    case MODAL_ALT('c'):
        delete_selections(m, reg, key == 'd' || key == 'c');
        if (key == 'c' || key == MODAL_ALT('c')) modal_enter_insert(m, 1);
        return PARSE_DONE;
    case 'y':
        yank(m, reg, true);
        return PARSE_DONE;
    case 'p':
    case 'P':
        paste(m, reg, key == 'P', c, false);
        return PARSE_DONE;
    case 'R':
        paste(m, reg, false, 1, true);
        return PARSE_DONE;
    case 'r':
        if (one) return PARSE_WAIT;
        if (i + 2 != n || k[i + 1] == MODAL_KEY_ESCAPE) return PARSE_BAD;
        replace_chars_with(m, k[i + 1]);
        return PARSE_DONE;
    case '~':
    case '`':
    case MODAL_ALT('`'): {
        ModalText t;
        mt_init(&t, m->ed);
        ModalRange r[MAX_SELS];
        u32 cnt = acted_all(m, &t, r);
        Sels s;
        sels_get(m, &s);
        modal_change_case(m, r, cnt, key == '~' ? CASE_SWAP : key == '`' ? CASE_LOWER : CASE_UPPER);
        sels_put(m, &s);
        m->repeatable = true;
        return PARSE_DONE;
    }
    case '>':
    case '<':
        indent(m, key == '<', c);
        return PARSE_DONE;
    case 'J': {
        editor_join_lines(m->ed);
        m->repeatable = true;
        return PARSE_DONE;
    }
    case MODAL_CTRL('c'):
        comment(m);
        return PARSE_DONE;
    case MODAL_CTRL('a'):
    case MODAL_CTRL('x'):
        if (modal_increment(m, key == MODAL_CTRL('a') ? (i64)c : -(i64)c)) m->repeatable = true;
        return PARSE_DONE;
    case 'i':
    case 'a':
    case 'I':
    case 'A':
        enter_insert_at(m, key);
        m->repeatable = true;
        modal_enter_insert(m, 1);
        return PARSE_DONE;
    case 'o':
    case 'O':
        editor_collapse(m->ed);
        editor_insert_line(m->ed, key == 'O');
        m->repeatable = true;
        modal_enter_insert(m, 1);
        return PARSE_DONE;
    case 'u':
    case 'U':
        for (u32 j = 0; j < c; j++) {
            if (key == 'u')
                editor_undo(m->ed);
            else
                editor_redo(m->ed);
        }
        return PARSE_DONE;
    case MODAL_ALT('u'):
    case MODAL_ALT('U'):
        for (u32 j = 0; j < c; j++) {
            if (key == MODAL_ALT('u'))
                editor_soft_undo(m->ed);
            else
                editor_soft_redo(m->ed);
        }
        return PARSE_DONE;
    case 'v':
        m->mode = m->mode == MODAL_SELECT ? MODAL_NORMAL : MODAL_SELECT;
        return PARSE_DONE;
    case '.': {
        // The last change again: the command that entered Insert mode and what was typed.
        if (!m->sh->last_change.len) return PARSE_DONE;
        ArenaMark scratch = scratch_begin(NULL);
        Str keys = str_dup(scratch.arena,
                           (Str){(const char *)m->sh->last_change.items, m->sh->last_change.len});
        bool was = m->replaying_change;
        m->replaying_change = true;
        for (u32 j = 0; j < c; j++) modal_replay(m, keys);
        m->replaying_change = was;
        scratch_end(scratch);
        return PARSE_DONE;
    }
    case MODAL_KEY_ESCAPE:
        m->mode = MODAL_NORMAL;
        return PARSE_DONE;
    case ':':
        open_prompt(m, ':', S(""));
        return PARSE_DONE;
    case 'Q':
    case 'q':
        macro_key(m, reg, key == 'Q');
        return PARSE_DONE;
    case MODAL_KEY_TAB:
        modal_action(m, "go-forward");
        return PARSE_DONE;
    case MODAL_CTRL('o'):
        modal_action(m, "go-back");
        return PARSE_DONE;
    case 'g':
        if (one) return PARSE_WAIT;
        if (i + 2 != n) return PARSE_BAD;
        return goto_command(m, k[i + 1], has_count ? count : 0, extend);
    case 'm':
        return match_command(m, k, n, i + 1, c, extend);
    case 'z':
    case 'Z':
        if (one) return PARSE_WAIT;
        if (i + 2 != n) return PARSE_BAD;
        switch (k[i + 1]) {
        case 'z':
        case 'c':
            if (m->sh->host.scroll) m->sh->host.scroll(m->sh->host.user, MODAL_SCROLL_CENTER);
            return PARSE_DONE;
        case 't':
            if (m->sh->host.scroll) m->sh->host.scroll(m->sh->host.user, MODAL_SCROLL_TOP);
            return PARSE_DONE;
        case 'b':
            if (m->sh->host.scroll) m->sh->host.scroll(m->sh->host.user, MODAL_SCROLL_BOTTOM);
            return PARSE_DONE;
        case 'j':
            modal_action(m, "scroll-down");
            return PARSE_DONE;
        case 'k':
            modal_action(m, "scroll-up");
            return PARSE_DONE;
        default:
            return PARSE_BAD;
        }
    case ' ':
        if (one) return PARSE_WAIT;
        if (k[i + 1] == 'w') {
            if (i + 2 >= n) return PARSE_WAIT;
            return i + 3 == n && window_command(m, k[i + 2]) ? PARSE_DONE : PARSE_BAD;
        }
        if (i + 2 != n) return PARSE_BAD;
        return space_command(m, k[i + 1], c) ? PARSE_DONE : PARSE_BAD;
    case MODAL_CTRL('w'):
        if (one) return PARSE_WAIT;
        return i + 2 == n && window_command(m, k[i + 1]) ? PARSE_DONE : PARSE_BAD;
    case '[':
    case ']': {
        if (one) return PARSE_WAIT;
        if (i + 2 != n) return PARSE_BAD;
        bool forward = key == ']';
        switch (k[i + 1]) {
        case 'd':
        case 'D':
            modal_action(m, forward ? "next-problem" : "previous-problem");
            return PARSE_DONE;
        case 'g':
            modal_action(m, forward ? "git-next-change" : "git-previous-change");
            return PARSE_DONE;
        case 'p': {
            ModalText t;
            mt_init(&t, m->ed);
            Sels s;
            sels_get(m, &s);
            for (u32 j = 0; j < s.n; j++) {
                u32 to = mt_paragraph(&t, cursor_of(&t, s.r[j]), forward);
                s.r[j] = extend ? extend_to(&t, s.r[j], to) : cursor_at(to);
            }
            sels_put(m, &s);
            return PARSE_DONE;
        }
        default:
            return PARSE_BAD;
        }
    }
    default:
        return PARSE_BAD;
    }
}

void helix_prompt(Modal *m, u32 kind, Str line) {
    regex_selections(m, kind, line);
}

ModalParse helix_step(Modal *m) {
    u32 k[512];
    u32 n = modal_keys((Str){(const char *)m->pending.items, m->pending.len}, k, ARRAY_LEN(k));
    if (!n) return PARSE_WAIT;
    if (n > 1 && k[n - 1] == MODAL_KEY_ESCAPE) return PARSE_BAD;
    u32 i = 0, count = 0;
    while (i < n && k[i] >= '0' && k[i] <= '9' && (count || k[i] != '0')) {
        count = count < 100000 ? count * 10 + (k[i] - '0') : count;
        i++;
    }
    u32 reg = 0;
    if (i < n && k[i] == '"') {
        if (i + 1 >= n) return PARSE_WAIT;
        reg = k[i + 1];
        if (!modal_register_name(reg)) return PARSE_BAD;
        i += 2;
    }
    if (i >= n) return PARSE_WAIT;
    // A command is complete when helix_run says so; it runs then, as one undo step.
    modal_run_begin(m);
    ModalParse r = helix_run(m, k, n, i, count, count > 0, reg);
    if (r != PARSE_DONE) {
        // Nothing ran: close the step that was opened for it.
        m->repeatable = false;
        if (!m->insert_group) editor_group_end(m->ed);
        return r;
    }
    modal_run_end(m, count);
    return r;
}
