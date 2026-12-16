#include "text/markdown.h"

#include "text/md_math.h"

#include "base/utf8.h"

#include <stdlib.h>

#define MAX_DEPTH 24
#define MAX_LOOKAHEAD 4096 // how far the end of an emphasis or a link is looked for
#define MAX_COLUMNS 64

typedef struct Line {
    Str s;
    u32 row;
} Line;

typedef struct Ref {
    Str id, url;
} Ref;

// A footnote: its id, its text, and its number once a mark uses it (0 until then).
typedef struct Footnote {
    Str id, text;
    u32 number;
} Footnote;

typedef struct Parser {
    Arena *arena;
    MdBlocks *out;
    Array(Ref) refs;
    Array(Footnote) notes;
    u32 notes_used;
} Parser;

typedef Array(MdSpan) SpanList;

static char at(Str s, usize i) {
    return i < s.len ? s.ptr[i] : 0;
}
static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == 0;
}
static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}
static bool is_alnum(char c) {
    return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (u8)c >= 0x80;
}
static bool is_punct(char c) {
    return c > ' ' && (u8)c < 0x7f && !is_alnum(c);
}
static Str lower(Arena *arena, Str s) {
    char *p = arena_push(arena, s.len + 1, 1);
    for (usize i = 0; i < s.len; i++)
        p[i] = s.ptr[i] >= 'A' && s.ptr[i] <= 'Z' ? (char)(s.ptr[i] + 32) : s.ptr[i];
    return (Str){p, s.len};
}
static bool blank(Str s) {
    return str_trim(s).len == 0;
}
static usize indent_of(Str s) {
    usize i = 0;
    while (i < s.len && s.ptr[i] == ' ') i++;
    return i;
}

// --- inline text ----------------------------------------------------------------

typedef struct Inline {
    Parser *p;
    Str s;
    SpanList *out;
    Str href;
    ByteBuf pending; // text not yet turned into a span
    u32 depth;
} Inline;

static void flush(Inline *in, u8 flags) {
    if (!in->pending.len) return;
    MdSpan span = {.text = str_dup(in->p->arena, (Str){(char *)in->pending.items, in->pending.len}),
                   .flags = flags,
                   .href = in->href};
    array_push(in->out, span);
    array_clear(&in->pending);
}

static void put(Inline *in, Str s) {
    array_append(&in->pending, (const u8 *)s.ptr, s.len);
}

// A link's "(url "title")" starting at i, the "(": the offset after it, or 0.
static usize link_target(Str s, usize i, Arena *arena, Str *url) {
    if (at(s, i) != '(') return 0;
    i++;
    while (at(s, i) == ' ') i++;
    usize start = i, end;
    if (at(s, i) == '<') {
        start = ++i;
        while (i < s.len && s.ptr[i] != '>') i++;
        end = i++;
    } else {
        for (int depth = 0; i < s.len && s.ptr[i] != ' '; i++) {
            if (s.ptr[i] == '(') depth++;
            if (s.ptr[i] == ')' && depth-- == 0) break;
        }
        end = i;
    }
    while (at(s, i) == ' ') i++;
    char quote = at(s, i);
    if (quote == '"' || quote == '\'') {
        i++;
        while (i < s.len && s.ptr[i] != quote) i++;
        i++;
        while (at(s, i) == ' ') i++;
    }
    if (at(s, i) != ')') return 0;
    *url = str_dup(arena, str_sub(s, start, end));
    return i + 1;
}

// The "]" that closes the "[" at i, or 0.
static usize closing_bracket(Str s, usize i) {
    int depth = 0;
    for (usize j = i; j < s.len && j < i + MAX_LOOKAHEAD; j++) {
        if (s.ptr[j] == '\\')
            j++;
        else if (s.ptr[j] == '[')
            depth++;
        else if (s.ptr[j] == ']' && --depth == 0)
            return j;
    }
    return 0;
}

static bool find_ref(const Parser *p, Str id, Str *url) {
    Str key = lower(p->arena, str_trim(id));
    for (usize i = 0; i < p->refs.len; i++) {
        if (!str_eq(p->refs.items[i].id, key)) continue;
        *url = p->refs.items[i].url;
        return true;
    }
    return false;
}

// An attribute of an HTML tag.
static Str attribute(Str tag, const char *name) {
    usize n = strlen(name);
    for (usize i = 1; i + n + 1 < tag.len; i++) {
        if (memcmp(tag.ptr + i, name, n) != 0 || tag.ptr[i + n] != '=' || !is_space(tag.ptr[i - 1]))
            continue;
        usize start = i + n + 1;
        char quote = at(tag, start);
        bool quoted = quote == '"' || quote == '\'';
        usize end = start += quoted;
        while (end < tag.len &&
               (quoted ? tag.ptr[end] != quote : !is_space(tag.ptr[end]) && tag.ptr[end] != '>'))
            end++;
        return str_sub(tag, start, end);
    }
    return S("");
}

