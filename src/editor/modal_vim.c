// Vim's grammar: [count]["reg][count]operator[count]motion, the commands of Normal mode, and
// Visual mode in its three kinds.
#include "editor/modal_internal.h"

#include "base/utf8.h"

#include <stdio.h>
#include <string.h>

typedef enum MotionKind { MOTION_EXCLUSIVE, MOTION_INCLUSIVE, MOTION_LINEWISE } MotionKind;

typedef struct VimMotion {
    u32 key;
    u32 arg; // the character of f t F T, the mark of ` and '
    bool g;  // the motion is g followed by key
} VimMotion;

#define SEARCH_FORWARD MODAL_CTRL('^')  // a / line ended: the pattern is the last search
#define SEARCH_BACKWARD MODAL_CTRL('_') // a ? line ended

static bool is_digit(u32 k) {
    return k >= '0' && k <= '9';
}

// Digits not starting with 0 (which is a motion). 0 for none.
static u32 parse_count(const u32 *k, u32 n, u32 *i) {
    if (*i >= n || !is_digit(k[*i]) || k[*i] == '0') return 0;
    u32 count = 0;
    while (*i < n && is_digit(k[*i])) {
        count = count < 100000 ? count * 10 + (k[*i] - '0') : count;
        (*i)++;
    }
    return count;
}

// --- motions --------------------------------------------------------------------------

static ModalParse parse_motion(const u32 *k, u32 n, u32 *i, VimMotion *mo) {
    if (*i >= n) return PARSE_WAIT;
    u32 key = k[(*i)++];
    *mo = (VimMotion){key, 0, false};
    switch (key) {
    case 'h':
    case 'l':
    case 'j':
    case 'k':
    case ' ':
    case MODAL_KEY_BACKSPACE:
    case MODAL_KEY_LEFT:
    case MODAL_KEY_RIGHT:
    case MODAL_KEY_UP:
    case MODAL_KEY_DOWN:
    case MODAL_KEY_HOME:
    case MODAL_KEY_END:
    case MODAL_KEY_ENTER:
    case MODAL_CTRL('j'):
    case MODAL_CTRL('n'):
    case MODAL_CTRL('p'):
    case '+':
    case '-':
    case '_':
    case 'w':
    case 'W':
    case 'b':
    case 'B':
    case 'e':
    case 'E':
    case '0':
    case '^':
    case '$':
    case '|':
    case 'G':
    case ';':
    case ',':
    case '%':
    case '{':
    case '}':
    case 'H':
    case 'M':
    case 'L':
    case 'n':
    case 'N':
    case '*':
    case '#':
    case SEARCH_FORWARD:
    case SEARCH_BACKWARD:
    case MODAL_CTRL('d'):
    case MODAL_CTRL('u'):
    case MODAL_CTRL('f'):
    case MODAL_CTRL('b'):
        return PARSE_DONE;
    case 'f':
    case 'F':
    case 't':
    case 'T':
    case '`':
    case '\'':
        if (*i >= n) return PARSE_WAIT;
        mo->arg = k[(*i)++];
        if (mo->arg == MODAL_KEY_ESCAPE) return PARSE_BAD;
        return PARSE_DONE;
    case 'g':
        if (*i >= n) return PARSE_WAIT;
        mo->g = true;
        mo->key = k[(*i)++];
        return key_in(mo->key, "gEe_jk*#") ? PARSE_DONE : PARSE_BAD;
    default:
        return PARSE_BAD;
    }
}

static bool motion_is_jump(const VimMotion *mo) {
    if (mo->g) return mo->key == 'g' || mo->key == '*' || mo->key == '#';
    return key_in(mo->key, "G%{}HMLnN*#`'") || mo->key == SEARCH_FORWARD ||
           mo->key == SEARCH_BACKWARD;
}

static bool motion_is_vertical(const VimMotion *mo) {
    if (mo->g) return mo->key == 'j' || mo->key == 'k';
    switch (mo->key) {
    case 'j':
    case 'k':
    case MODAL_KEY_UP:
    case MODAL_KEY_DOWN:
    case MODAL_CTRL('j'):
    case MODAL_CTRL('n'):
    case MODAL_CTRL('p'):
    case MODAL_CTRL('d'):
    case MODAL_CTRL('u'):
    case MODAL_CTRL('f'):
    case MODAL_CTRL('b'):
        return true;
    default:
        return false;
    }
}

static u32 view_rows(Modal *m) {
    if (m->view_last == UINT32_MAX) return 20;
    return MAX(m->view_last - m->view_first + 1, 1);
}

// A row `delta` away, within the text.
static u32 row_by(ModalText *t, u32 row, i64 delta) {
    i64 r = (i64)row + delta;
    i64 last = (i64)mt_rows(t) - 1;
    return (u32)CLAMP(r, 0, last);
}

// The column a vertical motion keeps for selection i.
static u32 goal_of(Modal *m, ModalText *t, u32 i, u32 from) {
    if (m->goals_valid && i < m->goals.len) return m->goals.items[i];
    return mt_column(t, from);
}

static void set_goal(Modal *m, u32 i, u32 column) {
    while (m->goals.len <= i) array_push(&m->goals, 0);
    m->goals.items[i] = column;
}

static bool search_char(Modal *m, ModalText *t, u32 from, u32 kind, u32 ch, u32 count, bool repeat,
                        u32 *to) {
    bool forward = kind == 'f' || kind == 't';
    bool till = kind == 't' || kind == 'T';
    // ; after t, from right before the character, would not move: it looks one further.
    if (repeat && till) {
        u32 row = mt_row(t, from);
        if (forward && mt_next(t, from) < mt_line_end(t, row)) from = mt_next(t, from);
        if (!forward && from > mt_line_start(t, row)) from = mt_prev(t, from);
    }
    bool fold = m->sh->options.smartcase_find && !(ch >= 'A' && ch <= 'Z');
    return mt_find_char(t, from, ch, forward, till, count, fold, to);
}

// Where a mark is. ` and ' are the place before the last jump, . the last change, < and > the
// last Visual selection.
static bool mark_offset(Modal *m, u32 mark, u32 *out) {
    Buffer *buf = editor_buffer(m->ed);
    if (mark >= 'a' && mark <= 'z' && (m->marks_set & (1u << (mark - 'a')))) {
        *out = buf_anchor_offset(buf, m->marks[mark - 'a']);
        return true;
    }
    if ((mark == '`' || mark == '\'') && m->jump_set) {
        *out = buf_anchor_offset(buf, m->jump);
        return true;
    }
    if (mark == '.' && m->last_edit_set) {
        *out = buf_anchor_offset(buf, m->last_edit);
        return true;
    }
    if ((mark == '<' || mark == '>') && m->gv_set) {
        u32 a = buf_anchor_offset(buf, m->gv_tail), b = buf_anchor_offset(buf, m->gv_head);
        *out = mark == '<' ? MIN(a, b) : MAX(a, b);
        return true;
    }
    return false;
}

// * and #: the word under the cursor becomes the search, as a whole word when whole.
static bool star_search(Modal *m, ModalText *t, u32 from, bool backward, bool whole, u32 count,
                        u32 *to) {
    ModalRange w;
    if (!modal_text_object(m, from, 'w', true, 1, &w) || mt_kind(t, w.start, false) != KIND_WORD)
        return false;
    ArenaMark scratch = scratch_begin(NULL);
    Str word = mt_read(t, scratch.arena, w.start, w.end);
    Str pattern = word;
    if (!m->sh->options.literal_search) {
        // The word's characters as themselves.
        ByteBuf p = {0};
        if (whole) array_append(&p, (const u8 *)"\\b", 2);
        for (usize k = 0; k < word.len; k++) {
            if (strchr("\\^$.|?*+()[]{}", word.ptr[k])) array_push(&p, (u8)'\\');
            array_push(&p, (u8)word.ptr[k]);
        }
        if (whole) array_append(&p, (const u8 *)"\\b", 2);
        pattern = str_dup(scratch.arena, (Str){(const char *)p.items, p.len});
        array_free(&p);
    }
    u32 s = 0, e;
    bool ok = modal_search_set(m, pattern, backward) &&
              modal_search_next(m, w.start, backward, count, &s, &e);
    scratch_end(scratch);
    *to = s;
    return ok;
}

