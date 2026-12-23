#include "test.h"

#include "base/arena.h"
#include "platform/os.h"
#include "workspace/js_test.h"
#include "workspace/test_results.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

TEST(testresults_junit_pytest) {
    Arena *a = arena_new(0);
    TestResults r = {0};
    Str xml = S("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                "<testsuites><testsuite name=\"pytest\" errors=\"0\" failures=\"1\" tests=\"4\">\n"
                "<testcase classname=\"test_math\" name=\"test_add\" time=\"0.001\" />\n"
                "<testcase classname=\"test_math.TestCalc\" name=\"test_sub\" time=\"0.002\">"
                "<failure message=\"assert 1 == 2\">def test_sub():\n&gt;  assert 1 == 2\n"
                "E  assert 1 == 2</failure></testcase>\n"
                "<!-- a comment <testcase name=\"no\"/> -->\n"
                "<testcase classname=\"test_math\" name=\"test_skip[a&amp;b]\" time=\"0\">"
                "<skipped type=\"pytest.skip\" message=\"not &#233;t&#xE9;\">skip</skipped>"
                "</testcase>\n"
                "<testcase classname=\"test_math\" name=\"test_err\" file=\"t/test_math.py\" "
                "line=\"40\"><error><![CDATA[boom & <bust>]]></error><system-out>x</system-out>"
                "</testcase>\n"
                "</testsuite></testsuites>\n");
    CHECK(test_results_junit(xml, a, &r));
    CHECK_EQ(r.len, 4);
    if (r.len == 4) {
        CHECK_STR(r.items[0].name, S("test_add"));
        CHECK_EQ(r.items[0].status, TEST_PASSED);
        CHECK(r.items[0].seconds > 0.0009 && r.items[0].seconds < 0.0011);
        CHECK_STR(r.items[1].suite, S("test_math.TestCalc"));
        CHECK_EQ(r.items[1].status, TEST_FAILED);
        CHECK_STR(r.items[1].message, S("assert 1 == 2"));
        CHECK_STR(r.items[2].name, S("test_skip[a&b]"));
        CHECK_EQ(r.items[2].status, TEST_SKIPPED);
        CHECK_STR(r.items[2].message, S("not \xc3\xa9t\xc3\xa9"));
        CHECK_EQ(r.items[3].status, TEST_FAILED);
        CHECK_STR(r.items[3].message, S("boom & <bust>"));
        CHECK_STR(r.items[3].file, S("t/test_math.py"));
        CHECK_EQ(r.items[3].line, 40);
        // Matching a result to what the gutter shows.
        CHECK(test_result_is(&r.items[0], S("test_add"), S("")));
        CHECK(test_result_is(&r.items[1], S("test_sub"), S("TestCalc")));
        CHECK(!test_result_is(&r.items[1], S("test_sub"), S("Other")));
        CHECK(test_result_is(&r.items[1], S("TestCalc"), S("")));
        CHECK(test_result_is(&r.items[2], S("test_skip"), S("")));
        CHECK(!test_result_is(&r.items[0], S("test_ad"), S("")));
    }
    array_free(&r);
    arena_free(a);
}

TEST(testresults_junit_malformed) {
    Arena *a = arena_new(0);
    TestResults r = {0};
    // Not JUnit at all.
    CHECK(!test_results_junit(S("hello"), a, &r));
    CHECK(!test_results_junit(S("<html><body/></html>"), a, &r));
    CHECK_EQ(r.len, 0);
    // Cut in the middle: what was read is kept, and it is reported as broken.
    CHECK(!test_results_junit(S("<testsuite><testcase name=\"a\"/><testcase name=\"b\" "
                                "time=\"1\"><failure message=\"x"),
                              a, &r));
    CHECK_EQ(r.len, 1);
    array_clear(&r);
    // A case left open at the end is still reported.
    CHECK(test_results_junit(S("<testsuite><testcase name=\"a\"><failure message=\"m\"/>"), a, &r));
    CHECK_EQ(r.len, 1);
    if (r.len) CHECK_EQ(r.items[0].status, TEST_FAILED);
    array_clear(&r);
    // Bad entities and numbers stay as they are.
    CHECK(test_results_junit(S("<testsuite><testcase name=\"&bogus; &#xD800; &#99999999;\" "
                               "time=\"-3\" line=\"x\"/></testsuite>"),
                             a, &r));
    if (r.len) {
        CHECK_STR(r.items[0].name, S("&bogus; &#xD800; &#99999999;"));
        CHECK(r.items[0].seconds == -1);
        CHECK_EQ(r.items[0].line, 0);
    }
    array_free(&r);
    arena_free(a);
}

