#include "test.h"

#include "base/array.h"
#include "base/rng.h"
#include "base/utf8.h"
#include "text/rope.h"

static const char *k_pieces[] = {
    "a",
    "hello",
    "\n",
    "\n\n",
    "\xC3\xA9",
    "\xE6\x97\xA5\xE6\x9C\xAC",
    "\xF0\x9F\x99\x82",
    " ",
    "line one\nline two\n",
    "x\xCC\x81",
    "\t",
    "0123456789abcdefghijklmnopqrstuvwxyz",
};

static void model_replace(ByteBuf *m, usize start, usize end, Str s) {
    ByteBuf out = {0};
    array_append(&out, m->items, start);
    array_append(&out, (const u8 *)s.ptr, s.len);
    array_append(&out, m->items + end, m->len - end);
    array_free(m);
    *m = out;
}

// A random valid boundary in the model text.
static u32 random_boundary(Rng *rng, const ByteBuf *m) {
    u32 off = rng_below(rng, (u32)m->len + 1);
    while (off > 0 && off < m->len && !utf8_is_boundary(m->items[off])) off--;
    return off;
}

static void check_rope(const Rope *r, const ByteBuf *m) {
    rope_check(r);
    Str ms = {(const char *)m->items, m->len};
    CHECK_EQ(rope_len(r), m->len);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(r, scratch.arena);
    CHECK(str_eq(text, ms));
    scratch_end(scratch);
    TextSummary want = text_summarize(ms);
    TextSummary got = rope_summary(r);
    CHECK(memcmp(&want, &got, sizeof want) == 0);
    CHECK_EQ(want.chars, utf8_count(ms));
    CHECK_EQ(want.utf16, utf8_utf16_len(ms));
}

TEST(rope_random_edits_match_model) {
    Rng rng = rng_seed(3);
    for (int round = 0; round < 20; round++) {
        Rope r = rope_new();
        ByteBuf m = {0};
        for (int step = 0; step < 400; step++) {
            u32 a = random_boundary(&rng, &m), b = random_boundary(&rng, &m);
            u32 start = MIN(a, b), end = MAX(a, b);
            if (rng_below(&rng, 4) != 0) end = start; // mostly insertions
            if (end - start > 200) end = start;
            Str s = S("");
            char big[600];
            if (rng_below(&rng, 5) != 0) {
                s = str_from_cstr(k_pieces[rng_below(&rng, ARRAY_LEN(k_pieces))]);
                if (rng_below(&rng, 10) == 0) { // occasionally a long run
                    usize n = 0;
                    while (n + s.len < sizeof big) memcpy(big + n, s.ptr, s.len), n += s.len;
                    s = (Str){big, n};
                }
            }
            rope_replace(&r, start, end, s);
            model_replace(&m, start, end, s);
            if (step % 50 == 0) check_rope(&r, &m);
        }
        check_rope(&r, &m);

        // Slices, splits and reads agree with the model.
        for (int i = 0; i < 30; i++) {
            u32 a = random_boundary(&rng, &m), b = random_boundary(&rng, &m);
            u32 start = MIN(a, b), end = MAX(a, b);
            Rope slice = rope_slice(&r, start, end);
            ByteBuf part = {0};
            array_append(&part, m.items + start, end - start);
            check_rope(&slice, &part);
            Rope again = rope_from_str((Str){(const char *)part.items, part.len});
            CHECK(rope_eq(&slice, &again));
            rope_free(&again);
            rope_free(&slice);
            array_free(&part);
        }
        rope_free(&r);
        array_free(&m);
    }
}

TEST(rope_positions_match_naive) {
    Rng rng = rng_seed(5);
    ByteBuf m = {0};
    for (int i = 0; i < 600; i++) {
        Str s = str_from_cstr(k_pieces[rng_below(&rng, ARRAY_LEN(k_pieces))]);
        array_append(&m, (const u8 *)s.ptr, s.len);
    }
    Rope r = rope_from_str((Str){(const char *)m.items, m.len});
    u32 row = 0, col = 0, col16 = 0, line_start = 0;
    for (u32 off = 0; off <= m.len; off++) {
        if (off == m.len || utf8_is_boundary(m.items[off])) {
            TextPoint p = rope_offset_to_point(&r, off);
            CHECK_EQ(p.row, row);
            CHECK_EQ(p.col, col);
            TextPointUtf16 p16 = rope_offset_to_point_utf16(&r, off);
            CHECK_EQ(p16.row, row);
            CHECK_EQ(p16.col, col16);
            CHECK_EQ(rope_point_to_offset(&r, p), off);
            CHECK_EQ(rope_point_utf16_to_offset(&r, p16), off);
            CHECK_EQ(rope_line_start(&r, row), line_start);
            CHECK_EQ(rope_clip(&r, off, false), off);
        } else {
            CHECK(rope_clip(&r, off, false) < off);
            CHECK(rope_clip(&r, off, true) > off);
        }
        if (off == m.len) break;
        u8 b = m.items[off];
        if (b == '\n') {
            CHECK_EQ(rope_line_end(&r, row), off);
            row++, col = 0, col16 = 0, line_start = off + 1;
        } else {
            col++;
            col16 += utf8_is_boundary(b) + (b >= 0xF0);
        }
    }
    CHECK_EQ(rope_line_count(&r), row + 1);
    // Out-of-range points clamp.
    CHECK_EQ(rope_point_to_offset(&r, (TextPoint){row + 5, 0}), m.len);
    CHECK_EQ(rope_point_to_offset(&r, (TextPoint){0, 100000}), rope_line_end(&r, 0));
    rope_free(&r);
    array_free(&m);
}

TEST(rope_clone_is_a_snapshot) {
    Rope r = rope_from_str(S("the quick brown fox"));
    Rope snap = rope_clone(&r);
    rope_replace(&r, 4, 9, S("slow"));
    rope_append(&r, S(" jumps"));
    ArenaMark scratch = scratch_begin(NULL);
    CHECK_STR(rope_to_str(&snap, scratch.arena), S("the quick brown fox"));
    CHECK_STR(rope_to_str(&r, scratch.arena), S("the slow brown fox jumps"));
    Rope removed = rope_remove(&r, 0, 4);
    CHECK_STR(rope_to_str(&removed, scratch.arena), S("the "));
    rope_insert_rope(&r, 4, removed);
    CHECK_STR(rope_to_str(&r, scratch.arena), S("slowthe  brown fox jumps"));
    scratch_end(scratch);
    rope_free(&r);
    rope_free(&snap);
}

TEST(rope_large_file) {
    // ~4 MB, 100k lines.
    ByteBuf m = {0};
    for (u32 i = 0; i < 100000; i++) {
        char line[64];
        int n = snprintf(line, sizeof line, "line %u: the quick brown fox jumps\n", i);
        array_append(&m, (const u8 *)line, (usize)n);
    }
    Rope r = rope_from_str((Str){(const char *)m.items, m.len});
    CHECK_EQ(rope_line_count(&r), 100001);
    CHECK(tree_height(&r.tree) <= 6);
    u32 start = rope_line_start(&r, 54321);
    char buf[16];
    rope_read(&r, start, start + 10, buf);
    CHECK(memcmp(buf, "line 54321", 10) == 0);
    rope_free(&r);
    array_free(&m);
}