// Where motion mo takes the cursor of selection i, from `from`.
static bool motion_target(Modal *m, ModalText *t, u32 i, u32 from, const VimMotion *mo, u32 count,
                          bool has_count, u32 *to, MotionKind *kind) {
    u32 row = mt_row(t, from);
    u32 c = MAX(count, 1);
    *kind = MOTION_EXCLUSIVE;
    if (mo->g) {
        switch (mo->key) {
        case 'g':
            *kind = MOTION_LINEWISE;
            *to = mt_first_nonblank(t, row_by(t, 0, (i64)(has_count ? count : 1) - 1));
            return true;
        case 'e':
        case 'E':
            *kind = MOTION_INCLUSIVE;
            *to = from;
            for (u32 k = 0; k < c; k++) *to = mt_word_end_back(t, *to, mo->key == 'E');
            return true;
        case '_':
            *kind = MOTION_INCLUSIVE;
            row = row_by(t, row, (i64)c - 1);
            *to = mt_line_end(t, row);
            while (*to > mt_line_start(t, row) && mt_kind(t, mt_prev(t, *to), false) == KIND_BLANK)
                *to = mt_prev(t, *to);
            *to = *to > mt_line_start(t, row) ? mt_prev(t, *to) : *to;
            return true;
        case 'j':
        case 'k': {
            VimMotion plain = {mo->key, 0, false};
            return motion_target(m, t, i, from, &plain, count, has_count, to, kind);
        }
        case '*':
        case '#':
            // The word under the cursor, also inside longer words.
            return star_search(m, t, from, mo->key == '#', false, c, to);
        default:
            return false;
        }
    }
    switch (mo->key) {
    case 'h':
    case MODAL_KEY_LEFT:
    case MODAL_KEY_BACKSPACE: {
        u32 start = mt_line_start(t, row);
        *to = from;
        for (u32 k = 0; k < c && *to > start; k++) *to = mt_prev(t, *to);
        return *to != from || from == start;
    }
    case 'l':
    case ' ':
    case MODAL_KEY_RIGHT: {
        u32 end = mt_line_end(t, row);
        *to = from;
        for (u32 k = 0; k < c && *to < end; k++) *to = mt_next(t, *to);
        return true;
    }
    case 'j':
    case 'k':
    case MODAL_KEY_DOWN:
    case MODAL_KEY_UP:
    case MODAL_CTRL('j'):
    case MODAL_CTRL('n'):
    case MODAL_CTRL('p'):
    case MODAL_CTRL('d'):
    case MODAL_CTRL('u'):
    case MODAL_CTRL('f'):
    case MODAL_CTRL('b'): {
        i64 delta = c;
        u32 page = view_rows(m);
        switch (mo->key) {
        case 'k':
        case MODAL_KEY_UP:
        case MODAL_CTRL('p'):
            delta = -(i64)c;
            break;
        case MODAL_CTRL('d'):
            delta = (i64)(has_count ? count : MAX(page / 2, 1));
            break;
        case MODAL_CTRL('u'):
            delta = -(i64)(has_count ? count : MAX(page / 2, 1));
            break;
        case MODAL_CTRL('f'):
            delta = (i64)(MAX(page, 3) - 2) * c;
            break;
        case MODAL_CTRL('b'):
            delta = -(i64)(MAX(page, 3) - 2) * c;
            break;
        default:
            break;
        }
        u32 target = row_by(t, row, delta);
        *kind = MOTION_LINEWISE;
        if (target == row && delta != 0 && mo->key != MODAL_CTRL('d') &&
            mo->key != MODAL_CTRL('u') && mo->key != MODAL_CTRL('f') && mo->key != MODAL_CTRL('b'))
            return false;
        u32 goal = goal_of(m, t, i, from);
        set_goal(m, i, goal);
        m->keep_column = true;
        // Never past the last character: Visual mode would take the line break.
        *to = goal == UINT32_MAX ? mt_last_char(t, target)
                                 : MIN(mt_at_column(t, target, goal), mt_last_char(t, target));
        return true;
    }
    case '+':
    case MODAL_KEY_ENTER:
    case '-':
    case '_': {
        i64 delta = mo->key == '-' ? -(i64)c : mo->key == '_' ? (i64)c - 1 : (i64)c;
        u32 target = row_by(t, row, delta);
        if (target == row && delta != 0) return false;
        *kind = MOTION_LINEWISE;
        *to = mt_first_nonblank(t, target);
        return true;
    }
    case 'w':
    case 'W':
        *to = from;
        for (u32 k = 0; k < c; k++) *to = mt_word_forward(t, *to, mo->key == 'W');
        return true;
    case 'b':
    case 'B':
        *to = from;
        for (u32 k = 0; k < c; k++) *to = mt_word_back(t, *to, mo->key == 'B');
        return true;
    case 'e':
    case 'E':
        *kind = MOTION_INCLUSIVE;
        *to = from;
        for (u32 k = 0; k < c; k++) *to = mt_word_end(t, *to, mo->key == 'E');
        return true;
    case '0':
    case MODAL_KEY_HOME:
        *to = mt_line_start(t, row);
        return true;
    case '^':
        *to = mt_first_nonblank(t, row);
        return true;
    case '$':
    case MODAL_KEY_END:
        *kind = MOTION_INCLUSIVE;
        row = row_by(t, row, (i64)c - 1);
        *to = mt_last_char(t, row);
        // An empty line: nothing to include.
        if (mt_line_start(t, row) == mt_line_end(t, row)) *kind = MOTION_EXCLUSIVE;
        set_goal(m, i, UINT32_MAX);
        m->keep_column = true;
        return true;
    case '|':
        *to = mt_at_column(t, row, c - 1);
        return true;
    case 'G':
        *kind = MOTION_LINEWISE;
        *to = mt_first_nonblank(t, has_count ? row_by(t, 0, (i64)count - 1) : mt_rows(t) - 1);
        return true;
    case 'f':
    case 'F':
    case 't':
    case 'T':
        m->sh->find_kind = mo->key;
        m->sh->find_char = mo->arg;
        *kind = mo->key == 'f' || mo->key == 't' ? MOTION_INCLUSIVE : MOTION_EXCLUSIVE;
        return search_char(m, t, from, mo->key, mo->arg, c, false, to);
    case ';':
    case ',': {
        u32 kind_key = m->sh->find_kind;
        if (!kind_key) return false;
        if (mo->key == ',') {
            static const char from_k[] = "fFtT", to_k[] = "FfTt";
            kind_key = (u32)to_k[strchr(from_k, (int)kind_key) - from_k];
        }
        *kind = kind_key == 'f' || kind_key == 't' ? MOTION_INCLUSIVE : MOTION_EXCLUSIVE;
        return search_char(m, t, from, kind_key, m->sh->find_char, c, true, to);
    }
    case '%':
        if (has_count) {
            *kind = MOTION_LINEWISE;
            u32 rows = mt_rows(t);
            u32 target = (u32)(((u64)MIN(count, 100) * rows + 99) / 100);
            *to = mt_first_nonblank(t, target ? target - 1 : 0);
            return true;
        }
        *kind = MOTION_INCLUSIVE;
        return mt_match_bracket(t, from, to);
    case '{':
    case '}':
        *to = from;
        for (u32 k = 0; k < c; k++) *to = mt_paragraph(t, *to, mo->key == '}');
        return true;
    case 'H':
    case 'M':
    case 'L': {
        u32 first = m->view_first, last = MIN(m->view_last, mt_rows(t) - 1);
        if (m->view_last == UINT32_MAX) first = last = row;
        u32 target = mo->key == 'H'   ? MIN(first + c - 1, last)
                     : mo->key == 'L' ? (last >= c - 1 ? MAX(last - (c - 1), first) : first)
                                      : first + (last - first) / 2;
        *kind = MOTION_LINEWISE;
        *to = mt_first_nonblank(t, target);
        return true;
    }
    case 'n':
    case 'N':
    case SEARCH_FORWARD:
    case SEARCH_BACKWARD: {
        bool backward = m->sh->search_backward;
        if (mo->key == 'N') backward = !backward;
        u32 s, e;
        if (!modal_search_next(m, from, backward, c, &s, &e)) return false;
        *to = s;
        return true;
    }
    case '*':
    case '#':
        return star_search(m, t, from, mo->key == '#', !mo->g, c, to);
    case '`':
    case '\'': {
        u32 at;
        if (!mark_offset(m, mo->arg, &at)) {
            modal_message(m, "mark %c is not set", (char)mo->arg);
            return false;
        }
        at = MIN(at, t->len);
        if (mo->key == '\'') {
            *kind = MOTION_LINEWISE;
            at = mt_first_nonblank(t, mt_row(t, at));
        }
        *to = at;
        return true;
    }
    default:
        return false;
    }
}