TEST(testresults_libtest) {
    Arena *a = arena_new(0);
    TestResults r = {0};
    Str out = S("running 4 tests\n"
                "test tests::adds ... ok\n"
                "test tests::subtracts ... FAILED\n"
                "test tests::slow ... ignored, takes a minute\n"
                "test old::panics ... FAILED\n"
                "test bench_x ... bench:          12 ns/iter (+/- 1)\n"
                "\nfailures:\n\n"
                "---- tests::subtracts stdout ----\n"
                "thread 'tests::subtracts' panicked at src/lib.rs:14:9:\n"
                "assertion `left == right` failed\n"
                "  left: 1\n"
                " right: 2\n"
                "note: run with `RUST_BACKTRACE=1` environment variable to display a backtrace\n"
                "\n"
                "---- old::panics stdout ----\n"
                "thread 'old::panics' panicked at 'boom', src/old.rs:3:5\n"
                "\nfailures:\n    tests::subtracts\n\n"
                "test result: FAILED. 1 passed; 2 failed; 1 ignored\n");
    test_results_libtest(out, a, &r);
    CHECK_EQ(r.len, 4);
    if (r.len == 4) {
        CHECK_STR(r.items[0].name, S("tests::adds"));
        CHECK_STR(r.items[0].suite, S("tests"));
        CHECK_EQ(r.items[0].status, TEST_PASSED);
        CHECK_EQ(r.items[1].status, TEST_FAILED);
        CHECK_STR(r.items[1].file, S("src/lib.rs"));
        CHECK_EQ(r.items[1].line, 14);
        CHECK_STR(r.items[1].message, S("assertion `left == right` failed\n  left: 1\n right: 2"));
        CHECK_EQ(r.items[2].status, TEST_SKIPPED);
        CHECK_STR(r.items[2].message, S("takes a minute"));
        CHECK_STR(r.items[3].message, S("boom"));
        CHECK_STR(r.items[3].file, S("src/old.rs"));
        CHECK_EQ(r.items[3].line, 3);
        CHECK(test_result_is(&r.items[1], S("subtracts"), S("")));
    }
    array_free(&r);
    arena_free(a);
}

// The reason of an ignored test is what follows "ignored, ": nothing else after "ignored" is
// one, and none is cut inside a character (what the fuzzer found: "ignoredFɢ,1").
TEST(testresults_libtest_reason_only_after_ignored_comma) {
    Arena *a = arena_new(0);
    TestResults r = {0};
    test_results_libtest(S("test a ... ignored\n"
                           "test b ... ignoredF\xc9\xa2,1\n"
                           "test c ... ignored, slow\n"),
                         a, &r);
    CHECK_EQ(r.len, 3);
    if (r.len == 3) {
        for (usize i = 0; i < 3; i++) CHECK_EQ(r.items[i].status, TEST_SKIPPED);
        CHECK_STR(r.items[0].message, S(""));
        CHECK_STR(r.items[1].message, S(""));
        CHECK_STR(r.items[2].message, S("slow"));
    }
    array_free(&r);
    arena_free(a);
}

// An old panic's message is between two quotes: a line with the opening one alone, then
// "', ", has no message, and nothing is taken from before it (what the fuzzer found).
TEST(testresults_libtest_old_panic_without_a_message) {
    Arena *a = arena_new(0);
    TestResults r = {0};
    test_results_libtest(S("test a ... FAILED\n"
                           "test b ... FAILED\n"
                           "---- a stdout ----\n"
                           "thread 'a' panicked at ', src/a.rs:3:5\n"
                           "---- b stdout ----\n"
                           "thread 'b' panicked at '', src/b.rs:4:5\n"),
                         a, &r);
    CHECK_EQ(r.len, 2);
    if (r.len == 2) {
        CHECK_STR(r.items[0].message, S(""));
        CHECK_STR(r.items[0].file, S(""));
        CHECK_STR(r.items[1].message, S(""));
        CHECK_STR(r.items[1].file, S("src/b.rs"));
        CHECK_EQ(r.items[1].line, 4);
    }
    array_free(&r);
    arena_free(a);
}

