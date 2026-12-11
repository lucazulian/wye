// collab/crypto: the primitives the collaboration transport is built from.
//
// X25519 (RFC 7748) and ChaCha20-Poly1305 (RFC 8439). HMAC and HKDF with SHA-256 (RFC 2104,
// RFC 5869), random bytes and wiping are in base (sha256.h, secret.h), since the database
// client needs them too. Written by hand, checked against the vectors of those documents, and
// not audited: see documentation/collaboration.md.
#ifndef WYE_CRYPTO_H
#define WYE_CRYPTO_H

#include "base/base.h"
#include "base/secret.h"
#include "base/sha256.h"

// out = scalar * point. False when the result is all zero (a point of small
// order was sent): the caller must give up.
bool x25519(u8 out[32], const u8 scalar[32], const u8 point[32]);
void x25519_public(u8 out[32], const u8 scalar[32]);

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
