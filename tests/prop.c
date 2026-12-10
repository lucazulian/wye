// The property runner: generation from a seeded Rng, recording of the choice sequence, and
// shrinking of a failing sequence. See prop.h for how properties are written.
#include "prop.h"

#include "base/rng.h"
#include "base/utf8.h"
#include "platform/os.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

// A case that draws more than this gets zeros from then on, which ends every list, so a
// generator that never stops still terminates.
#define PROP_MAX_DRAWS (1u << 18)
#define PROP_MAX_LABELS 32
#define PROP_DEFAULT_SHRINK 5000

typedef enum CaseStatus { CASE_PASS, CASE_FAIL, CASE_DISCARD } CaseStatus;

typedef struct PropLabel {
    const char *name;
    u32 count;
    bool this_case;
} PropLabel;

struct Prop {
    PropChoices choices; // what this case drew, in order
    usize pos;
    bool replaying; // draws come from source instead of the Rng
    const u64 *source;
    usize source_len;
    Rng rng;
    Arena *arena;
    u32 case_index;
    u32 size; // 0..100: how large generated values may grow
    bool failed, discarded;
    ByteBuf notes;
    ByteBuf failure; // the first failed check of this case
    PropLabel labels[PROP_MAX_LABELS];
    u32 label_count;
};

static u64 uniform(Prop *p, u64 max) {
    u64 r = rng_next(&p->rng);
    return max == UINT64_MAX ? r : r % (max + 1);
}

// Uniform values rarely hit the edges, where bugs are; this mixes in 0, 1, max, max - 1 and
// small numbers of every bit width.
static u64 biased(Prop *p, u64 max) {
    u32 r = rng_below(&p->rng, 100);
    if (r < 4) return 0;
    if (r < 7) return MIN(1, max);
    if (r < 10) return max;
    if (r < 12) return max ? max - 1 : 0;
    if (r < 55) {
        u32 bits = 1 + rng_below(&p->rng, 64);
        u64 v = bits == 64 ? rng_next(&p->rng) : rng_next(&p->rng) & ((1ull << bits) - 1);
        return max == UINT64_MAX ? v : v % (max + 1);
    }
    return uniform(p, max);
}

// The one place a choice is made. `generated` is the value used when not replaying; it must
// not exceed max.
static u64 choose(Prop *p, u64 max, u64 generated) {
    if (p->pos >= PROP_MAX_DRAWS) return 0;
    u64 v;
    if (p->replaying) {
        v = p->pos < p->source_len ? p->source[p->pos] : 0;
        // A shrink that removed choices shifts the rest; folding keeps every value in range.
        if (max != UINT64_MAX && v > max) v %= max + 1;
    } else {
        v = generated;
    }
    p->pos++;
    array_push(&p->choices, v);
    return v;
}

u64 prop_u64(Prop *p, u64 max) {
    return choose(p, max, biased(p, max));
}

u32 prop_u32(Prop *p, u32 max) {
    return (u32)prop_u64(p, max);
}

u32 prop_range_u32(Prop *p, u32 lo, u32 hi) {
    if (hi <= lo) return lo;
    return lo + prop_u32(p, hi - lo);
}

i64 prop_i64(Prop *p, i64 lo, i64 hi) {
    if (hi <= lo) return lo;
    u64 span = (u64)hi - (u64)lo;
    if (lo > 0) return lo + (i64)prop_u64(p, span);
    if (hi < 0) return hi - (i64)prop_u64(p, span);
    // Zero is in range: 0, 1, -1, 2, -2... while both sides last, then the longer side. The
    // smaller side has at most 2^63 - 1 values, so 2 * m does not overflow.
    u64 pos = (u64)hi, neg = (u64)0 - (u64)lo, m = MIN(pos, neg);
    u64 c = prop_u64(p, span);
    if (c <= 2 * m) {
        if (c == 0) return 0;
        return c % 2 ? (i64)((c + 1) / 2) : -(i64)(c / 2);
    }
    u64 mag = m + (c - 2 * m);
    return pos > neg ? (i64)mag : (i64)((u64)0 - mag);
}