TEST(testresults_gotest) {
    Arena *a = arena_new(0);
    TestResults r = {0};
    Str out = S("=== RUN   TestAdd\n"
                "--- PASS: TestAdd (0.00s)\n"
                "=== RUN   TestSub\n"
                "    math_test.go:12: got 1, want 2\n"
                "    math_test.go:13: again\n"
                "--- FAIL: TestSub (0.25s)\n"
                "=== RUN   TestTable\n"
                "=== RUN   TestTable/zero\n"
                "    table_test.go:7: zero failed\n"
                "    --- FAIL: TestTable/zero (0.00s)\n"
                "--- FAIL: TestTable (0.00s)\n"
                "=== RUN   TestLater\n"
                "    later_test.go:3: not yet\n"
                "other.go:9: not the test's, not indented\n"
                "--- SKIP: TestLater (0.00s)\n"
                "FAIL\nexit status 1\nFAIL\texample.com/m\t0.3s\n");
    test_results_gotest(out, a, &r);
    CHECK_EQ(r.len, 5);
    if (r.len == 5) {
        CHECK_EQ(r.items[0].status, TEST_PASSED);
        CHECK_STR(r.items[1].name, S("TestSub"));
        CHECK_EQ(r.items[1].status, TEST_FAILED);
        CHECK_STR(r.items[1].file, S("math_test.go"));
        CHECK_EQ(r.items[1].line, 12);
        CHECK_STR(r.items[1].message, S("got 1, want 2\nagain"));
        CHECK(r.items[1].seconds > 0.24 && r.items[1].seconds < 0.26);
        CHECK_STR(r.items[2].name, S("TestTable/zero"));
        CHECK_STR(r.items[2].message, S("zero failed"));
        CHECK(test_result_is(&r.items[2], S("TestTable"), S("")));
        CHECK_EQ(r.items[4].status, TEST_SKIPPED);
        CHECK_STR(r.items[4].message, S("not yet"));
    }
    array_free(&r);
    arena_free(a);
}

TEST(testresults_names_and_precedence) {
    Arena *a = arena_new(0);
    TestResults r = {0};
    // A failure wins over a skip in the same case; the first reason stays.
    CHECK(test_results_junit(S("<testsuite><testcase name=\"a\"><skipped message=\"s\"/>"
                               "<failure message=\"f\"/></testcase>"
                               "<testcase name=\"b\"><failure message=\"f\"/>"
                               "<skipped message=\"s\"/></testcase></testsuite>"),
                             a, &r));
    CHECK_EQ(r.len, 2);
    if (r.len == 2) {
        CHECK_EQ(r.items[0].status, TEST_FAILED);
        CHECK_STR(r.items[0].message, S("f"));
        CHECK_EQ(r.items[1].status, TEST_FAILED);
        CHECK_STR(r.items[1].message, S("f"));
    }
    // A class in the name itself (Class::method), and a dotted suite.
    TestResult m = {.name = S("TestCalc::test_sub"), .suite = S("")};
    CHECK(test_result_is(&m, S("test_sub"), S("TestCalc")));
    CHECK(!test_result_is(&m, S("test_sub"), S("Other")));
    TestResult d = {.name = S("test_sub"), .suite = S("pkg.mod.TestCalc")};
    CHECK(test_result_is(&d, S("test_sub"), S("TestCalc")));
    CHECK(test_result_is(&d, S("TestCalc"), S("")));
    CHECK(!test_result_is_exactly(&d, S("TestCalc"), S("")));
    CHECK(!test_result_is(&d, S(""), S("")));
    array_free(&r);
    arena_free(a);
}

