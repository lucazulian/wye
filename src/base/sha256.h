// base/sha256: checks that a download is what its publisher says it is.
#ifndef WYE_SHA256_H
#define WYE_SHA256_H

#include "base/base.h"

typedef struct Sha256 {
    u32 state[8];
    u64 length;
    u8 block[64];
} Sha256;

void sha256_init(Sha256 *s);
void sha256_update(Sha256 *s, const void *data, usize len);
// The digest as bytes (collab/crypto builds HMAC and HKDF on it).
void sha256_final(Sha256 *s, u8 out[32]);
// Lowercase hexadecimal, NUL-terminated.
void sha256_finish(Sha256 *s, char hex[65]);

#endif