// At "<": an address, a tag (dropped, except images and line breaks) or a
// comment. Returns the offset after it, or 0.
static usize angle(Inline *in, usize i, u8 flags) {
    Str s = in->s;
    if (str_starts_with(str_sub(s, i, s.len), S("<!--"))) {
        usize end = str_find(str_sub(s, i, s.len), S("-->"));
        return end == STR_NPOS ? s.len : i + end + 3;
    }
    usize end = i + 1;
    while (end < s.len && end < i + MAX_LOOKAHEAD && s.ptr[end] != '>') end++;
    if (at(s, end) != '>') return 0;
    Str tag = str_sub(s, i + 1, end);
    if (str_find(tag, S("://")) != STR_NPOS && str_find_char(tag, ' ') == STR_NPOS &&
        str_find_char(tag, '\n') == STR_NPOS) {
        flush(in, flags);
        MdSpan span = {.text = tag, .flags = flags, .href = tag};
        array_push(in->out, span);
        return end + 1;
    }
    char c = at(tag, 0) == '/' ? at(tag, 1) : at(tag, 0);
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return 0;
    Str name = lower(in->p->arena, str_sub(tag, 0, 4));
    if (str_starts_with(name, S("img")) && !is_alnum(at(name, 3))) {
        Str width = attribute(tag, "width");
        MdSpan span = {.text = attribute(tag, "alt"),
                       .image = true,
                       .src = attribute(tag, "src"),
                       .href = in->href};
        for (usize k = 0; k < width.len && k < 5 && is_digit(width.ptr[k]); k++)
            span.width = span.width * 10 + (u32)(width.ptr[k] - '0');
        flush(in, flags);
        array_push(in->out, span);
    } else if (str_starts_with(name, S("br")) && !is_alnum(at(name, 2))) {
        flush(in, flags);
        MdSpan span = {.line_break = true};
        array_push(in->out, span);
    }
    return end + 1;
}

static usize entity(Inline *in, usize i) {
    static const struct {
        const char *name, *text;
    } names[] = {{"&amp;", "&"},   {"&lt;", "<"},    {"&gt;", ">"},     {"&quot;", "\""},
                 {"&#39;", "'"},   {"&apos;", "'"},  {"&nbsp;", " "},   {"&copy;", "©"},
                 {"&mdash;", "—"}, {"&ndash;", "–"}, {"&hellip;", "…"}, {"&rarr;", "→"}};
    Str rest = str_sub(in->s, i, in->s.len);
    for (usize k = 0; k < ARRAY_LEN(names); k++) {
        if (!str_starts_with(rest, str_from_cstr(names[k].name))) continue;
        put(in, str_from_cstr(names[k].text));
        return i + strlen(names[k].name);
    }
    return 0;
}

// Whether a run of n delimiters at i can open or close an emphasis.
static bool can_open(Str s, usize i, usize n) {
    char before = i ? s.ptr[i - 1] : 0, after = at(s, i + n);
    if (is_space(after) || (is_punct(after) && is_alnum(before))) return false;
    return s.ptr[i] != '_' || !is_alnum(before);
}
static bool can_close(Str s, usize i, usize n) {
    char before = i ? s.ptr[i - 1] : 0, after = at(s, i + n);
    if (is_space(before) || (is_punct(before) && is_alnum(after))) return false;
    return s.ptr[i] != '_' || !is_alnum(after);
}

static usize run_length(Str s, usize i) {
    usize n = 1;
    while (at(s, i + n) == s.ptr[i]) n++;
    return n;
}

// Is there something further on that closes what opens here?
static bool has_closer(Str s, usize i, usize n) {
    char c = s.ptr[i];
    for (usize j = i + n; j < s.len && j < i + MAX_LOOKAHEAD; j++) {
        if (s.ptr[j] == '\\') {
            j++;
        } else if (s.ptr[j] == c) {
            usize m = run_length(s, j);
            if (m >= n && can_close(s, j, m)) return true;
            j += m - 1;
        }
    }
    return false;
}

// Whether the dollar at `end` closes a formula opened with n dollars: it is not escaped, and
// there are as many.
static bool closes_formula(Str s, usize end, usize n) {
    if (s.ptr[end] != '$' || s.ptr[end - 1] == '\\') return false;
    return n == 1 || at(s, end + 1) == '$';
}

