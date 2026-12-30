// Test runner. Usage: wye_tests [filter]  (runs tests whose name contains filter)
#include "test.h"

#include "base/array.h"
#include "platform/os.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct TestCase {
    const char *name;
    TestFn fn;
} TestCase;

static TestCase g_tests[4096];
static usize g_test_count;
static int g_failures;
static Array(char *) g_temp; // what the running test left to remove

void test_register(const char *name, TestFn fn) {
    ASSERT(g_test_count < ARRAY_LEN(g_tests));
    g_tests[g_test_count++] = (TestCase){name, fn};
}

void test_fail(const char *file, int line, const char *fmt, ...) {
    g_failures++;
    if (g_failures > 20) return; // keep the output readable
    fprintf(stderr, "    %s:%d: ", file, line);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void test_temp_path(const char *path) {
    char *copy = strdup(path);
    ASSERT(copy);
    array_push(&g_temp, copy);
}

char *test_temp_dir(char *path) {
    if (!mkdtemp(path)) return NULL;
    test_temp_path(path);
    return path;
}

bool test_temp_file(char *path) {
    if (!os_temp_file(path)) return false;
    test_temp_path(path);
    return true;
}

static void remove_temp(void) {
    for (usize i = 0; i < g_temp.len; i++) {
        if (!os_remove_tree(g_temp.items[i]))
            test_fail(__FILE__, __LINE__, "%s could not be removed", g_temp.items[i]);
        free(g_temp.items[i]);
    }
    g_temp.len = 0;
}

static int by_name(const void *a, const void *b) {
    return strcmp(((const TestCase *)a)->name, ((const TestCase *)b)->name);
}

int main(int argc, char **argv) {
    const char *filter = argc > 1 ? argv[1] : NULL;
    qsort(g_tests, g_test_count, sizeof(TestCase), by_name);
    int ran = 0, failed = 0;
    u64 start = os_now_ns();
    for (usize i = 0; i < g_test_count; i++) {
        if (filter && !strstr(g_tests[i].name, filter)) continue;
        int before = g_failures;
        u64 t0 = os_now_ns();
        g_tests[i].fn();
        remove_temp();
        f64 ms = (f64)(os_now_ns() - t0) / 1e6;
        bool ok = g_failures == before;
        printf("%s %-44s %8.1f ms\n", ok ? "ok  " : "FAIL", g_tests[i].name, ms);
        ran++;
        failed += !ok;
    }
    array_free(&g_temp);
    printf("\n%d tests, %d failed, %.2f s\n", ran, failed, (f64)(os_now_ns() - start) / 1e9);
    return failed ? 1 : 0;
}
