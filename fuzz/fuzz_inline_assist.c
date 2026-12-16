// The inline assistant's reading of a model's answer: any bytes, as a part's new text and as a
// command for a terminal.
#include "ai/inline_assist.h"
#include "base/utf8.h"

#include <stddef.h>
#include <stdint.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    Arena *a = arena_new(0);
    Str in = {(const char *)data, size};
    usize cut = size ? data[0] % (size + 1) : 0;
    Str part = str_sub(in, 0, cut), answer = str_sub(in, cut, size);
    Str out;
    if (inline_assist_answer(a, answer, part, &out)) ASSERT(utf8_valid(out));
    bool more;
    if (inline_assist_command(a, answer, &out, &more)) {
        ASSERT(utf8_valid(out) && out.len > 0);
        for (usize i = 0; i < out.len; i++) ASSERT((u8)out.ptr[i] >= 0x20 && out.ptr[i] != 0x7f);
    }
    u32 from, to;
    inline_assist_context(in, (u32)(cut / 2), (u32)cut, &from, &to);
    ASSERT(from <= to && to <= size);
    arena_free(a);
    return 0;
}
