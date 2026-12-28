// base/sha512: the hash Ed25519 is built on (base/ed25519.h). Nothing else uses it: downloads
// are checked with SHA-256.
#ifndef WYE_SHA512_H
#define WYE_SHA512_H

#include "base/base.h"

typedef struct Sha512 {
    u64 state[8];
    u64 length; // in bytes: inputs here are far below the 2^64 bits a u64 of bits would hold
    u8 block[128];
} Sha512;

void sha512_init(Sha512 *s);
void sha512_update(Sha512 *s, const void *data, usize len);
void sha512_final(Sha512 *s, u8 out[64]);

#endif