static void parse_inline(Inline *in) {
    Str s = in->s;
    u8 flags = 0;
    in->depth++;
    for (usize i = 0; i < s.len;) {
        char c = s.ptr[i];
        usize next = 0;
        if (c == '\\' && is_punct(at(s, i + 1))) {
            put(in, str_sub(s, i + 1, i + 2));
            i += 2;
            continue;
        }
        if (c == '\n') {
            // Two spaces or a backslash before it make it a real line break.
            bool hard = i >= 2 && s.ptr[i - 1] == ' ' && s.ptr[i - 2] == ' ';
            if (i && s.ptr[i - 1] == '\\' && in->pending.len) {
                in->pending.len--;
                hard = true;
            }
            while (in->pending.len && array_last(&in->pending) == ' ') in->pending.len--;
            if (hard) {
                flush(in, flags);
                MdSpan span = {.line_break = true};
                array_push(in->out, span);
            } else {
                put(in, S(" "));
            }
            i++;
            while (at(s, i) == ' ') i++;
            continue;
        }
        if (c == '`') {
            usize n = run_length(s, i), j = i + n;
            while (j < s.len && (s.ptr[j] != '`' || run_length(s, j) != n))
                j += s.ptr[j] == '`' ? run_length(s, j) : 1;
            if (j < s.len) {
                Str code = str_sub(s, i + n, j);
                if (code.len > 2 && code.ptr[0] == ' ' && code.ptr[code.len - 1] == ' ')
                    code = str_sub(code, 1, code.len - 1);
                char *flat = arena_push(in->p->arena, code.len + 1, 1);
                for (usize k = 0; k < code.len; k++)
                    flat[k] = code.ptr[k] == '\n' ? ' ' : code.ptr[k];
                flush(in, flags);
                MdSpan span = {
                    .text = {flat, code.len}, .flags = flags | MD_CODE, .href = in->href};
                array_push(in->out, span);
                i = j + n;
            } else {
                put(in, str_sub(s, i, i + n));
                i += n;
            }
            continue;
        }
        if (c == '*' || c == '_' || (c == '~' && at(s, i + 1) == '~')) {
            usize n = run_length(s, i);
            u8 bits = c == '~' ? (n == 2 ? MD_STRIKE : 0)
                      : n == 1 ? MD_ITALIC
                      : n == 2 ? MD_BOLD
                      : n == 3 ? MD_BOLD | MD_ITALIC
                               : 0;
            bool closes = bits && (flags & bits) == bits && can_close(s, i, n);
            bool opens = bits && !(flags & bits) && can_open(s, i, n) && has_closer(s, i, n);
            if (closes || opens) {
                flush(in, flags);
                flags ^= bits;
            } else {
                put(in, str_sub(s, i, i + n));
            }
            i += n;
            continue;
        }
        // "[^id]": the mark of a footnote that exists.
        if (c == '[' && at(s, i + 1) == '^') { // mutate: ignore: || finds no note either
            usize close = closing_bracket(s, i);
            Str id = close ? lower(in->p->arena, str_sub(s, i + 2, close)) : S("");
            Footnote *note = NULL;
            // mutate: ignore below: one past is the array's spare room, never an id.
            for (usize k = 0; k < in->p->notes.len && !note && id.len; k++) // mutate: ignore
                if (str_eq(in->p->notes.items[k].id, id)) note = &in->p->notes.items[k];
            if (note) {
                if (!note->number) note->number = ++in->p->notes_used;
                flush(in, flags);
                MdSpan span = {.text = str_fmt(in->p->arena, "[%u]", note->number),
                               .flags = flags | MD_FOOTNOTE,
                               .href = str_fmt(in->p->arena, "#fn-%u", note->number)};
                array_push(in->out, span);
                i = close + 1;
                continue;
            }
        }
        // "$...$": a formula, when the dollars hug what is between them and the closing one
        // is not followed by a digit (so that prices stay prices). "$$...$$" likewise.
        if (c == '$' && !(flags & MD_CODE)) {
            usize n = at(s, i + 1) == '$' ? 2 : 1, end = i + n;
            // s goes on in memory past its end: reading one byte more shows nothing.
            while (end < s.len && !closes_formula(s, end, n)) // mutate: ignore
                end++;
            bool closed = end < s.len && end > i + n;
            if (closed && !is_space(s.ptr[i + n]) && !is_space(s.ptr[end - 1]) &&
                !is_digit(at(s, end + n))) {
                flush(in, flags);
                MdSpan span = {.text = md_math_text(in->p->arena, str_sub(s, i + n, end)),
                               .flags = flags | MD_MATH,
                               .href = in->href};
                if (span.text.len) array_push(in->out, span);
                i = end + n;
                continue;
            }
        }
        bool image = c == '!' && at(s, i + 1) == '[';
        if ((c == '[' || image) && in->depth < 8) {
            usize open = i + image, close = closing_bracket(s, open);
            Str url = S(""), label = str_sub(s, open + 1, close);
            if (close) {
                next = link_target(s, close + 1, in->p->arena, &url);
                usize ref_end =
                    !next && at(s, close + 1) == '[' ? closing_bracket(s, close + 1) : 0;
                if (ref_end) {
                    Str id = str_sub(s, close + 2, ref_end);
                    if (find_ref(in->p, id.len ? id : label, &url)) next = ref_end + 1;
                } else if (!next && find_ref(in->p, label, &url)) {
                    next = close + 1;
                }
            }
            if (next && image) {
                flush(in, flags);
                MdSpan span = {.text = label, .image = true, .src = url, .href = in->href};
                array_push(in->out, span);
            } else if (next) {
                flush(in, flags);
                Inline inner = {
                    .p = in->p, .s = label, .out = in->out, .href = url, .depth = in->depth};
                usize first = in->out->len;
                parse_inline(&inner);
                array_free(&inner.pending);
                for (usize k = first; k < in->out->len; k++) in->out->items[k].flags |= flags;
            }
        } else if (c == '<') {
            next = angle(in, i, flags);
        } else if (c == '&') {
            next = entity(in, i);
        } else if (c == 'h' && !in->href.len && (i == 0 || !is_alnum(s.ptr[i - 1])) &&
                   (str_starts_with(str_sub(s, i, s.len), S("https://")) ||
                    str_starts_with(str_sub(s, i, s.len), S("http://")))) {
            usize end = i;
            while (end < s.len && !is_space(s.ptr[end]) && !strchr("\n<>)]\"`", s.ptr[end])) end++;
            while (strchr(".,;:!?'*_", s.ptr[end - 1])) end--;
            flush(in, flags);
            Str url = str_sub(s, i, end);
            MdSpan span = {.text = url, .flags = flags, .href = url};
            array_push(in->out, span);
            next = end;
        }
        if (next) {
            i = next;
            continue;
        }
        put(in, str_sub(s, i, i + 1));
        i++;
    }
    flush(in, flags);
    in->depth--;
}