bool prop_bool(Prop *p) {
    return choose(p, 1, rng_below(&p->rng, 2)) == 1;
}

bool prop_chance(Prop *p, u32 percent) {
    return choose(p, 1, rng_below(&p->rng, 100) < percent) == 1;
}

u32 prop_pick(Prop *p, u32 n) {
    if (n <= 1) return 0;
    return (u32)choose(p, n - 1, rng_below(&p->rng, n));
}

u32 prop_weighted(Prop *p, const u32 *weights, u32 n) {
    if (n <= 1) return 0;
    u64 total = 0;
    for (u32 i = 0; i < n; i++) total += weights[i];
    u32 pick = 0;
    if (total) {
        u64 r = rng_next(&p->rng) % total;
        while (pick + 1 < n && r >= weights[pick]) r -= weights[pick++];
    }
    return (u32)choose(p, n - 1, pick);
}

f64 prop_f64(Prop *p) {
    static const f64 k_special[] = {0.5,    -1.0, 0.1,     1e300, -1e300, 1e-300,
                                    5e-324, 1e21, 123.456, 1e15,  -0.25,  9007199254740993.0};
    switch (prop_weighted(p, (const u32[]){10, 30, 20, 10, 10}, 5)) {
    case 0:
        return 0.0;
    case 1:
        return (f64)prop_i64(p, -100000, 100000);
    case 2:
        return (f64)prop_i64(p, -100000, 100000) / (f64)(1u << prop_u32(p, 20));
    case 3:
        return k_special[prop_pick(p, ARRAY_LEN(k_special))];
    default: {
        u64 bits = prop_u64(p, UINT64_MAX);
        f64 d;
        memcpy(&d, &bits, sizeof d);
        return d == d && d - d == 0 ? d : 0.0; // NaN and infinities are not numbers JSON has
    }
    }
}

bool prop_more(Prop *p, u32 *count, u32 average, u32 max) {
    if (*count >= max) return false;
    u32 avg = MAX(1u, average * MAX(p->size, 5u) / 100);
    bool more = choose(p, 1, rng_below(&p->rng, avg + 1) < avg) == 1;
    if (more) (*count)++;
    return more;
}

static Str finish(Prop *p, ByteBuf *b) {
    Str s = str_dup(p->arena, (Str){(const char *)b->items, b->len});
    array_free(b);
    return s;
}

Str prop_bytes(Prop *p, u32 max_len) {
    ByteBuf b = {0};
    u32 n = 0;
    while (prop_more(p, &n, MAX(1u, max_len / 3), max_len)) {
        u8 generated = rng_below(&p->rng, 2) ? (u8)(0x20 + rng_below(&p->rng, 95))
                                             : (u8)rng_below(&p->rng, 256);
        array_push(&b, (u8)choose(p, 255, generated));
    }
    return finish(p, &b);
}

Str prop_from(Prop *p, Str alphabet, u32 max_len) {
    ByteBuf b = {0};
    u32 n = 0;
    if (alphabet.len == 0) return (Str){0};
    while (prop_more(p, &n, MAX(1u, max_len / 3), max_len))
        array_push(&b, (u8)alphabet.ptr[prop_pick(p, (u32)alphabet.len)]);
    return finish(p, &b);
}

Str prop_ascii(Prop *p, u32 max_len) {
    return prop_from(
        p,
        S("abcxyzABCXYZ0123456789 \n\t"
          "defghijklmnopqrstuvwDEFGHIJKLMNOPQRSTUVW!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~"),
        max_len);
}

u32 prop_codepoint(Prop *p) {
    switch (prop_weighted(p, (const u32[]){50, 10, 15, 15, 10}, 5)) {
    case 0:
        return 0x20 + (prop_u32(p, 94) + ('a' - 0x20)) % 95; // printable ASCII, 'a' first
    case 1:
        return '\n';
    case 2:
        return 0x80 + prop_u32(p, 0x7FF - 0x80);
    case 3: {
        u32 cp = 0x800 + prop_u32(p, 0xFFFF - 0x800 - 0x800);
        return cp >= 0xD800 ? cp + 0x800 : cp; // over the surrogates
    }
    default:
        return 0x10000 + prop_u32(p, 0x10FFFF - 0x10000);
    }
}

