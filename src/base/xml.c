#include "base/xml.h"

#include "base/array.h"
#include "base/utf8.h"

#include <string.h>

void xml_init(Xml *x, Str src) {
    *x = (Xml){.src = src};
    // A byte order mark is not part of the document.
    if (src.len >= 3 && !memcmp(src.ptr, "\xef\xbb\xbf", 3)) x->pos = 3;
}

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool is_name(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-' || c == '.' || c == ':' || (u8)c >= 0x80;
}

static XmlEvent fail(Xml *x, const char *why) {
    x->error = why;
    x->pos = x->src.len;
    return XML_ERROR;
}

static bool at(const Xml *x, const char *s) {
    usize n = strlen(s);
    return x->src.len - x->pos >= n && !memcmp(x->src.ptr + x->pos, s, n);
}

// Moves past the next `end`. False when there is none.
static bool skip_past(Xml *x, const char *end) {
    usize found = str_find(str_sub(x->src, x->pos, x->src.len), str_from_cstr(end));
    if (found == STR_NPOS) return false;
    x->pos += found + strlen(end);
    return true;
}

// <!DOCTYPE ... [ ... ]>: to its closing bracket, whatever its internal subset holds.
static bool skip_doctype(Xml *x) {
    u32 square = 0;
    for (; x->pos < x->src.len; x->pos++) {
        char c = x->src.ptr[x->pos];
        if (c == '[') square++;
        if (c == ']' && square) square--;
        if (c == '>' && !square) {
            x->pos++;
            return true;
        }
    }
    return false;
}

static XmlEvent open_tag(Xml *x) {
    usize start = ++x->pos;
    while (x->pos < x->src.len && is_name(x->src.ptr[x->pos])) x->pos++;
    x->name = str_sub(x->src, start, x->pos);
    if (!x->name.len) return fail(x, "a tag has no name");
    // To the end of the tag; a '>' inside a quoted value does not end it.
    usize attrs = x->pos;
    char quote = 0;
    for (; x->pos < x->src.len; x->pos++) {
        char c = x->src.ptr[x->pos];
        if (quote) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '>') {
            break;
        } else if (c == '<') {
            return fail(x, "a tag is not closed");
        }
    }
    if (x->pos >= x->src.len) return fail(x, "a tag is not closed");
    bool self = x->pos > attrs && x->src.ptr[x->pos - 1] == '/';
    x->attrs = str_sub(x->src, attrs, x->pos - (self ? 1 : 0));
    x->pos++;
    if (x->depth >= XML_MAX_DEPTH) return fail(x, "elements are nested too deeply");
    x->open[x->depth++] = x->name;
    x->closing_self = self;
    return XML_OPEN;
}

static XmlEvent close_tag(Xml *x) {
    usize start = x->pos += 2;
    while (x->pos < x->src.len && is_name(x->src.ptr[x->pos])) x->pos++;
    x->name = str_sub(x->src, start, x->pos);
    while (x->pos < x->src.len && is_space(x->src.ptr[x->pos])) x->pos++;
    if (x->pos >= x->src.len || x->src.ptr[x->pos] != '>') return fail(x, "a tag is not closed");
    x->pos++;
    if (!x->depth || !str_eq(x->open[x->depth - 1], x->name))
        return fail(x, "an element is closed that is not the one open");
    x->depth--;
    return XML_CLOSE;
}

XmlEvent xml_next(Xml *x) {
    x->cdata = false;
    if (x->error) return XML_ERROR;
    if (x->closing_self) {
        x->closing_self = false;
        x->name = x->open[--x->depth];
        return XML_CLOSE;
    }
    for (;;) {
        if (x->pos >= x->src.len)
            return x->depth ? fail(x, "the document ends inside an element") : XML_END;
        if (x->src.ptr[x->pos] != '<') {
            usize start = x->pos;
            while (x->pos < x->src.len && x->src.ptr[x->pos] != '<') x->pos++;
            x->text = str_sub(x->src, start, x->pos);
            bool blank = !str_trim(x->text).len;
            if (blank && (!x->keep_space || !x->depth)) continue;
            if (!x->depth) return fail(x, "there is text outside the document's element");
            return XML_TEXT;
        }
        if (at(x, "<!--")) {
            if (!skip_past(x, "-->")) return fail(x, "a comment is not closed");
        } else if (at(x, "<![CDATA[")) {
            usize start = x->pos + 9;
            if (!skip_past(x, "]]>")) return fail(x, "a CDATA section is not closed");
            x->text = str_sub(x->src, start, x->pos - 3);
            x->cdata = true;
            if (!x->depth) return fail(x, "there is text outside the document's element");
            if (x->text.len) return XML_TEXT;
        } else if (at(x, "<?")) {
            if (!skip_past(x, "?>")) return fail(x, "a processing instruction is not closed");
        } else if (at(x, "<!")) {
            if (!skip_doctype(x)) return fail(x, "a declaration is not closed");
        } else if (at(x, "</")) {
            return close_tag(x);
        } else {
            return open_tag(x);
        }
    }
}

