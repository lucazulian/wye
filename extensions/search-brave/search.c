// Brave Search as a search provider. Rebuild search.wasm with build.sh.
//
// The request is GET /res/v1/web/search?count=N&q=QUERY; the answer is JSON,
//   { "web": { "results": [ { "title": "...", "url": "...", "description": "..." } ] } }
// read here with a scanner of JSON small enough to check by eye. An answer
// that is not shaped like that gives no results.
#include "../wye.h"

static void add(const char *text) {
    wye_search_path(text, wye_strlen(text));
}

WYE_EXPORT(brave_request) void brave_request(void) {
    uint32_t len;
    char *query = wye_input(&len);
    if (!query) return;
    add("/res/v1/web/search?count=");
    wye_search_count();
    add("&q=");
    wye_search_path_escaped(query, len);
}

// Where the scanner is. `ok` goes to 0 at the first thing that is not JSON,
// and every step after that does nothing.
typedef struct Scan {
    const char *at, *end;
    int ok;
} Scan;

static void spaces(Scan *s) {
    while (s->at < s->end && (*s->at == ' ' || *s->at == '\t' || *s->at == '\n' || *s->at == '\r'))
        s->at++;
}

static int take(Scan *s, char ch) {
    spaces(s);
    if (!s->ok || s->at >= s->end || *s->at != ch) return 0;
    s->at++;
    return 1;
}

static int hex4(Scan *s, uint32_t *out) {
    if (s->end - s->at < 4) return 0;
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s->at[i];
        uint32_t d = c >= '0' && c <= '9'   ? (uint32_t)(c - '0')
                     : c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a' + 10)
                     : c >= 'A' && c <= 'F' ? (uint32_t)(c - 'A' + 10)
                                            : 16;
        if (d > 15) return 0;
        v = v * 16 + d;
    }
    s->at += 4;
    *out = v;
    return 1;
}

