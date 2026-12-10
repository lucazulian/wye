// The property framework itself: generators stay in their ranges, failures shrink to the
// smallest counterexample, runs are reproducible.
#include "prop.h"

#include "base/utf8.h"

#include <string.h>

static PropResult check_quiet(PropFn fn, u32 cases) {
    return prop_check(&(PropConfig){.name = "meta",
                                    .cases = cases,
                                    .seed = 42,
                                    .has_seed = true,
                                    .quiet = true,
                                    .ignore_env = true},
                      fn);
}

// The bodies below report what their last run saw through these, since a property has no
// argument but the Prop.
static u64 g_seen_u64;
static i64 g_seen_i64;
static u32 g_seen_list[64];
static u32 g_seen_len;
static char g_seen_text[256];

static void fails_at_1000(Prop *p) {
    g_seen_u64 = prop_u64(p, 1000000000);
    PROP_CHECK(g_seen_u64 < 1000);
}

TEST(prop_shrinks_an_integer_to_the_boundary) {
    PropResult r = check_quiet(fails_at_1000, 200);
    CHECK(r.failed);
    CHECK(prop_replay(fails_at_1000, r.choices.items, r.choices.len, false) == false);
    CHECK_EQ(g_seen_u64, 1000);
    CHECK(str_find(r.message, S("PROP_CHECK(g_seen_u64 < 1000)")) < r.message.len);
    prop_result_free(&r);
}

static void negative_fails(Prop *p) {
    g_seen_i64 = prop_i64(p, -1000, 1000);
    PROP_CHECK(g_seen_i64 >= -50);
}

TEST(prop_shrinks_a_signed_integer_toward_zero) {
    PropResult r = check_quiet(negative_fails, 300);
    CHECK(r.failed);
    prop_replay(negative_fails, r.choices.items, r.choices.len, false);
    CHECK_EQ(g_seen_i64, -51);
    prop_result_free(&r);
}

static void sum_fails(Prop *p) {
    u32 n = 0, sum = 0;
    g_seen_len = 0;
    while (prop_more(p, &n, 8, 64)) {
        u32 x = prop_u32(p, 1000);
        g_seen_list[g_seen_len++] = x;
        sum += x;
    }
    PROP_CHECK(sum <= 100);
}

TEST(prop_shrinks_a_list_to_one_element) {
    PropResult r = check_quiet(sum_fails, 300);
    CHECK(r.failed);
    prop_replay(sum_fails, r.choices.items, r.choices.len, false);
    CHECK_EQ(g_seen_len, 1);
    CHECK_EQ(g_seen_list[0], 101);
    CHECK_EQ(r.choices.len, 2); // "one more", 101
    CHECK(r.shrink_steps > 0);
    prop_result_free(&r);
}

static void no_z(Prop *p) {
    Str s = prop_ascii(p, 40);
    memcpy(g_seen_text, s.ptr, MIN(s.len, sizeof g_seen_text - 1));
    g_seen_text[MIN(s.len, sizeof g_seen_text - 1)] = 0;
    PROP_CHECK(str_find_char(s, 'z') == STR_NPOS);
}

TEST(prop_shrinks_a_string_to_the_offending_character) {
    PropResult r = check_quiet(no_z, 500);
    CHECK(r.failed);
    prop_replay(no_z, r.choices.items, r.choices.len, false);
    CHECK(strcmp(g_seen_text, "z") == 0);
    prop_result_free(&r);
}

// Order matters to this one: it fails only when a larger value comes before a smaller one.
static void sorted(Prop *p) {
    u32 n = 0, prev = 0;
    bool ok = true;
    g_seen_len = 0;
    while (prop_more(p, &n, 6, 64)) {
        u32 x = prop_u32(p, 100);
        g_seen_list[g_seen_len++] = x;
        if (n > 1 && x < prev) ok = false;
        prev = x;
    }
    PROP_CHECK(ok);
}

TEST(prop_shrinks_an_unsorted_list_to_two_elements) {
    PropResult r = check_quiet(sorted, 300);
    CHECK(r.failed);
    prop_replay(sorted, r.choices.items, r.choices.len, false);
    CHECK_EQ(g_seen_len, 2);
    CHECK_EQ(g_seen_list[0], 1);
    CHECK_EQ(g_seen_list[1], 0);
    prop_result_free(&r);
}

static void always_holds(Prop *p) {
    u32 a = prop_u32(p, 1000), b = prop_u32(p, 1000);
    PROP_CHECK_EQ(a + b, b + a);
}

TEST(prop_runs_every_case_of_a_passing_property) {
    PropResult r = check_quiet(always_holds, 250);
    CHECK(!r.failed && !r.gave_up);
    CHECK_EQ(r.cases, 250);
    CHECK_EQ(r.discards, 0);
    prop_result_free(&r);
}

