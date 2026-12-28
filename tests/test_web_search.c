// Tests of browser/search: what is made of a query and of a service's answer. The requests
// themselves, against a scripted service, are in test_ai.c (web_search_ too).
#include "test.h"

#include "base/utf8.h"
#include "browser/search.h"
#include "net/http.h"
#include "platform/os.h"

#include <stdio.h>
#include <string.h>

TEST(web_search_count_is_within_bounds) {
    CHECK_EQ(web_search_count(8), 8);
    CHECK_EQ(web_search_count(1), 1);
    CHECK_EQ(web_search_count(20), 20);
    CHECK_EQ(web_search_count(21), 20);
    CHECK_EQ(web_search_count(0), 1);
    CHECK_EQ(web_search_count(-5), 1);
    CHECK_EQ(web_search_count(INT64_MAX), 20);
    CHECK_EQ(web_search_count(INT64_MIN), 1);
}

TEST(web_search_escape_leaves_only_unreserved_bytes) {
    Arena *a = arena_new(0);
    CHECK_STR(web_search_escape(a, S("azAZ09-_.~")), S("azAZ09-_.~"));
    CHECK_STR(web_search_escape(a, S("a b&c=d#e?f/g+h%i")), S("a%20b%26c%3Dd%23e%3Ff%2Fg%2Bh%25i"));
    CHECK_STR(web_search_escape(a, S("\xc3\xa9\n\x7f")), S("%C3%A9%0A%7F"));
    CHECK_STR(web_search_escape(a, S("")), S(""));
    CHECK_STR(web_search_escape(a, (Str){"\0`{", 3}), S("%00%60%7B"));
    CHECK_STR(web_search_escape(a, S("@[/:")), S("%40%5B%2F%3A"));
    arena_free(a);
}

TEST(web_search_searxng_address) {
    Arena *a = arena_new(0);
    Str url;
    CHECK(web_search_searxng_url(a, S("http://localhost:8888"), S("wye editor"), &url));
    CHECK_STR(url, S("http://localhost:8888/search?q=wye%20editor&format=json"));
    // Slashes at the end and spaces around are not part of where the instance is.
    CHECK(web_search_searxng_url(a, S("  https://searx.example/sub//  "), S("a&b"), &url));
    CHECK_STR(url, S("https://searx.example/sub/search?q=a%26b&format=json"));
    CHECK(!web_search_searxng_url(a, S(""), S("q"), &url));
    CHECK(!web_search_searxng_url(a, S("localhost:8888"), S("q"), &url));
    CHECK(!web_search_searxng_url(a, S("ftp://searx.example"), S("q"), &url));
    // An address of a search already made is not an instance.
    CHECK(!web_search_searxng_url(a, S("https://searx.example/search?q=x"), S("q"), &url));
    CHECK(!web_search_searxng_url(a, S("https://searx.example/#top"), S("q"), &url));
    arena_free(a);
}

TEST(web_search_searxng_answer) {
    Arena *a = arena_new(0);
    WebSearchResult *r;
    u32 n;
    Str error = S("");
    CHECK(web_search_searxng_results(
        a,
        S("{\"query\": \"q\", \"number_of_results\": 2, \"results\": ["
          "{\"url\": \"https://a.example/\", \"title\": \"A\", \"content\": \"About A\", "
          "\"engine\": \"x\", \"score\": 1.5},"
          "{\"url\": \"https://b.example/\", \"title\": \"B\"},"
          "\"not a result\", 7, null,"
          "{\"url\": 5, \"title\": [], \"content\": {}}],"
          " \"answers\": [], \"suggestions\": [\"s\"]}"),
        &r, &n, &error));
    CHECK_EQ(n, 3);
    if (n == 3) {
        CHECK_STR(r[0].title, S("A"));
        CHECK_STR(r[0].url, S("https://a.example/"));
        CHECK_STR(r[0].extract, S("About A"));
        CHECK_STR(r[1].extract, S(""));
        // What is not a string is an empty one.
        CHECK_STR(r[2].url, S(""));
        CHECK_STR(r[2].title, S(""));
    }
    CHECK(web_search_searxng_results(a, S("{\"results\": []}"), &r, &n, &error));
    CHECK_EQ(n, 0);
    static const char *const k_bad[] = {
        "",    "[]", "{}", "{\"results\": {}}", "{\"results\": 3}", "<html>", "{\"results\": [",
        "null"};
    for (usize i = 0; i < ARRAY_LEN(k_bad); i++) {
        error = S("");
        CHECK(!web_search_searxng_results(a, str_from_cstr(k_bad[i]), &r, &n, &error));
        CHECK(str_starts_with(error, S("the answer is not a SearXNG result in JSON")));
        CHECK_EQ(n, 0);
    }
    arena_free(a);
}

