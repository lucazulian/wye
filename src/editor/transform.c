#include "editor/transform.h"

#include "base/array.h"
#include "base/grapheme.h"
#include "base/utf8.h"

#include <string.h>

// --- case ---------------------------------------------------------------------------

typedef struct Cps {
    u32 *cp;
    usize len;
} Cps;

static Cps decode_all(Arena *arena, Str s) {
    Cps out = {arena_alloc_n(arena, u32, MAX(s.len, 1)), 0};
    for (usize i = 0; i < s.len;) {
        u32 cp;
        i += utf8_decode((const u8 *)s.ptr + i, s.len - i, &cp, NULL);
        out.cp[out.len++] = cp;
    }
    return out;
}

typedef struct Out {
    char *ptr;
    usize len;
} Out;

static void put(Out *o, u32 cp) {
    o->len += utf8_encode(cp, (u8 *)o->ptr + o->len);
}

static bool is_digit(u32 c) {
    return c >= '0' && c <= '9';
}

// Letters as far as these transforms are concerned: ASCII ones, and anything from Latin-1
// letters up that is not punctuation or a space.
static bool is_letter(u32 c) {
    if (c < 0x80) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    if (c < 0xC0 || c == 0xD7 || c == 0xF7) return false;
    if (c >= 0x2000 && c <= 0x206F) return false; // general punctuation
    if (c >= 0x3000 && c <= 0x303F) return false; // CJK punctuation
    return true;
}

static bool is_alnum(u32 c) {
    return is_letter(c) || is_digit(c);
}

static bool is_upper(u32 c) {
    return unicode_to_lower(c) != c;
}

static bool is_lower(u32 c) {
    return unicode_to_upper(c) != c;
}

static bool is_blank(u32 c) {
    return c == ' ' || c == '\t';
}

static bool is_sep(u32 c) {
    return c == '_' || c == '-' || is_blank(c);
}

// Writes the words of cp[a, b) in the given case, joined by sep (0 for camel case).
static void put_words(Out *o, const u32 *cp, usize a, usize b, TextCase c) {
    u32 sep = c == CASE_SNAKE ? '_' : c == CASE_KEBAB ? '-' : 0;
    usize words = 0;
    usize i = a;
    while (i < b) {
        while (i < b && is_sep(cp[i])) i++;
        if (i == b) break;
        usize start = i++;
        while (i < b && !is_sep(cp[i])) {
            bool boundary = is_upper(cp[i]) && (is_lower(cp[i - 1]) || is_digit(cp[i - 1]));
            // "HTTPServer": the last capital of a run starts the next word.
            if (is_upper(cp[i]) && is_upper(cp[i - 1]) && i + 1 < b && is_lower(cp[i + 1]))
                boundary = true;
            if (boundary) break;
            i++;
        }
        if (words > 0 && sep) put(o, sep);
        for (usize k = start; k < i; k++) {
            bool capital = c == CASE_CAMEL && words > 0 && k == start;
            put(o, capital ? unicode_to_upper(cp[k]) : unicode_to_lower(cp[k]));
        }
        words++;
    }
}