// The range an operator takes from `from` along a motion, as Vim makes it.
static ModalRange motion_range(ModalText *t, u32 from, u32 to, MotionKind kind, bool word) {
    u32 start = MIN(from, to), end = MAX(from, to);
    if (kind == MOTION_LINEWISE)
        return (ModalRange){mt_line_start(t, mt_row(t, start)), mt_line_next(t, mt_row(t, end)),
                            true};
    if (kind == MOTION_INCLUSIVE) end = mt_next(t, end);
    // An exclusive motion that ends at the start of a later line stops at the end of the line
    // before (dw on the last word of a line keeps the line break). From the start of a line it
    // takes whole lines instead, except for w.
    u32 end_row = mt_raw_row(t, end);
    if (kind == MOTION_EXCLUSIVE && end > start && end_row > mt_row(t, start) &&
        end == rope_line_start(t->rope, end_row)) {
        u32 row = mt_row(t, start);
        if (!word && start <= mt_first_nonblank(t, row))
            return (ModalRange){mt_line_start(t, row), end, true};
        end = mt_line_end(t, end_row - 1);
    }
    return (ModalRange){start, MAX(end, start), false};
}

// --- operators ------------------------------------------------------------------------

static u32 sel_cursors(Modal *m, u32 *out, u32 cap, u32 *primary) {
    SelRange r[256];
    u32 n = modal_sels(m, r, MIN(cap, (u32)ARRAY_LEN(r)), primary);
    for (u32 i = 0; i < n; i++) out[i] = sel_head(r[i]);
    return n;
}

// Sorts ranges and merges those that overlap.
static u32 tidy_ranges(ModalRange *r, u32 n) {
    for (u32 i = 1; i < n; i++)
        for (u32 j = i; j > 0 && r[j - 1].start > r[j].start; j--) {
            ModalRange tmp = r[j];
            r[j] = r[j - 1];
            r[j - 1] = tmp;
        }
    u32 out = 0;
    for (u32 i = 0; i < n; i++) {
        if (out && r[i].start < r[out - 1].end) {
            r[out - 1].end = MAX(r[out - 1].end, r[i].end);
            continue;
        }
        r[out++] = r[i];
    }
    return out;
}

// The text a register gets from ranges: lines end with their line break.
static Str range_text(Modal *m, Arena *arena, const ModalRange *r, u32 n, bool linewise) {
    Str text = modal_join_ranges(m, arena, r, n);
    if (linewise && (!text.len || text.ptr[text.len - 1] != '\n'))
        text = str_concat(arena, text, S("\n"));
    if (linewise && n > 1) {
        // Joined lines already end with their break: drop the joints.
        ModalText t;
        mt_init(&t, m->ed);
        Str all = {0};
        for (u32 i = 0; i < n; i++) {
            Str piece = mt_read(&t, arena, r[i].start, r[i].end);
            if (!piece.len || piece.ptr[piece.len - 1] != '\n')
                piece = str_concat(arena, piece, S("\n"));
            all = i ? str_concat(arena, all, piece) : piece;
        }
        text = all;
    }
    return text;
}

static void delete_ranges(Modal *m, ModalRange *r, u32 n, bool linewise) {
    ModalText t;
    mt_init(&t, m->ed);
    Replacement reps[256];
    u32 cursors[256];
    i64 shift = 0;
    for (u32 i = 0; i < n; i++) {
        u32 start = r[i].start, end = r[i].end;
        // The last lines of the text, which end without a break: the break before them goes.
        if (linewise && end >= t.len && start > 0 && (t.len == 0 || mt_byte(&t, t.len - 1) != '\n'))
            start--;
        reps[i] = (Replacement){start, end, S("")};
        cursors[i] = (u32)((i64)start + shift);
        shift -= (i64)(end - start);
    }
    u32 primary = 0;
    modal_replace(m, reps, n);
    mt_init(&t, m->ed);
    for (u32 i = 0; i < n; i++) {
        u32 at = MIN(cursors[i], t.len);
        if (linewise) at = mt_first_nonblank(&t, mt_row(&t, at));
        cursors[i] = at;
    }
    modal_set_cursors(m, cursors, n, primary);
}

static void operate(Modal *m, u32 op, ModalRange *r, u32 n, u32 reg, u32 count, bool linewise) {
    n = tidy_ranges(r, n);
    bool empty = true;
    for (u32 i = 0; i < n; i++)
        if (r[i].end > r[i].start) empty = false;
    if (!n || (empty && !linewise && op != 'c')) return;
    ArenaMark scratch = scratch_begin(NULL);
    ModalText t;
    mt_init(&t, m->ed);
    switch (op) {
    case 'd':
    case 'c': {
        Str text = range_text(m, scratch.arena, r, n, linewise);
        modal_store(m, reg, text, linewise, false);
        m->repeatable = true;
        if (op == 'c' && linewise) {
            // The lines become one empty line with the first one's indentation.
            Replacement reps[256];
            u32 cursors[256];
            i64 shift = 0;
            for (u32 i = 0; i < n; i++) {
                u32 row = mt_row(&t, r[i].start);
                u32 indent_end = mt_first_nonblank(&t, row);
                Str indent = mt_read(&t, scratch.arena, r[i].start, indent_end);
                u32 end = r[i].end;
                if (end > r[i].start && mt_byte(&t, end - 1) == '\n') end--;
                reps[i] = (Replacement){r[i].start, end, indent};
                cursors[i] = (u32)((i64)r[i].start + shift) + (u32)indent.len;
                shift += (i64)indent.len - (i64)(end - r[i].start);
            }
            modal_replace(m, reps, n);
            modal_set_cursors(m, cursors, n, 0);
        } else {
            delete_ranges(m, r, n, linewise);
        }
        if (op == 'c') modal_enter_insert(m, 1);
        break;
    }
    case 'y': {
        Str text = range_text(m, scratch.arena, r, n, linewise);
        modal_store(m, reg, text, linewise, true);
        modal_note_yank(m, r[0].start, r[n - 1].end);
        if (!linewise) {
            u32 cursors[256];
            for (u32 i = 0; i < n; i++) cursors[i] = r[i].start;
            modal_set_cursors(m, cursors, n, 0);
        } else {
            // yy stays; yk goes up to the first line yanked.
            u32 primary, cursors[256], k = sel_cursors(m, cursors, ARRAY_LEN(cursors), &primary);
            for (u32 i = 0; i < k && i < n; i++)
                if (mt_row(&t, cursors[i]) != mt_row(&t, r[i].start))
                    cursors[i] = mt_first_nonblank(&t, mt_row(&t, r[i].start));
            modal_set_cursors(m, cursors, k, primary);
        }
        break;
    }
    case '>':
    case '<': {
        u32 first = mt_row(&t, r[0].start);
        u32 last_end = r[n - 1].end > r[n - 1].start ? r[n - 1].end - 1 : r[n - 1].end;
        u32 last = mt_row(&t, MAX(last_end, r[n - 1].start));
        modal_indent_rows(m, first, last, op == '<', count);
        m->repeatable = true;
        break;
    }
    case '~':
    case 'u':
    case 'U':
        modal_change_case(m, r, n, op == '~' ? CASE_SWAP : op == 'u' ? CASE_LOWER : CASE_UPPER);
        {
            u32 cursors[256];
            for (u32 i = 0; i < n; i++) cursors[i] = r[i].start;
            modal_set_cursors(m, cursors, n, 0);
        }
        m->repeatable = true;
        break;
    case 'C': { // gc: comments
        u32 first = mt_row(&t, r[0].start);
        u32 last_end = r[n - 1].end > r[n - 1].start ? r[n - 1].end - 1 : r[n - 1].end;
        modal_toggle_comment(m, first, mt_row(&t, MAX(last_end, r[n - 1].start)));
        m->repeatable = true;
        break;
    }
    case 'J': { // gJ and J in Visual mode: the lines of the ranges joined
        u32 first = mt_row(&t, r[0].start);
        u32 last_end = r[n - 1].end > r[n - 1].start ? r[n - 1].end - 1 : r[n - 1].end;
        u32 last = mt_row(&t, MAX(last_end, r[n - 1].start));
        editor_select(m->ed, mt_line_start(&t, first), mt_line_end(&t, MAX(last, first + 1)));
        editor_join_lines(m->ed);
        editor_collapse(m->ed);
        m->repeatable = true;
        break;
    }
    default:
        break;
    }
    scratch_end(scratch);
}

// Joins count lines (at least two) at each cursor; gJ adds no space.
static void join_lines(Modal *m, u32 count, bool spaces) {
    ModalText t;
    mt_init(&t, m->ed);
    u32 primary, cursors[256], n = sel_cursors(m, cursors, ARRAY_LEN(cursors), &primary);
    u32 joins = count > 2 ? count - 1 : 1;
    if (spaces) {
        for (u32 k = 0; k < joins; k++) {
            mt_init(&t, m->ed);
            editor_join_lines(m->ed);
        }
        modal_clamp_cursors(m);
        m->repeatable = true;
        return;
    }
    Replacement reps[256];
    u32 out = 0;
    for (u32 i = 0; i < n; i++) {
        u32 row = mt_row(&t, cursors[i]);
        for (u32 k = 0; k < joins && row + k + 1 < mt_rows(&t) && out < ARRAY_LEN(reps); k++) {
            u32 end = mt_line_end(&t, row + k);
            reps[out++] = (Replacement){end, end + 1, S("")};
        }
    }
    modal_replace(m, reps, out);
    m->repeatable = true;
}