TEST(testresults_jest) {
    Arena *a = arena_new(0);
    TestResults r = {0};
    // What `jest --json` writes (shortened), with a colored failure and a file that did not run.
    Str json =
        S("{\"numTotalTests\": 4, \"testResults\": [\n"
          " {\"name\": \"/p/src/math.test.js\", \"status\": \"failed\", \"message\": \"\",\n"
          "  \"assertionResults\": [\n"
          "   {\"ancestorTitles\": [\"math\", \"adds\"], \"title\": \"1.5 + 1 [x]\",\n"
          "    \"status\": \"passed\", \"duration\": 3, \"failureMessages\": []},\n"
          "   {\"ancestorTitles\": [\"math\"], \"title\": \"subtracts\", \"status\": "
          "\"failed\",\n"
          "    \"duration\": null, \"failureMessages\": [\"Error: \\u001b[2mexpect(\\u001b[22m"
          "received).toBe(1)\\n    at Object.<anonymous> (/p/src/math.test.js:12:17)\"]},\n"
          "   {\"ancestorTitles\": [], \"title\": \"later\", \"status\": \"todo\",\n"
          "    \"location\": {\"line\": 30, \"column\": 3}}]},\n"
          " {\"name\": \"/p/src/broken.test.ts\", \"status\": \"failed\",\n"
          "  \"message\": \"SyntaxError: Unexpected token\", \"assertionResults\": []}]}\n");
    CHECK(test_results_jest(json, a, &r));
    CHECK_EQ(r.len, 4);
    if (r.len == 4) {
        CHECK_STR(r.items[0].name, S("1.5 + 1 [x]"));
        CHECK_STR(r.items[0].suite, S("adds"));
        CHECK_EQ(r.items[0].status, TEST_PASSED);
        CHECK(r.items[0].seconds > 0.0029 && r.items[0].seconds < 0.0031);
        CHECK_STR(r.items[0].file, S(""));
        CHECK_EQ(r.items[1].status, TEST_FAILED);
        CHECK_STR(r.items[1].message,
                  S("Error: expect(received).toBe(1)\n    at Object.<anonymous> "
                    "(/p/src/math.test.js:12:17)"));
        CHECK_STR(r.items[1].file, S("/p/src/math.test.js"));
        CHECK_EQ(r.items[1].line, 12);
        CHECK(r.items[1].seconds == -1);
        CHECK_EQ(r.items[2].status, TEST_SKIPPED);
        CHECK_EQ(r.items[2].line, 30);
        CHECK_STR(r.items[3].name, S("broken.test.ts"));
        CHECK_EQ(r.items[3].status, TEST_FAILED);
        CHECK_STR(r.items[3].message, S("SyntaxError: Unexpected token"));
        // A title is matched whole, dots, brackets and all; a describe by its own tests.
        CHECK(test_result_is_exactly(&r.items[0], S("1.5 + 1 [x]"), S("")));
        CHECK(!test_result_is_exactly(&r.items[0], S("5 + 1 [x]"), S("")));
        CHECK(test_result_is(&r.items[0], S("adds"), S("")));
        CHECK(!test_result_is_exactly(&r.items[0], S("adds"), S("")));
        CHECK(test_result_is(&r.items[1], S("math"), S("")));
        CHECK(!test_result_is(&r.items[0], S("math"), S("")));
    }
    // Not a report: nothing read.
    TestResults none = {0};
    CHECK(!test_results_jest(S("[1, 2]"), a, &none));
    CHECK(!test_results_jest(S("{\"testResults\": {}}"), a, &none));
    CHECK(!test_results_jest(S("not json"), a, &none));
    CHECK_EQ(none.len, 0);
    // Through the format's name, from a file.
    CHECK(test_format_in_file(TEST_FORMAT_JEST));
    CHECK(test_format_in_file(TEST_FORMAT_JUNIT));
    CHECK(!test_format_in_file(TEST_FORMAT_GO));
    test_results_read(TEST_FORMAT_JEST, json, a, &none);
    CHECK_EQ(none.len, 4);
    array_free(&none);
    array_free(&r);
    arena_free(a);
}

// A Jest report of one file, its tests given as JSON objects.
static Str jest_report(Arena *a, const char *name, const char *tests) {
    return str_fmt(a,
                   "{\"testResults\": [{\"name\": \"%s\", \"status\": \"failed\", "
                   "\"assertionResults\": [%s]}]}",
                   name, tests);
}

