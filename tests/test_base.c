#include "test.h"

#include "base/arena.h"
#include "base/base64.h"
#include "base/array.h"
#include "base/map.h"
#include "base/rng.h"
#include "base/str.h"

TEST(arena_push_and_reset) {
    Arena *a = arena_new(256);
    u8 *p = arena_push(a, 10, 1);
    memset(p, 1, 10);
    u64 *q = arena_alloc(a, u64);
    CHECK(((usize)q & 7) == 0);
    CHECK_EQ(*q, 0);
    ArenaMark mark = arena_mark(a);
    usize used = arena_used(a);
    // Force several new blocks, including one larger than the block size.
    for (int i = 0; i < 50; i++) memset(arena_push(a, 100, 8), 0xAB, 100);
    memset(arena_push(a, 5000, 16), 0xCD, 5000);
    CHECK(arena_used(a) > used);
    arena_reset_to(mark);
    CHECK_EQ(arena_used(a), used);
    for (int i = 0; i < 10; i++) CHECK_EQ(p[i], 1);
    arena_clear(a);
    CHECK_EQ(arena_used(a), 0);
    arena_free(a);
}

TEST(arena_scratch_avoids_conflict) {
    ArenaMark s1 = scratch_begin(NULL);
    ArenaMark s2 = scratch_begin(s1.arena);
    CHECK(s1.arena != s2.arena);
    Str a = str_fmt(s1.arena, "%d-%s", 42, "x");
    CHECK_STR(a, S("42-x"));
    scratch_end(s2);
    scratch_end(s1);
}

TEST(str_basics) {
    Arena *a = arena_new(0);
    Str s = S("  hello world\n");
    CHECK_STR(str_trim(s), S("hello world"));
    CHECK_EQ(str_find(s, S("world")), 8);
    CHECK_EQ(str_find(s, S("nope")), STR_NPOS);
    CHECK_EQ(str_find(s, S("")), 0);
    CHECK_EQ(str_find_char(s, 'w'), 8);
    CHECK(str_starts_with(S("abc"), S("ab")) && !str_starts_with(S("a"), S("ab")));
    CHECK(str_ends_with(S("abc"), S("bc")) && !str_ends_with(S("abc"), S("ab")));
    CHECK_STR(str_sub(S("abcdef"), 2, 4), S("cd"));
    CHECK_STR(str_sub(S("abc"), 2, 99), S("c"));
    CHECK_STR(str_sub(S("abc"), 5, 2), S(""));
    // An empty string has no storage: a slice of it must not offset the null pointer.
    Str none = str_sub((Str){0}, 0, 0);
    CHECK(none.ptr == NULL && none.len == 0);
    CHECK(str_starts_with((Str){0}, (Str){0}) && str_ends_with((Str){0}, (Str){0}));
    CHECK(str_cmp(S("abc"), S("abd")) < 0 && str_cmp(S("ab"), S("abc")) < 0);
    CHECK(str_cmp(S("b"), S("abc")) > 0 && str_cmp(S("x"), S("x")) == 0);
    CHECK(str_eq(S(""), (Str){0}));
    Str d = str_dup(a, S("copy"));
    CHECK_STR(d, S("copy"));
    CHECK_EQ(d.ptr[4], 0);
    CHECK_STR(str_concat(a, S("ab"), S("cd")), S("abcd"));
    CHECK_EQ(strcmp(str_cstr(a, S("zz")), "zz"), 0);
    CHECK(str_hash(S("a")) != str_hash(S("b")));
    arena_free(a);
}

TEST(array_grows) {
    U32Array xs = {0};
    for (u32 i = 0; i < 1000; i++) array_push(&xs, i * 3);
    CHECK_EQ(xs.len, 1000);
    CHECK_EQ(xs.items[999], 2997);
    array_remove(&xs, 0);
    CHECK_EQ(xs.items[0], 3);
    CHECK_EQ(array_pop(&xs), 2997);
    u32 more[3] = {7, 8, 9};
    array_append(&xs, more, 3);
    CHECK_EQ(array_last(&xs), 9);
    CHECK_EQ(xs.len, 1001);
    array_free(&xs);
    CHECK_EQ(xs.cap, 0);
}

// The map is compared with a brute-force model under random operations.
TEST(map_matches_model) {
    enum { KEYS = 300 };
    Map m = {0};
    bool present[KEYS] = {0};
    u64 value[KEYS] = {0};
    Rng rng = rng_seed(7);
    for (int step = 0; step < 20000; step++) {
        u32 k = rng_below(&rng, KEYS);
        u64 key = (u64)k * 0x10001; // spread and collide
        switch (rng_below(&rng, 3)) {
        case 0: {
            u64 v = rng_next(&rng);
            CHECK_EQ(map_put(&m, key, v), present[k]);
            present[k] = true;
            value[k] = v;
            break;
        }
        case 1:
            CHECK_EQ(map_remove(&m, key), present[k]);
            present[k] = false;
            break;
        default: {
            u64 v = 0;
            CHECK_EQ(map_get(&m, key, &v), present[k]);
            if (present[k]) CHECK(v == value[k]);
        }
        }
    }
    usize count = 0, iter = 0;
    u64 key, val;
    while (map_next(&m, &iter, &key, &val)) {
        count++;
        CHECK(present[key / 0x10001] && value[key / 0x10001] == val);
    }
    CHECK_EQ(count, m.len);
    map_clear(&m);
    CHECK(!map_get(&m, 0, NULL));
    map_free(&m);
}

TEST(strmap_basics) {
    StrMap m = {0};
    char key[32];
    for (int i = 0; i < 500; i++) {
        int n = snprintf(key, sizeof key, "key-%d", i);
        CHECK(!strmap_put(&m, (Str){key, (usize)n}, (u64)i));
    }
    CHECK(strmap_put(&m, S("key-7"), 700));
    for (int i = 0; i < 500; i += 2) {
        int n = snprintf(key, sizeof key, "key-%d", i);
        CHECK(strmap_remove(&m, (Str){key, (usize)n}));
    }
    CHECK_EQ(m.len, 250);
    u64 v = 0;
    CHECK(strmap_get(&m, S("key-7"), &v) && v == 700);
    CHECK(!strmap_get(&m, S("key-8"), &v));
    CHECK(strmap_get(&m, S("key-499"), &v) && v == 499);
    strmap_free(&m);
}

// RFC 4648, section 10.
TEST(base64_vectors) {
    Arena *a = arena_new(0);
    const char *in[] = {"", "f", "fo", "foo", "foob", "fooba", "foobar"};
    const char *out[] = {"", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
    for (int i = 0; i < 7; i++)
        CHECK_STR(base64_encode(a, str_from_cstr(in[i])), str_from_cstr(out[i]));
    u8 bytes[] = {0xff, 0x00, 0xfe};
    CHECK_STR(base64_encode(a, (Str){(const char *)bytes, 3}), S("/wD+"));
    arena_free(a);
}

// The bits after the last byte must be zero: "AA+=" would decode to the same two bytes as the
// canonical "AA8=", so two texts would stand for one value.
TEST(base64_rejects_nonzero_padding_bits) {
    Arena *a = arena_new(0);
    Str dec;
    CHECK(base64_decode(a, S("AA8="), &dec) && dec.len == 2);
    CHECK(!base64_decode(a, S("AA+="), &dec));
    CHECK(base64_decode(a, S("Zg=="), &dec) && dec.len == 1);
    CHECK(!base64_decode(a, S("Zh=="), &dec));
    arena_free(a);
}
