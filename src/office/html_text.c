#include "office/html_text.h"

#include "base/array.h"
#include "base/utf8.h"

#include <string.h>

#define HTML_TITLE_MAX 512 // bytes of a title
#define HTML_HREF_MAX 2048 // bytes of a link's address; a longer one is left out
#define HTML_LIST_INDENT 8 // levels of a nested list that are indented
#define ENTITY_NAME_MAX 8  // mutate: ignore (bytes of a reference's name: more than any has)

// The character references of the common set, by name.
static const struct {
    const char *name;
    u32 cp; // 0: nothing is written
} k_entities[] = {
    {"amp", '&'},       {"lt", '<'},       {"gt", '>'},       {"quot", '"'},     {"apos", '\''},
    {"nbsp", ' '},      {"ensp", ' '},     {"emsp", ' '},     {"thinsp", ' '},   {"shy", 0},
    {"zwj", 0},         {"zwnj", 0},       {"copy", 0xA9},    {"reg", 0xAE},     {"trade", 0x2122},
    {"hellip", 0x2026}, {"mdash", 0x2014}, {"ndash", 0x2013}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
    {"sbquo", 0x201A},  {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"bdquo", 0x201E}, {"laquo", 0xAB},
    {"raquo", 0xBB},    {"bull", 0x2022},  {"middot", 0xB7},  {"deg", 0xB0},     {"times", 0xD7},
    {"divide", 0xF7},   {"plusmn", 0xB1},  {"euro", 0x20AC},  {"pound", 0xA3},   {"yen", 0xA5},
    {"cent", 0xA2},     {"sect", 0xA7},    {"para", 0xB6},    {"micro", 0xB5},   {"frac12", 0xBD},
    {"frac14", 0xBC},   {"frac34", 0xBE},  {"larr", 0x2190},  {"uarr", 0x2191},  {"rarr", 0x2192},
    {"darr", 0x2193},   {"harr", 0x2194},  {"iexcl", 0xA1},   {"iquest", 0xBF},  {"agrave", 0xE0},
    {"aacute", 0xE1},   {"acirc", 0xE2},   {"auml", 0xE4},    {"ccedil", 0xE7},  {"egrave", 0xE8},
    {"eacute", 0xE9},   {"ecirc", 0xEA},   {"euml", 0xEB},    {"igrave", 0xEC},  {"iacute", 0xED},
    {"iuml", 0xEF},     {"ntilde", 0xF1},  {"ograve", 0xF2},  {"oacute", 0xF3},  {"ocirc", 0xF4},
    {"ouml", 0xF6},     {"ugrave", 0xF9},  {"uacute", 0xFA},  {"ucirc", 0xFB},   {"uuml", 0xFC},
    {"szlig", 0xDF},    {"Agrave", 0xC0},  {"Aacute", 0xC1},  {"Auml", 0xC4},    {"Ccedil", 0xC7},
    {"Egrave", 0xC8},   {"Eacute", 0xC9},  {"Ntilde", 0xD1},  {"Ouml", 0xD6},    {"Uuml", 0xDC},
};

typedef struct Html {
    Str in;
    ByteBuf out;
    bool full;     // HTML_TEXT_MAX reached: nothing more is written
    bool space;    // white space seen since the last character written
    u32 skip;      // nav, svg and template elements open: their contents are dropped
    u32 svg;       // svg elements open: their titles are not the page's
    bool head;     // in the head, which may end without its end tag
    u32 pre;       // pre elements open
    bool pre_line; // just after <pre>, where a first line break is not the text's
    u32 lists;     // ul and ol open
    bool link;     // a link is open, its "[" written at out.len == link_at
    usize link_at;
    ByteBuf href; // the open link's address
    bool titled;  // the page's title was read
    ByteBuf title;
} Html;

static void put(Html *h, const void *s, usize n) {
    if (h->full || h->out.len + n > HTML_TEXT_MAX)
        h->full = true;
    else
        array_append(&h->out, (const u8 *)s, n);
}

static void put_cp(Html *h, u32 cp) {
    u8 buf[4];
    put(h, buf, utf8_encode(cp, buf));
}