// The message Jest gives a failed test, read back.
static Str jest_message(Arena *a, const char *failures) {
    TestResults r = {0};
    Str message = S("?");
    Str json = jest_report(
        a, "/p/a.test.js",
        str_cstr(a,
                 str_fmt(a, "{\"title\": \"t\", \"status\": \"failed\", \"failureMessages\": %s}",
                         failures)));
    if (test_results_jest(json, a, &r) && r.len == 1) message = r.items[0].message;
    array_free(&r);
    return message;
}

// The line a failed test is placed on, from its message alone.
static u32 jest_line(Arena *a, const char *name, const char *message) {
    TestResults r = {0};
    u32 line = 99;
    Str json = jest_report(a, name,
                           str_cstr(a, str_fmt(a,
                                               "{\"title\": \"t\", \"status\": \"failed\", "
                                               "\"failureMessages\": [\"%s\"]}",
                                               message)));
    if (test_results_jest(json, a, &r) && r.len == 1) line = r.items[0].line;
    array_free(&r);
    return line;
}

TEST(testresults_jest_messages_and_places) {
    Arena *a = arena_new(0);
    // Escapes go: their parameters, and their last byte, from @ to ~.
    CHECK_STR(jest_message(a, "[\"\\u001b[1;31mred\\u001b[0m\"]"), S("red"));
    CHECK_STR(jest_message(a, "[\"\\u001b[?25lA\"]"), S("A"));
    CHECK_STR(jest_message(a, "[\"\\u001b[2@B\"]"), S("B"));
    CHECK_STR(jest_message(a, "[\"\\u001b[3~C\"]"), S("C"));
    CHECK_STR(jest_message(a, "[\"\\u001b[3\\u007fxD\"]"), S("D"));
    // An escape that is not ESC [ loses the ESC alone.
    CHECK_STR(jest_message(a, "[\"a\\u001b(Bb\"]"), S("a(Bb"));
    // Every message, one per line; none, nothing.
    CHECK_STR(jest_message(a, "[\"one\", \"two\"]"), S("one\ntwo"));
    CHECK_STR(jest_message(a, "7"), S(""));
    // The place is the first that is in the file, wherever the file's name appears.
    CHECK_EQ(jest_line(a, "/p/a.test.js", "/p/a.test.js:3:1"), 3);
    CHECK_EQ(jest_line(a, "/p/a.test.js",
                       "in /p/a.test.js, at (/p/a.test.jsx:5:1)\\n at (/p/a.test.js:9:2)"),
             9);
    CHECK_EQ(jest_line(a, "/p/a.test.js", "at /p/a.test.js:4:1 then"), 4);
    CHECK_EQ(jest_line(a, "/p/a.test.js", "at /p/a.test.js:6:1\\nthen"), 6);
    CHECK_EQ(jest_line(a, "/p/a.test.js", "no place"), 0);
    CHECK_EQ(jest_line(a, "", ":4:1"), 0);
    arena_free(a);
}

TEST(testresults_jest_fields_and_files) {
    Arena *a = arena_new(0);
    TestResults r = {0};
    Str json = S("{\"testResults\": ["
                 "{\"name\": \"a.test.js\", \"status\": \"failed\", \"message\": \"m\"},"
                 "{\"name\": \"/p/b.test.js\", \"status\": \"failed\", \"assertionResults\": 5},"
                 "{\"name\": \"/p/c.test.js\", \"status\": \"passed\"},"
                 "{\"name\": \"/p/d.test.js\", \"status\": \"passed\", \"assertionResults\": ["
                 "{\"title\": \"zero\", \"status\": \"passed\", \"duration\": 0,"
                 " \"location\": {\"line\": 1}},"
                 "{\"title\": \"slow\", \"status\": \"passed\", \"duration\": 1500}]}]}");
    CHECK(test_results_jest(json, a, &r));
    CHECK_EQ(r.len, 4);
    if (r.len == 4) {
        // Files that did not run, by their name, with no time; one that passed with no
        // tests gives nothing.
        CHECK_STR(r.items[0].name, S("a.test.js"));
        CHECK(r.items[0].seconds < 0);
        CHECK_STR(r.items[1].name, S("b.test.js"));
        CHECK_STR(r.items[2].name, S("zero"));
        CHECK(r.items[2].seconds == 0);
        CHECK_EQ(r.items[2].line, 1);
        CHECK(r.items[3].seconds == 1.5);
    }
    // A describe with a dot in its name stands for its tests, but is not one of them.
    TestResult m = {.suite = S("math v1.2"), .name = S("adds")};
    CHECK(test_result_is(&m, S("math v1.2"), S("")));
    CHECK(!test_result_is_exactly(&m, S("math v1.2"), S("")));
    CHECK(!test_result_is(&m, S("math v1.2"), S("x")));
    array_free(&r);
    arena_free(a);
}

