// base/inflate: DEFLATE (RFC 1951) decompression, for PNG images, the terminal's pictures and
// ZIP archives.
//
// The caller says how many bytes it wants and gives the room for them: that bound is what
// keeps a small hostile stream from growing without end. Input is not trusted: a malformed
// stream gives false, never a crash.
#ifndef WYE_INFLATE_H
#define WYE_INFLATE_H

#include "base/base.h"
#include "base/str.h"

// A raw DEFLATE stream inflated into exactly out_len bytes: false when it is malformed or
// holds fewer. What follows them is not read.
bool inflate_raw(Str in, u8 *out, usize out_len);
// A zlib stream (RFC 1950): the same, after its two bytes of header. The checksum is not read.
bool zlib_inflate(Str in, u8 *out, usize out_len);

#endif