Str text_change_case(Arena *arena, Str s, TextCase c) {
    ArenaMark scratch = scratch_begin(arena);
    Cps in = decode_all(scratch.arena, s);
    // Case mapping never makes a code point longer in UTF-8, and a separator is only added
    // before a capital that has a small form (at most 2 bytes): 4 bytes each is enough.
    Out o = {arena_push(arena, in.len * 4 + 1, 1), 0};
    const u32 *cp = in.cp;
    if (c == CASE_UPPER || c == CASE_LOWER || c == CASE_TITLE || c == CASE_SWAP) {
        for (usize i = 0; i < in.len; i++) {
            u32 x = cp[i];
            if (c == CASE_UPPER) {
                x = unicode_to_upper(x);
            } else if (c == CASE_LOWER) {
                x = unicode_to_lower(x);
            } else if (c == CASE_SWAP) {
                x = is_upper(x) ? unicode_to_lower(x) : unicode_to_upper(x);
            } else {
                // A word goes on after an apostrophe between letters: "don't".
                bool inside = i > 0 && (is_alnum(cp[i - 1]) ||
                                        (cp[i - 1] == '\'' && i > 1 && is_alnum(cp[i - 2])));
                x = inside ? unicode_to_lower(x) : unicode_to_upper(x);
            }
            put(&o, x);
        }
    } else {
        usize i = 0;
        while (i < in.len) {
            if (!is_alnum(cp[i]) && cp[i] != '_' && cp[i] != '-') {
                put(&o, cp[i++]);
                continue;
            }
            // A run of letters, digits, "_", "-", and blanks with a word on both sides.
            usize a = i, b = i;
            for (usize k = i; k < in.len; k++) {
                if (is_alnum(cp[k]) || cp[k] == '_' || cp[k] == '-')
                    b = k + 1;
                else if (!is_blank(cp[k]))
                    break;
            }
            usize lead = a, trail = b;
            while (lead < b && (cp[lead] == '_' || cp[lead] == '-')) lead++;
            while (trail > lead && (cp[trail - 1] == '_' || cp[trail - 1] == '-')) trail--;
            for (usize k = a; k < lead; k++) put(&o, cp[k]);
            put_words(&o, cp, lead, trail, c);
            for (usize k = trail; k < b; k++) put(&o, cp[k]);
            i = b;
        }
    }
    scratch_end(scratch);
    return (Str){o.ptr, o.len};
}

// --- line order ----------------------------------------------------------------------

static int cmp_bytes(Str a, Str b) {
    return str_cmp(a, b);
}

static int cmp_nocase(Str a, Str b) {
    usize i = 0, j = 0;
    while (i < a.len && j < b.len) {
        u32 x, y;
        i += utf8_decode((const u8 *)a.ptr + i, a.len - i, &x, NULL);
        j += utf8_decode((const u8 *)b.ptr + j, b.len - j, &y, NULL);
        x = unicode_to_lower(x);
        y = unicode_to_lower(y);
        if (x != y) return x < y ? -1 : 1;
    }
    if (i < a.len || j < b.len) return i < a.len ? 1 : -1;
    return cmp_bytes(a, b);
}

// Stable merge sort of line indices; ties keep their order.
static void sort_indices(u32 *idx, u32 *tmp, usize n, const Str *lines, bool nocase) {
    for (usize width = 1; width < n; width *= 2) {
        for (usize lo = 0; lo < n; lo += 2 * width) {
            usize mid = MIN(lo + width, n), hi = MIN(lo + 2 * width, n);
            usize a = lo, b = mid, k = lo;
            while (a < mid && b < hi) {
                Str x = lines[idx[a]], y = lines[idx[b]];
                int c = nocase ? cmp_nocase(x, y) : cmp_bytes(x, y);
                tmp[k++] = c <= 0 ? idx[a++] : idx[b++];
            }
            while (a < mid) tmp[k++] = idx[a++];
            while (b < hi) tmp[k++] = idx[b++];
        }
        memcpy(idx, tmp, n * sizeof *idx);
    }
}