TEST(testresults_format_names) {
    CHECK_EQ(test_format_named(S("junit")), TEST_FORMAT_JUNIT);
    CHECK_EQ(test_format_named(S("libtest")), TEST_FORMAT_LIBTEST);
    CHECK_EQ(test_format_named(S("gotest")), TEST_FORMAT_GO);
    CHECK_EQ(test_format_named(S("jest")), TEST_FORMAT_JEST);
    CHECK_EQ(test_format_named(S("tap")), TEST_FORMAT_NONE);
}

TEST(testresults_js_runner_named) {
    CHECK_EQ(js_test_runner_named(S("{\"scripts\": {\"test\": \"vitest --run\"}}")),
             JS_RUNNER_VITEST);
    CHECK_EQ(js_test_runner_named(S("{\"scripts\": {\"test\": \"jest --ci\"}, "
                                    "\"devDependencies\": {\"vitest\": \"3\"}}")),
             JS_RUNNER_JEST);
    CHECK_EQ(
        js_test_runner_named(S("{\"devDependencies\": {\"jest\": \"29\", \"vitest\": \"3\"}}")),
        JS_RUNNER_VITEST);
    CHECK_EQ(js_test_runner_named(S("{\"dependencies\": {\"jest\": \"29\"}}")), JS_RUNNER_JEST);
    CHECK_EQ(js_test_runner_named(S("{\"scripts\": {\"test\": \"mocha\"}, \"name\": \"jest\"}")),
             JS_RUNNER_NONE);
    CHECK_EQ(js_test_runner_named(S("not json")), JS_RUNNER_NONE);
}

