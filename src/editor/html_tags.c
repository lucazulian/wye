#include "editor/html_tags.h"

#include "base/array.h"

#include <string.h>

#define CLOSE_WINDOW KB(8)
#define CLOSE_CANDIDATES 256
#define PAIR_HALF_WINDOW KB(512)

static const char *const k_void_tags[] = {"area",  "base",   "br",    "col",  "embed",
                                          "hr",    "img",    "input", "link", "meta",
                                          "param", "source", "track", "wbr",  "keygen"};

// Words after which a '<' starts JSX rather than a generic: "return<div>".
static const char *const k_jsx_keywords[] = {"return", "yield", "await", "case",   "default",
                                             "else",   "in",    "of",    "typeof", "do"};

bool html_tag_name_char(u32 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '_' || c == ':' || c == '.' || c >= 0x80;
}

// 0x7f starting a name would change nothing: it is no name character, so the name is empty.
static bool name_start_char(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' ||
           c >= 0x80; // mutate: ignore
}

static bool is_space(u8 c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int lower(u8 c) {
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static bool eq_nocase(Str a, Str b) {
    if (a.len != b.len) return false;
    for (usize i = 0; i < a.len; i++)
        if (lower((u8)a.ptr[i]) != lower((u8)b.ptr[i])) return false;
    return true;
}

static bool is_void(Str name) {
    for (usize i = 0; i < ARRAY_LEN(k_void_tags); i++)
        if (eq_nocase(name, str_from_cstr(k_void_tags[i]))) return true;
    return false;
}

typedef enum TagKind {
    TAG_NONE, // the '<' does not start a tag
    TAG_OPEN,
    TAG_CLOSE,
    TAG_SELF, // "<x/>"
    TAG_SKIP, // a comment, CDATA, a doctype or a processing instruction
} TagKind;

typedef struct Tag {
    TagKind kind;
    usize name_start, name_end;
    usize end; // just after the '>', or `hi` for a SKIP that is not closed
} Tag;

static usize find(Str s, usize from, usize hi, const char *needle) {
    usize n = strlen(needle);
    for (usize i = from; i + n <= hi; i++)
        if (memcmp(s.ptr + i, needle, n) == 0) return i;
    return STR_NPOS;
}

static Tag skip_to(Str s, usize from, usize hi, const char *needle) {
    usize at = find(s, from, hi, needle);
    return (Tag){.kind = TAG_SKIP, .end = at == STR_NPOS ? hi : at + strlen(needle)};
}

// A comment or CDATA: `open` at `at`, up to after `close` (or to hi when it is not closed).
static bool skip_construct(Str s, usize at, usize hi, const char *open, const char *close,
                           Tag *out) {
    usize n = strlen(open);
    // An opener that just fits before hi is skipped to hi whether it is seen or not.
    if (hi - at < n || memcmp(s.ptr + at, open, n) != 0) return false; // mutate: ignore
    *out = skip_to(s, at + n, hi, close);
    return true;
}

// From a '{' to just after its '}', over quoted strings. STR_NPOS when not closed before hi.
static usize skip_expression(Str s, usize p, usize hi) {
    u32 depth = 0;
    for (; p < hi; p++) {
        u8 c = (u8)s.ptr[p];
        if (c == '"' || c == '\'' || c == '`') {
            for (p++; p < hi && (u8)s.ptr[p] != c; p++)
                if (s.ptr[p] == '\\') p++;
            if (p >= hi) return STR_NPOS; // mutate: ignore (from 0, the tag's own '<' ends it too)
        } else if (c == '{') {
            depth++;
        } else if (c == '}' && --depth == 0) {
            return p + 1; // mutate: ignore (the '}' is then read as an attribute character)
        }
    }
    return STR_NPOS; // mutate: ignore (from 0, the tag's own '<' ends it too)
}

// The tag that starts at the '<' at `at`, read no further than `hi`.
static Tag read_tag(Str s, usize at, usize hi, bool jsx) {
    Tag none = {.kind = TAG_NONE};
    usize p = at + 1;
    if (p >= hi) return none;
    u8 c = (u8)s.ptr[p];
    if (c == '!') {
        Tag t;
        if (skip_construct(s, at, hi, "<!--", "-->", &t) ||
            skip_construct(s, at, hi, "<![CDATA[", "]]>", &t))
            return t;
        return skip_to(s, p, hi, ">");
    }
    if (c == '?') return skip_to(s, p, hi, ">");
    if (c == '>') {
        if (!jsx) return none;
        return (Tag){.kind = TAG_OPEN, .name_start = p, .name_end = p, .end = p + 1};
    }
    bool closing = c == '/';
    if (closing) p++;
    Tag t = {.name_start = p};
    if (p < hi && name_start_char((u8)s.ptr[p]))
        while (p < hi && html_tag_name_char((u8)s.ptr[p])) p++;
    t.name_end = p;
    if (t.name_end == t.name_start && !(closing && jsx)) return none;
    if (closing) {
        while (p < hi && is_space((u8)s.ptr[p])) p++;
        if (p >= hi || s.ptr[p] != '>') return none;
        t.kind = TAG_CLOSE;
        t.end = p + 1; // mutate: ignore (the scan goes on over the '>', which is no tag)
        return t;
    }
    // After the name: attributes, "/>" or ">". "<T,>" and "<a<b" are not tags.
    if (p >= hi || !(is_space((u8)s.ptr[p]) || s.ptr[p] == '>' || s.ptr[p] == '/')) return none;
    while (p < hi) {
        c = (u8)s.ptr[p];
        if (c == '"' || c == '\'') {
            const char *q = memchr(s.ptr + p + 1, c, hi - p - 1);
            if (!q) return none;
            p = (usize)(q - s.ptr) + 1;
        } else if (c == '{' && jsx) {
            p = skip_expression(s, p, hi);
            if (p == STR_NPOS) return none;
        } else if (c == '>') {
            t.kind = TAG_OPEN;
            t.end = p + 1;
            return t;
        } else if (c == '/' && p + 1 < hi && s.ptr[p + 1] == '>') {
            t.kind = TAG_SELF; // mutate: ignore (TAG_NONE: neither closes nor pairs either)
            t.end = p + 2;     // mutate: ignore (the scan goes on over the '>', which is no tag)
            return t;
        } else if (c == '<') {
            return none;
        } else {
            p++;
        }
    }
    return none;
}

// In JSX, a '<' right after a name, ')' or ']' is a generic or a comparison, not a tag.
static bool ident_char(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '$' || c >= 0x80;
}

static bool jsx_tag_can_start(Str s, usize at) {
    if (!at) return true;
    u8 c = (u8)s.ptr[at - 1];
    if (c == ')' || c == ']') return false;
    if (!ident_char(c)) return true;
    usize from = at;
    while (from > 0 && ident_char((u8)s.ptr[from - 1])) from--;
    Str word = str_sub(s, from, at);
    for (usize i = 0; i < ARRAY_LEN(k_jsx_keywords); i++)
        if (str_eq(word, str_from_cstr(k_jsx_keywords[i]))) return true;
    return false;
}

// Whether `at` is inside a comment opened after `lo` and not closed before `at`.
static bool in_comment(Str s, usize lo, usize at) {
    usize open = STR_NPOS;
    for (usize i = lo; (i = find(s, i, at, "<!--")) != STR_NPOS; i++) open = i;
    return open != STR_NPOS && find(s, open + 4, at, "-->") == STR_NPOS;
}

Str html_close_tag(Arena *arena, Str before, bool jsx, bool xml) {
    Str none = {0};
    usize len = before.len;
    if (!len || before.ptr[len - 1] != '>') return none;
    usize lo = len > CLOSE_WINDOW ? len - CLOSE_WINDOW : 0; // mutate: ignore (lo is 0 either way)
    u32 tries = 0;
    // The first byte looked at is the '>' itself, so starting one later changes nothing.
    for (usize at = len - 1; at > lo && tries < CLOSE_CANDIDATES;) { // mutate: ignore
        at--;
        if (before.ptr[at] != '<') continue;
        tries++;
        // A tag that ends before the '>' may be inside a quoted value of the one that ends at it
        // ("<a title='<b>'>"), so the search goes on; none of them ending there leaves it text.
        Tag t = read_tag(before, at, len, jsx);
        if (t.kind == TAG_NONE || t.end != len) continue;
        if (t.kind != TAG_OPEN) return none;
        Str name = str_sub(before, t.name_start, t.name_end);
        if (!jsx && !xml && is_void(name)) return none;
        if (jsx && !jsx_tag_can_start(before, at)) return none;
        if (!jsx && in_comment(before, lo, at)) return none;
        return str_fmt(arena, "</%.*s>", STR_ARG(name));
    }
    return none;
}

typedef struct Scanner {
    Str s;
    usize pos, hi;
    bool jsx, html;
} Scanner;

// The next tag that has a name (open, close or self-closing); false at the end.
static bool next_tag(Scanner *sc, Tag *out) {
    while (sc->pos < sc->hi) { // mutate: ignore (memchr of nothing finds nothing)
        const char *lt = memchr(sc->s.ptr + sc->pos, '<', sc->hi - sc->pos);
        if (!lt) break;
        usize at = (usize)(lt - sc->s.ptr);
        Tag t = read_tag(sc->s, at, sc->hi, sc->jsx);
        if (t.kind == TAG_NONE) {
            sc->pos = at + 1;
            continue;
        }
        sc->pos = t.end;
        if (t.kind == TAG_SKIP) continue;
        Str name = str_sub(sc->s, t.name_start, t.name_end);
        if (sc->html && t.kind == TAG_OPEN &&
            (eq_nocase(name, S("script")) || eq_nocase(name, S("style")))) {
            // Raw text up to its closing tag, which is read next.
            usize p = t.end;
            for (; p + 1 < sc->hi; p++) {
                if (sc->s.ptr[p] != '<' || sc->s.ptr[p + 1] != '/') continue;
                Str rest = str_sub(sc->s, p + 2, MIN(p + 2 + name.len, sc->hi));
                if (eq_nocase(rest, name)) break;
            }
            sc->pos = p;
        }
        *out = t;
        return true;
    }
    sc->pos = sc->hi; // mutate: ignore (another call finds no '<' either)
    return false;
}

static bool same_name(const Scanner *sc, const Tag *a, Str name) {
    Str n = str_sub(sc->s, a->name_start, a->name_end);
    return sc->html ? eq_nocase(n, name) : str_eq(n, name);
}

bool html_tag_pair(Str text, u32 offset, bool jsx, bool xml, u32 *name_start, u32 *name_end,
                   u32 *other_start, u32 *other_end) {
    // No name ends past the text, and 4 GB of text is not tested.
    if (offset > text.len || text.len > UINT32_MAX) return false; // mutate: ignore
    usize lo = offset - MIN(offset, (u32)PAIR_HALF_WINDOW);
    usize hi = MIN(text.len, (usize)offset + PAIR_HALF_WINDOW);
    Scanner sc = {.s = text, .pos = lo, .hi = hi, .jsx = jsx, .html = !jsx && !xml};
    Tag target = {0}, t; // mutate: ignore (target is set before it is read)
    bool found = false;
    while (!found && next_tag(&sc, &t)) {
        if (t.name_start > offset) return false;
        found = t.name_end >= offset && t.kind != TAG_SELF;
        target = t;
    }
    if (!found) return false;
    Str name = str_sub(text, target.name_start, target.name_end);
    if (sc.html && is_void(name)) return false;
    Tag pair = {0}; // mutate: ignore (pair is set before it is read)
    bool paired = false;
    if (target.kind == TAG_OPEN) {
        u32 depth = 1;
        while (!paired && next_tag(&sc, &t)) {
            if (t.kind == TAG_SELF || !same_name(&sc, &t, name)) continue;
            if (t.kind == TAG_OPEN)
                depth++;
            else
                depth--;
            paired = depth == 0;
            pair = t;
        }
    } else {
        // The open tag left unmatched last before the closing one.
        Array(Tag) open = {0};
        Scanner back = {.s = text, .pos = lo, .hi = target.name_start, .jsx = jsx, .html = sc.html};
        while (next_tag(&back, &t)) {
            if (t.kind == TAG_SELF || !same_name(&back, &t, name)) continue;
            if (t.kind == TAG_OPEN)
                array_push(&open, t);
            else if (open.len)
                open.len--;
        }
        paired = open.len > 0;
        if (paired) pair = array_last(&open);
        array_free(&open); // mutate: ignore (a leak, which LeakSanitizer does not see on macOS)
    }
    if (!paired) return false;
    *name_start = (u32)target.name_start;
    *name_end = (u32)target.name_end;
    *other_start = (u32)pair.name_start;
    *other_end = (u32)pair.name_end;
    return true;
}

// Where a tag read by next_tag starts: its '<', before "/" for a closing tag.
static usize tag_start(const Tag *t) {
    return t->kind == TAG_CLOSE ? t->name_start - 2 : t->name_start - 1;
}

bool html_enclosing_element(Str text, u32 start, u32 end, bool jsx, bool xml, HtmlElement *out) {
    if (start > end || end > text.len) return false;
    // Only a text of exactly 4 GiB - 1 bytes would tell `>=` from `>`.
    if (text.len > UINT32_MAX) return false; // mutate: ignore (see above)
    usize lo = start - MIN(start, (u32)PAIR_HALF_WINDOW);
    usize hi = MIN(text.len, (usize)end + PAIR_HALF_WINDOW);
    Scanner sc = {.s = text, .pos = lo, .hi = hi, .jsx = jsx, .html = !jsx && !xml};
    Array(Tag) open = {0};
    Tag t;
    bool found = false;
    // Elements are complete in the order they close, so the first that holds the range is the
    // innermost one.
    while (!found && next_tag(&sc, &t)) {
        if (t.kind == TAG_SELF) continue;
        Str name = str_sub(text, t.name_start, t.name_end);
        if (t.kind == TAG_OPEN) {
            if (!sc.html || !is_void(name)) array_push(&open, t);
            continue;
        }
        // The nearest open tag of the name; those opened after it are left unclosed, as HTML
        // allows for <p> and <li>.
        usize k = open.len;
        while (k > 0 && !same_name(&sc, &open.items[k - 1], name)) k--;
        if (k == 0) continue;
        Tag o = open.items[k - 1];
        open.len = k - 1;
        usize os = tag_start(&o), ce = t.end;
        if (os <= start && end <= ce && !(os == start && ce == end)) {
            *out = (HtmlElement){(u32)os, (u32)o.end, (u32)tag_start(&t), (u32)ce};
            found = true;
        }
    }
    array_free(&open); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return found;
}
