// UTF-8 decoding and grapheme segmentation on arbitrary bytes.
#include "base/arena.h"
#include "base/grapheme.h"
#include "base/utf8.h"

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Str s = {(const char *)data, size};
    usize prefix = utf8_valid_prefix(s);
    ASSERT(prefix <= size);
    ASSERT(utf8_valid(str_sub(s, 0, prefix)));
    ASSERT((prefix == size) == utf8_valid(s));

    Arena *arena = arena_new(0);
    Str clean = utf8_sanitize(arena, s);
    ASSERT(utf8_valid(clean));
    if (prefix == size) ASSERT(str_eq(clean, s));

    // Clusters tile the string, never split a code point and never go backwards.
    usize off = 0, clusters = 0;
    while (off < clean.len) {
        usize next = grapheme_next(clean, off);
        ASSERT(next > off && next <= clean.len);
        ASSERT(next == clean.len || utf8_is_boundary((u8)clean.ptr[next]));
        // grapheme_prev rescans from the start, so only check the first clusters.
        if (clusters < 64) ASSERT(grapheme_prev(clean, next) == off);
        off = next;
        clusters++;
    }
    ASSERT(clusters == grapheme_count(clean));
    ASSERT(clusters <= utf8_count(clean));
    arena_free(arena);
    return 0;
}
