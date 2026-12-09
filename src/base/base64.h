// base/base64: binary as text (RFC 4648, the standard alphabet with padding), for images sent
// to models and the salts and proofs of SCRAM authentication.
#ifndef WYE_BASE64_H
#define WYE_BASE64_H

#include "base/arena.h"
#include "base/str.h"

// The encoding of `data`, in the arena.
Str base64_encode(Arena *arena, Str data);
// The bytes `text` stands for, in the arena. False for anything that is not canonical base64
// with padding: a character outside the alphabet, a length that is not a multiple of four.
bool base64_decode(Arena *arena, Str text, Str *out);

#endif