// r{c}: count characters at each cursor become c; Enter breaks the line instead.
static void replace_chars(Modal *m, u32 ch, u32 count) {
    ModalText t;
    mt_init(&t, m->ed);
    u32 primary, cursors[256], n = sel_cursors(m, cursors, ARRAY_LEN(cursors), &primary);
    Replacement reps[256];
    u32 out = 0, after[256];
    ArenaMark scratch = scratch_begin(NULL);
    u8 enc[4];
    u32 len = utf8_encode(ch, enc);
    i64 shift = 0;
    for (u32 i = 0; i < n; i++) {
        u32 end = cursors[i], line_end = mt_line_end(&t, mt_row(&t, cursors[i]));
        u32 k = 0;
        for (; k < count && end < line_end; k++) end = mt_next(&t, end);
        if (k < count) continue; // not that many characters: nothing changes
        Str with;
        if (ch == MODAL_KEY_ENTER) {
            with = S("\n");
        } else {
            ByteBuf b = {0};
            for (u32 j = 0; j < count; j++) array_append(&b, enc, len);
            with = str_dup(scratch.arena, (Str){(const char *)b.items, b.len});
            array_free(&b);
        }
        reps[out] = (Replacement){cursors[i], end, with};
        u32 cursor = (u32)((i64)cursors[i] + shift) + (u32)with.len;
        after[out] = ch == MODAL_KEY_ENTER ? cursor : cursor - len;
        shift += (i64)with.len - (i64)(end - cursors[i]);
        out++;
    }
    if (out) {
        modal_replace(m, reps, out);
        modal_set_cursors(m, after, out, MIN(primary, out - 1));
        m->repeatable = true;
    }
    scratch_end(scratch);
}

// ~ in Normal mode: the case of count characters swapped, and the cursor after them.
static void swap_case_chars(Modal *m, u32 count) {
    ModalText t;
    mt_init(&t, m->ed);
    u32 primary, cursors[256], n = sel_cursors(m, cursors, ARRAY_LEN(cursors), &primary);
    ModalRange r[256];
    for (u32 i = 0; i < n; i++) {
        u32 end = cursors[i], line_end = mt_line_end(&t, mt_row(&t, cursors[i]));
        for (u32 k = 0; k < count && end < line_end; k++) end = mt_next(&t, end);
        r[i] = (ModalRange){cursors[i], end, false};
    }
    modal_change_case(m, r, n, CASE_SWAP);
    mt_init(&t, m->ed);
    for (u32 i = 0; i < n; i++) cursors[i] = r[i].end;
    modal_set_cursors(m, cursors, n, primary);
    m->repeatable = true;
}

// --- Visual mode ------------------------------------------------------------------------

static void visual_set(Modal *m, const u32 *tails, const u32 *heads, u32 n) {
    Buffer *buf = editor_buffer(m->ed);
    array_clear(&m->vtail);
    array_clear(&m->vhead);
    for (u32 i = 0; i < n; i++) {
        array_push(&m->vtail, buf_anchor_at(buf, tails[i], BIAS_LEFT));
        array_push(&m->vhead, buf_anchor_at(buf, heads[i], BIAS_LEFT));
    }
}

static u32 visual_get(Modal *m, u32 *tails, u32 *heads, u32 cap) {
    Buffer *buf = editor_buffer(m->ed);
    u32 n = MIN((u32)m->vtail.len, cap);
    u32 len = buf_len(buf);
    for (u32 i = 0; i < n; i++) {
        tails[i] = MIN(buf_anchor_offset(buf, m->vtail.items[i]), len);
        heads[i] = MIN(buf_anchor_offset(buf, m->vhead.items[i]), len);
    }
    return n;
}

// The ranges of the Visual selections, as an operator takes them.
static u32 visual_ranges(Modal *m, ModalRange *out, u32 cap, bool *linewise) {
    ModalText t;
    mt_init(&t, m->ed);
    u32 tails[256], heads[256];
    u32 n = visual_get(m, tails, heads, ARRAY_LEN(tails));
    *linewise = m->mode == MODAL_VISUAL_LINE;
    u32 count = 0;
    if (m->mode == MODAL_VISUAL_BLOCK && n) {
        u32 r1 = mt_row(&t, MIN(tails[0], heads[0])), r2 = mt_row(&t, MAX(tails[0], heads[0]));
        u32 c1 = mt_column(&t, tails[0]), c2 = mt_column(&t, heads[0]);
        u32 left = MIN(c1, c2), right = MAX(c1, c2) + 1;
        bool to_end = m->goals_valid && m->goals.len && m->goals.items[0] == UINT32_MAX;
        for (u32 row = r1; row <= r2 && count < cap; row++) {
            u32 s = mt_at_column(&t, row, left);
            u32 e = to_end ? mt_line_end(&t, row) : mt_at_column(&t, row, right);
            if (s == mt_line_end(&t, row) && mt_column(&t, s) < left) continue; // too short
            out[count++] = (ModalRange){s, e, false};
        }
        return count;
    }
    for (u32 i = 0; i < n && count < cap; i++) {
        u32 a = MIN(tails[i], heads[i]), b = MAX(tails[i], heads[i]);
        if (*linewise) {
            out[count++] = (ModalRange){mt_line_start(&t, mt_row(&t, a)),
                                        mt_line_next(&t, mt_row(&t, b)), true};
        } else {
            u32 end = b < t.len ? mt_next(&t, b) : b;
            out[count++] = (ModalRange){a, end, false};
        }
    }
    return count;
}

void vim_visual_update(Modal *m) {
    ModalText t;
    mt_init(&t, m->ed);
    u32 tails[256], heads[256];
    u32 n = visual_get(m, tails, heads, ARRAY_LEN(tails));
    if (!n) return;
    SelRange sels[256];
    u32 count = 0, primary = 0;
    if (m->mode == MODAL_VISUAL_BLOCK) {
        ModalRange r[256];
        bool lw;
        count = visual_ranges(m, r, ARRAY_LEN(r), &lw);
        u32 head_row = mt_row(&t, heads[0]);
        bool left = mt_column(&t, heads[0]) < mt_column(&t, tails[0]);
        for (u32 i = 0; i < count; i++) {
            sels[i] = (SelRange){r[i].start, r[i].end, left};
            if (mt_row(&t, r[i].start) == head_row) primary = i;
        }
        if (!count) {
            sels[0] = (SelRange){heads[0], heads[0], false};
            count = 1;
        }
    } else {
        for (u32 i = 0; i < n; i++) {
            bool reversed = heads[i] < tails[i];
            u32 a = MIN(tails[i], heads[i]), b = MAX(tails[i], heads[i]);
            if (m->mode == MODAL_VISUAL_LINE) {
                a = mt_line_start(&t, mt_row(&t, a));
                b = mt_line_next(&t, mt_row(&t, b));
            } else {
                b = b < t.len ? mt_next(&t, b) : b;
            }
            sels[count++] = (SelRange){a, b, reversed};
        }
        primary = n - 1;
    }
    editor_set_selections(m->ed, sels, count, primary);
}

void vim_visual_from_editor(Modal *m, ModalMode kind) {
    ModalText t;
    mt_init(&t, m->ed);
    SelRange r[256];
    u32 n = modal_sels(m, r, ARRAY_LEN(r), NULL);
    u32 tails[256], heads[256];
    for (u32 i = 0; i < n; i++) {
        tails[i] = sel_tail(r[i]);
        heads[i] = sel_head(r[i]);
        // The cursor is on the last character of a selection made forwards.
        if (!r[i].reversed && r[i].end > r[i].start) heads[i] = mt_prev(&t, heads[i]);
        if (r[i].reversed && r[i].end > r[i].start) tails[i] = mt_prev(&t, tails[i]);
    }
    visual_set(m, tails, heads, n);
    m->mode = kind;
    vim_visual_update(m);
}

static void visual_enter(Modal *m, ModalMode kind) {
    u32 primary, cursors[256], n = sel_cursors(m, cursors, ARRAY_LEN(cursors), &primary);
    if (kind == MODAL_VISUAL_BLOCK && n > 1) {
        cursors[0] = cursors[primary];
        n = 1;
    }
    visual_set(m, cursors, cursors, n);
    m->mode = kind;
    vim_visual_update(m);
}