bool xml_skip(Xml *x) {
    u32 depth = x->depth;
    if (!depth) return false;
    for (;;) {
        XmlEvent ev = xml_next(x);
        if (ev == XML_END || ev == XML_ERROR) return false;
        if (ev == XML_CLOSE && x->depth < depth) return true;
    }
}

bool xml_leaf(Xml *x, Arena *arena, Str *text) {
    u32 depth = x->depth;
    *text = S("");
    if (!depth) return false;
    for (;;) {
        XmlEvent ev = xml_next(x);
        if (ev == XML_END || ev == XML_ERROR) return false;
        if (ev == XML_CLOSE && x->depth < depth) return true;
        // The text of the element itself, not of what is inside it; the first piece.
        if (ev == XML_TEXT && x->depth == depth && !text->len)
            *text = x->cdata ? str_dup(arena, x->text) : xml_decode(arena, str_trim(x->text));
    }
}

bool xml_attr(const Xml *x, Arena *arena, const char *name, Str *value) {
    Str a = x->attrs, want = str_from_cstr(name);
    usize i = 0;
    // The attributes are a slice of a tag that open_tag has seen closed, with its quotes
    // paired: the byte after them is '>' or '/', which is no name, blank, '=' or quote. So a
    // bound one further changes nothing, and a value always ends. Hence the marks below.
    while (i < a.len) {
        while (i < a.len && !is_name(a.ptr[i])) i++; // mutate: ignore
        usize start = i;
        while (i < a.len && is_name(a.ptr[i])) i++; // mutate: ignore
        Str key = str_sub(a, start, i);
        while (i < a.len && is_space(a.ptr[i])) i++; // mutate: ignore
        if (i >= a.len || a.ptr[i] != '=') continue; // mutate: ignore
        i++;
        while (i < a.len && is_space(a.ptr[i])) i++; // mutate: ignore
        // mutate: ignore
        if (i >= a.len || (a.ptr[i] != '"' && a.ptr[i] != '\'')) continue; // mutate: ignore
        char quote = a.ptr[i++];
        usize from = i;
        while (i < a.len && a.ptr[i] != quote) i++; // mutate: ignore
        if (i >= a.len) return false;               // mutate: ignore
        if (key.len && str_eq(key, want)) {
            *value = xml_decode(arena, str_sub(a, from, i));
            return true;
        }
        i++; // mutate: ignore, a closing quote is skipped as what is no name anyway
    }
    return false;
}

static void push_utf8(ByteBuf *out, u32 cp) {
    // What no text can hold is the replacement character.
    if (!cp || cp > 0x10ffff) cp = 0xfffd;
    // mutate: ignore, utf8_encode replaces half a surrogate pair by itself
    if (cp >= 0xd800 && cp <= 0xdfff) cp = 0xfffd; // mutate: ignore
    u8 buf[4];
    u32 n = utf8_encode(cp, buf);
    array_append(out, buf, n);
}

Str xml_decode(Arena *arena, Str raw) {
    if (str_find_char(raw, '&') == STR_NPOS) return str_dup(arena, raw);
    static const struct {
        const char *name;
        char c;
    } named[] = {{"lt;", '<'}, {"gt;", '>'}, {"amp;", '&'}, {"quot;", '"'}, {"apos;", '\''}};
    ByteBuf out = {0};
    for (usize i = 0; i < raw.len;) {
        if (raw.ptr[i] != '&') {
            array_push(&out, (u8)raw.ptr[i++]);
            continue;
        }
        Str rest = str_sub(raw, i + 1, raw.len);
        bool done = false;
        for (usize k = 0; k < ARRAY_LEN(named) && !done; k++) {
            usize n = strlen(named[k].name);
            if (rest.len < n || memcmp(rest.ptr, named[k].name, n) != 0) continue;
            array_push(&out, (u8)named[k].c);
            i += 1 + n;
            done = true;
        }
        if (!done && rest.len >= 2 && rest.ptr[0] == '#') {
            bool hex = rest.ptr[1] == 'x' || rest.ptr[1] == 'X';
            usize k = hex ? 2 : 1, digits = 0;
            u32 cp = 0;
            for (; k < rest.len && digits < 8; k++, digits++) {
                char c = rest.ptr[k];
                u32 d;
                if (c >= '0' && c <= '9')
                    d = (u32)(c - '0');
                else if (hex && c >= 'a' && c <= 'f')
                    d = (u32)(c - 'a') + 10;
                else if (hex && c >= 'A' && c <= 'F')
                    d = (u32)(c - 'A') + 10;
                else
                    break;
                cp = cp * (hex ? 16 : 10) + d;
            }
            if (digits && k < rest.len && rest.ptr[k] == ';') {
                push_utf8(&out, cp);
                i += 1 + k + 1;
                done = true;
            }
        }
        if (!done) array_push(&out, (u8)raw.ptr[i++]);
    }
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out); // mutate: ignore, a leak no test can see
    return text;
}
