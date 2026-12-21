// workspace/test_results: what a test run reports, read from the files and output test runners
// write: JUnit XML (pytest, vitest, cargo-nextest, go-junit-report...), the JSON report of Jest
// (`jest --json`, also written by Vitest's json reporter), the text of Rust's test harness
// (`cargo test`), and the text of `go test -v`.
//
// All four are input from programs of the project, so they are read as hostile: malformed
// input gives fewer results, never a crash; results, names and messages are bounded.
// Results are allocated in the arena given.
#ifndef WYE_TEST_RESULTS_H
#define WYE_TEST_RESULTS_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"

#define TEST_RESULTS_MAX 10000
#define TEST_TEXT_MAX 4096 // bytes kept of a name or a message

typedef enum TestStatus { TEST_PASSED, TEST_FAILED, TEST_SKIPPED } TestStatus;

typedef struct TestResult {
    Str suite;   // JUnit's classname, the module path of a Rust test, "" when not known
    Str name;    // as the runner names it: "test_add", "tests::adds", "TestAdd/zero"
    Str file;    // where the failure is, when the runner says; "" otherwise
    u32 line;    // from 1; 0 when not known
    Str message; // why it failed or was skipped, its first lines
    f64 seconds; // -1 when not known
    TestStatus status;
} TestResult;
typedef Array(TestResult) TestResults;

typedef enum TestFormat {
    TEST_FORMAT_NONE,
    TEST_FORMAT_JUNIT,
    TEST_FORMAT_LIBTEST,
    TEST_FORMAT_GO,
    TEST_FORMAT_JEST
} TestFormat;

// "junit", "libtest", "gotest", "jest"; TEST_FORMAT_NONE for anything else.
TestFormat test_format_named(Str name);
// Whether the runner writes its results to a file ({junit} in its command) rather than to the
// terminal: JUnit and Jest.
bool test_format_in_file(TestFormat format);

// Every <testcase> of a JUnit XML document, at any depth. False when the text is not XML that
// holds a <testsuite> or <testsuites>; the cases read before a fault are kept.
bool test_results_junit(Str xml, Arena *arena, TestResults *out);
// The lines `test NAME ... ok|FAILED|ignored` of Rust's test harness, with the panic message
// and place of each failure from its `---- NAME stdout ----` section.
void test_results_libtest(Str output, Arena *arena, TestResults *out);
// The lines `--- PASS|FAIL|SKIP: NAME (0.01s)` of `go test -v`, with the `file_test.go:12:
// message` lines printed while the test ran.
void test_results_gotest(Str output, Arena *arena, TestResults *out);
// Every test of a Jest JSON report: the title as the name, the innermost `describe` as the
// suite, the place of a failure from the first line of its stack in the test's file. A test
// file that failed before its tests ran (it does not build) is one failed result named after
// the file. False when the text is not JSON with `testResults`; color escapes are removed from
// messages.
bool test_results_jest(Str json, Arena *arena, TestResults *out);
// Reads text in the given format; JUnit's failure to parse gives no results.
void test_results_read(TestFormat format, Str text, Arena *arena, TestResults *out);

// Whether a result is the test a runnable stands for, by its name and the name of what contains
// it (a class, or "" at the top level): the last part of the result's name, without parameters
// (`test_x[1]`) or Go subtests (`TestX/case`), is the runnable's name, or the runnable is the
// result's class or module.
bool test_result_is(const TestResult *r, Str name, Str parent);
// The same, without the class or module that stands for its tests: the test itself.
bool test_result_is_exactly(const TestResult *r, Str name, Str parent);

#endif
