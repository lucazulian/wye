// base/utf8: decoding, encoding and strict validation (RFC 3629: no overlong
// forms, no surrogates, nothing above U+10FFFF).
#ifndef WYE_UTF8_H
#define WYE_UTF8_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

#define UTF8_REPLACEMENT 0xFFFDu

// Decodes one code point from p[0..n). Returns the bytes consumed (0 only when
// n == 0). An invalid sequence consumes one byte and yields U+FFFD with
// *valid == false (valid may be NULL).
u32 utf8_decode(const u8 *p, usize n, u32 *cp, bool *valid);
// Encodes cp into out (up to 4 bytes); invalid scalars become U+FFFD.
u32 utf8_encode(u32 cp, u8 *out);

bool utf8_valid(Str s);
// Length of the longest valid prefix.
usize utf8_valid_prefix(Str s);
// Copy of s with every invalid byte replaced by U+FFFD.
Str utf8_sanitize(Arena *arena, Str s);

// Number of code points; s must be valid.
usize utf8_count(Str s);
// UTF-16 code units needed for s; s must be valid.
usize utf8_utf16_len(Str s);

// Simple one-to-one case mapping for ASCII, Latin-1, Latin Extended-A, Greek and Cyrillic;
// other code points are returned as they are (no special casing such as "ß" to "SS").
u32 unicode_to_upper(u32 cp);
u32 unicode_to_lower(u32 cp);

// True when a code point may start at this byte (i.e. not a continuation byte).
static inline bool utf8_is_boundary(u8 b) {
    return (b & 0xC0) != 0x80;
}

#endif
