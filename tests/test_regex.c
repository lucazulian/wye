#include "test.h"

#include "base/array.h"
#include "base/regex.h"
#include "platform/os.h"

#include <stdlib.h>

#define NONE ((usize) - 1)

typedef struct Case {
    const char *pattern;
    const char *text;
    usize start, end; // NONE, NONE: no match
    u32 flags;
} Case;

static void check_cases(const Case *cases, usize count) {
    for (usize i = 0; i < count; i++) {
        const Case *c = &cases[i];
        const char *error = NULL;
        Regex *re = regex_compile(str_from_cstr(c->pattern), c->flags, &error);
        if (!re) {
            test_fail(__FILE__, __LINE__, "/%s/ does not compile: %s", c->pattern, error);
            continue;
        }
        RegexMatch m = {NONE, NONE};
        bool found = regex_search(re, str_from_cstr(c->text), 0, &m, 1);
        if (!found) m = (RegexMatch){NONE, NONE};
        if (m.start != c->start || m.end != c->end)
            test_fail(__FILE__, __LINE__, "/%s/ on \"%s\": got [%lld, %lld), want [%lld, %lld)",
                      c->pattern, c->text, (long long)m.start, (long long)m.end,
                      (long long)c->start, (long long)c->end);
        // The answer must not depend on whether captures are requested.
        CHECK_EQ(regex_search(re, str_from_cstr(c->text), 0, NULL, 0), found);
        regex_free(re);
    }
}

TEST(regex_literals_and_quantifiers) {
    static const Case cases[] = {
        {"abc", "xxabcx", 2, 5, 0},
        {"abc", "xxabx", NONE, NONE, 0},
        {"", "abc", 0, 0, 0},
        {"", "", 0, 0, 0},
        {"a*", "baaa", 0, 0, 0},
        {"a+", "baaa", 1, 4, 0},
        {"a+", "bbb", NONE, NONE, 0},
        {"ab?c", "ac abc", 0, 2, 0},
        {"ab?c", "xabc", 1, 4, 0},
        {"x*", "", 0, 0, 0},
        {"a.c", "abc", 0, 3, 0},
        {"a.c", "a\nc", NONE, NONE, 0},
        {".+", "ab\ncd", 0, 2, 0},
        {"a{3}", "aaaa", 0, 3, 0},
        {"a{3}", "aa", NONE, NONE, 0},
        {"a{2,}", "a aaaa", 2, 6, 0},
        {"a{0}b", "ab", 1, 2, 0},
        {"\\d{2,3}", "1 12345", 2, 5, 0},
        {"(?:ab){2,3}", "abababab", 0, 6, 0},
        {"a{2}{3}", "aaaaaaa", 0, 6, 0},
        {"a{1000}", "aaa", NONE, NONE, 0},
        // Braces that are not a quantifier are literals.
        {"a{,2}", "a{,2}", 0, 5, 0},
        {"a{x", "a{x", 0, 3, 0},
        {"{1}", "{1}", 0, 3, 0},
        {"a}", "a}", 0, 2, 0},
    };
    check_cases(cases, ARRAY_LEN(cases));
}

TEST(regex_lazy) {
    static const Case cases[] = {
        {"a+?", "baaa", 1, 2, 0},    {"a*?", "aaa", 0, 0, 0},
        {"a*?b", "aaab", 0, 4, 0},   {"ab??", "ab", 0, 1, 0},
        {"ab??c", "abc", 0, 3, 0},   {"<.+?>", "<a><b>", 0, 3, 0},
        {"<.+>", "<a><b>", 0, 6, 0}, {"\\d{2,3}?", "1 12345", 2, 4, 0},
        {"a{2,}?", "aaaa", 0, 2, 0},
    };
    check_cases(cases, ARRAY_LEN(cases));
}

