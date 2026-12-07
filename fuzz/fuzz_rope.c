// Rope edits against a flat byte array.
#include "base/array.h"
#include "text/rope.h"

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Rope rope = rope_new();
    Rope snap = rope_new();
    ByteBuf model = {0}, snap_model = {0};
    usize pos = 0;
    while (pos + 4 <= size) {
        u32 a = ((u32)data[pos] << 8 | data[pos + 1]) % ((u32)model.len + 1);
        u32 del = data[pos + 2] % 40;
        u32 ins = data[pos + 3];
        pos += 4;
        u32 end = MIN((u32)model.len, a + del);
        usize n = MIN((usize)ins, size - pos);
        Str text = {(const char *)data + pos, n}; // arbitrary bytes, not just UTF-8
        pos += n;

        if (ins == 255) { // take a snapshot instead of editing
            rope_free(&snap);
            snap = rope_clone(&rope);
            array_clear(&snap_model);
            array_append(&snap_model, model.items, model.len);
            continue;
        }
        rope_replace(&rope, a, end, text);
        ByteBuf next = {0};
        array_append(&next, model.items, a);
        array_append(&next, (const u8 *)text.ptr, text.len);
        array_append(&next, model.items + end, model.len - end);
        array_free(&model);
        model = next;
    }

    rope_check(&rope);
    rope_check(&snap);
    Rope expect = rope_from_str((Str){(const char *)model.items, model.len});
    ASSERT(rope_eq(&rope, &expect));
    TextSummary s1 = rope_summary(&rope),
                s2 = text_summarize((Str){(const char *)model.items, model.len});
    ASSERT(memcmp(&s1, &s2, sizeof s1) == 0);
    Rope expect_snap = rope_from_str((Str){(const char *)snap_model.items, snap_model.len});
    ASSERT(rope_eq(&snap, &expect_snap));

    // Position conversions round-trip at every line start.
    for (u32 row = 0; row < rope_line_count(&rope); row++) {
        u32 off = rope_line_start(&rope, row);
        TextPoint p = rope_offset_to_point(&rope, off);
        ASSERT(p.row == row && p.col == 0);
        ASSERT(rope_point_to_offset(&rope, p) == off);
    }

    rope_free(&rope);
    rope_free(&snap);
    rope_free(&expect);
    rope_free(&expect_snap);
    array_free(&model);
    array_free(&snap_model);
    return 0;
}