Str prop_utf8(Prop *p, u32 max_len) {
    ByteBuf b = {0};
    u32 n = 0;
    while (prop_more(p, &n, MAX(1u, max_len / 4), max_len)) {
        u8 enc[4];
        u32 len = utf8_encode(prop_codepoint(p), enc);
        if (b.len + len > max_len) break;
        array_append(&b, enc, len);
    }
    return finish(p, &b);
}

Str prop_lines(Prop *p, u32 max_lines, u32 max_line) {
    static const char *const k_lines[] = {"",   "a",         "b",        "c",     "{", "}",
                                          "x;", "return 0;", "  if (y)", "\t\tz", "é", "a b"};
    ByteBuf b = {0};
    u32 n = 0;
    while (prop_more(p, &n, MAX(1u, max_lines / 2), max_lines)) {
        Str line = prop_chance(p, 85) ? prop_one_of(p, k_lines, ARRAY_LEN(k_lines))
                                      : prop_ascii(p, max_line);
        for (usize i = 0; i < line.len; i++)
            if (line.ptr[i] != '\n') array_push(&b, (u8)line.ptr[i]);
        array_push(&b, '\n');
    }
    if (b.len && prop_chance(p, 30)) b.len--; // no final newline
    return finish(p, &b);
}

Str prop_one_of(Prop *p, const char *const *options, u32 n) {
    return n ? str_from_cstr(options[prop_pick(p, n)]) : (Str){0};
}

Arena *prop_arena(Prop *p) {
    return p->arena;
}

u32 prop_case(const Prop *p) {
    return p->case_index;
}

bool prop_assume(Prop *p, bool cond) {
    if (!cond) p->discarded = true;
    return cond;
}

static void buf_vprintf(ByteBuf *b, const char *fmt, va_list ap) {
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    if (n > 0) {
        array_reserve(b, b->len + (usize)n + 1);
        vsnprintf((char *)b->items + b->len, (usize)n + 1, fmt, ap2);
        b->len += (usize)n;
    }
    va_end(ap2);
}

void prop_note(Prop *p, const char *fmt, ...) {
    if (p->notes.len > 64 * 1024) return; // a note per step of a long case is enough
    array_append(&p->notes, "      ", 6);
    va_list ap;
    va_start(ap, fmt);
    buf_vprintf(&p->notes, fmt, ap);
    va_end(ap);
    array_push(&p->notes, '\n');
}

void prop_label(Prop *p, const char *label) {
    for (u32 i = 0; i < p->label_count; i++) {
        if (p->labels[i].name == label || strcmp(p->labels[i].name, label) == 0) {
            p->labels[i].this_case = true;
            return;
        }
    }
    if (p->label_count < PROP_MAX_LABELS) p->labels[p->label_count++] = (PropLabel){label, 0, true};
}

bool prop_failed(const Prop *p) {
    return p->failed;
}

void prop_fail(Prop *p, const char *file, int line, const char *fmt, ...) {
    if (!p->failed) {
        const char *base = strrchr(file, '/');
        char head[256];
        int n = snprintf(head, sizeof head, "%s:%d: ", base ? base + 1 : file, line);
        array_append(&p->failure, head, (usize)MIN(n, (int)sizeof head - 1));
        va_list ap;
        va_start(ap, fmt);
        buf_vprintf(&p->failure, fmt, ap);
        va_end(ap);
    }
    p->failed = true;
}

static CaseStatus run_case(Prop *p, PropFn fn, bool replaying, const u64 *source,
                           usize source_len) {
    array_clear(&p->choices);
    array_clear(&p->notes);
    array_clear(&p->failure);
    p->pos = 0;
    p->replaying = replaying;
    p->source = source;
    p->source_len = source_len;
    p->failed = p->discarded = false;
    for (u32 i = 0; i < p->label_count; i++) p->labels[i].this_case = false;
    arena_clear(p->arena);
    fn(p);
    // Zeros at the end are what replay draws anyway; dropping them keeps sequences canonical.
    while (p->choices.len && array_last(&p->choices) == 0) p->choices.len--;
    if (p->failed) return CASE_FAIL;
    return p->discarded ? CASE_DISCARD : CASE_PASS;
}