TEST(regex_alternation) {
    static const Case cases[] = {
        {"cat|dog", "hotdog cat", 3, 6, 0},
        // Leftmost, then the first alternative that works: not the longest.
        {"a|ab", "ab", 0, 1, 0},
        {"ab|a", "ab", 0, 2, 0},
        {"(?:a|ab)c", "abc", 0, 3, 0},
        {"a|", "ba", 0, 0, 0},
        {"|a", "a", 0, 0, 0},
        {"x(?:a|b|c)+y", "zxabcay", 1, 7, 0},
        {"(?:)", "a", 0, 0, 0},
        {"()", "a", 0, 0, 0},
    };
    check_cases(cases, ARRAY_LEN(cases));
}

TEST(regex_anchors_and_boundaries) {
    static const Case cases[] = {
        {"^b", "a\nb", 2, 3, 0},         {"^b", "ab", NONE, NONE, 0},
        {"a$", "a\nb", 0, 1, 0},         {"a$", "ab", NONE, NONE, 0},
        {"^$", "a\n\nb", 2, 2, 0},       {"^", "abc", 0, 0, 0},
        {"$", "abc", 3, 3, 0},           {"^abc$", "x\nabc\ny", 2, 5, 0},
        {"^\\s*$", "a\n  \nb", 2, 4, 0}, {"\\bfoo\\b", "a foo_ foo", 7, 10, 0},
        {"\\bfoo\\b", "foo", 0, 3, 0},   {"\\Boo", "oo foo", 4, 6, 0},
        {"\\b", "  ab", 2, 2, 0},        {"\\b", "  ", NONE, NONE, 0},
        {"(?:^a)*b", "ab", 0, 2, 0},
    };
    check_cases(cases, ARRAY_LEN(cases));
}

TEST(regex_classes_and_escapes) {
    static const Case cases[] = {
        {"[a-c]+", "xxabcabd", 2, 7, 0},
        {"[^a-c]+", "abxyzc", 2, 5, 0},
        {"[^x]", "x\n", 1, 2, 0},
        {"[]a]+", "b]a]", 1, 4, 0},
        {"[^]a]+", "]ab]", 2, 3, 0},
        {"[a-]+", "b-a-", 1, 4, 0},
        {"[-a]+", "b-a-", 1, 4, 0},
        {"[a\\-z]+", "b-az", 1, 4, 0},
        {"[\\]\\\\]+", "a]\\b", 1, 3, 0},
        {"[\\d_]+", "ab_12c", 2, 5, 0},
        {"[^\\d\\s]+", "1 ab 2", 2, 4, 0},
        {"[\\D]+", "12ab3", 2, 4, 0},
        {"[.*+]+", "a.*+b", 1, 4, 0},
        {"\\d+", "abc 123 x", 4, 7, 0},
        {"\\D+", "12ab3", 2, 4, 0},
        {"\\w+", "  foo_Bar9 ", 2, 10, 0},
        {"\\W+", "ab, cd", 2, 4, 0},
        {"\\s+", "a \t\r\nb", 1, 5, 0},
        {"\\S+", "  ab  ", 2, 4, 0},
        {"a\\.b\\*", "axb* a.b*", 5, 9, 0},
        {"\\(x\\)\\[\\]\\{\\}\\|\\^\\$\\?\\+", "(x)[]{}|^$?+", 0, 12, 0},
        {"a\\\\b", "a\\b", 0, 3, 0},
        {"a\\nb\\tc\\r", "a\nb\tc\r", 0, 6, 0},
    };
    check_cases(cases, ARRAY_LEN(cases));
}

TEST(regex_unicode) {
    static const Case cases[] = {
        {"h.llo", "h\xC3\xA9llo", 0, 6, 0},
        {"^.$", "\xF0\x9F\x98\x80", 0, 4, 0},
        {"\xC3\xA9+", "caf\xC3\xA9\xC3\xA9!", 3, 7, 0},
        // Greek lowercase range, text "x λογος y".
        {"[\xCE\xB1-\xCF\x89]+", "x \xCE\xBB\xCE\xBF\xCE\xB3\xCE\xBF\xCF\x82 y", 2, 12, 0},
        {"[^a-z ]", "ab \xE2\x82\xAC", 3, 6, 0},
        // A class never matches half a code point.
        {"[\xC3\xA9]", "\xC3\xA8", NONE, NONE, 0},
        {"\\w+", "\xC3\xA9t\xC3\xA9", 2, 3, 0},
        // Invalid bytes are single U+FFFD code points, never a crash.
        {"a.b",
         "a\xFF"
         "b",
         0, 3, 0},
    };
    check_cases(cases, ARRAY_LEN(cases));
}

