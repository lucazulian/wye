#include "test.h"

#include "base/arena.h"
#include "workspace/test_results.h"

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

TEST(testresults_format_names) {
    CHECK_EQ(test_format_named(S("junit")), TEST_FORMAT_JUNIT);
    CHECK_EQ(test_format_named(S("libtest")), TEST_FORMAT_LIBTEST);
    CHECK_EQ(test_format_named(S("gotest")), TEST_FORMAT_GO);
    CHECK_EQ(test_format_named(S("tap")), TEST_FORMAT_NONE);
}
