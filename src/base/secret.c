#include "base/secret.h"

#include <stdlib.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/random.h>
#endif

void crypto_random(void *out, usize len) {
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    arc4random_buf(out, len);
#else
    u8 *p = out;
    while (len) {
        usize n = MIN(len, 256);
        ASSERT(getentropy(p, n) == 0);
        p += n;
        len -= n;
    }
#endif
}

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
