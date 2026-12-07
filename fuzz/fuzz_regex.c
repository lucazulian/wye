// Regex compiler and matcher on arbitrary patterns and texts.
#include "base/regex.h"
#include "base/utf8.h"

enum { MAX_PATTERN = 48, MAX_TEXT = 512, MAX_GROUPS = 16 };

// Random bytes almost never form interesting patterns, so most inputs are
// mapped onto alphabets dense in regex syntax.
static const char PATTERN_ALPHABET[] = "aab(((|)))**+??[[]]^^$..\\\\{{},-0123dwsbB:\n\xC3\xA9";
static const char TEXT_ALPHABET[] = "aaab_ 1\n\xC3\xA9";

static bool is_plain(Str s) {
    for (usize i = 0; i < s.len; i++)
        if (s.ptr[i] != 'a' && s.ptr[i] != 'b' && s.ptr[i] != '_') return false;
    return true;
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size < 2) return 0;
    u8 mode = data[0];
    usize plen = MIN((usize)data[1] % (MAX_PATTERN + 1), size - 2);
    usize tlen = MIN(size - 2 - plen, (usize)MAX_TEXT);
    char pattern[MAX_PATTERN], text_buf[MAX_TEXT];
    for (usize i = 0; i < plen; i++) {
        u8 b = data[2 + i];
        pattern[i] = mode & 1 ? (char)b : PATTERN_ALPHABET[b % (sizeof PATTERN_ALPHABET - 1)];
    }
    for (usize i = 0; i < tlen; i++) {
        u8 b = data[2 + plen + i];
        text_buf[i] = mode & 2 ? (char)b : TEXT_ALPHABET[b % (sizeof TEXT_ALPHABET - 1)];
    }
    Str pat = {pattern, plen}, text = {text_buf, tlen};

    const char *error = NULL;
    Regex *re = regex_compile(pat, mode & 4 ? REGEX_ICASE : 0, &error);
    if (!re) {
        ASSERT(error && error[0]);
        return 0;
    }
    u32 ngroups = regex_group_count(re);
    ASSERT(ngroups <= plen);

    // Walk all matches like find-all does; this must terminate.
    usize from = 0, count = 0;
    for (;;) {
        RegexMatch m[MAX_GROUPS];
        bool found = regex_search(re, text, from, m, MAX_GROUPS);
        // Asking for fewer captures must not change the answer.
        RegexMatch whole = {0, 0};
        ASSERT(regex_search(re, text, from, &whole, 1) == found);
        ASSERT(regex_search(re, text, from, NULL, 0) == found);
        if (!found) break;
        ASSERT(whole.start == m[0].start && whole.end == m[0].end);
        ASSERT(m[0].start >= from && m[0].start <= m[0].end && m[0].end <= text.len);
        for (u32 g = 1; g < MAX_GROUPS; g++) {
            bool unset = m[g].start == (usize)-1;
            ASSERT(unset == (m[g].end == (usize)-1));
            ASSERT(g <= ngroups || unset);
            if (unset) continue;
            ASSERT(m[0].start <= m[g].start && m[g].start <= m[g].end && m[g].end <= m[0].end);
        }
        // A pattern without metacharacters is a plain substring search.
        if (!(mode & 4) && is_plain(pat)) {
            usize at = str_find(str_sub(text, from, text.len), pat);
            ASSERT(at != STR_NPOS && m[0].start == from + at && m[0].end == m[0].start + plen);
        }
        count++;
        ASSERT(count <= text.len + 1);
        from = m[0].end;
        if (m[0].end == m[0].start) {
            if (from >= text.len) break;
            from++;
            while (from < text.len && !utf8_is_boundary((u8)text.ptr[from])) from++;
        }
    }
    if (!(mode & 4) && is_plain(pat) && plen > 0 && count == 0)
        ASSERT(str_find(text, pat) == STR_NPOS);
    regex_free(re);
    return 0;
}
