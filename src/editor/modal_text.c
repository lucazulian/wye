// The text as the modal interpreter reads it: characters, lines, words, and the motions and
// text objects made of them. Offsets are bytes; a character is a code point.
#include "editor/modal_internal.h"

#include "base/utf8.h"
#include "language/language.h"

#include <string.h>

void mt_init(ModalText *t, const Editor *ed) {
    t->rope = buf_text(editor_buffer(ed));
    t->len = rope_len(t->rope);
    t->base = t->n = 0;
}

int mt_byte(ModalText *t, u32 offset) {
    if (offset >= t->len) return -1;
    if (offset < t->base || offset >= t->base + t->n) {
        // A window around the offset, since motions read both ways.
        t->base = offset > sizeof t->buf / 2 ? offset - (u32)sizeof t->buf / 2 : 0;
        u32 end = MIN(t->len, t->base + (u32)sizeof t->buf);
        t->n = rope_read(t->rope, t->base, end, t->buf);
    }
    return (u8)t->buf[offset - t->base];
}

u32 mt_char(ModalText *t, u32 offset) {
    u8 bytes[4];
    u32 n = 0;
    for (; n < 4; n++) {
        int b = mt_byte(t, offset + n);
        if (b < 0) break;
        bytes[n] = (u8)b;
    }
    if (!n) return 0;
    u32 cp;
    bool valid;
    utf8_decode(bytes, n, &cp, &valid);
    return valid ? cp : bytes[0];
}

u32 mt_next(ModalText *t, u32 offset) {
    if (offset >= t->len) return t->len;
    offset++;
    while (offset < t->len && (mt_byte(t, offset) & 0xC0) == 0x80) offset++;
    return offset;
}

u32 mt_prev(ModalText *t, u32 offset) {
    if (offset == 0) return 0;
    offset--;
    while (offset > 0 && (mt_byte(t, offset) & 0xC0) == 0x80) offset--;
    return offset;
}

CharKind mt_kind(ModalText *t, u32 offset, bool big) {
    int c = mt_byte(t, offset);
    if (c < 0 || c == '\n') return KIND_EOL;
    if (c == ' ' || c == '\t' || c == '\r') return KIND_BLANK;
    if (big) return KIND_WORD;
    if (c >= 0x80 || c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
        (c >= 'A' && c <= 'Z'))
        return KIND_WORD;
    return KIND_PUNCT;
}

u32 mt_row(ModalText *t, u32 offset) {
    return MIN(rope_offset_to_point(t->rope, MIN(offset, t->len)).row, mt_rows(t) - 1);
}

u32 mt_raw_row(ModalText *t, u32 offset) {
    return rope_offset_to_point(t->rope, MIN(offset, t->len)).row;
}

// As Vim and Helix count them: the empty row after a final line break is no line.
u32 mt_rows(ModalText *t) {
    u32 rows = rope_line_count(t->rope);
    if (rows > 1 && t->len && mt_byte(t, t->len - 1) == '\n') rows--;
    return rows;
}

u32 mt_line_start(ModalText *t, u32 row) {
    return rope_line_start(t->rope, row);
}

u32 mt_line_end(ModalText *t, u32 row) {
    return rope_line_end(t->rope, row);
}

u32 mt_line_next(ModalText *t, u32 row) {
    u32 end = mt_line_end(t, row);
    return end < t->len ? end + 1 : end;
}

u32 mt_first_nonblank(ModalText *t, u32 row) {
    u32 at = mt_line_start(t, row), end = mt_line_end(t, row);
    while (at < end && mt_kind(t, at, false) == KIND_BLANK) at++;
    return at;
}

u32 mt_last_char(ModalText *t, u32 row) {
    u32 start = mt_line_start(t, row), end = mt_line_end(t, row);
    return end > start ? mt_prev(t, end) : start;
}

bool mt_row_blank(ModalText *t, u32 row) {
    return mt_first_nonblank(t, row) == mt_line_end(t, row);
}

u32 mt_column(ModalText *t, u32 offset) {
    u32 at = mt_line_start(t, mt_row(t, offset)), col = 0;
    while (at < offset) {
        at = mt_next(t, at);
        col++;
    }
    return col;
}

