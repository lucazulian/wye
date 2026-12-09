// base/sha256: checks that a download is what its publisher says it is, and the constructions
// built on the hash: HMAC and HKDF for the collaboration transport, PBKDF2 for SCRAM.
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

void hmac_sha256(u8 out[32], const void *key, usize key_len, const void *data, usize len);
// Extract then expand; out_len at most 255 * 32.
void hkdf_sha256(u8 *out, usize out_len, const void *salt, usize salt_len, const void *ikm,
                 usize ikm_len, const void *info, usize info_len);
// The first 32-byte block of PBKDF2 with HMAC-SHA-256: SCRAM's Hi(). iterations >= 1.
void pbkdf2_sha256(u8 out[32], const void *password, usize password_len, const void *salt,
                   usize salt_len, u32 iterations);

#endif
