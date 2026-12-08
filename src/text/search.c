#include "text/search.h"

#include "base/regex.h"
#include "base/utf8.h"

#include <stdlib.h>

struct Search {
    char *query;
    usize len;
    u32 flags;
    Regex *regex;
};

static u8 fold(u8 c) {
    return (c >= 'A' && c <= 'Z') ? (u8)(c + 32) : c;
}

static bool is_word(u8 c) {
    return c >= 0x80 || c == '_' || (c >= '0' && c <= '9') || (fold(c) >= 'a' && fold(c) <= 'z');
}

static bool whole_word(Str t, usize start, usize end) {
    return (start == 0 || !is_word((u8)t.ptr[start - 1])) &&
           (end >= t.len || !is_word((u8)t.ptr[end]));
}

Search *search_new(Str query, u32 flags, const char **error) {
    if (error) *error = NULL;
    if (!query.len) return NULL;
    Regex *re = NULL;
    if (flags & FIND_REGEX) {
        re = regex_compile(query, flags & FIND_CASE ? 0 : REGEX_ICASE, error);
        if (!re) return NULL;
    }
    Search *s = calloc(1, sizeof *s);
    ASSERT(s);
    s->query = malloc(query.len);
    ASSERT(s->query);
    memcpy(s->query, query.ptr, query.len);
    s->len = query.len;
    s->flags = flags;
    s->regex = re;
    return s;
}

void search_free(Search *s) {
    if (!s) return;
    regex_free(s->regex);
    free(s->query);
    free(s);
}

static void add_hit(const Search *s, Str t, usize start, usize end, SearchHits *hits) {
    SearchHit h = {(u32)start, (u32)end};
    if (!(s->flags & FIND_WORD) || whole_word(t, start, end)) array_push(hits, h);
}

void search_all(const Search *s, Str t, u32 max, SearchHits *hits) {
    if (s->regex) {
        RegexMatch m;
        for (usize from = 0;
             from <= t.len && hits->len < max && regex_search(s->regex, t, from, &m, 1);) {
            if (m.end > m.start) add_hit(s, t, m.start, m.end, hits);
            // Always move forward, by a whole code point after an empty match.
            from = m.end > m.start ? m.end : m.end + 1;
            while (from < t.len && !utf8_is_boundary((u8)t.ptr[from])) from++;
        }
        return;
    }
    const u8 *q = (const u8 *)s->query, *p = (const u8 *)t.ptr;
    bool icase = !(s->flags & FIND_CASE);
    u8 lo = icase ? fold(q[0]) : q[0], up = icase && lo >= 'a' && lo <= 'z' ? (u8)(lo - 32) : lo;
    for (usize i = 0; i + s->len <= t.len && hits->len < max;) {
        if (lo == up) { // the common letters have two cases; for the rest, skip fast
            const u8 *at = memchr(p + i, lo, t.len - s->len + 1 - i);
            if (!at) return;
            i = (usize)(at - p);
        } else if (p[i] != lo && p[i] != up) {
            i++;
            continue;
        }
        usize k = 1;
        while (k < s->len && (icase ? fold(p[i + k]) == fold(q[k]) : p[i + k] == q[k])) k++;
        usize before = hits->len;
        if (k == s->len) add_hit(s, t, i, i + k, hits);
        i += hits->len > before ? s->len : 1;
    }
}

Str search_expand(const Search *s, Str t, SearchHit hit, Str r, Arena *arena) {
    if (!s->regex || str_find_char(r, '$') == STR_NPOS) return r;
    RegexMatch groups[10] = {0};
    if (!regex_search(s->regex, t, hit.start, groups, 10) || groups[0].start != hit.start) return r;
    u32 count = MIN(regex_group_count(s->regex), 9);
    ByteBuf out = {0};
    for (usize i = 0; i < r.len; i++) {
        char next = i + 1 < r.len ? r.ptr[i + 1] : 0;
        if (r.ptr[i] == '$' && next == '$') {
            array_push(&out, '$');
            i++;
        } else if (r.ptr[i] == '$' && next >= '0' && next <= '9' && (u32)(next - '0') <= count) {
            RegexMatch g = groups[next - '0'];
            if (g.start != (usize)-1) {
                Str part = str_sub(t, g.start, g.end);
                array_append(&out, (const u8 *)part.ptr, part.len);
            }
            i++;
        } else {
            array_push(&out, (u8)r.ptr[i]);
        }
    }
    Str result = str_dup(arena, (Str){(char *)out.items, out.len});
    array_free(&out);
    return result;
}