Str text_order_lines(Arena *arena, Str s, LineOrder order) {
    ArenaMark scratch = scratch_begin(arena);
    usize n = 1;
    for (usize i = 0; i < s.len; i++) n += s.ptr[i] == '\n';
    Str *lines = arena_alloc_n(scratch.arena, Str, n);
    usize k = 0, from = 0;
    for (usize i = 0; i <= s.len; i++) {
        if (i == s.len || s.ptr[i] == '\n') {
            lines[k++] = str_sub(s, from, i);
            from = i + 1;
        }
    }
    u32 *idx = arena_alloc_n(scratch.arena, u32, n);
    u32 *tmp = arena_alloc_n(scratch.arena, u32, n);
    bool *drop = arena_alloc_n(scratch.arena, bool, n);
    for (usize i = 0; i < n; i++) idx[i] = (u32)i;
    if (order == LINES_SORT || order == LINES_SORT_NOCASE) {
        sort_indices(idx, tmp, n, lines, order == LINES_SORT_NOCASE);
    } else if (order == LINES_REVERSE) {
        for (usize i = 0; i < n; i++) idx[i] = (u32)(n - 1 - i);
    } else {
        // Sorted, equal lines are next to each other with the first one first.
        sort_indices(idx, tmp, n, lines, false);
        for (usize i = 1; i < n; i++)
            if (str_eq(lines[idx[i]], lines[idx[i - 1]])) drop[idx[i]] = true;
        for (usize i = 0; i < n; i++) idx[i] = (u32)i;
    }
    char *out = arena_push(arena, s.len + 1, 1);
    usize len = 0;
    bool first = true;
    for (usize i = 0; i < n; i++) {
        if (drop[idx[i]]) continue;
        if (!first) out[len++] = '\n';
        first = false;
        Str l = lines[idx[i]];
        memcpy(out + len, l.ptr, l.len);
        len += l.len;
    }
    scratch_end(scratch);
    return (Str){out, len};
}

// --- wrapping paragraphs -------------------------------------------------------------

typedef struct Prefix {
    usize len;        // bytes of the prefix, its blanks after it included
    usize marker;     // where a list item's marker starts; == len when there is none
    usize deco_start; // the comment markers and quotes: [deco_start, deco_end)
    usize deco_end;
} Prefix;

static bool blank_byte(char c) {
    return c == ' ' || c == '\t';
}

static usize skip_blank(Str l, usize i) {
    while (i < l.len && blank_byte(l.ptr[i])) i++;
    return i;
}

static Prefix line_prefix(Str l, const WrapOptions *o) {
    usize i = skip_blank(l, 0);
    Prefix p = {.deco_start = i};
    for (;;) {
        usize before = i;
        Str rest = str_sub(l, i, l.len);
        if (o->comment.len && str_starts_with(rest, o->comment)) {
            i += o->comment.len;
            while (i < l.len && l.ptr[i] == o->comment.ptr[o->comment.len - 1]) i++; // "///"
        } else if (o->stars && i < l.len && l.ptr[i] == '*' &&
                   (i + 1 == l.len || blank_byte(l.ptr[i + 1]))) {
            i++;
        } else if (i < l.len && l.ptr[i] == '>') {
            i++;
        }
        if (i == before) break;
        p.deco_end = i;
        i = skip_blank(l, i);
    }
    if (!p.deco_end) p.deco_end = p.deco_start;
    p.len = p.marker = i;
    usize m = i;
    if (m < l.len && (l.ptr[m] == '-' || l.ptr[m] == '+' || (l.ptr[m] == '*' && !o->stars))) {
        m++;
    } else {
        while (m < l.len && m - i < 9 && l.ptr[m] >= '0' && l.ptr[m] <= '9') m++;
        m = m > i && m < l.len && (l.ptr[m] == '.' || l.ptr[m] == ')') ? m + 1 : i;
    }
    if (m > i && m < l.len && blank_byte(l.ptr[m])) p.len = skip_blank(l, m);
    return p;
}

static u32 columns(Str s, u32 tab_width, u32 col) {
    for (usize i = 0; i < s.len;) {
        if (s.ptr[i] == '\t') {
            col += tab_width - col % tab_width;
            i++;
            continue;
        }
        usize next = grapheme_next(s, i);
        col += grapheme_width(str_sub(s, i, next));
        i = next;
    }
    return col;
}

static void put_str(ByteBuf *out, Str s) {
    array_append(out, (const u8 *)s.ptr, s.len);
}