TEST(web_search_clean_keeps_what_can_be_shown) {
    Arena *a = arena_new(0);
    char *long_text = arena_alloc_n(a, char, 3000);
    memset(long_text, 'x', 3000);
    // 2047 bytes and then a character of two: the cut does not go through it.
    char *edge = arena_alloc_n(a, char, 2100);
    memset(edge, 'y', 2100);
    memcpy(edge + 2047, "\xc3\xa9", 2);
    Str long_url = str_fmt(a, "https://long.example/%.*s", 3000, long_text);
    WebSearchResult in[] = {
        {S("  One\ttitle\r\nof  lines \x7f "), S(" https://one.example/a "), S("An\n\nextract")},
        {S("No address"), S(""), S("x")},
        {S("Script"), S("javascript:alert(1)"), S("x")},
        {S("File"), S("file:///etc/passwd"), S("x")},
        {S("Data"), S("data:text/html,x"), S("x")},
        {S("Relative"), S("/a/b"), S("x")},
        {S("Cut"), long_url, S("x")},
        {(Str){long_text, 3000}, S("http://two.example/"), (Str){edge, 2100}},
        {S("bad \xff utf8"), S("https://three.example/"), S("\xe2\x82")},
        {S(""), S("https://four.example/"), S("")},
    };
    WebSearchResult *out;
    u32 n = web_search_clean(a, in, ARRAY_LEN(in), 20, &out);
    CHECK_EQ(n, 4);
    if (n == 4) {
        CHECK_STR(out[0].title, S("One title of lines"));
        CHECK_STR(out[0].url, S("https://one.example/a"));
        CHECK_STR(out[0].extract, S("An extract"));
        CHECK_EQ(out[1].title.len, WEB_SEARCH_FIELD_MAX);
        CHECK_STR(out[1].url, S("http://two.example/"));
        CHECK_EQ(out[1].extract.len, WEB_SEARCH_FIELD_MAX - 1);
        CHECK(utf8_valid(out[2].title) && utf8_valid(out[2].extract));
        CHECK(str_starts_with(out[2].title, S("bad ")) && str_ends_with(out[2].title, S(" utf8")));
        CHECK_STR(out[3].title, S(""));
    }
    // The first `max` that can be shown, not the first `max` given.
    n = web_search_clean(a, in, ARRAY_LEN(in), 2, &out);
    CHECK_EQ(n, 2);
    if (n == 2) CHECK_STR(out[1].url, S("http://two.example/"));
    CHECK_EQ(web_search_clean(a, in, ARRAY_LEN(in), 0, &out), 0);
    CHECK_EQ(web_search_clean(a, in, 0, 20, &out), 0);
    // Never more than 20, whatever is asked.
    WebSearchResult many[30];
    for (u32 i = 0; i < 30; i++)
        many[i] = (WebSearchResult){S("t"), str_fmt(a, "https://m.example/%u", i), S("")};
    CHECK_EQ(web_search_clean(a, many, 30, 1000, &out), WEB_SEARCH_COUNT_MAX);
    CHECK_STR(out[19].url, S("https://m.example/19"));
    arena_free(a);
}

TEST(web_search_text_numbers_the_results) {
    Arena *a = arena_new(0);
    WebSearchResult r[] = {{S("First"), S("https://a.example/"), S("About it")},
                           {S(""), S("https://b.example/"), S("")}};
    CHECK_STR(web_search_text(a, S("the query"), r, 2),
              S("Results for \"the query\":\n\n1. First\n   https://a.example/\n   About it\n\n"
                "2. (no title)\n   https://b.example/"));
    CHECK_STR(web_search_text(a, S("the query"), r, 0), S("No results for \"the query\"."));
    // The query is said back as one line, and not all of a long one.
    char *long_query = arena_alloc_n(a, char, 500);
    memset(long_query, 'q', 500);
    Str text = web_search_text(a, (Str){long_query, 500}, r, 0);
    CHECK_EQ(text.len, strlen("No results for \"\".") + 200);
    CHECK_STR(web_search_text(a, S("two\nlines"), r, 0), S("No results for \"two lines\"."));
    arena_free(a);
}

