#include "ai/follow.h"

#include "base/utf8.h"

FollowSpan follow_span(Str before, Str after) {
    usize a = 0, z = 0;
    while (a < before.len && a < after.len && before.ptr[a] == after.ptr[a]) a++;
    while (a > 0 && ((a < before.len && !utf8_is_boundary((u8)before.ptr[a])) ||
                     (a < after.len && !utf8_is_boundary((u8)after.ptr[a]))))
        a--;
    while (z < before.len - a && z < after.len - a &&
           before.ptr[before.len - 1 - z] == after.ptr[after.len - 1 - z])
        z++;
    while (z > 0 && !utf8_is_boundary((u8)before.ptr[before.len - z])) z--;
    return (FollowSpan){a, before.len - z, after.len - z};
}

void follow_lines(const Rope *text, u32 start, u32 end, u32 *first, u32 *last) {
    u32 len = rope_len(text);
    start = MIN(start, len); // mutate: ignore: the rope clamps an offset past the end as well
    end = CLAMP(end, start, len);
    TextPoint from = rope_offset_to_point(text, start), to = rope_offset_to_point(text, end);
    *first = from.row;
    *last = to.row;
    if (end > start && to.col == 0) *last = to.row - 1;
}

u32 follow_line_offset(const Rope *text, u32 line) {
    u32 lines = rope_line_count(text);
    if (line == 0) return 0;
    return rope_line_start(text, MIN(line, lines) - 1);
}

f32 follow_fade(u64 marked_ns, u64 now_ns, u64 fade_ns) {
    u64 since = now_ns > marked_ns ? now_ns - marked_ns : 0; // mutate: ignore: equal is 0 too
    if (since >= fade_ns) return 0;
    return 1.0f - (f32)((f64)since / (f64)fade_ns);
}