static Prop *prop_new(void) {
    Prop *p = calloc(1, sizeof *p);
    ASSERT(p);
    p->arena = arena_new(0);
    p->size = 100;
    return p;
}

static void prop_free(Prop *p) {
    array_free(&p->choices);
    array_free(&p->notes);
    array_free(&p->failure);
    arena_free(p->arena);
    free(p);
}

// Shortlex: shorter is simpler; at equal length, the first smaller choice decides.
static bool simpler(const PropChoices *a, const PropChoices *b) {
    if (a->len != b->len) return a->len < b->len;
    for (usize i = 0; i < a->len; i++)
        if (a->items[i] != b->items[i]) return a->items[i] < b->items[i];
    return false;
}

typedef struct Shrinker {
    Prop *p;
    PropFn fn;
    PropChoices best;
    u32 runs, limit, steps;
} Shrinker;

// Replays a candidate; keeps it when it still fails and is simpler than the best so far.
static bool try_candidate(Shrinker *s, const PropChoices *candidate) {
    if (s->runs >= s->limit) return false;
    s->runs++;
    if (run_case(s->p, s->fn, true, candidate->items, candidate->len) != CASE_FAIL) return false;
    if (!simpler(&s->p->choices, &s->best)) return false;
    array_clear(&s->best);
    array_append(&s->best, s->p->choices.items, s->p->choices.len);
    s->steps++;
    return true;
}

static bool shrink_delete(Shrinker *s, PropChoices *c, usize k) {
    bool any = false;
    for (usize i = 0; i + k <= s->best.len && s->runs < s->limit;) {
        array_clear(c);
        array_append(c, s->best.items, i);
        array_append(c, s->best.items + i + k, s->best.len - i - k);
        if (try_candidate(s, c))
            any = true; // the same i now holds what came after
        else
            i++;
    }
    return any;
}

static bool shrink_zero(Shrinker *s, PropChoices *c, usize k) {
    bool any = false;
    for (usize i = 0; i + k <= s->best.len && s->runs < s->limit; i++) {
        bool nonzero = false;
        for (usize j = i; j < i + k; j++) nonzero |= s->best.items[j] != 0;
        if (!nonzero) continue;
        array_clear(c);
        array_append(c, s->best.items, s->best.len);
        memset(c->items + i, 0, k * sizeof *c->items);
        any |= try_candidate(s, c);
    }
    return any;
}

// Lowers each choice on its own, by bisection toward 0.
static bool shrink_values(Shrinker *s, PropChoices *c) {
    bool any = false;
    for (usize i = 0; i < s->best.len && s->runs < s->limit; i++) {
        u64 hi = s->best.items[i], lo = 0;
        if (hi == 0) continue;
        array_clear(c);
        array_append(c, s->best.items, s->best.len);
        c->items[i] = 0;
        if (try_candidate(s, c)) {
            any = true;
            continue;
        }
        while (lo + 1 < hi && s->runs < s->limit && i < s->best.len) {
            u64 mid = lo + (hi - lo) / 2;
            array_clear(c);
            array_append(c, s->best.items, s->best.len);
            c->items[i] = mid;
            if (try_candidate(s, c)) {
                any = true;
                hi = i < s->best.len ? s->best.items[i] : 0;
            } else {
                lo = mid;
            }
        }
    }
    return any;
}

// Puts a smaller choice before a larger one, which turns [5, 1] into [1, 5] where order does not
// matter to the failure.
static bool shrink_swap(Shrinker *s, PropChoices *c) {
    bool any = false;
    for (usize i = 0; i + 1 < s->best.len && s->runs < s->limit; i++) {
        if (s->best.items[i] <= s->best.items[i + 1]) continue;
        array_clear(c);
        array_append(c, s->best.items, s->best.len);
        u64 t = c->items[i];
        c->items[i] = c->items[i + 1];
        c->items[i + 1] = t;
        any |= try_candidate(s, c);
    }
    return any;
}