u32 mt_at_column(ModalText *t, u32 row, u32 c) {
    u32 at = mt_line_start(t, row), end = mt_line_end(t, row);
    while (c-- > 0 && at < end) at = mt_next(t, at);
    return at;
}

Str mt_read(ModalText *t, Arena *arena, u32 start, u32 end) {
    end = MIN(end, t->len);
    start = MIN(start, end);
    char *p = arena_push(arena, (usize)(end - start) + 1, 1);
    u32 n = rope_read(t->rope, start, end, p);
    p[n] = 0;
    return (Str){p, n};
}

// --- words --------------------------------------------------------------------------

static bool is_space(CharKind k) {
    return k == KIND_BLANK || k == KIND_EOL;
}

// An empty line counts as a word for w and b.
static bool empty_line_at(ModalText *t, u32 offset) {
    return mt_byte(t, offset) == '\n' && (offset == 0 || mt_byte(t, offset - 1) == '\n');
}

u32 mt_word_forward(ModalText *t, u32 offset, bool big) {
    if (offset >= t->len) return t->len;
    CharKind k = mt_kind(t, offset, big);
    if (!is_space(k))
        while (offset < t->len && mt_kind(t, offset, big) == k) offset = mt_next(t, offset);
    while (offset < t->len) {
        CharKind c = mt_kind(t, offset, big);
        if (c == KIND_BLANK) {
            offset++;
        } else if (c == KIND_EOL) {
            offset++;
            if (empty_line_at(t, offset)) break;
        } else {
            break;
        }
    }
    return offset;
}

u32 mt_word_end(ModalText *t, u32 offset, bool big) {
    offset = mt_next(t, offset);
    while (offset < t->len && is_space(mt_kind(t, offset, big))) offset = mt_next(t, offset);
    if (offset >= t->len) return t->len ? mt_prev(t, t->len) : 0;
    CharKind k = mt_kind(t, offset, big);
    for (;;) {
        u32 next = mt_next(t, offset);
        if (next >= t->len || mt_kind(t, next, big) != k) break;
        offset = next;
    }
    return offset;
}

u32 mt_word_back(ModalText *t, u32 offset, bool big) {
    if (offset == 0) return 0;
    offset = mt_prev(t, offset);
    while (offset > 0 && is_space(mt_kind(t, offset, big))) {
        if (empty_line_at(t, offset)) return offset;
        offset = mt_prev(t, offset);
    }
    CharKind k = mt_kind(t, offset, big);
    while (offset > 0 && mt_kind(t, mt_prev(t, offset), big) == k) offset = mt_prev(t, offset);
    return offset;
}

u32 mt_word_end_back(ModalText *t, u32 offset, bool big) {
    CharKind k = mt_kind(t, offset, big);
    if (!is_space(k)) {
        while (offset > 0 && mt_kind(t, offset, big) == k) offset = mt_prev(t, offset);
        if (mt_kind(t, offset, big) == k) return 0;
    }
    while (offset > 0 && is_space(mt_kind(t, offset, big))) {
        if (empty_line_at(t, offset)) return offset;
        offset = mt_prev(t, offset);
    }
    return offset;
}

// --- lines, characters, brackets ----------------------------------------------------

u32 mt_paragraph(ModalText *t, u32 offset, bool forward) {
    u32 rows = mt_rows(t), row = mt_row(t, offset);
    if (forward) {
        while (row + 1 < rows && mt_line_start(t, row) == mt_line_end(t, row)) row++;
        while (row + 1 < rows && mt_line_start(t, row) != mt_line_end(t, row)) row++;
        if (mt_line_start(t, row) != mt_line_end(t, row)) return t->len;
        return mt_line_start(t, row);
    }
    while (row > 0 && mt_line_start(t, row) == mt_line_end(t, row)) row--;
    while (row > 0 && mt_line_start(t, row) != mt_line_end(t, row)) row--;
    return mt_line_start(t, row);
}