static u8 last(const Html *h) {
    return h->out.len ? h->out.items[h->out.len - 1] : '\n';
}

static bool is_space(u32 cp) {
    return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f';
}

// Characters that are never written: controls, and the byte order mark.
static bool unwritten(u32 cp) {
    if (is_space(cp)) return false;
    if (cp < 0x20) return true; // mutate: ignore (0x20 is white space, returned above)
    return (cp >= 0x7F && cp < 0xA0) || cp == 0xFEFF;
}

// The space owed before the next character, unless at the start of a line.
static void flush_space(Html *h) {
    if (h->space && last(h) != '\n' && last(h) != ' ') put(h, " ", 1);
    h->space = false;
}

// Ends the line, and `n - 1` blank lines after it, unless at the start of the text.
// A space owed is not written after it: the line starts.
static void breaks(Html *h, u32 n) {
    if (!h->out.len || h->full) return;
    while (h->out.len && h->out.items[h->out.len - 1] == ' ') h->out.len--;
    Str out = {(const char *)h->out.items, h->out.len};
    u32 have = (u32)str_ends_with(out, S("\n")) + (u32)str_ends_with(out, S("\n\n"));
    for (; have < n; have++) put(h, "\n", 1);
}

static void text_cp(Html *h, u32 cp) {
    if (h->skip || h->head || unwritten(cp)) return;
    if (h->pre) {
        if (cp == '\r') return;
        if (cp == '\n' && h->pre_line) {
            h->pre_line = false;
            return;
        }
        h->pre_line = false;
        put_cp(h, cp == '\f' ? ' ' : cp);
        return;
    }
    if (is_space(cp)) {
        h->space = true;
        return;
    }
    flush_space(h);
    put_cp(h, cp);
}

