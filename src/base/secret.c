#include "base/secret.h"

bool crypto_equal(const void *a, const void *b, usize len) {
    const volatile u8 *x = a, *y = b;
    u8 diff = 0;
    for (usize i = 0; i < len; i++) diff |= x[i] ^ y[i];
    return diff == 0;
}

void crypto_wipe(void *p, usize len) {
    volatile u8 *b = p;
    while (len--) *b++ = 0;
}
