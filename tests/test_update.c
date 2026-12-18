// net/update: versions compared, the two addresses, and the two answers read.
#include "test.h"

#include "net/update.h"

#include <string.h>

static int compare(const char *a, const char *b) {
    UpdateVersion va, vb;
    CHECK(update_version_parse(str_from_cstr(a), &va));
    CHECK(update_version_parse(str_from_cstr(b), &vb));
    return update_version_compare(&va, &vb);
}

TEST(update_version_parses_numbers_and_dots) {
    UpdateVersion v;
    CHECK(update_version_parse(S("0.9.5"), &v));
    CHECK_EQ(v.part[0], 0);
    CHECK_EQ(v.part[1], 9);
    CHECK_EQ(v.part[2], 5);
    CHECK_EQ(v.part[3], 0);
    CHECK(update_version_parse(S("v12.0.345.6"), &v));
    CHECK_EQ(v.part[0], 12);
    CHECK_EQ(v.part[2], 345);
    CHECK_EQ(v.part[3], 6);
    CHECK(update_version_parse(S("7"), &v));
    CHECK_EQ(v.part[0], 7);
    CHECK(update_version_parse(S("999999999"), &v));
    CHECK_EQ(v.part[0], 999999999);
}

TEST(update_version_refuses_what_is_not_one) {
    static const char *const bad[] = {
        "",     "v",    ".",   "1.",  ".1",   "1..2",   "1.2.3.4.5",  "1.2-rc1", "1.2 ",
        " 1.2", "V1.2", "vv1", "1,2", "0x10", "1.2.3a", "1234567890", "-1",      "1.v2"};
    UpdateVersion v;
    for (usize i = 0; i < ARRAY_LEN(bad); i++)
        CHECK(!update_version_parse(str_from_cstr(bad[i]), &v));
}

TEST(update_version_compares_part_by_part) {
    CHECK_EQ(compare("0.9.5", "0.9.5"), 0);
    CHECK_EQ(compare("v0.9.5", "0.9.5"), 0);
    CHECK_EQ(compare("1.2", "1.2.0.0"), 0);
    CHECK_EQ(compare("0.9.6", "0.9.5"), 1);
    CHECK_EQ(compare("0.9.5", "0.9.6"), -1);
    CHECK_EQ(compare("0.10.0", "0.9.9"), 1); // numbers, not text
    CHECK_EQ(compare("1.0", "0.99.99"), 1);
    CHECK_EQ(compare("0.9.5.1", "0.9.5"), 1);
    CHECK_EQ(compare("0.9.5", "0.9.5.1"), -1);
    CHECK_EQ(compare("2.0.0", "10.0.0"), -1);
}

#define SHA1 "0123456789abcdef0123456789abcdef01234567"
#define SHA256 "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

TEST(update_addresses) {
    Arena *a = arena_new(0);
    Str api = S("https://api.example.com/repos/acme/wye");
    CHECK_STR(update_release_address(a, api),
              S("https://api.example.com/repos/acme/wye/releases/latest"));
    CHECK_STR(update_commits_address(a, api, S(SHA1)),
              S("https://api.example.com/repos/acme/wye/compare/" SHA1 "...main"));
    CHECK_STR(update_commits_address(a, api, S(SHA256)),
              S("https://api.example.com/repos/acme/wye/compare/" SHA256 "...main"));
    // A build that does not know its commit, or anything that is not a commit's full name.
    static const char *const bad[] = {"",
                                      "unknown",
                                      "0123456",
                                      SHA1 "0",
                                      SHA256 "0",
                                      "0123456789ABCDEF0123456789abcdef01234567",
                                      "0123456789abcdef0123456789abcdef0123456g",
                                      "g123456789abcdef0123456789abcdef01234567",
                                      "0123456789abcdef0123456789abcdef0123456/",
                                      "0123456789abcdef 123456789abcdef01234567"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++)
        CHECK_STR(update_commits_address(a, api, str_from_cstr(bad[i])), S(""));
    arena_free(a);
}