static bool is_alpha(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool is_digit(u8 c) {
    return c >= '0' && c <= '9';
}

static u8 lower(u8 c) {
    return c >= 'A' && c <= 'Z' ? (u8)(c - 'A' + 'a') : c; // mutate: ignore (no word has a z)
}

static i32 hex_value(u8 c) {
    if (is_digit(c)) return c - '0';
    c = lower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// A character reference at `at` (an '&'): its length, and its character in *cp (0: none
// written). 0 when it is not one: the '&' is text.
static usize entity(Str s, usize at, u32 *cp) {
    const u8 *p = (const u8 *)s.ptr;
    usize i = at + 1;
    if (i < s.len && p[i] == '#') {
        i++;
        bool hex = i < s.len && (p[i] == 'x' || p[i] == 'X');
        i += hex;
        usize digits = i;
        u32 v = 0;
        for (; i < s.len; i++) {
            i32 d = hex ? hex_value(p[i]) : is_digit(p[i]) ? p[i] - '0' : -1;
            if (d < 0) break;
            if (v <= 0x10FFFF) v = v * (hex ? 16 : 10) + (u32)d; // mutate: ignore (past it: U+FFFD)
        }
        if (i == digits) return 0;
        if (i < s.len && p[i] == ';') i++;
        // Surrogates and what is past U+10FFFF are written U+FFFD by utf8_encode.
        *cp = v ? v : UTF8_REPLACEMENT;
        return i - at;
    }
    usize start = i;
    while (i < s.len && i - start != ENTITY_NAME_MAX && (is_alpha(p[i]) || is_digit(p[i]))) i++;
    if (i == start || i >= s.len || p[i] != ';') return 0;
    Str name = str_sub(s, start, i);
    for (usize k = 0; k < ARRAY_LEN(k_entities); k++) {
        if (str_eq(name, str_from_cstr(k_entities[k].name))) {
            *cp = k_entities[k].cp;
            return i + 1 - at;
        }
    }
    return 0;
}

// The character at `at`, a reference decoded: its length, and the character in *cp (0: none).
static usize char_at(Str s, usize at, u32 *cp) {
    if (s.ptr[at] == '&') {
        usize n = entity(s, at, cp);
        if (n) return n;
    }
    return utf8_decode((const u8 *)s.ptr + at, s.len - at, cp, NULL);
}

// The text of a range, references decoded, white space made single spaces, trimmed, into
// `b`, at most `max` bytes.
static void plain_text(ByteBuf *b, Str s, usize max) {
    bool space = false;
    for (usize i = 0; i < s.len;) {
        u32 cp;
        i += char_at(s, i, &cp);
        if (!cp || unwritten(cp)) continue;
        if (is_space(cp)) {
            space = b->len > 0;
            continue;
        }
        u8 buf[4];
        u32 n = utf8_encode(cp, buf);
        if (b->len + space + n > max) return;
        if (space) array_push(b, ' ');
        space = false;
        array_append(b, buf, n);
    }
}

static bool starts_nocase(Str s, const char *prefix) {
    usize n = strlen(prefix);
    if (s.len < n) return false;
    for (usize i = 0; i < n; i++)
        if (lower((u8)s.ptr[i]) != (u8)prefix[i]) return false;
    return true;
}

// An address as it goes in a Markdown link. False when there is none worth giving.
static bool make_href(Html *h, Str raw) {
    array_clear(&h->href);
    raw = str_trim(raw);
    if (raw.len > HTML_HREF_MAX) return false; // mutate: ignore (refused below too; spares work)
    for (usize i = 0; i < raw.len;) {
        u32 cp;
        i += char_at(raw, i, &cp);
        if (!cp || unwritten(cp) || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f') continue;
        if (cp == ' ' || cp == '(' || cp == ')' || cp == '<' || cp == '>') {
            char esc[4];
            static const char hexd[] = "0123456789ABCDEF";
            esc[0] = '%', esc[1] = hexd[cp >> 4], esc[2] = hexd[cp & 15];
            array_append(&h->href, (const u8 *)esc, 3);
            continue;
        }
        u8 buf[4];
        array_append(&h->href, buf, utf8_encode(cp, buf));
    }
    Str href = {(const char *)h->href.items, h->href.len};
    return href.len && href.len <= HTML_HREF_MAX && href.ptr[0] != '#' &&
           !starts_nocase(href, "javascript:");
}

static bool name_is(const char *name, const char *const *set, usize count) {
    for (usize i = 0; i < count; i++)
        if (!strcmp(name, set[i])) return true;
    return false;
}

static const char *const k_dropped[] = {"nav", "svg", "template"};
static const char *const k_paragraphs[] = {"p", "blockquote", "table", "hr", "dl", "figure"};
static const char *const k_lines[] = {
    "div",  "section", "article", "header",     "footer",   "main",    "aside",   "tr",
    "dt",   "dd",      "form",    "figcaption", "address",  "details", "summary", "fieldset",
    "body", "caption", "center",  "option",     "textarea", "label",   "legend",  "noscript"};

static void open_tag(Html *h, const char *name, bool closing, bool self_closing, Str href) {
    if (!strcmp(name, "head")) {
        h->head = !closing;
        return;
    }
    if (!strcmp(name, "body") || !strcmp(name, "html")) h->head = false;
    if (name_is(name, k_dropped, ARRAY_LEN(k_dropped))) {
        bool svg = !strcmp(name, "svg");
        if (!closing && !self_closing) {
            h->skip++;
            h->svg += svg;
        } else if (closing && h->skip) {
            h->skip--;
            if (svg && h->svg) h->svg--;
        }
        return;
    }
    if (h->skip || h->head) return;
    if (!strcmp(name, "br")) {
        if (h->pre) {
            put(h, "\n", 1);
            return;
        }
        // Not more than one blank line; a space owed is not written at the line's start.
        while (h->out.len && h->out.items[h->out.len - 1] == ' ') h->out.len--;
        Str out = {(const char *)h->out.items, h->out.len};
        if (out.len && !str_ends_with(out, S("\n\n"))) put(h, "\n", 1);
        return;
    }
    if (!strcmp(name, "pre")) {
        if (!closing) {
            if (!h->pre++) {
                breaks(h, 2);
                put(h, "```\n", 4);
            }
            h->pre_line = true;
        } else if (h->pre && !--h->pre) {
            if (last(h) != '\n') put(h, "\n", 1);
            put(h, "```", 3);
            breaks(h, 2);
        }
        return;
    }
    if (h->pre) return; // inside pre only the text and its line breaks count
    if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]) {
        breaks(h, 2);
        if (!closing) {
            static const char hashes[] = "###### ";
            u32 level = (u32)(name[1] - '0');
            put(h, hashes + 6 - level, level + 1);
        }
        return;
    }
    if (!strcmp(name, "ul") || !strcmp(name, "ol")) {
        if (!closing)
            h->lists++;
        else if (h->lists)
            h->lists--;
        breaks(h, h->lists ? 1 : 2);
        return;
    }
    if (!strcmp(name, "li")) {
        if (closing) return;
        breaks(h, 1);
        for (u32 i = 1; i < MIN(h->lists, HTML_LIST_INDENT); i++) put(h, "  ", 2);
        put(h, "- ", 2);
        return;
    }
    if (!strcmp(name, "a")) {
        if (!closing && !h->link && make_href(h, href)) {
            flush_space(h);
            put(h, "[", 1);
            h->link = !h->full;
            h->link_at = h->out.len;
        } else if (closing && h->link) {
            h->link = false;
            // A space owed is not in the text yet: the text ends with what was written.
            if (h->out.len == h->link_at) {
                h->out.len--; // no text: no link
            } else {
                put(h, "](", 2);
                put(h, h->href.items, h->href.len);
                put(h, ")", 1);
            }
        }
        return;
    }
    if (!strcmp(name, "td") || !strcmp(name, "th")) {
        h->space = true;
        return;
    }
    if (name_is(name, k_paragraphs, ARRAY_LEN(k_paragraphs)))
        breaks(h, 2);
    else if (name_is(name, k_lines, ARRAY_LEN(k_lines)))
        breaks(h, 1);
}

// Where the end tag `</name` of a raw text element starts at `from` or after; s.len for none.
static usize raw_end(Str s, usize from, const char *name) {
    usize n = strlen(name);
    for (usize i = from; i < s.len; i++) { // mutate: ignore (at the end, nothing is left)
        Str rest = str_sub(s, i, s.len);
        // An end tag cut by the end of the page ends the element as well as it would.
        if (!str_starts_with(rest, S("</")) || rest.len < 2 + n) continue; // mutate: ignore
        bool same = true;
        for (usize k = 0; k < n && same; k++) same = lower((u8)rest.ptr[2 + k]) == (u8)name[k];
        if (!same) continue;
        u8 after = rest.len > 2 + n ? (u8)rest.ptr[2 + n] : '>'; // mutate: ignore (as above)
        if (after == '>' || after == '/' || is_space(after)) return i;
    }
    return s.len;
}

// Past the '>' at or after `from`.
static usize past_gt(Str s, usize from) {
    const char *gt = memchr(s.ptr + from, '>', s.len - from);
    return gt ? (usize)(gt - s.ptr) + 1 : s.len;
}

// A tag, a comment or a declaration at `at` (a '<'): returns where the text goes on.
static usize tag(Html *h, usize at) {
    Str s = h->in;
    const u8 *p = (const u8 *)s.ptr;
    usize i = at + 1;
    if (i < s.len && p[i] == '!') {
        if (str_starts_with(str_sub(s, i, s.len), S("!--"))) {
            usize end = str_find(str_sub(s, i + 1, s.len), S("-->"));
            return end == STR_NPOS ? s.len : i + 1 + end + 3;
        }
        return past_gt(s, i);
    }
    if (i < s.len && p[i] == '?') return past_gt(s, i);
    bool closing = i < s.len && p[i] == '/';
    i += closing;
    if (i >= s.len || !is_alpha(p[i])) {
        if (closing) return past_gt(s, i); // "</" and no name: dropped to its '>'
        text_cp(h, '<');
        return at + 1;
    }
    char name[16];
    usize len = 0;
    for (; i < s.len && (is_alpha(p[i]) || is_digit(p[i]) || p[i] == '-' || p[i] == ':'); i++)
        if (len < sizeof name - 1) name[len++] = (char)lower(p[i]);
    name[len] = 0; // a longer name is cut, and is still none we know
    Str href = S("");
    bool self_closing = false;
    // The attributes, up to the '>'.
    while (i < s.len && p[i] != '>') {
        if (is_space(p[i]) || p[i] == '/') {
            self_closing = p[i] == '/';
            i++;
            continue;
        }
        self_closing = false;
        usize name_at = i;
        while (i < s.len && !is_space(p[i]) && p[i] != '=' && p[i] != '>' && p[i] != '/') i++;
        if (i == name_at) i++; // a lone '=' or quote: passed over
        Str attr = str_sub(s, name_at, i);
        while (i < s.len && is_space(p[i])) i++;
        if (i >= s.len || p[i] != '=') continue;
        i++;
        while (i < s.len && is_space(p[i])) i++;
        Str value;
        if (i < s.len && (p[i] == '"' || p[i] == '\'')) {
            const u8 *q = memchr(p + i + 1, p[i], s.len - i - 1);
            usize end = q ? (usize)(q - p) : s.len;
            value = str_sub(s, i + 1, end);
            i = q ? end + 1 : s.len;
        } else {
            usize v = i;
            while (i < s.len && !is_space(p[i]) && p[i] != '>') i++;
            value = str_sub(s, v, i);
        }
        if (attr.len == 4 && lower((u8)attr.ptr[0]) == 'h' && lower((u8)attr.ptr[1]) == 'r' &&
            lower((u8)attr.ptr[2]) == 'e' && lower((u8)attr.ptr[3]) == 'f')
            href = value;
    }
    if (i >= s.len) return s.len; // a tag cut by the end of the page is none
    usize next = i + 1;
    bool raw =
        !closing && (!strcmp(name, "script") || !strcmp(name, "style") || !strcmp(name, "title"));
    if (raw) {
        usize end = raw_end(s, next, name);
        if (!strcmp(name, "title") && !h->titled && !h->svg) {
            h->titled = true;
            plain_text(&h->title, str_sub(s, next, end), HTML_TITLE_MAX);
        }
        return past_gt(s, end);
    }
    if (name[0]) open_tag(h, name, closing, self_closing, href);
    return next;
}

Str html_to_text(Arena *arena, Str html, Str *title) {
    Html h = {.in = html};
    for (usize i = 0; i < html.len && !h.full;) {
        if (html.ptr[i] == '<') {
            i = tag(&h, i);
            continue;
        }
        u32 cp;
        i += char_at(html, i, &cp);
        if (cp) text_cp(&h, cp);
    }
    if (h.pre && !h.full) {
        if (last(&h) != '\n') put(&h, "\n", 1);
        put(&h, "```", 3);
    }
    while (h.out.len && (h.out.items[h.out.len - 1] == '\n' || h.out.items[h.out.len - 1] == ' '))
        h.out.len--;
    Str out = str_dup(arena, (Str){(const char *)h.out.items, h.out.len});
    if (title) *title = str_dup(arena, (Str){(const char *)h.title.items, h.title.len});
    array_free(&h.out);   // mutate: ignore (a leak, which the macOS sanitizers do not report)
    array_free(&h.href);  // mutate: ignore (likewise)
    array_free(&h.title); // mutate: ignore (likewise)
    return out;
}

bool html_is_html(Str content_type, Str body) {
    Str type = str_trim(content_type);
    if (starts_nocase(type, "text/html") || starts_nocase(type, "application/xhtml")) return true;
    if (type.len && !starts_nocase(type, "application/octet-stream")) return false;
    if (str_starts_with(body, S("\xEF\xBB\xBF"))) body = str_sub(body, 3, body.len);
    body = str_trim(body);
    static const char *const starts[] = {"<!doctype html", "<html",  "<head",
                                         "<body",          "<title", "<meta"};
    for (usize i = 0; i < ARRAY_LEN(starts); i++) {
        if (!starts_nocase(body, starts[i])) continue;
        usize n = strlen(starts[i]);
        u8 after = body.len > n ? (u8)body.ptr[n] : '>';
        if (after == '>' || after == '/' || is_space(after)) return true;
    }
    return false;
}
