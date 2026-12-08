// base/base64: binary as text (RFC 4648, the standard alphabet with padding),
// for images sent to models.
#ifndef WYE_BASE64_H
#define WYE_BASE64_H

#include "base/arena.h"
#include "base/str.h"

// The encoding of `data`, in the arena.
Str base64_encode(Arena *arena, Str data);

#endif