static const char k_release[] =
    "{\"tag_name\": \"v0.9.6\", \"draft\": false, \"prerelease\": false,"
    " \"html_url\": \"https://github.com/acme/wye/releases/tag/v0.9.6\","
    " \"body\": \"Wye is an editor.\\r\\n\\r\\nSince 0.9.5:\\r\\n\\r\\n- One\\r\\n"
    "-   Two, with spaces  \\r\\n* Three\\r\\n-not an item\\r\\n- \\r\\n- Four\\r\\n- Five\\r\\n"
    "- Six\\r\\n\\r\\nThe end.\"}";

TEST(update_release_newer) {
    Update u;
    CHECK(update_read_release(S(k_release), S("0.9.5"), &u));
    CHECK(u.newer);
    CHECK(!u.commits);
    CHECK_EQ(u.count, 0);
    CHECK_STR(str_from_cstr(u.id), S("0.9.6"));
    CHECK_STR(str_from_cstr(u.url), S("https://github.com/acme/wye/releases/tag/v0.9.6"));
    CHECK_EQ(u.line_count, 4);
    CHECK_STR(str_from_cstr(u.lines[0].text), S("One"));
    CHECK_STR(str_from_cstr(u.lines[0].mark), S(""));
    CHECK_STR(str_from_cstr(u.lines[1].text), S("Two, with spaces"));
    CHECK_STR(str_from_cstr(u.lines[2].text), S("Three"));
    CHECK_STR(str_from_cstr(u.lines[3].text), S("Four"));
    CHECK_EQ(u.more, 2);
    char text[64];
    update_label(&u, text, sizeof text);
    CHECK_STR(str_from_cstr(text), S("Wye 0.9.6"));
    update_title(&u, text, sizeof text);
    CHECK_STR(str_from_cstr(text), S("Wye 0.9.6 is available"));
}

TEST(update_release_same_or_older_is_not_newer) {
    Update u;
    CHECK(update_read_release(S(k_release), S("0.9.6"), &u));
    CHECK(!u.newer);
    CHECK_STR(str_from_cstr(u.id), S("0.9.6"));
    CHECK(update_read_release(S(k_release), S("0.10.0"), &u));
    CHECK(!u.newer);
    CHECK(update_read_release(S(k_release), S("0.9.5.9"), &u));
    CHECK(u.newer);
}

TEST(update_release_unfinished_is_not_newer) {
    Update u;
    CHECK(update_read_release(
        S("{\"tag_name\":\"v9.0.0\",\"draft\":true,\"html_url\":\"https://e.example/r\"}"),
        S("0.9.5"), &u));
    CHECK(!u.newer);
    CHECK(update_read_release(
        S("{\"tag_name\":\"v9.0.0\",\"prerelease\":true,\"html_url\":\"https://e.example/r\"}"),
        S("0.9.5"), &u));
    CHECK(!u.newer);
    CHECK(update_read_release(S("{\"tag_name\":\"9.0.0\",\"html_url\":\"https://e.example/r\"}"),
                              S("0.9.5"), &u));
    CHECK(u.newer); // no "v", no notes
    CHECK_STR(str_from_cstr(u.id), S("9.0.0"));
    CHECK_EQ(u.line_count, 0);
    CHECK_EQ(u.more, 0);
}

