#include "text/search.h"

#include "base/regex.h"
#include "base/utf8.h"

#include <stdlib.h>

struct Search {
    char *query;
    usize len;
    u32 flags;
    Regex *regex;
    // Without match case: the query's code points folded (unicode_fold), and the bytes a match
    // can start with, the first bytes of every code point that folds to the query's first.
    u32 *folded;
    usize folded_len;
    bool starts[256];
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

static void mark_start(Search *s, u32 cp) {
    u8 bytes[4];
    utf8_encode(cp, bytes);
    s->starts[bytes[0]] = true;
}

static void prepare_folded(Search *s) {
    s->folded = malloc(s->len * sizeof *s->folded);
    ASSERT(s->folded);
    for (usize i = 0; i < s->len;) {
        u32 cp;
        i += utf8_decode((const u8 *)s->query + i, s->len - i, &cp, NULL);
        s->folded[s->folded_len++] = unicode_fold(cp);
    }
    // At most three code points fold to one (test utf8_case_folding): the room and its bound
    // are not reached.
    u32 first = s->folded[0], others[4]; // mutate: ignore (see above)
    mark_start(s, first);
    u32 n = MIN(unicode_fold_sources(first, others, 4), 4u); // mutate: ignore (see above)
    for (u32 i = 0; i < n; i++) mark_start(s, others[i]);    // mutate: ignore (see above)
}

// The end of a match of the folded query at `at`, or 0 when there is none there.
static usize folded_match_end(const Search *s, Str t, usize at) {
    usize i = at;
    for (usize k = 0; k < s->folded_len; k++) {
        if (i >= t.len) return 0;
        u32 cp = (u8)t.ptr[i];
        if (cp < 0x80) // mutate: ignore (a fast path: utf8_decode gives the same)
            i++;
        else
            i += utf8_decode((const u8 *)t.ptr + i, t.len - i, &cp, NULL);
        if (unicode_fold(cp) != s->folded[k]) return 0;
    }
    return i;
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
    // Folding prepared and not used would change nothing but memory.
    if (!re && !(flags & FIND_CASE)) prepare_folded(s); // mutate: ignore (see above)
    return s;
}

void search_free(Search *s) {
    if (!s) return;
    regex_free(s->regex);
    free(s->folded); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    free(s->query);
    free(s);
}

static void add_hit(const Search *s, Str t, usize start, usize end, SearchHits *hits) {
    SearchHit h = {(u32)start, (u32)end};
    if (!(s->flags & FIND_WORD) || whole_word(t, start, end)) array_push(hits, h);
}

static void regex_all(const Search *s, Str t, u32 max, bool keep_empty, SearchHits *hits) {
    RegexMatch m;
    for (usize from = 0;
         from <= t.len && hits->len < max && regex_search(s->regex, t, from, &m, 1);) {
        if (m.end > m.start || keep_empty) add_hit(s, t, m.start, m.end, hits);
        // Always move forward, by a whole code point after an empty match.
        from = m.end > m.start ? m.end : m.end + 1;
        while (from < t.len && !utf8_is_boundary((u8)t.ptr[from])) from++;
    }
}

void search_all_with_empty(const Search *s, Str t, u32 max, SearchHits *hits) {
    if (s->regex) {
        regex_all(s, t, max, true, hits);
        return;
    }
    search_all(s, t, max, hits);
}

void search_all(const Search *s, Str t, u32 max, SearchHits *hits) {
    if (s->regex) {
        regex_all(s, t, max, false, hits);
        return;
    }
    if (!(s->flags & FIND_CASE)) {
        for (usize i = 0; i < t.len && hits->len < max;) {
            usize end = s->starts[(u8)t.ptr[i]] ? folded_match_end(s, t, i) : 0;
            usize before = hits->len;
            if (end) add_hit(s, t, i, end, hits);
            i = hits->len > before ? end : i + 1;
        }
        return;
    }
    const u8 *q = (const u8 *)s->query, *p = (const u8 *)t.ptr;
    for (usize i = 0; i + s->len <= t.len && hits->len < max;) {
        const u8 *at = memchr(p + i, q[0], t.len - s->len + 1 - i);
        if (!at) return;
        i = (usize)(at - p); // mutate: ignore (without it the same match is found later)
        usize before = hits->len;
        if (!memcmp(p + i, q, s->len)) add_hit(s, t, i, i + s->len, hits);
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
