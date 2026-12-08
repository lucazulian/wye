// collab/crypto: the primitives the collaboration transport is built from.
//
// X25519 (RFC 7748), ChaCha20-Poly1305 (RFC 8439), HMAC and HKDF with SHA-256
// (RFC 2104, RFC 5869). Written by hand, checked against the vectors of those
// documents, and not audited: see docs/phase-11-collaboration.md.
#ifndef WYE_CRYPTO_H
#define WYE_CRYPTO_H

#include "base/base.h"

// Bytes from the operating system's generator. Aborts when there is none.
void crypto_random(void *out, usize len);
// Equality that takes the same time wherever the first difference is.
bool crypto_equal(const void *a, const void *b, usize len);
// Overwrites a key that is no longer needed.
void crypto_wipe(void *p, usize len);

// out = scalar * point. False when the result is all zero (a point of small
// order was sent): the caller must give up.
bool x25519(u8 out[32], const u8 scalar[32], const u8 point[32]);
void x25519_public(u8 out[32], const u8 scalar[32]);

void hmac_sha256(u8 out[32], const void *key, usize key_len, const void *data, usize len);
// Extract then expand; out_len at most 255 * 32.
void hkdf_sha256(u8 *out, usize out_len, const void *salt, usize salt_len, const void *ikm,
                 usize ikm_len, const void *info, usize info_len);

void chacha20_xor(u8 *data, usize len, const u8 key[32], const u8 nonce[12], u32 counter);
void poly1305(u8 tag[16], const u8 *data, usize len, const u8 key[32]);

#define AEAD_TAG 16
// out gets len bytes of ciphertext followed by the tag. out may be in.
void aead_seal(u8 *out, const u8 *in, usize len, const u8 *aad, usize aad_len, const u8 key[32],
               const u8 nonce[12]);
// in is len bytes of ciphertext followed by the tag. False, and nothing
// written, when it is not what was sealed.
bool aead_open(u8 *out, const u8 *in, usize len, const u8 *aad, usize aad_len, const u8 key[32],
               const u8 nonce[12]);

#endif
