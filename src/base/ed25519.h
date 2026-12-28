// base/ed25519: Ed25519 signatures (RFC 8032), for the index of an extension registry
// (ext/registry.h): the index is signed where it is made and checked where it is read.
//
// A key pair is made from a seed of 32 random bytes, which is the secret: ed25519_public gives
// the key to publish. Verification is strict where the RFC lets an implementation choose: a
// signature whose S is not below the group's order, a public key that is not the canonical
// encoding of a point, and an R that is not one either are all refused, so a signature has
// one form. Signing takes the time its message's length gives, whatever the key.
#ifndef WYE_ED25519_H
#define WYE_ED25519_H

#include "base/str.h"

enum { ED25519_KEY = 32, ED25519_SIGNATURE = 64 };

void ed25519_public(const u8 seed[ED25519_KEY], u8 public_key[ED25519_KEY]);
void ed25519_sign(const u8 seed[ED25519_KEY], Str message, u8 signature[ED25519_SIGNATURE]);
bool ed25519_verify(const u8 public_key[ED25519_KEY], Str message,
                    const u8 signature[ED25519_SIGNATURE]);

#endif