static void visual_leave(Modal *m, bool collapse_to_start) {
    u32 tails[256], heads[256];
    u32 n = visual_get(m, tails, heads, ARRAY_LEN(tails));
    if (n) {
        Buffer *buf = editor_buffer(m->ed);
        m->gv_tail = buf_anchor_at(buf, tails[n - 1], BIAS_LEFT);
        m->gv_head = buf_anchor_at(buf, heads[n - 1], BIAS_LEFT);
        m->gv_set = true;
        m->last_visual = m->mode;
    }
    m->mode = MODAL_NORMAL;
    if (collapse_to_start) {
        for (u32 i = 0; i < n; i++) heads[i] = MIN(tails[i], heads[i]);
    }
    modal_set_cursors(m, heads, MAX(n, 1), n ? n - 1 : 0);
}

static void visual_motion(Modal *m, const VimMotion *mo, u32 count, bool has_count) {
    ModalText t;
    mt_init(&t, m->ed);
    u32 tails[256], heads[256];
    u32 n = visual_get(m, tails, heads, ARRAY_LEN(tails));
    if (motion_is_jump(mo) && n) modal_set_jump(m);
    for (u32 i = 0; i < n; i++) {
        u32 to;
        MotionKind kind;
        if (!motion_target(m, &t, i, heads[i], mo, count, has_count, &to, &kind)) continue;
        heads[i] = MIN(to, t.len);
    }
    visual_set(m, tails, heads, n);
    vim_visual_update(m);
}

// I and A on a block: a cursor on every row, at the left column or after the right one.
static void block_insert(Modal *m, bool append) {
    ModalText t;
    mt_init(&t, m->ed);
    ModalRange r[256];
    bool lw;
    u32 n = visual_ranges(m, r, ARRAY_LEN(r), &lw);
    u32 cursors[256];
    for (u32 i = 0; i < n; i++) cursors[i] = append ? r[i].end : r[i].start;
    visual_leave(m, true);
    if (n) modal_set_cursors(m, cursors, n, 0);
    m->block_append = true;
    m->repeatable = true;
    modal_enter_insert(m, 1);
}

static void visual_operator(Modal *m, u32 op, u32 reg, u32 count) {
    ModalRange r[256];
    bool linewise;
    u32 n = visual_ranges(m, r, ARRAY_LEN(r), &linewise);
    ModalMode kind = m->mode;
    visual_leave(m, true);
    if (kind == MODAL_VISUAL_BLOCK && (op == 'd' || op == 'y' || op == 'c')) {
        // A block goes into the register as its rows, one per line.
        ArenaMark scratch = scratch_begin(NULL);
        Str text = modal_join_ranges(m, scratch.arena, r, n);
        modal_store(m, reg, text, false, op == 'y');
        if (op == 'y') {
            modal_note_yank(m, r[0].start, r[n - 1].end);
        } else {
            m->repeatable = true;
            Replacement reps[256];
            u32 cursors[256];
            i64 shift = 0;
            for (u32 i = 0; i < n; i++) {
                reps[i] = (Replacement){r[i].start, r[i].end, S("")};
                cursors[i] = (u32)((i64)r[i].start + shift);
                shift -= (i64)(r[i].end - r[i].start);
            }
            modal_replace(m, reps, n);
            if (op == 'c') {
                modal_set_cursors(m, cursors, n, 0);
                modal_enter_insert(m, 1);
            } else {
                modal_set_cursors(m, cursors, 1, 0);
            }
        }
        scratch_end(scratch);
        return;
    }
    operate(m, op, r, n, reg, count, linewise);
}

static void visual_put(Modal *m, u32 reg) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    bool linewise;
    if (!modal_fetch(m, reg, scratch.arena, &text, &linewise)) {
        scratch_end(scratch);
        return;
    }
    ModalRange r[256];
    bool lw;
    u32 n = visual_ranges(m, r, ARRAY_LEN(r), &lw);
    Str old = range_text(m, scratch.arena, r, n, lw);
    if (lw && (!text.len || text.ptr[text.len - 1] != '\n'))
        text = str_concat(scratch.arena, text, S("\n"));
    if (!lw && linewise && text.len && text.ptr[text.len - 1] == '\n')
        text = str_concat(scratch.arena, S("\n"), text);
    visual_leave(m, true);
    modal_replace_selections_with(m, r, n, text);
    // The text replaced goes into the unnamed register, as a delete.
    modal_store(m, 0, old, lw, false);
    m->repeatable = true;
    scratch_end(scratch);
}

static ModalParse visual_step(Modal *m, const u32 *k, u32 n) {
    u32 i = 0;
    u32 count = parse_count(k, n, &i);
    u32 reg = 0;
    if (i < n && k[i] == '"') {
        if (i + 1 >= n) return PARSE_WAIT;
        reg = k[i + 1];
        if (!modal_register_name(reg)) return PARSE_BAD;
        i += 2;
        u32 more = parse_count(k, n, &i);
        if (more) count = count ? count * more : more;
    }
    if (i >= n) return PARSE_WAIT;
    bool has_count = count > 0;
    u32 c = MAX(count, 1);
    u32 key = k[i];
    ModalMode kind = m->mode;
    // Two-key commands.
    if (key == 'g' || key == 'i' || key == 'a' || key == 'r') {
        if (i + 1 >= n) return PARSE_WAIT;
        u32 next = k[i + 1];
        if (key == 'i' || key == 'a') {
            ModalRange obj;
            u32 tails[256], heads[256];
            u32 sels = visual_get(m, tails, heads, ARRAY_LEN(tails));
            modal_run_begin(m);
            for (u32 s = 0; s < sels; s++) {
                if (!modal_text_object(m, heads[s], next, key == 'i', c, &obj)) continue;
                if (obj.end <= obj.start) continue;
                ModalText t;
                mt_init(&t, m->ed);
                // A cursor alone takes the object; a selection grows to take it in.
                tails[s] =
                    tails[s] == heads[s] ? obj.start : MIN(MIN(tails[s], heads[s]), obj.start);
                heads[s] = mt_prev(&t, obj.end);
                if (obj.linewise && m->mode == MODAL_VISUAL) m->mode = MODAL_VISUAL_LINE;
            }
            visual_set(m, tails, heads, sels);
            vim_visual_update(m);
            modal_run_end(m, count);
            return PARSE_DONE;
        }
        if (key == 'r') {
            if (next == MODAL_KEY_ESCAPE) return PARSE_BAD;
            ModalRange r[256];
            bool lw;
            u32 cnt = visual_ranges(m, r, ARRAY_LEN(r), &lw);
            modal_run_begin(m);
            visual_leave(m, true);
            ArenaMark scratch = scratch_begin(NULL);
            ModalText t;
            mt_init(&t, m->ed);
            Replacement reps[256];
            u8 enc[4];
            u32 len = utf8_encode(next, enc);
            for (u32 s = 0; s < cnt; s++) {
                ByteBuf b = {0};
                for (u32 at = r[s].start; at < r[s].end; at = mt_next(&t, at)) {
                    if (mt_byte(&t, at) == '\n')
                        array_push(&b, (u8)'\n');
                    else
                        array_append(&b, enc, len);
                }
                reps[s] =
                    (Replacement){r[s].start, r[s].end,
                                  str_dup(scratch.arena, (Str){(const char *)b.items, b.len})};
                array_free(&b);
            }
            modal_replace(m, reps, cnt);
            scratch_end(scratch);
            m->repeatable = true;
            modal_run_end(m, count);
            return PARSE_DONE;
        }
        // g
        u32 op = next == '~'   ? '~'
                 : next == 'u' ? 'u'
                 : next == 'U' ? 'U'
                 : next == 'c' ? 'C'
                 : next == 'J' ? 'J'
                               : 0;
        if (op) {
            modal_run_begin(m);
            visual_operator(m, op, reg, c);
            modal_run_end(m, count);
            return PARSE_DONE;
        }
        if (next == 'v') {
            modal_run_begin(m);
            modal_run_end(m, count);
            return PARSE_DONE;
        }
        // Otherwise a g motion.
    }
    switch (key) {
    case MODAL_KEY_ESCAPE:
    case MODAL_CTRL('c'):
        modal_run_begin(m);
        visual_leave(m, false);
        modal_run_end(m, 0);
        return PARSE_DONE;
    case 'v':
    case 'V':
    case MODAL_CTRL('v'): {
        ModalMode want = key == 'v'   ? MODAL_VISUAL
                         : key == 'V' ? MODAL_VISUAL_LINE
                                      : MODAL_VISUAL_BLOCK;
        modal_run_begin(m);
        if (want == kind) {
            visual_leave(m, false);
        } else {
            if (want == MODAL_VISUAL_BLOCK && m->vtail.len > 1) {
                u32 tails[256], heads[256];
                u32 sels = visual_get(m, tails, heads, ARRAY_LEN(tails));
                visual_set(m, &tails[sels - 1], &heads[sels - 1], 1);
            }
            m->mode = want;
            vim_visual_update(m);
        }
        m->keep_column = true;
        modal_run_end(m, 0);
        return PARSE_DONE;
    }
    case 'o':
    case 'O': {
        u32 tails[256], heads[256];
        u32 sels = visual_get(m, tails, heads, ARRAY_LEN(tails));
        visual_set(m, heads, tails, sels);
        vim_visual_update(m);
        return PARSE_DONE;
    }
    case 'd':
    case 'x':
    case MODAL_KEY_DELETE:
    case 'y':
    case 'c':
    case 's':
    case '>':
    case '<':
    case '~':
    case 'u':
    case 'U':
    case 'J':
    case 'D':
    case 'X':
    case 'Y':
    case 'C':
    case 'S':
    case 'R': {
        u32 op = key == 'x' || key == MODAL_KEY_DELETE ? 'd' : key == 's' ? 'c' : key;
        if (key == 'D' || key == 'X' || key == 'Y' || key == 'C' || key == 'S' || key == 'R') {
            if (kind == MODAL_VISUAL_BLOCK && (key == 'D' || key == 'X' || key == 'C')) {
                m->goals_valid = true;
                set_goal(m, 0, UINT32_MAX);
            } else {
                m->mode = MODAL_VISUAL_LINE;
            }
            op = key == 'Y' ? 'y' : key == 'D' || key == 'X' ? 'd' : 'c';
        }
        modal_run_begin(m);
        visual_operator(m, op, reg, c);
        modal_run_end(m, count);
        return PARSE_DONE;
    }
    case 'p':
    case 'P':
        modal_run_begin(m);
        visual_put(m, reg);
        modal_run_end(m, count);
        return PARSE_DONE;
    case 'I':
    case 'A':
        modal_run_begin(m);
        if (kind == MODAL_VISUAL_BLOCK) {
            block_insert(m, key == 'A');
        } else {
            ModalRange r[256];
            bool lw;
            u32 cnt = visual_ranges(m, r, ARRAY_LEN(r), &lw);
            visual_leave(m, true);
            if (cnt) {
                u32 at = key == 'I' ? r[0].start : r[cnt - 1].end;
                if (lw && key == 'A' && at > 0) at--;
                modal_set_cursors(m, &at, 1, 0);
            }
            modal_enter_insert(m, 1);
        }
        modal_run_end(m, count);
        return PARSE_DONE;
    case ':': {
        visual_leave(m, false);
        m->before_command = MODAL_NORMAL;
        m->command_kind = ':';
        array_clear(&m->command);
        array_append(&m->command, (const u8 *)"'<,'>", 5);
        array_clear(&m->command_prefix);
        m->mode = MODAL_COMMAND;
        return PARSE_DONE;
    }
    default:
        break;
    }
    VimMotion mo;
    u32 at = i;
    ModalParse p = parse_motion(k, n, &at, &mo);
    if (p != PARSE_DONE) return p;
    if (at != n) return PARSE_BAD;
    if (mo.key == SEARCH_FORWARD || mo.key == SEARCH_BACKWARD || mo.key == '/' || mo.key == '?')
        modal_set_jump(m);
    modal_run_begin(m);
    visual_motion(m, &mo, count, has_count);
    if (!motion_is_vertical(&mo) && mo.key != '$' && mo.key != MODAL_KEY_END)
        m->keep_column = false;
    modal_run_end(m, count);
    return PARSE_DONE;
}