// Moves value from one choice to a later one: lowering a length or count and raising the
// element after it can keep the failure while making the first choice simpler.
static bool shrink_redistribute(Shrinker *s, PropChoices *c) {
    bool any = false;
    for (usize i = 0; i + 1 < s->best.len && s->runs < s->limit; i++) {
        if (s->best.items[i] == 0) continue;
        for (usize j = i + 1; j < MIN(i + 4, s->best.len) && s->runs < s->limit; j++) {
            array_clear(c);
            array_append(c, s->best.items, s->best.len);
            c->items[i]--;
            c->items[j]++;
            if (c->items[j] == 0) continue; // wrapped
            if (try_candidate(s, c)) {
                any = true;
                break;
            }
        }
    }
    return any;
}

static void shrink(Shrinker *s) {
    PropChoices c = {0};
    static const usize k_blocks[] = {8, 4, 2, 1};
    bool progress = true;
    while (progress && s->runs < s->limit) {
        progress = false;
        for (usize b = 0; b < ARRAY_LEN(k_blocks); b++)
            progress |= shrink_delete(s, &c, k_blocks[b]);
        for (usize b = 0; b < ARRAY_LEN(k_blocks); b++) progress |= shrink_zero(s, &c, k_blocks[b]);
        progress |= shrink_values(s, &c);
        progress |= shrink_swap(s, &c);
        if (!progress) progress |= shrink_redistribute(s, &c);
    }
    array_free(&c);
}

static bool env_u64(const char *name, u64 *out) {
    const char *v = getenv(name);
    if (!v || !*v) return false;
    char *end;
    unsigned long long n = strtoull(v, &end, 0);
    if (*end) return false;
    *out = n;
    return true;
}

static bool parse_choices(const char *text, PropChoices *out) {
    const char *s = text;
    while (*s) {
        while (*s == ' ' || *s == ',' || *s == '[' || *s == ']' || *s == '\n') s++;
        if (!*s) break;
        char *end;
        unsigned long long n = strtoull(s, &end, 10);
        if (end == s) return false;
        array_push(out, (u64)n);
        s = end;
    }
    return true;
}

static void copy_report(PropResult *r, Prop *p) {
    r->message = str_dup(r->arena, (Str){(const char *)p->failure.items, p->failure.len});
}

