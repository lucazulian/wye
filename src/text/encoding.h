// text/encoding: the bytes of a file turned into the UTF-8 text a buffer holds, and back.
//
// A file is read in three steps: encoding_detect says which encoding its bytes are in and
// whether they start with a byte order mark, the mark is taken off (encoding_bom gives its
// bytes), and encoding_decode turns the rest into UTF-8. Writing is encoding_encode, which
// refuses text the encoding has no bytes for rather than writing something else.
//
// The single-byte encodings are tables of 128 code points, as the WHATWG Encoding Standard
// gives them: a byte the encoding leaves undefined reads as the control character of the
// same number, so that every byte has a character and decoding then encoding gives the
// bytes back. Bytes come from files, which may hold anything: nothing here asserts on them.
#ifndef WYE_ENCODING_H
#define WYE_ENCODING_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

typedef enum Encoding {
    ENCODING_UTF8,
    ENCODING_UTF16LE,
    ENCODING_UTF16BE,
    ENCODING_ISO_8859_1,
    ENCODING_ISO_8859_2,
    ENCODING_ISO_8859_15,
    ENCODING_WINDOWS_1250,
    ENCODING_WINDOWS_1251,
    ENCODING_WINDOWS_1252,
    ENCODING_MAC_ROMAN,
    ENCODING_COUNT
} Encoding;

// What reads bytes that carry no mark and are not UTF-8, unless the settings name another.
#define ENCODING_FALLBACK_DEFAULT ENCODING_WINDOWS_1252

// The name settings, actions and tests use ("windows-1252"), and the one a person reads
// ("Western (Windows 1252)").
const char *encoding_name(Encoding e);
const char *encoding_label(Encoding e);
// The encoding a name stands for, letter case aside: the names above and a few others in
// common use ("latin1", "cp1252", "utf8"). False for a name that is none of them.
bool encoding_from_name(Str name, Encoding *out);
// One byte per character: every encoding but the Unicode ones.
bool encoding_is_single_byte(Encoding e);
// The byte order mark of a Unicode encoding; empty for the others, which have none.
Str encoding_bom(Encoding e);

// The encoding of a file's bytes, and in *bom (may be NULL) whether they start with its
// byte order mark. In this order: a byte order mark says so; bytes that hold zeros the way
// UTF-16 text in Latin letters does are UTF-16 without a mark (the rule is beside
// ENCODING_UTF16_SAMPLE); valid UTF-8 is UTF-8; anything else is `fallback`. A fallback that
// is not single-byte counts as UTF-8.
Encoding encoding_detect(Str raw, Encoding fallback, bool *bom);
// UTF-16 without a mark is told from the first ENCODING_UTF16_SAMPLE bytes of a file of even
// length: at least half of the bytes of one parity are zero and none of the other is. Text
// with few Latin letters (Chinese, say) does not pass, and is read by Reopen with Encoding.
#define ENCODING_UTF16_SAMPLE 4096

// `raw` (without its byte order mark) as UTF-8, in arena, or `raw` itself when it is valid
// UTF-8 already. What the encoding cannot read (invalid UTF-8, half a surrogate pair, a last
// odd byte of UTF-16) becomes U+FFFD and sets *lossy (may be NULL); a single-byte encoding
// reads every byte and never does.
Str encoding_decode(Arena *arena, Encoding e, Str raw, bool *lossy);
// Where in `text` (UTF-8) the first character is that the encoding cannot write, STR_NPOS
// when it can write all of it. Bytes that are not UTF-8 cannot be written in any.
usize encoding_unencodable(Encoding e, Str text);
// Appends `text` to out in the encoding, without a byte order mark. False, with nothing
// appended, when encoding_unencodable finds a character.
bool encoding_encode(ByteBuf *out, Encoding e, Str text);

#endif
