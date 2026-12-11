// base/secret: bytes that must not be left behind or give themselves away. Comparison that
// takes the same time wherever the first difference is, and wiping. Used by the collaboration
// transport and by database authentication. Random bytes are the system's: os_random.
#ifndef WYE_SECRET_H
#define WYE_SECRET_H

#include "base/base.h"

// Equality that takes the same time wherever the first difference is.
bool crypto_equal(const void *a, const void *b, usize len);
// Overwrites a key or a password that is no longer needed, in a way the compiler keeps.
void crypto_wipe(void *p, usize len);

#endif
