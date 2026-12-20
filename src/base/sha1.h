// base/sha1: SHA-1 (RFC 3174), for MySQL's mysql_native_password, whose scramble is built on
// it. Broken for signatures and certificates: use it for nothing else.
#ifndef WYE_SHA1_H
#define WYE_SHA1_H

#include "base/base.h"

typedef struct Sha1 {
    u32 state[5];
    u64 length;
    u8 block[64];
} Sha1;

void sha1_init(Sha1 *s);
void sha1_update(Sha1 *s, const void *data, usize len);
void sha1_final(Sha1 *s, u8 out[20]);
// The digest of one buffer.
void sha1(u8 out[20], const void *data, usize len);

#endif