TEST(update_release_refuses_what_is_not_an_answer) {
    static const char *const bad[] = {
        "",
        "{",
        "42",
        "[]",
        "{\"message\":\"Not Found\"}",
        "{\"tag_name\":7,\"html_url\":\"https://e.example/r\"}",
        "{\"tag_name\":\"nightly\",\"html_url\":\"https://e.example/r\"}",
        "{\"tag_name\":\"v9.0.0-rc1\",\"html_url\":\"https://e.example/r\"}",
        // The page must be one a browser may be sent to.
        "{\"tag_name\":\"v9.0.0\"}",
        "{\"tag_name\":\"v9.0.0\",\"html_url\":\"http://e.example/r\"}",
        "{\"tag_name\":\"v9.0.0\",\"html_url\":\"https://\"}",
        "{\"tag_name\":\"v9.0.0\",\"html_url\":\"file:///etc/passwd\"}",
        "{\"tag_name\":\"v9.0.0\",\"html_url\":\"https://e.example/a b\"}",
        "{\"tag_name\":\"v9.0.0\",\"html_url\":\"https://e.example/a\\nb\"}",
        "{\"tag_name\":\"v9.0.0\",\"html_url\":\"https://e.example/a\\\"b\"}",
        "{\"tag_name\":\"v9.0.0\",\"html_url\":\"https://e.example/a'b\"}",
        "{\"tag_name\":\"v9.0.0\",\"html_url\":\"https://e.example/a`b\"}",
        "{\"tag_name\":\"v9.0.0\",\"html_url\":\"https://e.example/a\\\\b\"}",
        "{\"tag_name\":\"v9.0.0\",\"html_url\":\"https://e.example/\\u007f\"}",
        "{\"tag_name\":\"v9.0.0\",\"html_url\":\"https://e.example/\\u00e9\"}",
    };
    Update u;
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        CHECK(!update_read_release(str_from_cstr(bad[i]), S("0.9.5"), &u));
        CHECK(!u.newer);
    }
    // The shortest page there can be, and every character an address may hold.
    CHECK(
        update_read_release(S("{\"tag_name\":\"v9\",\"html_url\":\"https://x\"}"), S("0.9.5"), &u));
    CHECK_STR(str_from_cstr(u.url), S("https://x"));
    CHECK(update_read_release(
        S("{\"tag_name\":\"v9\",\"html_url\":\"https://e.example/~a/!$&()*+,;=:@%20?q#f|{}\"}"),
        S("0.9.5"), &u));
    CHECK_STR(str_from_cstr(u.url), S("https://e.example/~a/!$&()*+,;=:@%20?q#f|{}"));
    // This build's own version has to be one too.
    CHECK(!update_read_release(S(k_release), S("unknown"), &u));
}

TEST(update_release_page_length) {
    Arena *a = arena_new(0);
    Update u;
    char path[600];
    memset(path, 'a', sizeof path);
    usize most = sizeof u.url - 1 - strlen("https://");
    Str fits = str_fmt(a, "{\"tag_name\":\"v9\",\"html_url\":\"https://%.*s\"}", (int)most, path);
    CHECK(update_read_release(fits, S("0.9.5"), &u));
    CHECK_EQ(strlen(u.url), sizeof u.url - 1);
    Str over =
        str_fmt(a, "{\"tag_name\":\"v9\",\"html_url\":\"https://%.*s\"}", (int)most + 1, path);
    CHECK(!update_read_release(over, S("0.9.5"), &u));
    arena_free(a);
}

TEST(update_release_notes_are_cleaned_and_cut) {
    Arena *a = arena_new(0);
    Update u;
    // A control character becomes a space; a long note is cut between characters.
    char longer[200];
    memset(longer, 'x', sizeof longer);
    Str json = str_fmt(a,
                       "{\"tag_name\":\"v9\",\"html_url\":\"https://e.example/r\","
                       "\"body\":\"- a\\tb\\u007fc\\n- %.*s\\u00e9\\u00e9\\n\"}",
                       (int)(sizeof u.lines[0].text - 2), longer);
    CHECK(update_read_release(json, S("0.9.5"), &u));
    CHECK_EQ(u.line_count, 2);
    CHECK_STR(str_from_cstr(u.lines[0].text), S("a b c"));
    // 118 x fit and the first byte of the é would be the 119th: the é is left out whole.
    CHECK_EQ(strlen(u.lines[1].text), sizeof u.lines[1].text - 2);
    CHECK_EQ(u.lines[1].text[sizeof u.lines[1].text - 3], 'x');
    json = str_fmt(a,
                   "{\"tag_name\":\"v9\",\"html_url\":\"https://e.example/r\","
                   "\"body\":\"- %.*s\\u00e9\\u00e9\\n\"}",
                   (int)(sizeof u.lines[0].text - 3), longer);
    CHECK(update_read_release(json, S("0.9.5"), &u));
    CHECK_EQ(strlen(u.lines[0].text), sizeof u.lines[0].text - 1); // one é fits exactly
    CHECK_EQ((u8)u.lines[0].text[sizeof u.lines[0].text - 2], 0xa9);
    arena_free(a);
}