static MdSpans inline_spans(Parser *p, Str s) {
    SpanList list = {0};
    Inline in = {.p = p, .s = s, .out = &list};
    parse_inline(&in);
    array_free(&in.pending);
    MdSpans out = {arena_alloc_n(p->arena, MdSpan, MAX(list.len, 1)), (u32)list.len};
    if (list.len) memcpy(out.items, list.items, list.len * sizeof(MdSpan));
    array_free(&list);
    return out;
}

// --- blocks -------------------------------------------------------------------------

typedef struct Context {
    u8 quote, indent;
    bool tight;
} Context;

static MdBlock *add(Parser *p, MdKind kind, u32 row, Context c) {
    MdBlock b = {.kind = kind,
                 .row = row,
                 .quote = c.quote,
                 .indent = c.indent,
                 .tight = c.tight,
                 .task = -1};
    array_push(p->out, b);
    return &array_last(p->out);
}

static u32 heading_level(Str s) {
    u32 n = 0;
    while (at(s, n) == '#') n++;
    return n >= 1 && n <= 6 && is_space(at(s, n)) ? n : 0;
}

static bool is_rule(Str s) {
    char c = at(s, 0);
    u32 n = 0;
    if (c != '-' && c != '*' && c != '_') return false;
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] == c)
            n++;
        else if (!is_space(s.ptr[i]))
            return false;
    }
    return n >= 3;
}

static usize fence(Str s) {
    char c = at(s, 0);
    if (c != '`' && c != '~') return 0;
    usize n = run_length(s, 0);
    return n >= 3 && (c == '~' || str_find_char(str_sub(s, n, s.len), '`') == STR_NPOS) ? n : 0;
}

// Length of a list marker with the spaces after it; 0 when there is none.
static usize list_marker(Str s, bool *ordered) {
    usize n = 0;
    *ordered = is_digit(at(s, 0));
    if (*ordered) {
        while (n < 9 && is_digit(at(s, n))) n++;
        if (at(s, n) != '.' && at(s, n) != ')') return 0;
        n++;
    } else if (at(s, 0) == '-' || at(s, 0) == '*' || at(s, 0) == '+') {
        n = 1;
    } else {
        return 0;
    }
    if (!is_space(at(s, n))) return 0;
    usize spaces = 0;
    while (at(s, n + spaces) == ' ') spaces++;
    return n + (spaces >= 1 && spaces <= 4 ? spaces : 1);
}

