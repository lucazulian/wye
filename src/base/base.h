// base: fixed-width types, assertions and small macros shared by every module.
#ifndef WYE_BASE_H
#define WYE_BASE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;
typedef size_t usize;
typedef float f32;
typedef double f64;
__extension__ typedef unsigned __int128 u128;

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(x, lo, hi) ((x) < (lo) ? (lo) : (x) > (hi) ? (hi) : (x))
#define ALIGN_UP(x, a) (((x) + ((a) - 1)) & ~((usize)(a) - 1))
#define KB(x) ((usize)(x) << 10)
#define MB(x) ((usize)(x) << 20)
#define UNUSED(x) ((void)(x))

#if defined(__GNUC__) || defined(__clang__)
#define WYE_NORETURN __attribute__((noreturn))
#define WYE_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define WYE_NORETURN
#define WYE_PRINTF(fmt, args)
#endif

WYE_NORETURN void wye_panic(const char *file, int line, const char *msg);
// The last failed assertion as "file:line: cond", or "": for crash reports.
const char *wye_panic_message(void);

// ASSERT is always on: the fuzzers rely on it to turn broken invariants into crashes.
#define ASSERT(cond) ((cond) ? (void)0 : wye_panic(__FILE__, __LINE__, #cond))

// DASSERT is for checks too hot for release builds.
#ifdef NDEBUG
#define DASSERT(cond) ((void)0)
#else
#define DASSERT(cond) ASSERT(cond)
#endif

// Sanitizer detection, used by the arena to poison released memory.
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define WYE_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__)
#define WYE_ASAN 1
#endif

#endif
