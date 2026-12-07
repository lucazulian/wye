// base/rng: small deterministic PRNG (xorshift64*), for tests and fuzzers.
#ifndef WYE_RNG_H
#define WYE_RNG_H

#include "base/base.h"

typedef struct Rng {
    u64 state;
} Rng;

static inline Rng rng_seed(u64 seed) {
    return (Rng){seed * 0x9e3779b97f4a7c15ull + 0x1234567887654321ull};
}

static inline u64 rng_next(Rng *r) {
    u64 x = r->state;
    if (x == 0) x = 0x9e3779b97f4a7c15ull;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    r->state = x;
    return x * 0x2545f4914f6cdd1dull;
}

// Uniform-ish value in [0, n); n == 0 returns 0.
static inline u32 rng_below(Rng *r, u32 n) {
    return n ? (u32)((rng_next(r) >> 32) % n) : 0;
}

#endif