static bool starts_block(Str s) {
    bool ordered;
    return indent_of(s) < 4 &&
           (s = str_sub(s, indent_of(s), s.len),
            heading_level(s) || fence(s) || at(s, 0) == '>' || str_starts_with(s, S("<!--")) ||
                is_rule(s) || str_starts_with(s, S("$$")) || list_marker(s, &ordered));
}

static void parse_lines(Parser *p, Line *l, usize n, Context c, u32 depth);

static usize split_cells(Str s, Str *cells, usize max) {
    s = str_trim(s);
    if (at(s, 0) == '|') s = str_sub(s, 1, s.len);
    usize n = 0, start = 0;
    bool code = false;
    for (usize i = 0; i <= s.len && n < max; i++) {
        if (i < s.len && s.ptr[i] == '`') code = !code;
        bool bar = i < s.len && s.ptr[i] == '|' && !code && (i == 0 || s.ptr[i - 1] != '\\');
        if (!bar && i < s.len) continue;
        if (i == s.len && start == s.len && n) break; // the closing bar
        cells[n++] = str_trim(str_sub(s, start, i));
        start = i + 1;
    }
    return n;
}

// "| --- | :-: |": the number of columns, or 0.
static usize delimiter_row(Str s, MdAlign *aligns) {
    Str cells[MAX_COLUMNS];
    if (str_find_char(s, '-') == STR_NPOS || str_find_char(s, '|') == STR_NPOS) return 0;
    usize n = split_cells(s, cells, MAX_COLUMNS);
    for (usize i = 0; i < n; i++) {
        Str c = cells[i];
        bool left = at(c, 0) == ':', right = c.len > 1 && c.ptr[c.len - 1] == ':';
        Str dashes = str_sub(c, left, c.len - right);
        if (!dashes.len) return 0;
        for (usize k = 0; k < dashes.len; k++)
            if (dashes.ptr[k] != '-') return 0;
        aligns[i] = left && right ? MD_CENTER : right ? MD_RIGHT : MD_LEFT;
    }
    return n;
}

static usize parse_table(Parser *p, Line *l, usize n, usize i, Context c) {
    MdAlign aligns[MAX_COLUMNS];
    Str cells[MAX_COLUMNS];
    if (i + 1 >= n || str_find_char(l[i].s, '|') == STR_NPOS) return 0;
    usize columns = delimiter_row(l[i + 1].s, aligns);
    if (!columns || split_cells(l[i].s, cells, MAX_COLUMNS) != columns) return 0;
    usize end = i + 2;
    while (end < n && !blank(l[end].s) && str_find_char(l[end].s, '|') != STR_NPOS) end++;
    MdBlock *b = add(p, MD_TABLE, l[i].row, c);
    b->rows = (u32)(end - i - 1);
    b->columns = (u32)columns;
    b->aligns = arena_alloc_n(p->arena, MdAlign, columns);
    memcpy(b->aligns, aligns, columns * sizeof *aligns);
    MdSpans *grid = b->cells = arena_alloc_n(p->arena, MdSpans, b->rows * columns);
    for (u32 r = 0; r < b->rows; r++) {
        usize got = split_cells(l[r ? i + 1 + r : i].s, cells, MAX_COLUMNS);
        for (usize k = 0; k < columns && k < got; k++)
            grid[r * columns + k] = inline_spans(p, cells[k]);
    }
    return end;
}

// Lines of a container with `cut` removed from the first; the others lose as
// much of `strip` spaces as they have.
static Line *inner_lines(Parser *p, const Line *l, usize n, usize cut, usize strip) {
    Line *in = arena_alloc_n(p->arena, Line, MAX(n, 1));
    for (usize i = 0; i < n; i++) {
        usize k = i == 0 ? cut : MIN(indent_of(l[i].s), strip);
        in[i] = (Line){str_sub(l[i].s, MIN(k, l[i].s.len), l[i].s.len), l[i].row};
    }
    return in;
}