static void rejects_everything(Prop *p) {
    prop_assume(p, prop_u32(p, 10) > 100);
}

static void rejects_odd(Prop *p) {
    u32 x = prop_u32(p, 1000);
    if (!prop_assume(p, x % 2 == 0)) return;
    PROP_CHECK(x % 2 == 0);
}

TEST(prop_discards_cases_and_gives_up) {
    PropResult r = check_quiet(rejects_everything, 20);
    CHECK(r.gave_up && !r.failed);
    CHECK_EQ(r.cases, 0);
    prop_result_free(&r);
    r = check_quiet(rejects_odd, 100);
    CHECK(!r.gave_up && !r.failed);
    CHECK_EQ(r.cases, 100);
    CHECK(r.discards > 0);
    prop_result_free(&r);
}

TEST(prop_is_reproducible_from_its_seed) {
    PropResult a = check_quiet(sum_fails, 300), b = check_quiet(sum_fails, 300);
    CHECK(a.failed && b.failed);
    CHECK_EQ(a.failing_case, b.failing_case);
    CHECK_EQ(a.choices.len, b.choices.len);
    CHECK(a.choices.len == b.choices.len &&
          memcmp(a.choices.items, b.choices.items, a.choices.len * sizeof(u64)) == 0);
    prop_result_free(&a);
    prop_result_free(&b);
}

TEST(prop_shrinking_can_be_turned_off_by_limit) {
    PropResult r = prop_check(&(PropConfig){.name = "meta",
                                            .cases = 300,
                                            .seed = 7,
                                            .has_seed = true,
                                            .shrink_limit = 1,
                                            .quiet = true,
                                            .ignore_env = true},
                              sum_fails);
    CHECK(r.failed);
    CHECK(r.shrink_runs <= 1);
    prop_result_free(&r);
}

TEST(prop_replay_past_the_end_draws_the_simplest_values) {
    // An empty sequence makes every generator return its simplest value.
    CHECK(prop_replay(sum_fails, NULL, 0, false));
    CHECK_EQ(g_seen_len, 0);
    // Values out of range are folded into it.
    u64 big[] = {5000000000ull};
    prop_replay(fails_at_1000, big, 1, false);
    CHECK(g_seen_u64 <= 1000000000);
}

// The generators, checked with the framework they belong to.
PROP(prop_generators_stay_in_range, 400) {
    u32 lo = prop_u32(p, 1000), hi = prop_range_u32(p, lo, lo + 1000);
    u32 x = prop_range_u32(p, lo, hi);
    PROP_CHECK(x >= lo && x <= hi);
    i64 a = prop_i64(p, -7, 3);
    PROP_CHECK(a >= -7 && a <= 3);
    i64 b = prop_i64(p, INT64_MIN, INT64_MAX);
    (void)b;
    i64 c = prop_i64(p, 10, 20);
    PROP_CHECK(c >= 10 && c <= 20);
    i64 d = prop_i64(p, -20, -10);
    PROP_CHECK(d >= -20 && d <= -10);
    PROP_CHECK(prop_pick(p, 5) < 5);
    PROP_CHECK(prop_weighted(p, (const u32[]){1, 0, 3}, 3) != 1 || prop_failed(p));
    f64 f = prop_f64(p);
    PROP_CHECK(f == f);

    u32 cp = prop_codepoint(p);
    PROP_CHECK(cp <= 0x10FFFF && (cp < 0xD800 || cp > 0xDFFF));
    Str u = prop_utf8(p, 50);
    PROP_CHECK(u.len <= 50 && utf8_valid(u));
    Str s = prop_ascii(p, 30);
    PROP_CHECK(s.len <= 30);
    for (usize i = 0; i < s.len; i++) PROP_CHECK(s.ptr[i] >= 0x09 && s.ptr[i] < 0x7F);
    Str bytes = prop_bytes(p, 17);
    PROP_CHECK(bytes.len <= 17);
    Str lines = prop_lines(p, 10, 8);
    usize newlines = 0;
    for (usize i = 0; i < lines.len; i++) newlines += lines.ptr[i] == '\n';
    PROP_CHECK(newlines <= 10);
    Str from = prop_from(p, S("xy"), 9);
    for (usize i = 0; i < from.len; i++) PROP_CHECK(from.ptr[i] == 'x' || from.ptr[i] == 'y');

    u32 n = 0;
    while (prop_more(p, &n, 50, 12)) {
    }
    PROP_CHECK(n <= 12);
    prop_label(p, n == 0 ? "empty list" : n == 12 ? "full list" : "some elements");
}
