// The bytes of any file, read in every encoding: the first byte of the input chooses the
// encoding and the fallback, the rest is the file. Detection names an encoding that exists,
// decoding gives valid UTF-8 whatever the bytes, what was read whole is written back byte for
// byte, and the bytes taken as text are either written or refused at a character that is in
// them.
#include "base/arena.h"
#include "base/utf8.h"
#include "text/encoding.h"

#include <string.h>

static void read_and_write_back(Arena *a, Encoding e, Str raw) {
    bool lossy = false;
    Str text = encoding_decode(a, e, raw, &lossy);
    ASSERT(utf8_valid(text));
    ASSERT(!lossy || !encoding_is_single_byte(e));
    if (lossy) return;
    ByteBuf out = {0};
    ASSERT(encoding_encode(&out, e, text));
    ASSERT(out.len == raw.len && (raw.len == 0 || memcmp(out.items, raw.ptr, raw.len) == 0));
    array_free(&out);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size == 0) return 0;
    Arena *a = arena_new(0);
    // One past the last, too: a number that names no encoding.
    Encoding chosen = (Encoding)(data[0] % (ENCODING_COUNT + 1));
    Encoding fallback = (Encoding)((data[0] / (ENCODING_COUNT + 1)) % (ENCODING_COUNT + 1));
    Str raw = str_dup(a, (Str){(const char *)data + 1, size - 1});

    bool bom = false;
    Encoding found = encoding_detect(raw, fallback, &bom);
    ASSERT(found < ENCODING_COUNT);
    Str mark = encoding_bom(found);
    ASSERT(!bom || (mark.len && str_starts_with(raw, mark)));
    read_and_write_back(a, found, bom ? str_sub(raw, mark.len, raw.len) : raw);
    if (chosen < ENCODING_COUNT) read_and_write_back(a, chosen, raw);

    // The bytes as text to write.
    usize bad = encoding_unencodable(chosen, raw);
    ASSERT(bad == STR_NPOS || bad < raw.len);
    ByteBuf out = {0};
    ASSERT(encoding_encode(&out, chosen, raw) == (bad == STR_NPOS));
    ASSERT(bad == STR_NPOS || out.len == 0);
    array_free(&out);

    // And as a name.
    Encoding named = ENCODING_COUNT;
    if (encoding_from_name(raw, &named)) ASSERT(named < ENCODING_COUNT);
    arena_free(a);
    return 0;
}
