// Ed25519 on arbitrary bytes: verification never crashes on a key, a signature and a message
// that are anything at all, and what a seed signs verifies under its key and under no change
// of a bit.
#include "base/ed25519.h"

#include <string.h>

int LLVMFuzzerTestOneInput(const u8 *data, usize size);

int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    u8 key[32] = {0}, signature[64] = {0};
    usize at = 0;
    memcpy(key, data, MIN(size, (usize)32));
    at = MIN(size, (usize)32);
    memcpy(signature, data + at, MIN(size - at, (usize)64));
    at += MIN(size - at, (usize)64);
    Str message = {(const char *)data + at, size - at};
    // Bytes that came from nowhere are a signature of nothing, but for a key of small order:
    // the neutral point, with R neutral and S zero, accepts every message.
    static const u8 k_neutral[32] = {1};
    if (ed25519_verify(key, message, signature)) ASSERT(memcmp(key, k_neutral, 32) == 0);

    // The same bytes as a seed and what it signs.
    u8 own_key[32], own[64];
    ed25519_public(key, own_key);
    ed25519_sign(key, message, own);
    ASSERT(ed25519_verify(own_key, message, own));
    u8 pick = size ? data[size - 1] : 0;
    own[pick % 64] ^= (u8)(1u << (pick >> 6));
    ASSERT(!ed25519_verify(own_key, message, own));
    return 0;
}
