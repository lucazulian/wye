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
// Text from outside made fit for one line of the interface: cut at max bytes on a character
// boundary, tabs and line breaks turned into spaces, other control characters (C0, DEL and the
// C1 range) removed. Does not check that the rest is valid UTF-8.
Str utf8_clean_line(Arena *arena, Str s, usize max);

// Number of code points; s must be valid.
usize utf8_count(Str s);
// UTF-16 code units needed for s; s must be valid.
usize utf8_utf16_len(Str s);

// Simple one-to-one case mapping for ASCII, Latin-1, Latin Extended-A, Greek and Cyrillic;
// other code points are returned as they are (no special casing such as "ß" to "SS").
u32 unicode_to_upper(u32 cp);
u32 unicode_to_lower(u32 cp);
// Unicode's simple case folding (one code point to one): two code points that differ only in
// case fold to the same one, in every script ("K", "k" and the Kelvin sign K; "Σ", "σ", "ς").
// What case-insensitive search compares.
u32 unicode_fold(u32 cp);
// The code points other than `folded` itself that fold to it (for "k": "K" and the Kelvin
// sign), at most max of them in out. Returns how many there are; never more than 3.
u32 unicode_fold_sources(u32 folded, u32 *out, u32 max);

// True when a code point may start at this byte (i.e. not a continuation byte).
static inline bool utf8_is_boundary(u8 b) {
    return (b & 0xC0) != 0x80;
}

#endif