PropResult prop_check(const PropConfig *config, PropFn fn) {
    PropResult r = {0};
    r.arena = arena_new(0);
    bool env = !config->ignore_env;
    u32 cases = config->cases ? config->cases : 100;
    u64 scale;
    if (env && env_u64("WYE_PROP_SCALE", &scale) && scale > 0)
        cases = (u32)MIN((u64)cases * scale, (u64)UINT32_MAX / 2);
    u32 max_discards = config->max_discards ? config->max_discards : cases * 10;
    u64 limit = config->shrink_limit ? config->shrink_limit : PROP_DEFAULT_SHRINK;
    u64 env_limit;
    if (env && env_u64("WYE_PROP_SHRINK", &env_limit)) limit = env_limit;

    u64 seed = str_hash(str_from_cstr(config->name ? config->name : "prop"));
    const char *seed_env = env ? getenv("WYE_PROP_SEED") : NULL;
    if (config->has_seed) {
        seed = config->seed;
    } else if (seed_env && strcmp(seed_env, "random") == 0) {
        seed = hash_u64(os_now_ns() ^ (u64)(uintptr_t)&r);
        if (!config->quiet)
            fprintf(stderr, "    %s: WYE_PROP_SEED=%" PRIu64 "\n", config->name, seed);
    } else if (seed_env) {
        env_u64("WYE_PROP_SEED", &seed);
    }
    r.seed = seed;

    Prop *p = prop_new();
    const char *replay = env ? getenv("WYE_PROP_REPLAY") : NULL;
    if (replay && *replay) {
        PropChoices given = {0};
        if (!parse_choices(replay, &given)) {
            r.failed = true;
            r.message = S("WYE_PROP_REPLAY is not a list of numbers");
        } else {
            CaseStatus st = run_case(p, fn, true, given.items, given.len);
            r.failed = st == CASE_FAIL;
            r.cases = 1;
            array_append(&r.choices, p->choices.items, p->choices.len);
            copy_report(&r, p);
            if (r.failed && !config->quiet && p->notes.len)
                fprintf(stderr, "    counterexample:\n%.*s", (int)p->notes.len,
                        (const char *)p->notes.items);
        }
        array_free(&given);
        prop_free(p);
        return r;
    }

    for (u32 i = 0; r.cases < cases; i++) {
        p->case_index = r.cases;
        // Small values first: the first cases are near size 0, half way through it is 100.
        p->size = (u32)MIN(100u, (u64)r.cases * 200 / MAX(cases, 1u));
        p->rng = rng_seed(hash_u64(seed + i));
        CaseStatus st = run_case(p, fn, false, NULL, 0);
        if (st == CASE_DISCARD) {
            if (++r.discards > max_discards) {
                r.gave_up = true;
                break;
            }
            continue;
        }
        for (u32 l = 0; l < p->label_count; l++) p->labels[l].count += p->labels[l].this_case;
        if (st == CASE_PASS) {
            r.cases++;
            continue;
        }
        r.failed = true;
        r.failing_case = r.cases;
        Shrinker s = {.p = p, .fn = fn, .limit = (u32)MIN(limit, (u64)UINT32_MAX)};
        array_append(&s.best, p->choices.items, p->choices.len);
        shrink(&s);
        r.shrink_steps = s.steps;
        r.shrink_runs = s.runs;
        // One last run on the result, for its message and notes.
        run_case(p, fn, true, s.best.items, s.best.len);
        array_append(&r.choices, s.best.items, s.best.len);
        copy_report(&r, p);
        if (!config->quiet && p->notes.len)
            fprintf(stderr, "    counterexample:\n%.*s", (int)p->notes.len,
                    (const char *)p->notes.items);
        array_free(&s.best);
        break;
    }

    if (env && !config->quiet && getenv("WYE_PROP_VERBOSE")) {
        fprintf(stderr, "    %s: seed %" PRIu64 ", %u cases, %u discarded", config->name, seed,
                r.cases, r.discards);
        if (r.failed)
            fprintf(stderr, ", shrunk %u times in %u runs", r.shrink_steps, r.shrink_runs);
        fputc('\n', stderr);
        for (u32 l = 0; l < p->label_count; l++)
            fprintf(stderr, "      %5.1f%% %s\n",
                    r.cases ? 100.0 * p->labels[l].count / (r.cases + r.failed) : 0.0,
                    p->labels[l].name);
    }
    prop_free(p);
    return r;
}

bool prop_replay(PropFn fn, const u64 *choices, usize count, bool print) {
    Prop *p = prop_new();
    CaseStatus st = run_case(p, fn, true, choices, count);
    if (print && st == CASE_FAIL)
        fprintf(stderr, "%.*s%.*s\n", (int)p->notes.len, (const char *)p->notes.items,
                (int)p->failure.len, (const char *)p->failure.items);
    prop_free(p);
    return st != CASE_FAIL;
}

void prop_result_free(PropResult *result) {
    array_free(&result->choices);
    arena_free(result->arena);
    *result = (PropResult){0};
}

void prop_run(const char *name, const char *file, int line, u32 cases, PropFn fn) {
    PropResult r = prop_check(&(PropConfig){.name = name, .cases = cases}, fn);
    if (r.gave_up) {
        test_fail(file, line, "property %s gave up: %u cases discarded for %u run", name,
                  r.discards, r.cases);
    } else if (r.failed) {
        test_fail(file, line,
                  "property %s failed on case %u (seed %" PRIu64 "), shrunk %u times: %.*s", name,
                  r.failing_case, r.seed, r.shrink_steps, STR_ARG(r.message));
        if (r.choices.len <= 4096) {
            fprintf(stderr, "    replay: WYE_PROP_REPLAY=\"");
            for (usize i = 0; i < r.choices.len; i++)
                fprintf(stderr, "%s%" PRIu64, i ? " " : "", r.choices.items[i]);
            fprintf(stderr, "\" wye_tests %s\n", name);
        }
        fprintf(stderr, "    rerun:  WYE_PROP_SEED=%" PRIu64 " wye_tests %s\n", r.seed, name);
    }
    prop_result_free(&r);
}