TEST(web_search_that_cannot_start_says_so_at_the_first_poll) {
    WebSearchConfig c = {.service = "none"};
    Str text, service;
    WebSearch *s = web_search_start(&c, S("q"), 8, NULL, NULL);
    CHECK(!web_search_poll(s));
    CHECK_STR(str_from_cstr(web_search_result(s, &text, &service)),
              S("no search service is configured (ai.web.search)"));
    CHECK_STR(text, S(""));
    web_search_free(s);
    s = web_search_start(NULL, S("q"), 8, NULL, NULL);
    CHECK(!web_search_poll(s));
    CHECK(web_search_result(s, &text, NULL) != NULL);
    web_search_free(s);
    snprintf(c.service, sizeof c.service, "kagi");
    s = web_search_start(&c, S("q"), 8, NULL, NULL);
    CHECK(!web_search_poll(s));
    CHECK_STR(str_from_cstr(web_search_result(s, &text, NULL)),
              S("ai.web.search names a search service no extension brings"));
    web_search_free(s);
    web_search_free(NULL);
}

TEST(web_search_finds_the_provider_named_among_those_brought) {
    WebSearchConfig c = {.service = "second", .provider_count = 2};
    snprintf(c.providers[0].id, sizeof c.providers[0].id, "first");
    snprintf(c.providers[1].id, sizeof c.providers[1].id, "second");
    // Left in the list by an extension that is gone: past the count, it is not there.
    snprintf(c.providers[2].id, sizeof c.providers[2].id, "gone");
    CHECK(web_search_offered(&c, NULL));
    snprintf(c.service, sizeof c.service, "first");
    CHECK(web_search_offered(&c, NULL));
    snprintf(c.service, sizeof c.service, "gone");
    CHECK(!web_search_offered(&c, NULL));
}

static bool path_request(const WebSearchProvider *p, Str query, u32 count, Arena *arena, Str *path,
                         Str *error) {
    UNUSED(query), UNUSED(count), UNUSED(arena);
    if (!p->user) {
        *error = S("no room");
        return false;
    }
    *path = *(const Str *)p->user;
    return true;
}

// What a search that could not be made says, once it is over.
static Str search_error(Arena *arena, const WebSearchConfig *c, Str query) {
    Str text;
    WebSearch *s = web_search_start(c, query, 8, NULL, NULL);
    while (web_search_poll(s)) os_sleep_ms(1);
    const char *error = web_search_result(s, &text, NULL);
    Str said = str_dup(arena, str_from_cstr(error ? error : ""));
    web_search_free(s);
    return said;
}

TEST(web_search_refuses_a_query_that_is_no_text) {
    Arena *a = arena_new(0);
    // Nothing listens there: a query that is taken fails later, and says something else.
    WebSearchConfig c = {.service = "searxng", .url = "http://127.0.0.1:1"};
    Str refused = S("query has to be text, at most 1000 bytes");
    char *big = arena_alloc_n(a, char, 1001);
    memset(big, 'q', 1001);
    CHECK_STR(search_error(a, &c, S("")), refused);
    CHECK_STR(search_error(a, &c, S(" \n ")), refused);
    CHECK_STR(search_error(a, &c, (Str){big, 1001}), refused);
    CHECK_STR(search_error(a, &c, (Str){"a\0b", 3}), refused);
    CHECK_STR(search_error(a, &c, S("a\xff")), refused);
    CHECK(str_starts_with(search_error(a, &c, (Str){big, 1000}), S("SearXNG: ")));
    CHECK(str_starts_with(search_error(a, &c,
                                       S("a\x01"
                                         "b")),
                          S("SearXNG: ")));
    arena_free(a);
}