static u32 fold_ascii(u32 c) {
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

bool mt_find_char(ModalText *t, u32 offset, u32 ch, bool forward, bool till, u32 count,
                  bool ignore_case, u32 *out) {
    u32 row = mt_row(t, offset);
    u32 start = mt_line_start(t, row), end = mt_line_end(t, row);
    u32 at = offset;
    while (count > 0) {
        if (forward) {
            at = mt_next(t, at);
            if (at >= end) return false;
        } else {
            if (at <= start) return false;
            at = mt_prev(t, at);
        }
        u32 c = mt_char(t, at);
        if (c == ch || (ignore_case && fold_ascii(c) == fold_ascii(ch))) count--;
    }
    *out = till ? (forward ? mt_prev(t, at) : mt_next(t, at)) : at;
    return true;
}

static const char k_open[] = "([{", k_close[] = ")]}";

bool mt_match_bracket(ModalText *t, u32 offset, u32 *out) {
    u32 end = mt_line_end(t, mt_row(t, offset));
    u32 at = offset;
    const char *open = NULL, *close = NULL;
    for (; at < end; at++) {
        int c = mt_byte(t, at);
        if (c <= 0) continue;
        if ((open = strchr(k_open, c)) != NULL || (close = strchr(k_close, c)) != NULL) break;
    }
    if (at >= end) return false;
    char o = open ? *open : k_open[close - k_close], c = open ? k_close[open - k_open] : *close;
    int depth = 0;
    if (open) {
        for (u32 i = at; i < t->len; i++) {
            int b = mt_byte(t, i);
            if (b == o) depth++;
            if (b == c && --depth == 0) return *out = i, true;
        }
    } else {
        for (u32 i = at + 1; i-- > 0;) {
            int b = mt_byte(t, i);
            if (b == c) depth++;
            if (b == o && --depth == 0) return *out = i, true;
        }
    }
    return false;
}

// --- text objects -------------------------------------------------------------------

static bool word_object(ModalText *t, u32 offset, bool big, bool inner, u32 count,
                        ModalRange *out) {
    if (t->len == 0) return false;
    if (offset >= t->len) offset = mt_prev(t, t->len);
    u32 start = offset, end = offset;
    for (u32 i = 0; i < MAX(count, 1); i++) {
        if (end >= t->len) break;
        CharKind k = mt_kind(t, end, big);
        if (k == KIND_EOL) {
            end = mt_next(t, end);
            continue;
        }
        if (i == 0)
            while (start > 0 && mt_kind(t, mt_prev(t, start), big) == k) start = mt_prev(t, start);
        while (end < t->len && mt_kind(t, end, big) == k) end = mt_next(t, end);
        if (!inner && k != KIND_BLANK) {
            // A word and the blanks after it, or before it when it ends its line.
            u32 after = end;
            while (after < t->len && mt_kind(t, after, big) == KIND_BLANK) after++;
            if (after > end) {
                end = after;
            } else if (i == 0) {
                while (start > 0 && mt_kind(t, mt_prev(t, start), big) == KIND_BLANK)
                    start = mt_prev(t, start);
            }
        } else if (!inner && k == KIND_BLANK && end < t->len && mt_kind(t, end, big) != KIND_EOL) {
            CharKind w = mt_kind(t, end, big);
            while (end < t->len && mt_kind(t, end, big) == w) end = mt_next(t, end);
        }
    }
    *out = (ModalRange){start, end, false};
    return true;
}

static bool paragraph_object(ModalText *t, u32 offset, bool inner, u32 count, ModalRange *out) {
    u32 rows = mt_rows(t), row = mt_row(t, offset);
    bool blank = mt_row_blank(t, row);
    u32 first = row, last = row;
    while (first > 0 && mt_row_blank(t, first - 1) == blank) first--;
    for (u32 i = 0; i < MAX(count, 1); i++) {
        if (i > 0) {
            if (last + 1 >= rows) break;
            last++;
            blank = mt_row_blank(t, last);
        }
        while (last + 1 < rows && mt_row_blank(t, last + 1) == blank) last++;
        // Around blank lines: those and the paragraph after them.
        if (!inner && blank)
            while (last + 1 < rows && !mt_row_blank(t, last + 1)) last++;
        if (!inner && !blank) {
            if (last + 1 < rows && mt_row_blank(t, last + 1)) {
                last++;
                while (last + 1 < rows && mt_row_blank(t, last + 1)) last++;
            } else {
                while (first > 0 && mt_row_blank(t, first - 1)) first--;
            }
        }
    }
    *out = (ModalRange){mt_line_start(t, first), mt_line_next(t, last), true};
    return true;
}

// The opener before `before` that no closer after it closes.
static bool enclosing_open(ModalText *t, u32 before, char o, char c, u32 *open) {
    int depth = 0;
    for (u32 i = before; i-- > 0;) {
        int b = mt_byte(t, i);
        if (b == c) {
            depth++;
        } else if (b == o) {
            if (depth == 0) {
                *open = i;
                return true;
            }
            depth--;
        }
    }
    return false;
}

static bool pair_object(ModalText *t, u32 offset, char o, char c, bool inner, u32 count,
                        ModalRange *out) {
    if (offset >= t->len) return false;
    // On an opener, its pair; on a closer, its pair too, as the scan back starts before it.
    u32 open;
    if (mt_byte(t, offset) == o)
        open = offset;
    else if (!enclosing_open(t, offset, o, c, &open))
        return false;
    for (u32 i = 1; i < count; i++)
        if (!enclosing_open(t, open, o, c, &open)) return false;
    int depth = 0;
    u32 close = 0;
    bool closed = false;
    for (u32 i = open; i < t->len; i++) {
        int b = mt_byte(t, i);
        if (b == o) depth++;
        if (b == c && --depth == 0) {
            close = i;
            closed = true;
            break;
        }
    }
    if (!closed) return false;
    if (!inner) {
        *out = (ModalRange){open, close + 1, false};
        return true;
    }
    u32 start = open + 1, end = close;
    // A block on lines of its own: the lines between the brackets, as Vim's i{ takes them.
    if (mt_byte(t, start) == '\n') {
        u32 close_row = mt_row(t, close);
        if (mt_first_nonblank(t, close_row) == close && mt_row(t, start) + 1 < close_row) {
            *out = (ModalRange){start + 1, mt_line_start(t, close_row), true};
            return true;
        }
    }
    *out = (ModalRange){start, end, false};
    return true;
}

static bool quote_object(ModalText *t, u32 offset, char q, bool inner, ModalRange *out) {
    u32 row = mt_row(t, offset);
    u32 start = mt_line_start(t, row), end = mt_line_end(t, row);
    // The quotes of the line, pairing from its start; escaped ones do not count.
    u32 quotes[256];
    u32 n = 0;
    for (u32 i = start; i < end && n < ARRAY_LEN(quotes); i++) {
        if (mt_byte(t, i) == '\\') {
            i++;
            continue;
        }
        if (mt_byte(t, i) == q) quotes[n++] = i;
    }
    for (u32 k = 0; k + 1 < n; k += 2) {
        u32 a = quotes[k], b = quotes[k + 1];
        // The pair around the cursor, or the first one after it on the line.
        if (offset > b && k + 3 < n) continue;
        if (offset > b) break;
        if (inner) {
            *out = (ModalRange){a + 1, b, false};
            return true;
        }
        u32 s = a, e = b + 1;
        u32 after = e;
        while (after < end && mt_kind(t, after, false) == KIND_BLANK) after++;
        if (after > e) {
            e = after;
        } else {
            while (s > start && mt_kind(t, s - 1, false) == KIND_BLANK) s--;
        }
        *out = (ModalRange){s, e, false};
        return true;
    }
    return false;
}

static bool sentence_end_at(ModalText *t, u32 i) {
    int c = mt_byte(t, i);
    if (c != '.' && c != '!' && c != '?') return false;
    int n = mt_byte(t, i + 1);
    return n < 0 || n == ' ' || n == '\t' || n == '\n';
}

static bool sentence_object(ModalText *t, u32 offset, bool inner, ModalRange *out) {
    // A sentence ends with . ! or ? before a blank; a blank line ends one too.
    u32 start = offset;
    while (start > 0) {
        if (sentence_end_at(t, start - 1) || empty_line_at(t, start - 1)) break;
        start--;
    }
    while (start < offset && is_space(mt_kind(t, start, false))) start++;
    u32 end = offset;
    while (end < t->len && !sentence_end_at(t, end) && !empty_line_at(t, end)) end++;
    if (end < t->len && sentence_end_at(t, end)) end++;
    if (!inner)
        while (end < t->len && mt_kind(t, end, false) == KIND_BLANK) end++;
    *out = (ModalRange){start, end, false};
    return end > start;
}

// The element around offset, with the help of the editor's own expansion to tags.
static bool tag_object(Modal *m, u32 offset, bool inner, ModalRange *out) {
    u32 count = editor_sel_count(m->ed), primary = editor_primary_index(m->ed);
    SelRange saved[64];
    if (count > ARRAY_LEN(saved)) count = ARRAY_LEN(saved);
    for (u32 i = 0; i < count; i++) saved[i] = editor_sel(m->ed, i);
    editor_set_cursor(m->ed, offset);
    bool ok = editor_expand_to_tag(m->ed, false, false);
    if (ok && !inner) ok = editor_expand_to_tag(m->ed, false, false);
    SelRange r = editor_primary(m->ed);
    editor_set_selections(m->ed, saved, count, primary);
    if (!ok) return false;
    *out = (ModalRange){r.start, r.end, false};
    return true;
}

// Lines around offset at least as indented as its own: ii; ai with the line above too.
static bool indent_object(ModalText *t, u32 offset, bool inner, ModalRange *out) {
    u32 rows = mt_rows(t), row = mt_row(t, offset);
    while (row + 1 < rows && mt_row_blank(t, row)) row++;
    u32 level = mt_column(t, mt_first_nonblank(t, row));
    u32 first = row, last = row;
    while (first > 0 &&
           (mt_row_blank(t, first - 1) || mt_column(t, mt_first_nonblank(t, first - 1)) >= level))
        first--;
    while (last + 1 < rows &&
           (mt_row_blank(t, last + 1) || mt_column(t, mt_first_nonblank(t, last + 1)) >= level))
        last++;
    while (last > first && mt_row_blank(t, last)) last--;
    while (first < last && mt_row_blank(t, first)) first++;
    if (!inner && first > 0) first--;
    *out = (ModalRange){mt_line_start(t, first), mt_line_next(t, last), true};
    return true;
}

// The innermost item of the outline around offset (a function, a class): af is all of it, if
// its body, the lines after its first one (and before its last, when that one closes it).
static bool item_object(Modal *m, ModalText *t, u32 offset, bool inner, ModalRange *out) {
    Syntax *syntax = editor_syntax(m->ed);
    if (!syntax) return false;
    syntax_update(syntax);
    ArenaMark scratch = scratch_begin(NULL);
    Outline outline = {0};
    syntax_outline(syntax, scratch.arena, &outline);
    u32 around[32];
    u32 n = outline_enclosing(outline.items, outline.len, offset, around, ARRAY_LEN(around));
    bool ok = n > 0;
    if (ok) {
        OutlineItem it = outline.items[around[n - 1]];
        u32 first = mt_row(t, it.offset),
            last = mt_row(t, it.end > it.offset ? it.end - 1 : it.end);
        if (inner) {
            bool closes = last > first && mt_column(t, mt_first_nonblank(t, last)) <=
                                              mt_column(t, mt_first_nonblank(t, first));
            if (closes) last--;
            first++;
            ok = first <= last;
        }
        if (ok) *out = (ModalRange){mt_line_start(t, first), mt_line_next(t, last), true};
    }
    array_free(&outline);
    scratch_end(scratch);
    return ok;
}

bool modal_text_object(Modal *m, u32 offset, u32 ch, bool inner, u32 count, ModalRange *out) {
    ModalText t;
    mt_init(&t, m->ed);
    switch (ch) {
    case 'w':
        return word_object(&t, offset, false, inner, count, out);
    case 'W':
        return word_object(&t, offset, true, inner, count, out);
    case 's':
        return sentence_object(&t, offset, inner, out);
    case 'p':
        return paragraph_object(&t, offset, inner, count, out);
    case '(':
    case ')':
    case 'b':
        return pair_object(&t, offset, '(', ')', inner, count, out);
    case '[':
    case ']':
        return pair_object(&t, offset, '[', ']', inner, count, out);
    case '{':
    case '}':
    case 'B':
        return pair_object(&t, offset, '{', '}', inner, count, out);
    case '<':
    case '>':
        return pair_object(&t, offset, '<', '>', inner, count, out);
    case '"':
    case '\'':
    case '`':
        return quote_object(&t, offset, (char)ch, inner, out);
    case 't':
        return tag_object(m, offset, inner, out);
    case 'i':
        return indent_object(&t, offset, inner, out);
    case 'f':
        return item_object(m, &t, offset, inner, out);
    default:
        return false;
    }
}