static usize parse_list_item(Parser *p, Line *l, usize n, usize i, Context c, u32 depth,
                             bool first) {
    usize lead = indent_of(l[i].s);
    Str s = str_sub(l[i].s, lead, l[i].s.len);
    bool ordered, ignored, gap = false;
    usize width = list_marker(s, &ordered);
    usize end = i + 1;
    for (; end < n; end++) {
        if (blank(l[end].s)) {
            // A blank line belongs to the item when its text goes on after it.
            usize k = end;
            while (k < n && blank(l[k].s)) k++;
            if (k == n || indent_of(l[k].s) < lead + width) break;
            gap = true;
            end = k;
            continue;
        }
        if (indent_of(l[end].s) >= lead + width) continue;
        if (blank(l[end - 1].s) || starts_block(l[end].s)) break;
    }
    // Compact unless a blank line separates this item from the next one.
    usize after = end;
    while (after < n && blank(l[after].s)) after++;
    bool next_item =
        after < n &&
        list_marker(str_sub(l[after].s, indent_of(l[after].s), l[after].s.len), &ignored);
    bool loose = gap || (after > end && next_item);
    Line *in = inner_lines(p, l + i, end - i, lead + width, lead + width);
    i8 task = -1;
    Str t = in[0].s;
    if (t.len >= 3 && t.ptr[0] == '[' && t.ptr[2] == ']' && is_space(at(t, 3)) &&
        strchr(" xX", t.ptr[1])) {
        task = t.ptr[1] != ' ';
        in[0].s = str_sub(t, 4, t.len);
    }
    usize made = p->out->len;
    Context inner = {c.quote, (u8)MIN(c.indent + 1, 20), !loose};
    if (blank(in[0].s) && end - i == 1)
        add(p, MD_PARAGRAPH, l[i].row, inner);
    else
        parse_lines(p, in, end - i, inner, depth + 1);
    if (made < p->out->len) {
        MdBlock *b = &p->out->items[made];
        usize digits = 0;
        while (is_digit(at(s, digits))) digits++;
        if (!b->marker.len)
            b->marker = ordered ? str_fmt(p->arena, "%.*s.", (int)digits, s.ptr) : S("•");
        if (b->task < 0) b->task = task;
        if (first) b->tight = c.indent > 0 && !loose; // room above a list, not inside one
    }
    return end;
}