TEST(regex_icase) {
    static const Case cases[] = {
        {"hello", "say HeLLo", 4, 9, REGEX_ICASE}, {"HELLO", "say hello", 4, 9, REGEX_ICASE},
        {"hello", "say HeLLo", NONE, NONE, 0},     {"[a-c]+", "xABCx", 1, 4, REGEX_ICASE},
        {"[A-C]+", "xabcx", 1, 4, REGEX_ICASE},    {"[^a]+", "Ab", 1, 2, REGEX_ICASE},
    };
    check_cases(cases, ARRAY_LEN(cases));
    // Every script is folded: é and É, Σ and ς, k and the Kelvin sign.
    static const Case unicode[] = {
        {"\xC3\xA9t\xC3\xA9", "x\xC3\x89T\xC3\x89", 1, 6, REGEX_ICASE},
        {"\xCF\x83", "\xCE\xA3\xCF\x82", 0, 2, REGEX_ICASE},
        {"\xCF\x83+", "\xCE\xA3\xCF\x82", 0, 4, REGEX_ICASE},
        {"k", "\xE2\x84\xAA", 0, 3, REGEX_ICASE},
        {"[a-z]", "\xE2\x84\xAA", 0, 3, REGEX_ICASE},
        {"[\xCE\xA3]", "\xCF\x82", 0, 2, REGEX_ICASE},
        {"[^\xD0\xB4]+", "\xD0\x94x", 2, 3, REGEX_ICASE},
        {"\xC3\xA9", "\xC3\x89", NONE, NONE, 0},
        // A class takes the other code points of the same folding, and only those.
        {"[\xCF\x82]", "\xCE\xA3", 0, 2, REGEX_ICASE},
        {"[\xE2\x84\xAA]", "k", 0, 1, REGEX_ICASE},
        {"[x]", "\xE2\x84\xAA", NONE, NONE, REGEX_ICASE},
        {"[k]", "\xE2\x84\xAA", NONE, NONE, 0},
        {"[k]", "K", NONE, NONE, 0},
        {"[^k]", "\xE2\x84\xAA", NONE, NONE, REGEX_ICASE},
    };
    check_cases(unicode, ARRAY_LEN(unicode));
}

static void check_groups(const char *pattern, const char *text, const RegexMatch *want, u32 n) {
    Regex *re = regex_compile(str_from_cstr(pattern), 0, NULL);
    CHECK(re != NULL);
    if (!re) return;
    CHECK_EQ(regex_group_count(re), n - 1);
    RegexMatch got[8];
    CHECK(n <= ARRAY_LEN(got));
    CHECK(regex_search(re, str_from_cstr(text), 0, got, n));
    for (u32 i = 0; i < n; i++)
        if (got[i].start != want[i].start || got[i].end != want[i].end)
            test_fail(__FILE__, __LINE__, "/%s/ on \"%s\" group %u: got [%lld, %lld)", pattern,
                      text, i, (long long)got[i].start, (long long)got[i].end);
    regex_free(re);
}