TEST(testresults_js_runner_found_above_the_file) {
    char dir[] = "/tmp/wye-jstest-XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    Arena *a = arena_new(0);
    char path[600];
    // A monorepo: the runner is named at the top, a package of its own has none.
    snprintf(path, sizeof path, "%s/pkg", dir);
    CHECK(os_make_dir(path));
    snprintf(path, sizeof path, "%s/pkg/src", dir);
    CHECK(os_make_dir(path));
    snprintf(path, sizeof path, "%s/package.json", dir);
    CHECK(os_write_file(path, S("{\"devDependencies\": {\"vitest\": \"3\"}}")));
    snprintf(path, sizeof path, "%s/pkg/package.json", dir);
    CHECK(os_write_file(path, S("{\"name\": \"pkg\"}")));
    snprintf(path, sizeof path, "%s/pkg/src/a.test.ts", dir);
    Str found;
    CHECK_EQ(js_test_find(a, path, dir, &found), JS_RUNNER_VITEST);
    CHECK_STR(found, str_from_cstr(dir));
    // The package's own runner wins, and the walk stops at the root it is given.
    snprintf(path, sizeof path, "%s/pkg/package.json", dir);
    CHECK(os_write_file(path, S("{\"devDependencies\": {\"jest\": \"29\"}}")));
    snprintf(path, sizeof path, "%s/pkg/src/a.test.ts", dir);
    CHECK_EQ(js_test_find(a, path, dir, &found), JS_RUNNER_JEST);
    CHECK_STR(found, str_fmt(a, "%s/pkg", dir));
    char root[600];
    snprintf(root, sizeof root, "%s/pkg/src", dir);
    CHECK_EQ(js_test_find(a, path, root, &found), JS_RUNNER_NONE);
    CHECK_STR(found, S(""));
    // The command runs from that folder and writes its report where {junit} says.
    // The file is given from there.
    CHECK_STR(js_test_command(a, JS_RUNNER_JEST, S("/p/my app"), S("/p/my app/src/a b.test.js")),
              S("cd '/p/my app' && npx jest --json --outputFile={junit} --testLocationInResults "
                "--runTestsByPath 'src/a b.test.js'"));
    CHECK_STR(js_test_command(a, JS_RUNNER_VITEST, S("/p"), S("/p/a.test.ts")),
              S("cd /p && npx vitest run --reporter=default --reporter=json "
                "--outputFile.json={junit} a.test.ts"));
    CHECK_STR(js_test_command(a, JS_RUNNER_VITEST, S("/"), S("/a.test.ts")),
              S("cd / && npx vitest run --reporter=default --reporter=json "
                "--outputFile.json={junit} a.test.ts"));
    CHECK_STR(js_test_command(a, JS_RUNNER_NONE, S("/p"), S("/p/a.js")), S(""));
    // A folder given with its slash, and a file outside it, which keeps its whole path.
    CHECK_STR(js_test_command(a, JS_RUNNER_JEST, S("/p/"), S("/p/a.test.js")),
              S("cd /p/ && npx jest --json --outputFile={junit} --testLocationInResults "
                "--runTestsByPath a.test.js"));
    CHECK_STR(js_test_command(a, JS_RUNNER_JEST, S("/p"), S("/pq/a.test.js")),
              S("cd /p && npx jest --json --outputFile={junit} --testLocationInResults "
                "--runTestsByPath /pq/a.test.js"));
    CHECK_STR(js_test_regex_escape(a, S("adds 1.5 (a|b) [x] $y")),
              S("adds 1\\.5 \\(a\\|b\\) \\[x\\] \\$y"));
    // The root with its slash stops the walk the same; a root the file is not inside does not.
    snprintf(root, sizeof root, "%s/pkg/src/", dir);
    CHECK_EQ(js_test_find(a, path, root, &found), JS_RUNNER_NONE);
    snprintf(root, sizeof root, "%s/pkg/sr", dir);
    CHECK_EQ(js_test_find(a, path, root, &found), JS_RUNNER_JEST);
    CHECK_EQ(js_test_find(a, path, "/", &found), JS_RUNNER_JEST);
    CHECK_EQ(js_test_find(a, path, NULL, &found), JS_RUNNER_JEST);
    CHECK_STR(found, str_fmt(a, "%s/pkg", dir));
    // With no runner on the way, the walk ends at "/".
    snprintf(path, sizeof path, "%s/pkg/package.json", dir);
    CHECK(os_write_file(path, S("{}")));
    snprintf(path, sizeof path, "%s/package.json", dir);
    CHECK(os_write_file(path, S("{}")));
    snprintf(path, sizeof path, "%s/pkg/src/a.test.ts", dir);
    CHECK_EQ(js_test_find(a, path, NULL, &found), JS_RUNNER_NONE);
    snprintf(path, sizeof path, "%s/pkg/package.json", dir);
    CHECK(os_write_file(path, S("{\"devDependencies\": {\"jest\": \"29\"}}")));
    snprintf(path, sizeof path, "%s/pkg/src/a.test.ts", dir);
    // A folder named package.json is no file to read.
    snprintf(path, sizeof path, "%s/pkg/src/package.json", dir);
    CHECK(os_make_dir(path));
    snprintf(path, sizeof path, "%s/pkg/src/a.test.ts", dir);
    CHECK_EQ(js_test_find(a, path, dir, &found), JS_RUNNER_JEST);
    snprintf(path, sizeof path, "%s/pkg/src/package.json", dir);
    rmdir(path);
    static const char *const k_files[] = {"pkg/src/a.test.ts", "pkg/package.json", "package.json"};
    for (usize i = 0; i < ARRAY_LEN(k_files); i++) {
        snprintf(path, sizeof path, "%s/%s", dir, k_files[i]);
        os_remove_file(path);
    }
    snprintf(path, sizeof path, "%s/pkg/src", dir);
    rmdir(path);
    snprintf(path, sizeof path, "%s/pkg", dir);
    rmdir(path);
    rmdir(dir);
    arena_free(a);
}
