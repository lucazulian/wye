// Closing and pairing tags on arbitrary bytes, as HTML, JSX and XML:
//  - a closing tag is "</name>" with a name of tag characters, or nothing;
//  - a pair has both names inside the text, made of tag characters, and from the other name
//    the pair is found again.
// The bytes are also read through the alphabet of tags, so random input reaches them.
#include "base/arena.h"
#include "editor/html_tags.h"

static void check_name(Str text, u32 start, u32 end) {
    ASSERT(start <= end && end <= text.len);
    for (u32 i = start; i < end; i++) ASSERT(html_tag_name_char((u8)text.ptr[i]));
}

static void check(Arena *a, Str text, usize size) {
    for (int mode = 0; mode < 3; mode++) {
        bool jsx = mode == 1, xml = mode == 2;
        Str close = html_close_tag(a, text, jsx, xml);
        if (close.len) {
            ASSERT(close.len >= 3 && str_starts_with(close, S("</")) &&
                   str_ends_with(close, S(">")));
            for (usize i = 2; i + 1 < close.len; i++) ASSERT(html_tag_name_char((u8)close.ptr[i]));
        }
        // A handful of offsets: every '<' plus one, at most 64.
        u32 tried = 0;
        for (usize at = 0; at < text.len && tried < 64; at++) {
            if (text.ptr[at] != '<') continue;
            tried++;
            u32 offset = (u32)at + 1 + (u32)(size % 3), s, e, os, oe;
            if (!html_tag_pair(text, offset, jsx, xml, &s, &e, &os, &oe)) continue;
            check_name(text, s, e);
            check_name(text, os, oe);
            ASSERT(s <= offset && offset <= e);
            u32 s2, e2, os2, oe2;
            ASSERT(html_tag_pair(text, os, jsx, xml, &s2, &e2, &os2, &oe2));
            ASSERT(s2 == os && e2 == oe && os2 == s && oe2 == e);
        }
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    check(a, str_dup(a, (Str){(const char *)data, size}), size);
    static const char k_alphabet[] = "<<>>//aab \"'={}!-?[]";
    char *mapped = arena_push(a, size + 1, 1);
    for (usize i = 0; i < size; i++) mapped[i] = k_alphabet[data[i] % (sizeof k_alphabet - 1)];
    check(a, (Str){mapped, size}, size);
    arena_free(a);
    return 0;
}
