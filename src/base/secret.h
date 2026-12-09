// base/secret: bytes that must not be guessed or left behind. Random bytes from the operating
// system, comparison that takes the same time wherever the first difference is, and wiping.
// Used by the collaboration transport and by database authentication.
#ifndef WYE_SECRET_H
#define WYE_SECRET_H

#include "base/base.h"

// Bytes from the operating system's generator. Aborts when there is none.
void crypto_random(void *out, usize len);
// Equality that takes the same time wherever the first difference is.
bool crypto_equal(const void *a, const void *b, usize len);
// Overwrites a key or a password that is no longer needed, in a way the compiler keeps.
void crypto_wipe(void *p, usize len);

#endif