TEST(regex_groups) {
    check_groups("(a|ab)(c|bcd)(d*)", "abcd", (RegexMatch[]){{0, 4}, {0, 1}, {1, 4}, {4, 4}}, 4);
    check_groups("(\\w+)@(\\w+)\\.com", "to bob@example.com!",
                 (RegexMatch[]){{3, 18}, {3, 6}, {7, 14}}, 3);
    check_groups("(a)|(b)", "b", (RegexMatch[]){{0, 1}, {NONE, NONE}, {0, 1}}, 3);
    // A repeated group reports its last iteration.
    check_groups("(a|b)+", "abba", (RegexMatch[]){{0, 4}, {3, 4}}, 2);
    check_groups("(?:x(y))?z", "z", (RegexMatch[]){{0, 1}, {NONE, NONE}}, 2);
    check_groups("((a)(?:b))(c)", "abc", (RegexMatch[]){{0, 3}, {0, 2}, {0, 1}, {2, 3}}, 4);
    check_groups("(a+?)(a*)", "aaa", (RegexMatch[]){{0, 3}, {0, 1}, {1, 3}}, 3);
    check_groups("(a*)(b)", "xaab", (RegexMatch[]){{1, 4}, {1, 3}, {3, 4}}, 3);
    check_groups("()", "x", (RegexMatch[]){{0, 0}, {0, 0}}, 2);

    // Fewer or more slots than groups.
    Regex *re = regex_compile(S("(a)(b)"), 0, NULL);
    RegexMatch m[5];
    memset(m, 0x55, sizeof m);
    CHECK(regex_search(re, S("xab"), 0, m, 2));
    CHECK(m[0].start == 1 && m[0].end == 3 && m[1].start == 1 && m[1].end == 2);
    CHECK_EQ(m[2].start, 0x5555555555555555ull);
    CHECK(regex_search(re, S("xab"), 0, m, 5));
    CHECK(m[2].start == 2 && m[2].end == 3);
    CHECK(m[3].start == NONE && m[3].end == NONE && m[4].start == NONE && m[4].end == NONE);
    regex_free(re);
}

TEST(regex_search_from) {
    Regex *re = regex_compile(S("a"), 0, NULL);
    RegexMatch m;
    CHECK(regex_search(re, S("aXa"), 1, &m, 1) && m.start == 2 && m.end == 3);
    CHECK(!regex_search(re, S("aXa"), 3, &m, 1));
    CHECK(!regex_search(re, S("aXa"), 99, &m, 1));
    regex_free(re);

    // Assertions look at the text before `from`.
    re = regex_compile(S("^a"), 0, NULL);
    CHECK(!regex_search(re, S("ba"), 1, &m, 1));
    CHECK(regex_search(re, S("b\na"), 1, &m, 1) && m.start == 2);
    regex_free(re);
    re = regex_compile(S("\\bb"), 0, NULL);
    CHECK(!regex_search(re, S("ab"), 1, &m, 1));
    regex_free(re);

    re = regex_compile(S(""), 0, NULL);
    CHECK(regex_search(re, S("ab"), 2, &m, 1) && m.start == 2 && m.end == 2);
    regex_free(re);
}

// Collects every match the way the editor's find-all does.
static usize find_all(const char *pattern, Str text, RegexMatch *out, usize max) {
    Regex *re = regex_compile(str_from_cstr(pattern), 0, NULL);
    ASSERT(re);
    usize count = 0, from = 0;
    RegexMatch m;
    while (regex_search(re, text, from, &m, 1)) {
        if (count < max) out[count] = m;
        count++;
        from = m.end;
        if (m.end == m.start) {
            // Step over one code point, or stop at the end of the text.
            if (from >= text.len) break;
            from++;
            while (from < text.len && ((u8)text.ptr[from] & 0xC0) == 0x80) from++;
        }
    }
    regex_free(re);
    return count;
}

TEST(regex_find_all_makes_progress) {
    RegexMatch m[8];
    CHECK_EQ(find_all("x*", S("abc"), m, 8), 4);
    CHECK(m[0].start == 0 && m[1].start == 1 && m[2].start == 2 && m[3].start == 3);
    CHECK_EQ(find_all("a*", S("baac"), m, 8), 4);
    CHECK(m[0].start == 0 && m[0].end == 0);
    CHECK(m[1].start == 1 && m[1].end == 3);
    CHECK(m[2].start == 3 && m[2].end == 3);
    CHECK(m[3].start == 4 && m[3].end == 4);
    CHECK_EQ(find_all("^", S("a\nb\n"), m, 8), 3);
    CHECK_EQ(find_all("$", S("a\nb\n"), m, 8), 3);
    CHECK_EQ(find_all("\\b", S("ab cd"), m, 8), 4);
    CHECK_EQ(find_all("", S("\xC3\xA9\xC3\xA9"), m, 8), 3);
    CHECK_EQ(find_all("\\w+", S("one two  three"), m, 8), 3);
    CHECK(m[2].start == 9 && m[2].end == 14);
}

