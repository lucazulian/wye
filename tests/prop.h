// Property-based tests: a property is a function that draws its input from generators and
// checks something that must hold for every input. The runner calls it on many generated cases
// and, when one fails, shrinks it to a small counterexample before reporting it.
//
//   PROP(rope_slice_matches_model, 200) {
//       Str text = prop_utf8(p, 64);
//       u32 a = prop_u32(p, (u32)text.len), b = prop_range_u32(p, a, (u32)text.len);
//       prop_note(p, "text \"%.*s\", slice %u..%u", STR_ARG(text), a, b);
//       ...
//       PROP_CHECK_STR(got, want);
//   }
//
// PROP registers an ordinary test (the runner's filter matches its name); the body receives
// `Prop *p`. Checks record a failure and carry on, like CHECK, so cleanup at the end of the body
// still runs; `if (prop_failed(p))` stops early where carrying on makes no sense.
//
// Generators do not use randomness directly: every draw is recorded as a number in a choice
// sequence, and every generator maps a smaller number to a simpler value (0 is the simplest:
// lo, false, the empty string, the end of a list). Shrinking edits that sequence (removes runs
// of it, zeroes them, lowers single numbers) and replays the property on it, so any generator
// built from the ones here shrinks without writing a shrinker. Past the end of a sequence every
// draw is 0.
//
// Environment variables:
//   WYE_PROP_SEED=N        the base seed (default: derived from the property's name, so runs
//                          are reproducible); WYE_PROP_SEED=random picks one and prints it
//   WYE_PROP_SCALE=N       multiplies every property's number of cases (a nightly run: 100)
//   WYE_PROP_REPLAY="..."  runs only the given choice sequence, as printed by a failure
//   WYE_PROP_VERBOSE=1     prints seed, cases, discards, shrink steps and labels per property
//   WYE_PROP_SHRINK=N      the most replays shrinking may spend (default 5000; 0 disables it)
#ifndef WYE_PROP_H
#define WYE_PROP_H

#include "test.h"

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

typedef struct Prop Prop;
typedef void (*PropFn)(Prop *p);

typedef Array(u64) PropChoices;

// How one property runs. Fields left 0 take their defaults.
typedef struct PropConfig {
    const char *name;
    u32 cases;        // generated cases (default 100), before WYE_PROP_SCALE
    u32 max_discards; // cases prop_assume may reject (default 10 per case)
    u64 seed;         // used when has_seed
    bool has_seed;    // otherwise WYE_PROP_SEED or the name decide
    u32 shrink_limit; // replays while shrinking (default 5000)
    bool quiet;       // print nothing, even on failure (the framework's own tests)
    bool ignore_env;  // do not read WYE_PROP_* (the framework's own tests)
} PropConfig;

typedef struct PropResult {
    bool failed;
    bool gave_up; // too many discards before enough cases
    u32 cases;    // cases that ran to the end (not discarded)
    u32 discards;
    u32 shrink_steps;    // successful shrinks
    u32 shrink_runs;     // replays spent shrinking
    u64 seed;            // the base seed
    u32 failing_case;    // index of the first failing case
    PropChoices choices; // the shrunk counterexample; free with prop_result_free
    Str message;         // first failed check of the shrunk case, in `arena`
    Arena *arena;
} PropResult;

// Runs a property and reports the shrunk counterexample through the test framework.
void prop_run(const char *name, const char *file, int line, u32 cases, PropFn fn);
// Runs a property and returns what happened, without reporting it.
PropResult prop_check(const PropConfig *config, PropFn fn);
// Replays one choice sequence; true when the property holds on it.
bool prop_replay(PropFn fn, const u64 *choices, usize count, bool print);
void prop_result_free(PropResult *result);

