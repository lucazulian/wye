#include "test.h"

#include "base/css_color.h"

#include "base/arena.h"
#include "base/base64.h"
#include "base/array.h"
#include "base/map.h"
#include "base/rng.h"
#include "base/str.h"

#include <math.h>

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

TEST(str_to_u32_reads_whole_numbers_only) {
    u32 n = 7;
    CHECK(str_to_u32(S("0"), &n) && n == 0);
    CHECK(str_to_u32(S("42"), &n) && n == 42);
    CHECK(str_to_u32(S("007"), &n) && n == 7);
    CHECK(str_to_u32(S("4294967295"), &n) && n == UINT32_MAX);
    // What atoi would take for a number, or for 0.
    n = 7;
    static const char *const k_refused[] = {
        "",
        " 12",
        "12 ",
        "12abc",
        "abc",
        "-1",
        "+1",
        "1.5",
        "0x10",
        "4294967296",
        "99999999999999999999",
        "1\n",
    };
    for (usize i = 0; i < ARRAY_LEN(k_refused); i++) {
        CHECK(!str_to_u32(str_from_cstr(k_refused[i]), &n));
        CHECK_EQ(n, 7); // left as it was
    }
    // The length says where the text ends, not a NUL.
    CHECK(str_to_u32((Str){"123", 2}, &n) && n == 12);
    CHECK(!str_to_u32((Str){"1\0002", 3}, &n));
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

// --- colors of a stylesheet -------------------------------------------------------------------

static bool color_is(const char *text, u8 r, u8 g, u8 b, u8 a) {
    CssColor c = {0};
    usize n = css_color_parse(str_from_cstr(text), &c);
    return n == strlen(text) && c.len == n && c.r == r && c.g == g && c.b == b && c.a == a;
}

static usize color_len(const char *text) {
    CssColor c;
    return css_color_parse(str_from_cstr(text), &c);
}

TEST(css_color_hex_in_its_four_lengths) {
    CHECK(color_is("#fff", 255, 255, 255, 255));
    CHECK(color_is("#1a2", 0x11, 0xaa, 0x22, 255));
    CHECK(color_is("#1a2b", 0x11, 0xaa, 0x22, 0xbb));
    CHECK(color_is("#E066B0", 0xe0, 0x66, 0xb0, 255));
    CHECK(color_is("#e066b080", 0xe0, 0x66, 0xb0, 0x80));
    // Other counts of digits are no color, nor is one that goes on as a word.
    CHECK_EQ(color_len("#"), 0);
    CHECK_EQ(color_len("#f"), 0);
    CHECK_EQ(color_len("#ff"), 0);
    CHECK_EQ(color_len("#fffff"), 0);
    CHECK_EQ(color_len("#fffffff"), 0);
    CHECK_EQ(color_len("#fffffffff"), 0);
    CHECK_EQ(color_len("#fffg"), 0);
    CHECK_EQ(color_len("#fff-x"), 0);
    CHECK_EQ(color_len("#ggg"), 0);
    // What follows a color is not part of it.
    CHECK_EQ(color_len("#abc;"), 4);
    CHECK_EQ(color_len("#abcdef)"), 7);
    CHECK_EQ(color_len(""), 0);
    CHECK_EQ(color_len("fff"), 0);
}

TEST(css_color_rgb_with_commas_blanks_and_percentages) {
    CHECK(color_is("rgb(255, 0, 128)", 255, 0, 128, 255));
    CHECK(color_is("rgb(255,0,128)", 255, 0, 128, 255));
    CHECK(color_is("rgb(255 0 128)", 255, 0, 128, 255));
    CHECK(color_is("RGB( 10 , 20 , 30 )", 10, 20, 30, 255));
    CHECK(color_is("rgb(100%, 0%, 50%)", 255, 0, 128, 255));
    CHECK(color_is("rgb(12.6, 0.4, 300)", 13, 0, 255, 255));
    CHECK(color_is("rgb(-5, 0, 0)", 0, 0, 0, 255));
    // The opacity: after a comma or a slash, from 0 to 1 or in percent.
    CHECK(color_is("rgba(0, 0, 0, 0.5)", 0, 0, 0, 128));
    CHECK(color_is("rgba(0, 0, 0, .25)", 0, 0, 0, 64));
    CHECK(color_is("rgb(0 0 0 / 50%)", 0, 0, 0, 128));
    CHECK(color_is("rgba(1,2,3,1)", 1, 2, 3, 255));
    CHECK(color_is("rgba(1,2,3,7)", 1, 2, 3, 255));
    CHECK(color_is("rgba(1,2,3,0)", 1, 2, 3, 0));
    // What is not a color function with three parts.
    CHECK_EQ(color_len("rgb(1, 2)"), 0);
    CHECK_EQ(color_len("rgb(1, 2, 3"), 0);
    CHECK_EQ(color_len("rgb(1, 2, 3, )"), 0);
    CHECK_EQ(color_len("rgb(a, 2, 3)"), 0);
    CHECK_EQ(color_len("rgb 1, 2, 3)"), 0);
    CHECK_EQ(color_len("rgb(1,2,3 4)"), 0);
    CHECK_EQ(color_len("rgb(var(--x), 2, 3)"), 0);
    CHECK_EQ(color_len("rg"), 0);
    CHECK_EQ(color_len("red"), 0);
    CHECK_EQ(color_len("rgb(1, 2, 3) solid"), 12);
}

TEST(css_color_hsl_turns_into_red_green_and_blue) {
    CHECK(color_is("hsl(0, 100%, 50%)", 255, 0, 0, 255));
    CHECK(color_is("hsl(120, 100%, 50%)", 0, 255, 0, 255));
    CHECK(color_is("hsl(240deg 100% 50%)", 0, 0, 255, 255));
    CHECK(color_is("hsl(60, 100%, 50%)", 255, 255, 0, 255));
    CHECK(color_is("hsl(180, 100%, 25%)", 0, 128, 128, 255));
    CHECK(color_is("hsl(0, 0%, 100%)", 255, 255, 255, 255));
    CHECK(color_is("hsl(0, 0%, 0%)", 0, 0, 0, 255));
    CHECK(color_is("hsl(210, 50%, 40%)", 51, 102, 153, 255));
    CHECK(color_is("hsla(0, 100%, 50%, 0.5)", 255, 0, 0, 128));
    // A hue turns round the circle, the other two stay within their range.
    CHECK(color_is("hsl(360, 100%, 50%)", 255, 0, 0, 255));
    CHECK(color_is("hsl(-120, 100%, 50%)", 0, 0, 255, 255));
    CHECK(color_is("hsl(480, 100%, 50%)", 0, 255, 0, 255));
    CHECK(color_is("hsl(0, 250%, 50%)", 255, 0, 0, 255));
    CHECK(color_is("hsl(0, 100%, 900%)", 255, 255, 255, 255));
    // The second and third parts are percentages, the first is not.
    CHECK_EQ(color_len("hsl(0, 100, 50%)"), 0);
    CHECK_EQ(color_len("hsl(0, 100%, 50)"), 0);
    CHECK_EQ(color_len("hsl(10%, 100%, 50%)"), 0);
    CHECK_EQ(color_len("hs(0, 100%, 50%)"), 0);
}

TEST(css_colors_found_in_a_stylesheet) {
    Str css = S("#fab { color: #fab; border: 1px solid rgb(1, 2, 3) }\n"
                "a#abc:hover { background: linear-gradient(#000, hsl(0 0% 100%)) }\n"
                "/* #123 */\n.x { margin: 0 }\n"
                "$brand: #E066B0;\nargb(1,2,3): x; url(a#fff)\n");
    CssColor c[16];
    u32 n = css_colors_find(css, c, ARRAY_LEN(c));
    CHECK_EQ(n, 5);
    // The selector #fab is not a value; the one after the colon is.
    CHECK_EQ(c[0].start, (u32)str_find(css, S(": #fab")) + 2);
    CHECK_EQ(c[0].len, 4);
    CHECK_EQ(c[0].r, 0xff);
    CHECK_EQ(c[1].start, (u32)str_find(css, S("rgb(1")));
    CHECK_EQ(c[1].len, 12);
    CHECK_EQ(c[1].b, 3);
    CHECK_EQ(c[2].start, (u32)str_find(css, S("#000")));
    CHECK_EQ(c[3].start, (u32)str_find(css, S("hsl(")));
    CHECK_EQ(c[3].r, 255);
    CHECK_EQ(c[4].start, (u32)str_find(css, S("#E066B0")));
    // No more than there is room for, and none in a text without any.
    CHECK_EQ(css_colors_find(css, c, 2), 2);
    CHECK_EQ(css_colors_find(css, c, 0), 0);
    CHECK_EQ(css_colors_find(S("no colors: here, r h # rgb hsl("), c, ARRAY_LEN(c)), 0);
    CHECK_EQ(css_colors_find(S(""), c, ARRAY_LEN(c)), 0);
    // Two in a row, and one at the very end of the text.
    n = css_colors_find(S("x: #fff #000"), c, ARRAY_LEN(c));
    CHECK_EQ(n, 2);
    CHECK_EQ(c[1].start, 8);
    CHECK_EQ(c[1].len, 4);
}

// A color read, then written back in its own notation.
static Str rewritten(const char *text, Arena *a) {
    CssColor c;
    if (!css_color_parse(str_from_cstr(text), &c)) return S("(none)");
    char out[64];
    usize n = css_color_write(c, out, sizeof out);
    return str_dup(a, (Str){out, n});
}

TEST(css_color_written_back_in_its_notation) {
    Arena *a = arena_new(0);
    CHECK_STR(rewritten("#FAB", a), S("#ffaabb"));
    CHECK_STR(rewritten("#e066b080", a), S("#e066b080"));
    CHECK_STR(rewritten("rgb(255, 0, 128)", a), S("rgb(255, 0, 128)"));
    CHECK_STR(rewritten("rgb(255 0 128)", a), S("rgb(255 0 128)"));
    CHECK_STR(rewritten("rgba(1,2,3,0.5)", a), S("rgba(1, 2, 3, 0.5)"));
    CHECK_STR(rewritten("rgb(1 2 3 / 25%)", a), S("rgb(1 2 3 / 0.25)"));
    CHECK_STR(rewritten("rgba(1, 2, 3, 1)", a), S("rgb(1, 2, 3)"));
    CHECK_STR(rewritten("hsl(210, 50%, 40%)", a), S("hsl(210, 50%, 40%)"));
    CHECK_STR(rewritten("hsl(120deg 100% 25%)", a), S("hsl(120 100% 25.1%)"));
    CHECK_STR(rewritten("hsla(0, 100%, 50%, 0.5)", a), S("hsla(0, 100%, 50%, 0.5)"));
    CHECK_STR(rewritten("hsl(0, 0%, 100%)", a), S("hsl(0, 0%, 100%)"));
    CHECK_STR(rewritten("rgb(10 20 31)", a), S("rgb(10 20 31)"));
    CHECK_STR(rewritten("hsl(10 20.5% 30.5%)", a), S("hsl(9.4 20.5% 30.6%)"));
    // Cut to the room there is, and always ended.
    CssColor c;
    css_color_parse(S("rgb(255, 255, 255)"), &c);
    char small[8];
    CHECK_EQ(css_color_write(c, small, sizeof small), 7);
    CHECK_STR(str_from_cstr(small), S("rgb(255"));
    CHECK_EQ(css_color_write(c, small, 0), 0);
    arena_free(a);
}

TEST(css_color_hue_saturation_and_value) {
    CssColor c;
    css_color_parse(S("#ff0000"), &c);
    f32 h, s, v;
    css_color_to_hsv(c, &h, &s, &v);
    CHECK(h == 0 && s == 1 && v == 1);
    css_color_parse(S("rgb(51 102 153)"), &c);
    css_color_to_hsv(c, &h, &s, &v);
    CHECK(fabsf(h - 210) < 0.01f && fabsf(s - 0.6667f) < 0.001f && fabsf(v - 0.6f) < 0.001f);
    css_color_parse(S("#00ff00"), &c);
    css_color_to_hsv(c, &h, &s, &v);
    CHECK(fabsf(h - 120) < 0.01f);
    css_color_parse(S("#0000ff"), &c);
    css_color_to_hsv(c, &h, &s, &v);
    CHECK(fabsf(h - 240) < 0.01f);
    css_color_parse(S("#ff00ff"), &c);
    css_color_to_hsv(c, &h, &s, &v);
    CHECK(fabsf(h - 300) < 0.01f);
    // Back from a hue, keeping the opacity and the notation; what is out of range is clamped.
    css_color_parse(S("rgba(0, 0, 0, 0.5)"), &c);
    CssColor d = css_color_from_hsv(c, 210, 2.0f / 3, 0.6f);
    CHECK(d.r == 51 && d.g == 102 && d.b == 153 && d.a == 128 && d.form == CSS_COLOR_RGB);
    d = css_color_from_hsv(c, -240, 1, 1);
    CHECK(d.r == 0 && d.g == 255 && d.b == 0);
    d = css_color_from_hsv(c, 60, 5, -1);
    CHECK(d.r == 0 && d.g == 0 && d.b == 0);
    d = css_color_from_hsv(c, NAN, NAN, NAN);
    CHECK(d.r == 0 && d.g == 0 && d.b == 0);
    d = css_color_from_hsv(c, 30 + 720, NAN, 1);
    CHECK(d.r == 255 && d.g == 255 && d.b == 255);
    d = css_color_from_hsv(c, 30 + 720, 1, 2);
    CHECK(d.r == 255 && d.g == 128 && d.b == 0);
    d = css_color_from_hsv(c, -330, 2, 1);
    CHECK(d.r == 255 && d.g == 128 && d.b == 0);
    d = css_color_from_hsv(c, INFINITY, 1, 1);
    CHECK(d.r == 255 && d.g == 0 && d.b == 0);
    css_color_parse(S("#808080"), &c);
    css_color_to_hsv(c, &h, &s, &v);
    CHECK(h == 0 && s == 0);
    css_color_parse(S("#000"), &c);
    css_color_to_hsv(c, &h, &s, &v);
    CHECK(h == 0 && s == 0 && v == 0);
}

TEST(css_color_found_around_a_place) {
    Str text = S("const a = '#fab', b = \"rgb(1, 2, 3)\"; // #12 #abcdefg\n");
    CssColor c;
    usize hex = str_find(text, S("#fab"));
    CHECK(css_color_at(text, hex, &c) && c.start == hex && c.len == 4);
    CHECK(css_color_at(text, hex + 2, &c) && c.start == hex);
    CHECK(css_color_at(text, hex + 4, &c) && c.start == hex); // just after it
    CHECK(!css_color_at(text, hex + 5, &c));
    usize fn = str_find(text, S("rgb("));
    CHECK(css_color_at(text, fn + 8, &c) && c.start == fn && c.len == 12 &&
          c.form == CSS_COLOR_RGB && c.commas);
    CHECK(!css_color_at(text, str_find(text, S("#12")) + 1, &c));
    CHECK(!css_color_at(text, str_find(text, S("#abcdefg")) + 2, &c));
    CHECK(!css_color_at(text, text.len + 1, &c));
    CHECK(!css_color_at(S(""), 0, &c));
    // Two side by side: the one the place is in, else the later.
    Str two = S("#000 #fff");
    CHECK(css_color_at(two, 5, &c) && c.start == 5);
    CHECK(css_color_at(two, 4, &c) && c.start == 0);
    CHECK(css_color_at(two, 2, &c) && c.start == 0);
    CHECK(css_color_at(two, two.len, &c) && c.start == 5);
    // Far into a text; in capitals; never inside a word.
    Str far = S("/* a comment long enough to put the color past its first sixty-four bytes */ "
                "color: RGB(1, 2, 3); background: HSL(0, 100%, 50%); x#fff");
    usize upper = str_find(far, S("RGB"));
    CHECK(css_color_at(far, upper + 3, &c) && c.start == upper && c.r == 1);
    usize hsl = str_find(far, S("HSL"));
    CHECK(css_color_at(far, hsl, &c) && c.start == hsl && c.r == 255);
    CHECK(!css_color_at(far, far.len, &c));
    CHECK(css_color_at(S("#fff"), 4, &c));
    CHECK(css_color_at(S("a: hsl(0, 0%, 0%)"), 5, &c) && c.start == 3);
    CHECK(!css_color_at(S("x#fff"), 3, &c));
}

// The color at the start of a text held in memory of exactly its size: reading a byte past
// its end is caught by the sanitizer.
static usize color_exact(const char *text, CssColor *c) {
    usize n = strlen(text);
    char *copy = malloc(n ? n : 1);
    memcpy(copy, text, n);
    *c = (CssColor){.start = 99};
    usize len = css_color_parse((Str){copy, n}, c);
    free(copy);
    return len;
}

static u32 colors_exact(const char *text, CssColor *out, u32 cap) {
    usize n = strlen(text);
    char *copy = malloc(n ? n : 1);
    memcpy(copy, text, n);
    u32 found = css_colors_find((Str){copy, n}, out, cap);
    free(copy);
    return found;
}

TEST(css_color_reads_nothing_past_the_end_of_the_text) {
    CssColor c;
    static const char *const whole[] = {"#abc",         "#aabbcc",        "rgb(1,2,3)",
                                        "hsl(1,2%,3%)", "rgba(1,2,3,.5)", "rgb(1 2 3/50%)"};
    for (usize i = 0; i < ARRAY_LEN(whole); i++)
        CHECK_EQ(color_exact(whole[i], &c), strlen(whole[i]));
    // A parse that starts at the beginning says so.
    color_exact("#abc", &c);
    CHECK_EQ(c.start, 0);
    color_exact("rgb(1,2,3)", &c);
    CHECK_EQ(c.start, 0);
    // Cut anywhere, nothing is read past the cut, and nothing is a color.
    static const char *const cut[] = {
        "#",        "#a",       "rgb",    "rgb(",      "rgb(1",      "rgb(1,",     "rgb(1, ",
        "rgb(1,2,", "rgb(-",    "rgb(1.", "rgb(1,2,3", "rgb(1,2,3,", "rgb(1,2,3 ", "rgba(1,2,3,0.5",
        "hsl(",     "hsl(1deg", "rg",     "h",         "hs",         "RGBA"};
    for (usize i = 0; i < ARRAY_LEN(cut); i++) CHECK_EQ(color_exact(cut[i], &c), 0);
    CssColor found[4];
    CHECK_EQ(colors_exact("x: #fff", found, 4), 1);
    CHECK_EQ(colors_exact("x: #f", found, 4), 0);
    CHECK_EQ(colors_exact("rgb(1,2,3)", found, 4), 1);
    CHECK_EQ(found[0].start, 0);
    CHECK_EQ(colors_exact("r", found, 4), 0);
}

TEST(css_color_is_never_part_of_a_word) {
    CssColor c, found[4];
    // A color that goes on as a word, with each letter at the ends of the ranges.
    static const char *const words[] = {"#abcz", "#abcZ",    "#abcg",   "#abc_",
                                        "#abc-", "#aabbccz", "#aabbccx"};
    for (usize i = 0; i < ARRAY_LEN(words); i++) CHECK_EQ(color_exact(words[i], &c), 0);
    CHECK_EQ(color_exact("#abc.", &c), 4);
    // A color right after a word is part of the word.
    static const char *const after[] = {"x:0#fff",       "x:9#fff",        "x:a#fff", "x:z#fff",
                                        "x:A#fff",       "x:Z#fff",        "x:_#fff", "x:-#fff",
                                        "xrgb(1, 2, 3)", "Hhsl(0, 0%, 0%)"};
    for (usize i = 0; i < ARRAY_LEN(after); i++) CHECK_EQ(colors_exact(after[i], found, 4), 0);
    CHECK_EQ(colors_exact("x:/#fff", found, 4), 1);
    // Names in capitals, and two functions with nothing between them.
    CHECK_EQ(colors_exact("RGB(1, 2, 3)", found, 4), 1);
    CHECK_EQ(colors_exact("HSL(0, 0%, 0%)", found, 4), 1);
    CHECK_EQ(colors_exact("rgb(1,2,3)rgb(4,5,6)", found, 4), 2);
    CHECK_EQ(found[1].start, 10);
    CHECK_EQ(found[1].r, 4);
    // A name is matched from its first letter.
    CHECK_EQ(color_exact("xgb(1, 2, 3)", &c), 0);
    CHECK_EQ(color_exact("rxb(1, 2, 3)", &c), 0);
    CHECK_EQ(color_exact("hxl(0, 0%, 0%)", &c), 0);
    CHECK_EQ(color_exact("RGBA(1, 2, 3, 0.5)", &c), 18);
    CHECK_EQ(c.a, 128);
}

TEST(css_color_numbers_and_their_limits) {
    CssColor c;
    // Signs, digits at both ends of the range, and twelve characters at most for a number.
    CHECK(color_is("rgb(+255, 0, 0)", 255, 0, 0, 255));
    CHECK(color_is("rgb(90, 9, 0)", 90, 9, 0, 255));
    CHECK(color_is("rgb(000000000255, 0, 0)", 255, 0, 0, 255));
    CHECK_EQ(color_exact("rgb(0000000000255, 0, 0)", &c), 0);
    CHECK(color_is("rgb(0000000002.5, 0, 0)", 3, 0, 0, 255));
    CHECK_EQ(color_exact("rgb(00000000002.5, 0, 0)", &c), 0);
    CHECK(color_is("rgb(1.0000000009, 0, 0)", 1, 0, 0, 255));
    CHECK_EQ(color_exact("rgb(1.00000000009, 0, 0)", &c), 0);
    // Parts that are not apart are not three parts.
    CHECK_EQ(color_exact("rgb(1-2-3)", &c), 0);
    CHECK_EQ(color_exact("rgb(1+2+3)", &c), 0);
    // Percentages and opacities that do not fall on a whole step.
    CHECK(color_is("rgb(75%, 0, 0)", 191, 0, 0, 255));
    CHECK(color_is("rgb(0 0 0 / 75%)", 0, 0, 0, 191));
    CHECK(color_is("rgba(0, 0, 0, 0.75)", 0, 0, 0, 191));
    CHECK(color_is("rgba(0, 0, 0, 0.90)", 0, 0, 0, 230));
    CHECK(color_is("rgba(0, 0, 0, 0.09)", 0, 0, 0, 23));
    CHECK(color_is("rgba(0,0,0,0.5 )", 0, 0, 0, 128));
}

TEST(css_color_hsl_of_every_part_of_the_circle) {
    // Values from the standard conversion (Python's colorsys), each rounded to the nearest.
    CHECK(color_is("hsl(30, 60%, 70%)", 224, 179, 133, 255));
    CHECK(color_is("hsl(330, 40%, 30%)", 107, 46, 77, 255));
    CHECK(color_is("hsl(90, 80%, 20%)", 51, 92, 10, 255));
    CHECK(color_is("hsl(270, 25%, 85%)", 217, 207, 226, 255));
    CHECK(color_is("hsl(200, 70%, 55%)", 60, 167, 221, 255));
    CHECK(color_is("hsl(150, 30%, 60%)", 122, 184, 153, 255));
    CHECK(color_is("hsl(-330, 100%, 50%)", 255, 128, 0, 255));
    CHECK(color_is("hsl(0, 0%, 75%)", 191, 191, 191, 255));
    // Hues near a sixth of the circle, on either side, and one far below 0 with grey in it.
    CHECK(color_is("hsl(55, 60%, 50%)", 204, 191, 51, 255));
    CHECK(color_is("hsl(66, 60%, 50%)", 189, 204, 51, 255));
    CHECK(color_is("hsl(-330, 50%, 50%)", 191, 128, 64, 255));
}