static void parse_lines(Parser *p, Line *l, usize n, Context c, u32 depth) {
    if (depth > MAX_DEPTH) return;
    bool in_list = false;
    for (usize i = 0; i < n;) {
        Str s = l[i].s;
        if (blank(s)) {
            i++;
            continue;
        }
        usize lead = indent_of(s);
        if (lead >= 4) { // indented code
            ByteBuf code = {0};
            usize end = i;
            for (usize k = i; k < n && (blank(l[k].s) || indent_of(l[k].s) >= 4); k++)
                if (!blank(l[k].s)) end = k + 1;
            MdBlock *b = add(p, MD_CODE_BLOCK, l[i].row, c);
            for (; i < end; i++) {
                Str line = str_sub(l[i].s, MIN(4, l[i].s.len), l[i].s.len);
                array_append(&code, (const u8 *)line.ptr, line.len);
                array_push(&code, '\n');
            }
            b->code = str_dup(p->arena, (Str){(char *)code.items, code.len - 1});
            array_free(&code);
            in_list = false;
            continue;
        }
        s = str_sub(s, lead, s.len);
        bool ordered;
        // "$$" opens a formula on lines of its own, up to the "$$" that closes it (which may
        // be on the same line).
        if (str_starts_with(s, S("$$"))) {
            ByteBuf formula = {0};
            Str rest = str_trim(str_sub(s, 2, s.len));
            u32 row = l[i].row;
            bool closed = str_ends_with(rest, S("$$"));
            if (closed) rest = str_sub(rest, 0, rest.len - 2);
            array_append(&formula, (const u8 *)rest.ptr, rest.len);
            for (i++; !closed && i < n; i++) {
                Str t = str_trim(l[i].s);
                closed = str_ends_with(t, S("$$"));
                if (closed) t = str_sub(t, 0, t.len - 2);
                array_push(&formula, ' ');
                array_append(&formula, (const u8 *)t.ptr, t.len);
            }
            MdBlock *b = add(p, MD_MATH_BLOCK, row, c);
            MdSpan *span = arena_alloc_n(p->arena, MdSpan, 1);
            *span = (MdSpan){
                .text = md_math_text(p->arena, (Str){(const char *)formula.items, formula.len}),
                .flags = MD_MATH};
            b->text = (MdSpans){span, 1};
            array_free(&formula); // mutate: ignore: a leak, which ASan reports
            in_list = false;
            continue;
        }
        usize f = fence(s);
        if (f) {
            MdBlock *b = add(p, MD_CODE_BLOCK, l[i].row, c);
            Str info = str_trim(str_sub(s, f, s.len));
            usize word = 0;
            while (word < info.len && !is_space(info.ptr[word]) && info.ptr[word] != ',') word++;
            b->language = lower(p->arena, str_sub(info, 0, word));
            ByteBuf code = {0};
            for (i++; i < n; i++) {
                Str line = l[i].s, t = str_trim(line);
                if (t.len >= f && t.ptr[0] == s.ptr[0] && run_length(t, 0) == t.len) {
                    i++;
                    break;
                }
                line = str_sub(line, MIN(indent_of(line), lead), line.len);
                array_append(&code, (const u8 *)line.ptr, line.len);
                array_push(&code, '\n');
            }
            b->code = str_dup(p->arena, (Str){(char *)code.items, code.len ? code.len - 1 : 0});
            array_free(&code);
            // A block of "math" is a formula, not code.
            if (str_eq(b->language, S("math"))) {
                MdSpan *span = arena_alloc_n(p->arena, MdSpan, 1);
                *span = (MdSpan){.text = md_math_text(p->arena, b->code), .flags = MD_MATH};
                b->kind = MD_MATH_BLOCK;
                b->text = (MdSpans){span, 1};
            }
            in_list = false;
            continue;
        }
        u32 level = heading_level(s);
        if (level) {
            Str t = str_trim(str_sub(s, level, s.len));
            usize end = t.len; // closing hashes
            while (end && t.ptr[end - 1] == '#') end--;
            if (end == 0 || is_space(at(t, end - 1))) t = str_trim(str_sub(t, 0, end));
            MdSpans spans = inline_spans(p, t);
            MdBlock *b = add(p, MD_HEADING, l[i++].row, c);
            b->level = (u8)level;
            b->text = spans;
            in_list = false;
            continue;
        }
        if (at(s, 0) == '>') {
            usize end = i + 1;
            while (end < n && !blank(l[end].s) &&
                   (at(str_sub(l[end].s, indent_of(l[end].s), l[end].s.len), 0) == '>' ||
                    !starts_block(l[end].s)))
                end++;
            Line *in = arena_alloc_n(p->arena, Line, end - i);
            for (usize k = i; k < end; k++) {
                Str t = l[k].s;
                usize ind = indent_of(t);
                if (at(t, ind) == '>') t = str_sub(t, ind + 1 + (at(t, ind + 1) == ' '), t.len);
                in[k - i] = (Line){t, l[k].row};
            }
            parse_lines(p, in, end - i, (Context){(u8)MIN(c.quote + 1, 20), c.indent, false},
                        depth + 1);
            i = end;
            in_list = false;
            continue;
        }
        if (is_rule(s)) {
            add(p, MD_RULE, l[i++].row, c);
            in_list = false;
            continue;
        }
        if (list_marker(s, &ordered)) {
            i = parse_list_item(p, l, n, i, c, depth, !in_list);
            in_list = true;
            continue;
        }
        in_list = false;
        if (str_starts_with(s, S("<!--"))) {
            while (i < n && str_find(l[i].s, S("-->")) == STR_NPOS) i++;
            i++;
            continue;
        }
        usize table = parse_table(p, l, n, i, c);
        if (table) {
            i = table;
            continue;
        }
        // A paragraph, or a heading underlined with === or ---.
        usize start = i;
        ByteBuf text = {0};
        u8 underlined = 0;
        for (; i < n && !blank(l[i].s); i++) {
            Str t = str_trim(l[i].s);
            char u = at(t, 0);
            if (i > start && (u == '=' || u == '-') && run_length(t, 0) == t.len) {
                underlined = u == '=' ? 1 : 2;
                i++;
                break;
            }
            if (i > start && (starts_block(l[i].s) ||
                              (i + 1 < n && delimiter_row(l[i + 1].s, (MdAlign[MAX_COLUMNS]){0}))))
                break;
            Str line = str_sub(l[i].s, indent_of(l[i].s), l[i].s.len); // keeps trailing spaces
            if (i > start) array_push(&text, '\n');
            array_append(&text, (const u8 *)line.ptr, line.len);
        }
        MdSpans spans = inline_spans(p, str_dup(p->arena, (Str){(char *)text.items, text.len}));
        array_free(&text);
        bool visible = false;
        for (u32 k = 0; k < spans.count; k++)
            visible |= spans.items[k].image || !blank(spans.items[k].text);
        if (!visible) continue; // only HTML tags
        MdBlock *b = add(p, underlined ? MD_HEADING : MD_PARAGRAPH, l[start].row, c);
        b->level = underlined;
        b->text = spans;
    }
}