#define PROP(name, cases)                                                                          \
    static void prop_body_##name(Prop *p);                                                         \
    TEST(name) {                                                                                   \
        prop_run(#name, __FILE__, __LINE__, (cases), prop_body_##name);                            \
    }                                                                                              \
    static void prop_body_##name(Prop *p)

// Generators. Each returns the simplest value for a choice of 0.
u64 prop_u64(Prop *p, u64 max);              // [0, max]
u32 prop_u32(Prop *p, u32 max);              // [0, max]
u32 prop_range_u32(Prop *p, u32 lo, u32 hi); // [lo, hi]; hi < lo gives lo
i64 prop_i64(Prop *p, i64 lo, i64 hi);       // [lo, hi], shrinking toward 0 when in range
bool prop_bool(Prop *p);
// True with roughly the given chance in percent; shrinks to false.
bool prop_chance(Prop *p, u32 percent);
// Index into n weighted alternatives; shrinks toward index 0, so list the simplest first.
u32 prop_pick(Prop *p, u32 n);
u32 prop_weighted(Prop *p, const u32 *weights, u32 n);
// A double, mostly small integers and simple fractions, with the odd extreme value.
f64 prop_f64(Prop *p);
// Whether a list goes on: call before each element. The average length grows with the case
// number up to `average`; at `max` elements it says no without drawing.
bool prop_more(Prop *p, u32 *count, u32 average, u32 max);

// Strings are allocated in the property's arena, which is reset between cases.
Str prop_bytes(Prop *p, u32 max_len);                 // any bytes
Str prop_ascii(Prop *p, u32 max_len);                 // printable ASCII plus \n and \t
Str prop_from(Prop *p, Str alphabet, u32 max_len);    // bytes taken from alphabet
Str prop_utf8(Prop *p, u32 max_len);                  // valid UTF-8, mixed widths and newlines
Str prop_lines(Prop *p, u32 max_lines, u32 max_line); // short lines from a small vocabulary,
                                                      // so that line diffs find matches
u32 prop_codepoint(Prop *p);                          // a Unicode scalar value, never a surrogate
// Picks one of the given strings.
Str prop_one_of(Prop *p, const char *const *options, u32 n);

Arena *prop_arena(Prop *p);
// The case number, from 0; generators use it to start small.
u32 prop_case(const Prop *p);

// Rejects the case (it is not counted) when cond is false. Returns cond, so a body can write
// `if (!prop_assume(p, x)) return;`.
bool prop_assume(Prop *p, bool cond);
// Context printed with a counterexample; only the shrunk case's notes are kept.
void prop_note(Prop *p, const char *fmt, ...) WYE_PRINTF(2, 3);
// Counts the cases with this label, printed with WYE_PROP_VERBOSE, so a property can show that
// its generators reach the cases that matter. label must be a string literal.
void prop_label(Prop *p, const char *label);
bool prop_failed(const Prop *p);
void prop_fail(Prop *p, const char *file, int line, const char *fmt, ...) WYE_PRINTF(4, 5);

#define PROP_CHECK(cond)                                                                           \
    do {                                                                                           \
        if (!(cond)) prop_fail(p, __FILE__, __LINE__, "PROP_CHECK(%s)", #cond);                    \
    } while (0)

#define PROP_CHECK_EQ(a, b)                                                                        \
    do {                                                                                           \
        long long a_ = (long long)(a), b_ = (long long)(b);                                        \
        if (a_ != b_) prop_fail(p, __FILE__, __LINE__, "%s == %s (%lld vs %lld)", #a, #b, a_, b_); \
    } while (0)

#define PROP_CHECK_STR(a, b)                                                                       \
    do {                                                                                           \
        Str a_ = (a), b_ = (b);                                                                    \
        if (!str_eq(a_, b_))                                                                       \
            prop_fail(p, __FILE__, __LINE__, "%s == %s (\"%.*s\" vs \"%.*s\")", #a, #b,            \
                      STR_ARG(a_), STR_ARG(b_));                                                   \
    } while (0)

#endif