// --- Normal mode ------------------------------------------------------------------------

static void open_command_line(Modal *m, u32 kind, Str prefix, Str text) {
    m->before_command = m->mode;
    m->command_kind = kind;
    array_clear(&m->command);
    array_append(&m->command, (const u8 *)text.ptr, text.len);
    array_clear(&m->command_prefix);
    array_append(&m->command_prefix, (const u8 *)prefix.ptr, prefix.len);
    m->mode = MODAL_COMMAND;
}

static void move_cursors(Modal *m, const VimMotion *mo, u32 count, bool has_count) {
    ModalText t;
    mt_init(&t, m->ed);
    u32 primary, cursors[256], n = sel_cursors(m, cursors, ARRAY_LEN(cursors), &primary);
    u32 before = n ? cursors[primary] : 0;
    bool moved = false;
    for (u32 i = 0; i < n; i++) {
        u32 to;
        MotionKind kind;
        if (!motion_target(m, &t, i, cursors[i], mo, count, has_count, &to, &kind)) continue;
        cursors[i] = MIN(to, t.len);
        moved = true;
    }
    if (!moved) return;
    // Where the jump left from, once the motion has read the place before the last one ('').
    if (motion_is_jump(mo)) {
        m->jump = buf_anchor_at(editor_buffer(m->ed), before, BIAS_LEFT);
        m->jump_set = true;
    }
    modal_set_cursors(m, cursors, n, primary);
}

// The ranges an operator takes at every cursor along a motion or a text object.
static u32 operator_ranges(Modal *m, u32 op, const u32 *k, u32 n, u32 *i, u32 count, bool has_count,
                           ModalRange *out, bool *linewise, ModalParse *parse) {
    ModalText t;
    mt_init(&t, m->ed);
    u32 primary, cursors[256], cn = sel_cursors(m, cursors, ARRAY_LEN(cursors), &primary);
    *parse = PARSE_DONE;
    if (*i >= n) {
        *parse = PARSE_WAIT;
        return 0;
    }
    u32 key = k[*i];
    // dd, cc, yy, >>, <<, g~~, guu, gUU, gcc: count lines.
    u32 same = op == 'C' ? 'c' : op == '~' ? '~' : op == 'u' ? 'u' : op == 'U' ? 'U' : op;
    if (key == same || (op != 'd' && op != 'c' && op != 'y' && op != '>' && op != '<' &&
                        key == 'g' && *i + 1 < n && k[*i + 1] == same)) {
        *i += key == same ? 1 : 2;
        *linewise = true;
        u32 c = MAX(count, 1);
        for (u32 s = 0; s < cn; s++) {
            u32 row = mt_row(&t, cursors[s]);
            u32 last = MIN(row + c - 1, mt_rows(&t) - 1);
            out[s] = (ModalRange){mt_line_start(&t, row), mt_line_next(&t, last), true};
        }
        return cn;
    }
    if (key == 'g' && *i + 1 >= n) {
        *parse = PARSE_WAIT;
        return 0;
    }
    if (key == 'i' || key == 'a') {
        if (*i + 1 >= n) {
            *parse = PARSE_WAIT;
            return 0;
        }
        u32 obj = k[*i + 1];
        *i += 2;
        u32 got = 0;
        *linewise = false;
        for (u32 s = 0; s < cn; s++) {
            ModalRange r;
            if (!modal_text_object(m, cursors[s], obj, key == 'i', count, &r)) continue;
            out[got++] = r;
            if (r.linewise) *linewise = true;
        }
        if (!got) *parse = PARSE_BAD;
        return got;
    }
    if (key == '/' || key == '?') {
        // The motion is a search typed on the command line.
        *parse = PARSE_WAIT;
        return 0;
    }
    VimMotion mo;
    ModalParse p = parse_motion(k, n, i, &mo);
    if (p != PARSE_DONE) {
        *parse = p;
        return 0;
    }
    // cw on a word changes to its end, as ce does.
    if (op == 'c' && !mo.g && (mo.key == 'w' || mo.key == 'W')) {
        bool all_words = true;
        for (u32 s = 0; s < cn; s++)
            if (mt_kind(&t, cursors[s], false) == KIND_BLANK ||
                mt_kind(&t, cursors[s], false) == KIND_EOL)
                all_words = false;
        if (all_words) mo.key = mo.key == 'w' ? 'e' : 'E';
    }
    if (motion_is_jump(&mo)) modal_set_jump(m);
    u32 got = 0;
    *linewise = false;
    for (u32 s = 0; s < cn; s++) {
        u32 to;
        MotionKind kind;
        u32 from = cursors[s];
        if (!motion_target(m, &t, s, from, &mo, count, has_count, &to, &kind)) continue;
        // e from the end of a word goes on to the next one; ce from there changes one character.
        if (op == 'c' && (mo.key == 'e' || mo.key == 'E') && !mo.g && count <= 1) {
            u32 next = mt_next(&t, from);
            if (next >= t.len ||
                mt_kind(&t, next, mo.key == 'E') != mt_kind(&t, from, mo.key == 'E'))
                to = from;
        }
        ModalRange r = motion_range(&t, from, to, kind, !mo.g && (mo.key == 'w' || mo.key == 'W'));
        if (r.linewise) *linewise = true;
        out[got++] = r;
    }
    if (!got) *parse = PARSE_BAD;
    return got;
}

static void start_macro(Modal *m, u32 reg) {
    m->recording = reg;
    array_clear(&m->macro);
    modal_message(m, "recording @%c", (char)reg);
}