// Lays out the words of lines[0..n) (all of one paragraph) after their prefixes.
static void wrap_paragraph(ByteBuf *out, const Str *lines, const Prefix *pre, usize n,
                           const WrapOptions *o, Arena *arena) {
    Str first = str_sub(lines[0], 0, pre[0].len), rest;
    if (n > 1) {
        rest = str_sub(lines[1], 0, pre[1].len);
    } else {
        // The marker of a list item becomes blanks on the lines after the first.
        // One byte more than needed, so that an empty prefix is an allocation too.
        char *p = arena_push(arena, pre[0].len + 1, 1); // mutate: ignore (see above)
        memcpy(p, lines[0].ptr, pre[0].len);
        for (usize i = pre[0].marker; i < pre[0].len; i++) p[i] = ' '; // mutate: ignore (see above)
        rest = (Str){p, pre[0].len};
    }
    Str eol = lines[0].len && lines[0].ptr[lines[0].len - 1] == '\r' ? S("\r\n") : S("\n");
    u32 width = MAX(o->width, 1); // mutate: ignore (widths 0 and 1 wrap alike)
    u32 tab = CLAMP(o->tab_width, 1, 16);
    Str prefix = first;
    u32 col = columns(prefix, tab, 0);
    put_str(out, prefix);
    bool line_empty = true;
    for (usize k = 0; k < n; k++) {
        Str body = str_sub(lines[k], pre[k].len, lines[k].len);
        if (body.len && body.ptr[body.len - 1] == '\r') body.len--;
        for (usize i = 0; i < body.len;) { // mutate: ignore (at body.len the next line breaks)
            i = skip_blank(body, i);
            if (i == body.len) break;
            usize j = i;
            while (j < body.len && !blank_byte(body.ptr[j])) j++;
            Str word = str_sub(body, i, j);
            i = j;
            u32 w = columns(word, tab, 0);
            if (!line_empty && col + 1 + w > width) {
                put_str(out, eol);
                prefix = rest;
                col = columns(prefix, tab, 0);
                put_str(out, prefix);
                line_empty = true;
            }
            if (!line_empty) {
                array_push(out, (u8)' ');
                col++;
            }
            put_str(out, word);
            col += w;
            line_empty = false;
        }
    }
    // The last line keeps the end it had: the line break after it is written by the caller.
    Str last = lines[n - 1];
    if (last.len && last.ptr[last.len - 1] == '\r') array_push(out, (u8)'\r');
}

Str text_wrap_paragraphs(Arena *arena, Str s, WrapOptions o) {
    ArenaMark scratch = scratch_begin(arena);
    usize n = 1;
    for (usize i = 0; i < s.len; i++) n += s.ptr[i] == '\n';
    Str *lines = arena_alloc_n(scratch.arena, Str, n);
    Prefix *pre = arena_alloc_n(scratch.arena, Prefix, n);
    for (usize i = 0, k = 0, from = 0; i <= s.len; i++) {
        if (i < s.len && s.ptr[i] != '\n') continue;
        lines[k] = str_sub(s, from, i);
        Str bare = lines[k];
        if (bare.len && bare.ptr[bare.len - 1] == '\r') bare.len--;
        pre[k] = line_prefix(bare, &o);
        k++;
        from = i + 1;
    }
    ByteBuf out = {0};
    for (usize i = 0; i < n;) {
        if (i) array_push(&out, (u8)'\n');
        Str bare = lines[i];
        if (bare.len && bare.ptr[bare.len - 1] == '\r') bare.len--;
        if (skip_blank(bare, pre[i].len) == bare.len) { // only a prefix: kept as it is
            put_str(&out, lines[i++]);
            continue;
        }
        // The paragraph goes on while lines have text, the same comment markers and quotes,
        // and do not start another list item.
        Str deco = str_sub(lines[i], pre[i].deco_start, pre[i].deco_end);
        usize j = i + 1;
        while (j < n) {
            Str b = lines[j];
            if (b.len && b.ptr[b.len - 1] == '\r') b.len--;
            if (skip_blank(b, pre[j].len) == b.len || pre[j].marker != pre[j].len) break;
            if (!str_eq(str_sub(lines[j], pre[j].deco_start, pre[j].deco_end), deco)) break;
            j++;
        }
        wrap_paragraph(&out, lines + i, pre + i, j - i, &o, scratch.arena);
        i = j;
    }
    scratch_end(scratch); // mutate: ignore (memory kept until the arena goes, not seen)
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return result;
}
