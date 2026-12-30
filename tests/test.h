// Minimal test framework: TEST(name) registers itself, CHECK records failures.
#ifndef WYE_TEST_H
#define WYE_TEST_H

#include "base/base.h"
#include "base/str.h"

#include <stdio.h>

typedef void (*TestFn)(void);
void test_register(const char *name, TestFn fn);
void test_fail(const char *file, int line, const char *fmt, ...) WYE_PRINTF(3, 4);

// mkdtemp and os_temp_file for tests: what they make is removed, with what is in it, when the
// test ends, whether it passed or not. From the test's own thread only.
char *test_temp_dir(char *path);
bool test_temp_file(char *path);
// The same for a path the test names itself: whatever is there when the test ends is removed.
void test_temp_path(const char *path);

#define TEST(name)                                                                                 \
    static void test_##name(void);                                                                 \
    __attribute__((constructor)) static void register_##name(void) {                               \
        test_register(#name, test_##name);                                                         \
    }                                                                                              \
    static void test_##name(void)

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) test_fail(__FILE__, __LINE__, "CHECK(%s)", #cond);                            \
    } while (0)

#define CHECK_EQ(a, b)                                                                             \
    do {                                                                                           \
        long long a_ = (long long)(a), b_ = (long long)(b);                                        \
        if (a_ != b_) test_fail(__FILE__, __LINE__, "%s == %s (%lld vs %lld)", #a, #b, a_, b_);    \
    } while (0)

#define CHECK_STR(a, b)                                                                            \
    do {                                                                                           \
        Str a_ = (a), b_ = (b);                                                                    \
        if (!str_eq(a_, b_))                                                                       \
            test_fail(__FILE__, __LINE__, "%s == %s (\"%.*s\" vs \"%.*s\")", #a, #b, STR_ARG(a_),  \
                      STR_ARG(b_));                                                                \
    } while (0)

#endif