void markdown_parse(Arena *arena, Str text, MdBlocks *out) {
    Parser p = {.arena = arena, .out = out};
    Array(Line) lines = {0};
    bool fenced = false;
    bool in_note = false; // the lines that follow, while indented, go on with a footnote
    u32 row = 0;
    for (usize pos = 0; pos <= text.len; row++) {
        usize eol = MIN(str_find_char(str_sub(text, pos, text.len), '\n'), text.len - pos);
        Str s = str_sub(text, pos, pos + eol);
        pos += eol + 1;
        // Tabs that indent count as up to four spaces.
        if (str_find_char(s, '\t') != STR_NPOS) {
            ByteBuf b = {0};
            bool leading = true;
            for (usize i = 0; i < s.len; i++) {
                if (s.ptr[i] == '\t' && leading) {
                    do array_push(&b, ' ');
                    while (b.len % 4);
                } else {
                    array_push(&b, (u8)s.ptr[i]);
                    leading &= s.ptr[i] == ' ';
                }
            }
            s = str_dup(arena, (Str){(char *)b.items, b.len});
            array_free(&b);
        }
        Str t = str_trim(s);
        if (fence(t)) fenced = !fenced;
        // "[id]: url" defines a link used elsewhere, and shows nothing.
        usize close = !fenced && at(t, 0) == '[' && indent_of(s) < 4 ? closing_bracket(t, 0) : 0;
        if (close > 1 && at(t, close + 1) == ':' && t.ptr[1] != '^') {
            Str url = str_trim(str_sub(t, close + 2, t.len));
            usize end = 0;
            while (end < url.len && !is_space(url.ptr[end])) end++;
            Ref ref = {lower(arena, str_trim(str_sub(t, 1, close))), str_sub(url, 0, end)};
            if (ref.url.len) {
                array_push(&p.refs, ref);
                s = S("");
            }
        }
        // "[^id]: text" is a footnote, which shows at the end; lines indented under it are
        // more of its text.
        bool note_starts =
            close > 2 && at(t, close + 1) == ':' && t.ptr[1] == '^' && p.notes.len < 1000;
        if (note_starts) {
            Footnote note = {lower(arena, str_sub(t, 2, close)),
                             str_dup(arena, str_trim(str_sub(t, close + 2, t.len))), 0};
            array_push(&p.notes, note);
            in_note = true;
            s = S("");
        } else if (in_note && !fenced && t.len && indent_of(s) >= 2) {
            Footnote *note = &array_last(&p.notes);
            note->text = str_fmt(arena, "%.*s %.*s", STR_ARG(note->text), STR_ARG(t));
            s = S("");
        } else {
            in_note = false;
        }
        Line line = {s, row};
        array_push(&lines, line);
    }
    // Front matter: settings for other programs, between lines of dashes.
    usize first = 0;
    if (lines.len > 2 && str_eq(str_trim(lines.items[0].s), S("---"))) {
        for (usize i = 1; i < lines.len && !first; i++)
            if (str_eq(str_trim(lines.items[i].s), S("---"))) first = i + 1;
        if (first && str_find_char(lines.items[1].s, ':') == STR_NPOS) first = 0;
    }
    parse_lines(&p, lines.items + first, lines.len - first, (Context){0}, 0);
    // The footnotes that were marked, in the order of their numbers, after a rule. A note
    // may mark another, which then follows.
    u32 last_row = row - 1; // the loop above runs once at least
    if (p.notes_used) add(&p, MD_RULE, last_row, (Context){0});
    for (u32 number = 1; number <= p.notes_used; number++) {
        Str note = S("");
        // One past is the array's spare room, never numbered: mutate: ignore.
        for (usize k = 0; k < p.notes.len; k++) // mutate: ignore
            if (p.notes.items[k].number == number) note = p.notes.items[k].text;
        MdSpans spans = inline_spans(&p, note);
        MdBlock *b = add(&p, MD_PARAGRAPH, last_row, (Context){.indent = 1, .tight = number > 1});
        b->marker = str_fmt(arena, "%u.", number);
        b->anchor = str_fmt(arena, "fn-%u", number);
        b->text = spans;
    }
    array_free(&lines);
    array_free(&p.refs);
    array_free(&p.notes); // mutate: ignore: a leak, which ASan reports
}

Str markdown_slug(Arena *arena, MdSpans spans) {
    usize n = 0, len = 0;
    for (u32 i = 0; i < spans.count; i++) len += spans.items[i].text.len;
    char *out = arena_push(arena, len + 1, 1);
    for (u32 i = 0; i < spans.count; i++) {
        Str s = lower(arena, spans.items[i].text);
        for (usize k = 0; k < s.len; k++) {
            if (is_alnum(s.ptr[k]) || s.ptr[k] == '-' || s.ptr[k] == '_') out[n++] = s.ptr[k];
            if (s.ptr[k] == ' ') out[n++] = '-';
        }
    }
    return (Str){out, n};
}