#define COMMIT(n, message)                                                                         \
    "{\"sha\":\"" n "123456789abcdef0123456789abcdef01234567\",\"commit\":{\"message\":\"" message \
    "\"}}"

#define ONE(n, message) COMMIT(n, message) ","
static const char k_commits[] =
    "{\"status\":\"ahead\",\"ahead_by\":6,\"behind_by\":0,\"total_commits\":6,"
    " \"html_url\":\"https://github.com/acme/wye/compare/aaa...main\","
    " \"commits\":[" ONE("1", "First") ONE("2", "Second") ONE("3", "Third")
        ONE("4", "Fourth\\n\\nIts body.") ONE("5", "Fifth") COMMIT("6", "Sixth\\r\\nx") "]}";

TEST(update_commits_newest_first) {
    Update u;
    CHECK(update_read_commits(S(k_commits), &u));
    CHECK(u.newer);
    CHECK(u.commits);
    CHECK_EQ(u.count, 6);
    CHECK_STR(str_from_cstr(u.id), S("6123456789abcdef0123456789abcdef01234567"));
    CHECK_STR(str_from_cstr(u.url), S("https://github.com/acme/wye/compare/aaa...main"));
    CHECK_EQ(u.line_count, 4);
    CHECK_STR(str_from_cstr(u.lines[0].mark), S("6123456"));
    CHECK_STR(str_from_cstr(u.lines[0].text), S("Sixth"));
    CHECK_STR(str_from_cstr(u.lines[1].text), S("Fifth"));
    CHECK_STR(str_from_cstr(u.lines[2].mark), S("4123456"));
    CHECK_STR(str_from_cstr(u.lines[2].text), S("Fourth"));
    CHECK_STR(str_from_cstr(u.lines[3].text), S("Third"));
    CHECK_EQ(u.more, 2);
    char text[64];
    update_label(&u, text, sizeof text);
    CHECK_STR(str_from_cstr(text), S("6 commits"));
    update_title(&u, text, sizeof text);
    CHECK_STR(str_from_cstr(text), S("6 new commits on main"));
}

TEST(update_commits_one) {
    Update u;
    CHECK(update_read_commits(S("{\"ahead_by\":1,\"html_url\":\"https://e.example/c\","
                                "\"commits\":[" COMMIT("a", "Only") "]}"),
                              &u));
    CHECK(u.newer);
    CHECK_EQ(u.count, 1);
    CHECK_EQ(u.line_count, 1);
    CHECK_EQ(u.more, 0);
    char text[64];
    update_label(&u, text, sizeof text);
    CHECK_STR(str_from_cstr(text), S("1 commit"));
    update_title(&u, text, sizeof text);
    CHECK_STR(str_from_cstr(text), S("1 new commit on main"));
}

TEST(update_commits_more_than_the_service_lists) {
    // 300 ahead, of which the answer holds the last two it lists.
    Update u;
    CHECK(update_read_commits(S("{\"ahead_by\":300,\"html_url\":\"https://e.example/c\","
                                "\"commits\":[" COMMIT("a", "A") "," COMMIT("b", "B") "]}"),
                              &u));
    CHECK_EQ(u.count, 300);
    CHECK_EQ(u.line_count, 2);
    CHECK_EQ(u.more, 298);
    CHECK_STR(str_from_cstr(u.lines[0].text), S("B"));
    // Fewer ahead than listed is not believed past what is shown.
    CHECK(update_read_commits(S("{\"ahead_by\":1,\"html_url\":\"https://e.example/c\","
                                "\"commits\":[" COMMIT("a", "A") "," COMMIT("b", "B") "]}"),
                              &u));
    CHECK_EQ(u.line_count, 2);
    CHECK_EQ(u.more, 0);
}