static uint32_t utf8(char *to, uint32_t cp) {
    if (cp < 0x80) {
        to[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        to[0] = (char)(0xC0 | (cp >> 6));
        to[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        to[0] = (char)(0xE0 | (cp >> 12));
        to[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        to[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    to[0] = (char)(0xF0 | (cp >> 18));
    to[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    to[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    to[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

// A string, at its opening quote. With `to`, its text is written there (it is
// never longer than the string as written) and the length returned.
static uint32_t string(Scan *s, char *to) {
    uint32_t n = 0;
    if (!take(s, '"')) return s->ok = 0;
    while (s->at < s->end && *s->at != '"') {
        char c = *s->at++;
        uint32_t cp = (unsigned char)c;
        char bytes[4];
        uint32_t len = 1;
        bytes[0] = c;
        if (cp < 0x20) return s->ok = 0;
        if (c == '\\') {
            if (s->at >= s->end) return s->ok = 0;
            char e = *s->at++;
            if (e == 'u') {
                uint32_t low;
                if (!hex4(s, &cp)) return s->ok = 0;
                if (cp >= 0xD800 && cp < 0xDC00 && s->end - s->at >= 6 && s->at[0] == '\\' &&
                    s->at[1] == 'u') {
                    Scan pair = *s;
                    pair.at += 2;
                    if (hex4(&pair, &low) && low >= 0xDC00 && low < 0xE000) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                        *s = pair;
                    }
                }
                // Half of a pair is no character.
                if (cp >= 0xD800 && cp < 0xE000) cp = 0xFFFD;
                len = utf8(bytes, cp);
            } else {
                bytes[0] = e == 'n'   ? '\n'
                           : e == 't' ? '\t'
                           : e == 'r' ? '\r'
                           : e == 'b' ? '\b'
                           : e == 'f' ? '\f'
                                      : e;
                if (e != 'n' && e != 't' && e != 'r' && e != 'b' && e != 'f' && e != '"' &&
                    e != '\\' && e != '/')
                    return s->ok = 0;
            }
        }
        for (uint32_t i = 0; to && i < len; i++) to[n + i] = bytes[i];
        n += len;
    }
    if (s->at >= s->end) return s->ok = 0;
    s->at++;
    return n;
}

static void value(Scan *s, uint32_t depth);

// The members of an object or the items of a list, skipped.
static void inside(Scan *s, char close, uint32_t depth) {
    if (take(s, close)) return;
    do {
        if (close == '}') {
            string(s, 0);
            if (!take(s, ':')) s->ok = 0;
        }
        value(s, depth);
    } while (s->ok && take(s, ','));
    if (!take(s, close)) s->ok = 0;
}

// Any value, skipped.
static void value(Scan *s, uint32_t depth) {
    spaces(s);
    if (!s->ok || s->at >= s->end || depth > 64) {
        s->ok = 0;
        return;
    }
    char c = *s->at;
    if (c == '"') {
        string(s, 0);
    } else if (c == '{' || c == '[') {
        s->at++;
        inside(s, c == '{' ? '}' : ']', depth + 1);
    } else {
        // A number or a word: up to what ends it.
        const char *from = s->at;
        while (s->at < s->end && *s->at != ',' && *s->at != '}' && *s->at != ']' && *s->at != ' ' &&
               *s->at != '\t' && *s->at != '\n' && *s->at != '\r')
            s->at++;
        if (s->at == from) s->ok = 0;
    }
}

static int same(const char *a, uint32_t alen, const char *b) {
    uint32_t i = 0;
    for (; i < alen && b[i]; i++)
        if (a[i] != b[i]) return 0;
    return i == alen && !b[i];
}

// In an object, at its '{': leaves the scanner at the value of `key` and
// returns 1, or returns 0 with the object passed.
static int member(Scan *s, const char *key, char *scratch) {
    if (!take(s, '{')) return s->ok = 0;
    if (take(s, '}')) return 0;
    do {
        spaces(s);
        uint32_t len = string(s, scratch);
        if (!take(s, ':')) return s->ok = 0;
        if (same(scratch, len, key)) return 1;
        value(s, 1);
    } while (s->ok && take(s, ','));
    if (!take(s, '}')) s->ok = 0;
    return 0;
}

// Brave marks the words that matched with <strong>: not part of the text.
static uint32_t without_marks(char *text, uint32_t len) {
    static const char *const k_marks[] = {"<strong>", "</strong>"};
    uint32_t n = 0;
    for (uint32_t i = 0; i < len;) {
        uint32_t skip = 0;
        for (uint32_t m = 0; m < 2 && !skip; m++) {
            uint32_t mark = wye_strlen(k_marks[m]);
            if (len - i >= mark && same(text + i, mark, k_marks[m])) skip = mark;
        }
        if (skip)
            i += skip;
        else
            text[n++] = text[i++];
    }
    return n;
}

// One result, at its '{'. Its three strings go into `field`, each of which has
// room for the whole answer.
static void result(Scan *s, char *field[3], char *scratch) {
    static const char *const k_keys[] = {"title", "url", "description"};
    uint32_t len[3] = {0, 0, 0};
    if (!take(s, '{')) {
        s->ok = 0;
        return;
    }
    if (!take(s, '}')) {
        do {
            spaces(s);
            uint32_t key = string(s, scratch), which = 3;
            if (!take(s, ':')) s->ok = 0;
            for (uint32_t i = 0; i < 3; i++)
                if (same(scratch, key, k_keys[i])) which = i;
            spaces(s);
            if (which < 3 && s->ok && s->at < s->end && *s->at == '"')
                len[which] = string(s, field[which]);
            else
                value(s, 1);
        } while (s->ok && take(s, ','));
        if (!take(s, '}')) s->ok = 0;
    }
    if (!s->ok) return;
    len[2] = without_marks(field[2], len[2]);
    wye_search_result(field[0], len[0], field[1], len[1], field[2], len[2]);
}

WYE_EXPORT(brave_results) void brave_results(void) {
    uint32_t len;
    char *body = wye_input(&len);
    char *scratch = wye_alloc(len + 1), *field[3];
    for (int i = 0; i < 3; i++) field[i] = wye_alloc(len + 1);
    if (!body || !scratch || !field[0] || !field[1] || !field[2]) return;
    Scan s = {body, body + len, 1};
    if (!member(&s, "web", scratch) || !member(&s, "results", scratch)) return;
    if (!take(&s, '[') || take(&s, ']')) return;
    do {
        result(&s, field, scratch);
    } while (s.ok && take(&s, ','));
}