static void stop_macro(Modal *m) {
    // The q that stopped it is the last key recorded.
    if (m->macro.len) m->macro.len--;
    Str keys = (Str){(const char *)m->macro.items, m->macro.len};
    modal_set_register(m->sh, m->recording, keys, false); // a capital letter appends
    m->recording = 0;
    array_clear(&m->macro);
}

static void play_macro(Modal *m, u32 reg, u32 count) {
    Str keys;
    bool lw;
    if (reg == '@') reg = m->sh->last_macro;
    if (!reg) return;
    m->sh->last_macro = reg;
    ArenaMark scratch = scratch_begin(NULL);
    if (reg == ':') {
        if (modal_register(m->sh, ':', &keys, &lw)) {
            Str copy = str_dup(scratch.arena, keys);
            for (u32 i = 0; i < MAX(count, 1); i++) modal_ex(m, copy);
        }
    } else if (!modal_register(m->sh, reg, &keys, &lw)) {
        modal_message(m, "register %c is empty", (char)reg);
    } else {
        Str copy = str_dup(scratch.arena, keys);
        for (u32 i = 0; i < MAX(count, 1); i++) modal_replay(m, copy);
    }
    scratch_end(scratch);
}

static ModalParse normal_step(Modal *m, const u32 *k, u32 n) {
    u32 i = 0;
    u32 count = parse_count(k, n, &i);
    u32 reg = 0;
    if (i < n && k[i] == '"') {
        if (i + 1 >= n) return PARSE_WAIT;
        reg = k[i + 1];
        if (!modal_register_name(reg)) return PARSE_BAD;
        i += 2;
        u32 more = parse_count(k, n, &i);
        if (more) count = count ? count * more : more;
    }
    if (i >= n) return PARSE_WAIT;
    bool has_count = count > 0;
    u32 c = MAX(count, 1);
    u32 key = k[i];
    u32 next = i + 1 < n ? k[i + 1] : 0;
    bool two = i + 1 < n;

    // Operators.
    u32 op = 0;
    u32 after = i + 1;
    if (key == 'd' || key == 'c' || key == 'y' || key == '>' || key == '<') {
        op = key;
    } else if (key == 'g' && two && (next == '~' || next == 'u' || next == 'U' || next == 'c')) {
        op = next == 'c' ? 'C' : next;
        after = i + 2;
    }
    if (op) {
        m->mode = MODAL_OPERATOR;
        u32 at = after;
        u32 more = parse_count(k, n, &at);
        u32 total = more ? (count ? count * more : more) : count;
        if (at < n && (k[at] == '/' || k[at] == '?')) {
            // d/pattern: the command line, then the search as the motion.
            Str prefix = (Str){0};
            ArenaMark scratch = scratch_begin(NULL);
            ByteBuf b = {0};
            for (u32 j = 0; j < at; j++) {
                u8 enc[4];
                array_append(&b, enc, utf8_encode(k[j], enc));
            }
            prefix = str_dup(scratch.arena, (Str){(const char *)b.items, b.len});
            array_free(&b);
            open_command_line(m, k[at], prefix, S(""));
            m->before_command = MODAL_OPERATOR;
            scratch_end(scratch);
            return PARSE_DONE;
        }
        if (at < n && k[at] == MODAL_KEY_ESCAPE) {
            m->mode = MODAL_NORMAL;
            return PARSE_BAD;
        }
        ModalRange r[256];
        bool linewise = false;
        ModalParse p;
        u32 got = operator_ranges(m, op, k, n, &at, total, total > 0, r, &linewise, &p);
        if (p == PARSE_WAIT) return PARSE_WAIT;
        m->mode = MODAL_NORMAL;
        if (p == PARSE_BAD || at != n) return PARSE_BAD;
        modal_run_begin(m);
        operate(m, op, r, got, reg, (op == '>' || op == '<') ? 1 : MAX(total, 1), linewise);
        modal_run_end(m, count);
        return PARSE_DONE;
    }

    // Commands with a character after them.
    if (key_in(key, "rmq@")) {
        if (key == 'q' && m->recording) {
            stop_macro(m);
            return PARSE_DONE;
        }
        if (!two) return PARSE_WAIT;
        if (next == MODAL_KEY_ESCAPE) return PARSE_BAD;
        modal_run_begin(m);
        switch (key) {
        case 'r':
            replace_chars(m, next, c);
            break;
        case 'm':
            if (next >= 'a' && next <= 'z') {
                m->marks[next - 'a'] =
                    buf_anchor_at(editor_buffer(m->ed), sel_head(editor_primary(m->ed)), BIAS_LEFT);
                m->marks_set |= 1u << (next - 'a');
            } else if (next == '\'' || next == '`') {
                modal_set_jump(m);
            }
            break;
        case 'q':
            if ((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z') ||
                (next >= '0' && next <= '9') || next == '"')
                start_macro(m, next);
            break;
        case '@':
            play_macro(m, next, c);
            break;
        default:
            break;
        }
        modal_run_end(m, count);
        return PARSE_DONE;
    }

    if (key == 'g' || key == 'z' || key == 'Z' || key == MODAL_CTRL('w') || key == '[' ||
        key == ']') {
        if (!two) return PARSE_WAIT;
        if (i + 2 != n) return PARSE_BAD;
        const char *action = NULL;
        bool done = true;
        modal_run_begin(m);
        if (key == 'g') {
            switch (next) {
            case 'J':
                join_lines(m, c, false);
                break;
            case 'v':
                if (m->gv_set) {
                    Buffer *buf = editor_buffer(m->ed);
                    u32 a = buf_anchor_offset(buf, m->gv_tail),
                        b = buf_anchor_offset(buf, m->gv_head);
                    visual_set(m, &a, &b, 1);
                    m->mode = m->last_visual ? m->last_visual : MODAL_VISUAL;
                    vim_visual_update(m);
                }
                break;
            case 'p':
            case 'P':
                modal_paste(m, reg, next == 'P', c, true);
                m->repeatable = true;
                break;
            case 'I': {
                ModalText t;
                mt_init(&t, m->ed);
                u32 primary, cursors[256],
                    cn = sel_cursors(m, cursors, ARRAY_LEN(cursors), &primary);
                for (u32 s = 0; s < cn; s++) cursors[s] = mt_line_start(&t, mt_row(&t, cursors[s]));
                modal_set_cursors(m, cursors, cn, primary);
                m->repeatable = true;
                modal_enter_insert(m, c);
                break;
            }
            case 'i':
                if (m->last_edit_set) {
                    u32 at = buf_anchor_offset(editor_buffer(m->ed), m->last_edit);
                    modal_set_cursors(m, &at, 1, 0);
                }
                m->repeatable = true;
                modal_enter_insert(m, c);
                break;
            case 'd':
                action = "go-to-definition";
                break;
            case 'D':
                action = "go-to-type-definition";
                break;
            case 'r':
                action = "find-references";
                break;
            case 'x':
                action = "open-link";
                break;
            case 't':
                action = "next-tab";
                break;
            case 'T':
                action = "previous-tab";
                break;
            default:
                done = false;
                break;
            }
        } else if (key == 'z') {
            switch (next) {
            case 'z':
            case '.':
            case 't':
            case MODAL_KEY_ENTER:
            case 'b':
            case '-':
                if (m->sh->host.scroll)
                    m->sh->host.scroll(m->sh->host.user,
                                       next == 'z' || next == '.'   ? MODAL_SCROLL_CENTER
                                       : next == 'b' || next == '-' ? MODAL_SCROLL_BOTTOM
                                                                    : MODAL_SCROLL_TOP);
                break;
            case 'a':
            case 'c':
            case 'o':
                editor_toggle_fold(m->ed);
                break;
            default:
                done = false;
                break;
            }
        } else if (key == 'Z') {
            if (next == 'Z') {
                modal_action(m, "save");
                modal_action(m, "close-tab");
            } else if (next == 'Q') {
                modal_action(m, "close-tab");
            } else {
                done = false;
            }
        } else if (key == MODAL_CTRL('w')) {
            switch (next) {
            case 's':
            case 'S':
            case MODAL_CTRL('s'):
                action = "split-down";
                break;
            case 'v':
            case MODAL_CTRL('v'):
                action = "split-right";
                break;
            case 'w':
            case 'W':
            case 'h':
            case 'j':
            case 'k':
            case 'l':
            case 'p':
            case MODAL_CTRL('w'):
                action = "focus-next-pane";
                break;
            case 'c':
            case 'q':
                action = "close-tab";
                break;
            case 'o':
                action = "close-other-tabs";
                break;
            default:
                done = false;
                break;
            }
        } else {
            bool forward = key == ']';
            switch (next) {
            case 'd':
                action = forward ? "next-problem" : "previous-problem";
                break;
            case 'c':
                action = forward ? "git-next-change" : "git-previous-change";
                break;
            default:
                done = false;
                break;
            }
        }
        if (action) modal_action(m, action);
        if (!done && key == 'g') {
            // A g motion.
            modal_run_end(m, count);
            VimMotion mo;
            u32 at = i;
            if (parse_motion(k, n, &at, &mo) != PARSE_DONE || at != n) return PARSE_BAD;
            modal_run_begin(m);
            move_cursors(m, &mo, count, has_count);
            if (motion_is_vertical(&mo)) m->keep_column = true;
            modal_run_end(m, count);
            return PARSE_DONE;
        }
        modal_run_end(m, count);
        return done ? PARSE_DONE : PARSE_BAD;
    }

    if (i + 1 != n && !key_in(key, "fFtT`'")) return PARSE_BAD;

    // Commands of one key.
    ModalText t;
    mt_init(&t, m->ed);
    switch (key) {
    case 'x':
    case MODAL_KEY_DELETE:
    case 'X':
    case 's':
    case 'S':
    case 'D':
    case 'C':
    case 'Y': {
        // Shorthands: x is dl, X dh, s cl, S cc, D d$, C c$, Y yy.
        static const char from_k[] = "xXsSDCY";
        static const char *const to_k[] = {"dl", "dh", "cl", "cc", "d$", "c$", "yy"};
        u32 which = key == MODAL_KEY_DELETE ? 0 : (u32)(strchr(from_k, (int)key) - from_k);
        u32 keys[8];
        u32 kn = 0;
        for (const char *p = to_k[which]; *p; p++) keys[kn++] = (u32)*p;
        u32 at = 1;
        ModalRange r[256];
        bool linewise = false;
        ModalParse p;
        u32 got = operator_ranges(m, keys[0], keys, kn, &at, count, has_count, r, &linewise, &p);
        if (p != PARSE_DONE) return PARSE_BAD;
        modal_run_begin(m);
        if (got) operate(m, keys[0], r, got, reg, c, linewise);
        if (key == 'x' || key == 'X' || key == MODAL_KEY_DELETE || key == 's' || key == 'D' ||
            key == 'C' || key == 'S')
            m->repeatable = true;
        modal_run_end(m, count);
        return PARSE_DONE;
    }
    case 'p':
    case 'P':
        modal_run_begin(m);
        modal_paste(m, reg, key == 'P', c, false);
        m->repeatable = true;
        modal_run_end(m, count);
        return PARSE_DONE;
    case 'J':
        modal_run_begin(m);
        join_lines(m, c, true);
        modal_run_end(m, count);
        return PARSE_DONE;
    case 'u':
    case MODAL_CTRL('r'):
        modal_run_begin(m);
        for (u32 j = 0; j < c; j++) {
            if (key == 'u')
                editor_undo(m->ed);
            else
                editor_redo(m->ed);
        }
        {
            // The cursor goes to the start of what changed, and nothing stays selected.
            u32 at = editor_primary(m->ed).start;
            modal_set_cursors(m, &at, 1, 0);
        }
        modal_run_end(m, count);
        return PARSE_DONE;
    case '.': {
        if (!m->sh->last_change.len) return PARSE_DONE;
        ArenaMark scratch = scratch_begin(NULL);
        u32 times = has_count ? count : m->sh->last_change_count;
        Str keys = str_dup(scratch.arena,
                           (Str){(const char *)m->sh->last_change.items, m->sh->last_change.len});
        if (times) keys = str_fmt(scratch.arena, "%u%.*s", times, STR_ARG(keys));
        bool was = m->replaying_change;
        m->replaying_change = true;
        modal_replay(m, keys);
        m->replaying_change = was;
        if (has_count) m->sh->last_change_count = count;
        scratch_end(scratch);
        return PARSE_DONE;
    }
    case 'i':
    case 'a':
    case 'I':
    case 'A':
    case 'o':
    case 'O': {
        modal_run_begin(m);
        u32 primary, cursors[256], cn = sel_cursors(m, cursors, ARRAY_LEN(cursors), &primary);
        if (key == 'o' || key == 'O') {
            editor_insert_line(m->ed, key == 'O');
            m->insert_lines = true;
        } else {
            for (u32 s = 0; s < cn; s++) {
                u32 row = mt_row(&t, cursors[s]);
                if (key == 'a' && cursors[s] < mt_line_end(&t, row))
                    cursors[s] = mt_next(&t, cursors[s]);
                if (key == 'I') cursors[s] = mt_first_nonblank(&t, row);
                if (key == 'A') cursors[s] = mt_line_end(&t, row);
            }
            modal_set_cursors(m, cursors, cn, primary);
        }
        m->repeatable = true;
        modal_enter_insert(m, c);
        modal_run_end(m, count);
        return PARSE_DONE;
    }
    case 'R':
        modal_run_begin(m);
        m->repeatable = true;
        modal_enter_insert(m, 1);
        m->mode = MODAL_REPLACE;
        modal_run_end(m, count);
        return PARSE_DONE;
    case 'v':
    case 'V':
    case MODAL_CTRL('v'):
        modal_run_begin(m);
        visual_enter(m, key == 'v'   ? MODAL_VISUAL
                        : key == 'V' ? MODAL_VISUAL_LINE
                                     : MODAL_VISUAL_BLOCK);
        if (has_count && key == 'V' && count > 1) {
            VimMotion down = {'j', 0, false};
            visual_motion(m, &down, count - 1, true);
        }
        modal_run_end(m, count);
        return PARSE_DONE;
    case '~':
        modal_run_begin(m);
        swap_case_chars(m, c);
        modal_run_end(m, count);
        return PARSE_DONE;
    case MODAL_CTRL('a'):
    case MODAL_CTRL('x'):
        modal_run_begin(m);
        if (modal_increment(m, key == MODAL_CTRL('a') ? (i64)c : -(i64)c)) m->repeatable = true;
        modal_run_end(m, count);
        return PARSE_DONE;
    case ':': {
        Str range = S("");
        ArenaMark scratch = scratch_begin(NULL);
        if (has_count) range = count > 1 ? str_fmt(scratch.arena, ".,.+%u", count - 1) : S(".");
        open_command_line(m, ':', S(""), range);
        scratch_end(scratch);
        return PARSE_DONE;
    }
    case '/':
    case '?':
        open_command_line(m, key, S(""), S(""));
        return PARSE_DONE;
    case '&':
        modal_run_begin(m);
        modal_ex(m, S("s"));
        m->repeatable = true;
        modal_run_end(m, count);
        return PARSE_DONE;
    case MODAL_CTRL('o'):
        modal_action(m, "go-back");
        return PARSE_DONE;
    case MODAL_KEY_TAB:
        modal_action(m, "go-forward");
        return PARSE_DONE;
    case MODAL_CTRL('e'):
        modal_action(m, "scroll-down");
        return PARSE_DONE;
    case MODAL_CTRL('y'):
        modal_action(m, "scroll-up");
        return PARSE_DONE;
    case MODAL_CTRL(']'):
        modal_action(m, "go-to-definition");
        return PARSE_DONE;
    case 'K':
        modal_action(m, "hover");
        return PARSE_DONE;
    case MODAL_KEY_ESCAPE:
        modal_run_begin(m);
        if (editor_sel_count(m->ed) > 1) editor_collapse(m->ed);
        modal_run_end(m, 0);
        return PARSE_DONE;
    default:
        break;
    }

    VimMotion mo;
    u32 at = i;
    ModalParse p = parse_motion(k, n, &at, &mo);
    if (p != PARSE_DONE) return p;
    if (at != n) return PARSE_BAD;
    modal_run_begin(m);
    move_cursors(m, &mo, count, has_count);
    modal_run_end(m, count);
    return PARSE_DONE;
}

ModalParse vim_step(Modal *m) {
    u32 keys[512];
    u32 n =
        modal_keys((Str){(const char *)m->pending.items, m->pending.len}, keys, ARRAY_LEN(keys));
    if (!n) return PARSE_WAIT;
    // Escape drops what is pending.
    if (keys[n - 1] == MODAL_KEY_ESCAPE && (n > 1 || m->mode == MODAL_OPERATOR)) {
        if (m->mode == MODAL_OPERATOR) m->mode = MODAL_NORMAL;
        return PARSE_BAD;
    }
    bool visual =
        m->mode == MODAL_VISUAL || m->mode == MODAL_VISUAL_LINE || m->mode == MODAL_VISUAL_BLOCK;
    ModalParse r = visual ? visual_step(m, keys, n) : normal_step(m, keys, n);
    if (r == PARSE_BAD && m->mode == MODAL_OPERATOR) m->mode = MODAL_NORMAL;
    return r;
}