TEST(update_commits_past_those_shown_are_not_read) {
    // Five listed: the oldest, which no line shows, is not looked at.
    Update u;
    CHECK(update_read_commits(S("{\"ahead_by\":5,\"html_url\":\"https://e.example/c\","
                                "\"commits\":[{\"sha\":\"zz\"}," COMMIT("b", "B") "," COMMIT(
                                    "c", "C") "," COMMIT("d", "D") "," COMMIT("e", "E") "]}"),
                              &u));
    CHECK_EQ(u.line_count, 4);
    CHECK_EQ(u.more, 1);
    CHECK_STR(str_from_cstr(u.lines[3].text), S("B"));
}

TEST(update_commits_none_ahead) {
    Update u;
    CHECK(update_read_commits(S("{\"status\":\"identical\",\"ahead_by\":0,\"commits\":[]}"), &u));
    CHECK(!u.newer);
    CHECK(u.commits);
    CHECK_EQ(u.count, 0);
    // A build ahead of the branch, or beside it, has nothing to take either.
    CHECK(update_read_commits(S("{\"status\":\"behind\",\"ahead_by\":0,\"behind_by\":3}"), &u));
    CHECK(!u.newer);
}

TEST(update_commits_refuses_what_is_not_an_answer) {
    static const char *const bad[] = {
        "",
        "[]",
        "{\"message\":\"Not Found\"}",
        "{\"ahead_by\":-1}",
        "{\"ahead_by\":\"3\"}",
        "{\"ahead_by\":1000000001,\"html_url\":\"https://e.example/c\",\"commits\":[" COMMIT(
            "a", "A") "]}",
        "{\"ahead_by\":1,\"html_url\":\"https://e.example/c\"}",
        "{\"ahead_by\":1,\"html_url\":\"https://e.example/c\",\"commits\":[]}",
        "{\"ahead_by\":1,\"html_url\":\"https://e.example/c\",\"commits\":{}}",
        "{\"ahead_by\":1,\"html_url\":\"http://e.example/c\",\"commits\":[" COMMIT("a", "A") "]}",
        "{\"ahead_by\":1,\"commits\":[" COMMIT("a", "A") "]}",
        "{\"ahead_by\":1,\"html_url\":\"https://e.example/c\",\"commits\":[{\"sha\":\"abc\"}]}",
        "{\"ahead_by\":1,\"html_url\":\"https://e.example/c\",\"commits\":[7]}",
        "{\"ahead_by\":2,\"html_url\":\"https://e.example/"
        "c\",\"commits\":[{\"sha\":\"zz\"}," COMMIT("a", "A") "]}",
    };
    Update u;
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        CHECK(!update_read_commits(str_from_cstr(bad[i]), &u));
        CHECK(!u.newer);
    }
    CHECK(update_read_commits(S("{\"ahead_by\":1000000000,\"html_url\":\"https://e.example/c\","
                                "\"commits\":[" COMMIT("a", "A") "]}"),
                              &u));
    CHECK_EQ(u.count, 1000000000u);
}

TEST(update_due_once_a_day) {
    u64 t = 5000000000ull;
    CHECK(update_due(false, true, 0, t)); // nothing asked yet
    CHECK(update_due(true, false, t, t)); // the settings ask for another kind now
    CHECK(!update_due(true, true, t, t));
    CHECK(!update_due(true, true, t, t + UPDATE_EVERY_NS - 1));
    CHECK(update_due(true, true, t, t + UPDATE_EVERY_NS));
    CHECK(update_due(true, true, t, t + 3 * UPDATE_EVERY_NS));
    CHECK(!update_due(true, true, t, t - 1)); // a clock that went back asks nothing
    CHECK_EQ(UPDATE_EVERY_NS, 86400000000000ull);
}