TEST(regex_syntax_errors) {
    static const char *bad[] = {
        "(",       ")",     "a)",      "(a",     "((a)",      "[a",
        "[",       "[^",    "[]",      "*",      "+a",        "?",
        "a|*",     "(*)",   "\\",      "a\\",    "[a\\",      "\\q",
        "\\1",     "[\\q]", "a{1001}", "a{2,1}", "a{1,1001}", "a{99999999999999999999}",
        "(?<n>a)", "(?=a)", "(?",      "[z-a]",  "[a-\\d]",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        const char *error = NULL;
        Regex *re = regex_compile(str_from_cstr(bad[i]), 0, &error);
        if (re) test_fail(__FILE__, __LINE__, "/%s/ should not compile", bad[i]);
        CHECK(re || (error && error[0]));
        regex_free(re);
    }
    // A NULL error pointer is fine, and so is freeing NULL.
    CHECK(regex_compile(S("("), 0, NULL) == NULL);
    regex_free(NULL);
    const char *error = "untouched";
    Regex *re = regex_compile(S("a{1000}"), 0, &error);
    CHECK(re != NULL);
    CHECK_EQ(strcmp(error, "untouched"), 0);
    regex_free(re);
}

TEST(regex_limits_program_size) {
    static const char *huge[] = {
        "(a{1000}){1000}",
        "((a{10}){10}){1000}{1000}",
        "(?:(?:a?){1000}){1000}",
        "a{1000}{1000}{1000}{1000}{1000}{1000}",
        "(){1000}{1000}{1000}{1000}",
    };
    u64 t0 = os_now_ns();
    for (usize i = 0; i < ARRAY_LEN(huge); i++) {
        const char *error = NULL;
        CHECK(regex_compile(str_from_cstr(huge[i]), 0, &error) == NULL);
        CHECK(error != NULL);
    }
    // Repeating nothing is nothing, however often.
    Regex *re = regex_compile(S("(?:){1000}{1000}{1000}{1000}x"), 0, NULL);
    CHECK(re && regex_search(re, S("x"), 0, NULL, 0));
    regex_free(re);

    // Deep nesting is refused instead of overflowing the stack.
    ByteBuf deep = {0};
    for (int i = 0; i < 5000; i++) array_push(&deep, '(');
    array_push(&deep, 'a');
    for (int i = 0; i < 5000; i++) array_push(&deep, ')');
    CHECK(regex_compile((Str){(const char *)deep.items, deep.len}, 0, NULL) == NULL);
    deep.len = 0;
    array_push(&deep, 'a');
    for (int i = 0; i < 5000; i++) array_push(&deep, '*');
    CHECK(regex_compile((Str){(const char *)deep.items, deep.len}, 0, NULL) == NULL);
    array_free(&deep);
    CHECK((f64)(os_now_ns() - t0) / 1e9 < 5.0);
}

TEST(regex_pathological_is_linear) {
    enum { N = 5000 };
    char *text = malloc(N);
    memset(text, 'a', N);
    Str s = {text, N};
    static const struct {
        const char *pattern;
        bool match;
        usize start, end;
    } cases[] = {
        {"(a*)*b", false, 0, 0},
        {"(a|aa)+$", true, 0, N},
        {"(a+)+$", true, 0, N},
        {"(a|a|a)*c", false, 0, 0},
        {"(?:a?){30}a{30}b", false, 0, 0},
        {"(.*)(.*)(.*)(.*)x", false, 0, 0},
        {"(a*)*", true, 0, N},
    };
    u64 t0 = os_now_ns();
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Regex *re = regex_compile(str_from_cstr(cases[i].pattern), 0, NULL);
        CHECK(re != NULL);
        RegexMatch m[2];
        CHECK_EQ(regex_search(re, s, 0, m, 2), cases[i].match);
        if (cases[i].match) CHECK(m[0].start == cases[i].start && m[0].end == cases[i].end);
        regex_free(re);
    }
    // Backtracking engines need far longer than the age of the universe here.
    CHECK((f64)(os_now_ns() - t0) / 1e9 < 10.0);
    free(text);
}
