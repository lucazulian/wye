// What test runners report, on arbitrary bytes: JUnit XML, Jest's JSON, Rust's test harness and
// go test -v.
// Every result is bounded and valid where the input was, statuses are known, and a JUnit
// document wrapped around the input still parses without crashing.
#include "base/arena.h"
#include "base/array.h"
#include "base/utf8.h"
#include "workspace/test_results.h"

#include <string.h>

static void check(const TestResults *r) {
    ASSERT(r->len <= TEST_RESULTS_MAX);
    for (usize i = 0; i < r->len; i++) {
        const TestResult *t = &r->items[i];
        ASSERT(t->status == TEST_PASSED || t->status == TEST_FAILED || t->status == TEST_SKIPPED);
        ASSERT(t->name.len <= TEST_TEXT_MAX && t->suite.len <= TEST_TEXT_MAX);
        ASSERT(t->message.len <= TEST_TEXT_MAX && t->file.len <= TEST_TEXT_MAX);
        ASSERT(t->seconds == -1 || t->seconds >= 0);
        test_result_is(t, S("test_x"), S(""));
        test_result_is(t, t->name, t->suite);
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (!size) return 0;
    Arena *a = arena_new(0);
    Str in = {(const char *)data + 1, size - 1};
    TestResults r = {0};
    switch (data[0] % 5) {
    case 0:
        test_results_junit(in, a, &r);
        break;
    case 1:
        test_results_libtest(in, a, &r);
        break;
    case 2:
        test_results_gotest(in, a, &r);
        break;
    case 4:
        test_results_jest(in, a, &r);
        break;
    default: {
        Str wrapped =
            str_fmt(a, "<testsuite><testcase name=\"a\">%.*s</testcase></testsuite>", STR_ARG(in));
        test_results_junit(wrapped, a, &r);
        break;
    }
    }
    check(&r);
    // Valid UTF-8 in gives valid UTF-8 out: cuts are made at character boundaries. JSON that
    // parses is valid UTF-8 whatever the input.
    if ((utf8_valid(in) && (data[0] % 5 == 1 || data[0] % 5 == 2)) || data[0] % 5 == 4)
        for (usize i = 0; i < r.len; i++)
            ASSERT(utf8_valid(r.items[i].name) && utf8_valid(r.items[i].message));
    array_free(&r);
    arena_free(a);
    return 0;
}