TEST(web_search_of_a_provider_goes_nowhere_without_a_key_and_a_path) {
    Arena *a = arena_new(0);
    WebSearchConfig c = {.service = "p", .provider_count = 1};
    WebSearchProvider *p = &c.providers[0];
    snprintf(p->id, sizeof p->id, "p");
    snprintf(p->host, sizeof p->host, "127.0.0.1:1");
    snprintf(p->key_header, sizeof p->key_header, "X-Key");
    snprintf(p->key_env, sizeof p->key_env, "WYE_TEST_NO_SUCH_KEY");
    p->plain = true;
    p->request = path_request;
    // Named by its id until it has a title, of one letter even.
    CHECK(str_starts_with(search_error(a, &c, S("q")), S("p needs a key: the environment variable "
                                                         "WYE_TEST_NO_SUCH_KEY is not set.")));
    snprintf(p->title, sizeof p->title, "T");
    CHECK(str_starts_with(search_error(a, &c, S("q")), S("T needs a key: ")));
    p->key_header[0] = 0;
    CHECK_STR(search_error(a, &c, S("q")), S("T could not write its request: no room"));
    p->request = NULL;
    CHECK_STR(search_error(a, &c, S("q")), S("T could not write its request: "));
    p->request = path_request;

    Str no_path = S("T wrote a request that is no path");
    char *big = arena_alloc_n(a, char, WEB_SEARCH_PATH_MAX + 1);
    memset(big, 'p', WEB_SEARCH_PATH_MAX + 1);
    big[0] = '/';
    Str path = S("");
    p->user = &path;
    CHECK_STR(search_error(a, &c, S("q")), no_path);
    path = S("search?q=1");
    CHECK_STR(search_error(a, &c, S("q")), no_path);
    path = S("//elsewhere.example/search");
    CHECK_STR(search_error(a, &c, S("q")), no_path);
    path = (Str){big, WEB_SEARCH_PATH_MAX + 1};
    CHECK_STR(search_error(a, &c, S("q")), no_path);
    // The longest path allowed is asked for: nothing answers, which is another failure.
    path = (Str){big, WEB_SEARCH_PATH_MAX};
    Str said = search_error(a, &c, S("q"));
    CHECK(str_starts_with(said, S("T: ")));
    arena_free(a);
}

TEST(web_search_clean_bounds_a_field_before_and_after_its_spaces) {
    Arena *a = arena_new(0);
    usize max = WEB_SEARCH_FIELD_MAX;
    // A title is read up to four times the bound: what follows that many spaces is not looked for.
    char *spaces = arena_alloc_n(a, char, 5 * max);
    memset(spaces, ' ', 5 * max);
    spaces[4 * max - 1] = 'x';
    spaces[4 * max] = 'y';
    char *url = arena_alloc_n(a, char, max + 1);
    memset(url, 'u', max + 1);
    memcpy(url, "https://u.example/", 18);
    WebSearchResult in[] = {
        {(Str){spaces, 5 * max}, (Str){url, max},
         S("a\x1f"
           "b!c d")},
        {S("too long an address"), (Str){url, max + 1}, S("")},
    };
    WebSearchResult *out;
    u32 n = web_search_clean(a, in, 2, 20, &out);
    CHECK_EQ(n, 1);
    if (n == 1) {
        CHECK_STR(out[0].title, S("x"));
        CHECK_EQ(out[0].url.len, max);
        CHECK_STR(out[0].extract, S("a b!c d"));
    }
    arena_free(a);
}

TEST(web_search_searxng_answer_that_is_not_json_says_where) {
    Arena *a = arena_new(0);
    WebSearchResult *r;
    u32 n;
    Str error = S("");
    CHECK(!web_search_searxng_results(a, S("{\"results\": 3}"), &r, &n, &error));
    CHECK_STR(error, S("the answer is not a SearXNG result in JSON"));
    CHECK(!web_search_searxng_results(a, S("<html>"), &r, &n, &error));
    CHECK(str_starts_with(error, S("the answer is not a SearXNG result in JSON: ")));
    CHECK(error.len > strlen("the answer is not a SearXNG result in JSON: "));
    arena_free(a);
}

// The copy of the Brave Search extension the application tests install is the one that ships.
TEST(web_search_fixture_is_the_example_extension) {
    static const char *const k_files[] = {"extension.json", "search.wasm"};
    Arena *a = arena_new(0);
    for (usize i = 0; i < ARRAY_LEN(k_files); i++) {
        Str ships, copy;
        CHECK(os_read_file(
            a, str_cstr(a, str_fmt(a, WYE_SOURCE_DIR "/extensions/search-brave/%s", k_files[i])),
            &ships));
        CHECK(os_read_file(
            a,
            str_cstr(a, str_fmt(a, WYE_SOURCE_DIR "/tests/app/fixtures/search/search-brave/%s",
                                k_files[i])),
            &copy));
        CHECK_STR(copy, ships);
    }
    arena_free(a);
}
