#include "workspace/spell.h"

#include "base/array.h"
#include "base/utf8.h"

#include <stdlib.h>
#include <string.h>

#define MAX_WORD 64    // bytes; longer words are not checked, and not stored
#define MAX_DISTANCE 2 // edits a suggestion may be away
#define MAX_CANDIDATES 64

// Words of programs and of English that word lists often lack.
static const char *const k_common[] = {
    "args",     "argv",      "argc",       "async",    "await",     "bool",       "boolean",
    "buf",      "callback",  "callbacks",  "cli",      "config",    "configs",    "const",
    "ctx",      "dict",      "dir",        "dirs",     "enum",      "enums",      "env",
    "eof",      "errno",     "func",       "funcs",    "github",    "goto",       "hostname",
    "html",     "http",      "https",      "impl",     "init",      "inline",     "int",
    "iter",     "json",      "lambda",     "len",      "lib",       "libs",       "localhost",
    "malloc",   "metadata",  "middleware", "mutex",    "namespace", "nullable",   "param",
    "params",   "parser",    "parsers",    "plugin",   "plugins",   "println",    "printf",
    "ptr",      "regex",     "regexes",    "repo",     "repos",     "runtime",    "sizeof",
    "src",      "stderr",    "stdin",      "stdout",   "str",       "struct",     "structs",
    "subclass", "submodule", "sudo",       "symlink",  "symlinks",  "tmp",        "todo",
    "toml",     "tuple",     "typedef",    "uint",     "unicode",   "unix",       "url",
    "urls",     "utf",       "uuid",       "var",      "vars",      "webhook",    "whitespace",
    "workflow", "workflows", "yaml",       "username", "usernames", "email",      "emails",
    "online",   "offline",   "website",    "websites", "internet",  "login",      "logout",
    "signup",   "dropdown",  "checkbox",   "tooltip",  "frontend",  "backend",    "api",
    "apis",     "timestamp", "timestamps", "boolean",  "lookup",    "builtin",    "builtins",
    "codebase", "filename",  "filenames",  "pathname", "subfolder", "subfolders", "stdlib",
    "linter",   "unescape",  "unicode",    "wildcard", "wildcards", "utf8",       "ascii",
    "hashmap",  "app",       "apps",       "don't",    "doesn't",   "didn't",     "isn't",
    "aren't",   "wasn't",    "weren't",    "won't",    "can't",     "couldn't",   "shouldn't",
    "wouldn't", "hasn't",    "haven't",    "hadn't",   "it's",      "i'm",        "i've",
    "i'll",     "i'd",       "you're",     "you've",   "you'll",    "we're",      "we've",
    "we'll",    "they're",   "they've",    "they'll",  "that's",    "there's",    "here's",
    "let's",    "what's",    "who's",      "mustn't",  "needn't",   "ain't",      "o'clock",
};

typedef Array(Str) Words;

struct SpellDict {
    Arena *arena;
    Words words;  // lower case, in the arena
    u32 *slots;   // open addressing: index + 1 into words, 0 for none
    u32 capacity; // a power of two
};

static bool is_ascii_letter(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool is_apostrophe_at(Str s, usize i, usize *len) {
    if (s.ptr[i] == '\'') {
        *len = 1;
        return true;
    }
    // U+2019, the typographic one.
    if (i + 2 < s.len && (u8)s.ptr[i] == 0xE2 && (u8)s.ptr[i + 1] == 0x80 &&
        (u8)s.ptr[i + 2] == 0x99) {
        *len = 3;
        return true;
    }
    return false;
}

// A letter of a word at i, and its length in bytes; 0 when there is none.
static usize letter_at(Str s, usize i) {
    u8 c = (u8)s.ptr[i];
    // 0x7F and a lone 0x80 are no letters either way. mutate: ignore
    if (c < 0x80) return is_ascii_letter(c) ? 1 : 0;
    u32 cp;
    bool valid;
    u32 n = utf8_decode((const u8 *)s.ptr + i, s.len - i, &cp, &valid);
    if (!valid || !n) return 0;
    // Letters of other scripts; not punctuation, symbols, arrows, boxes or emoji.
    bool letter = cp >= 0xC0 && cp != 0xD7 && cp != 0xF7 && !(cp >= 0x2000 && cp <= 0x2BFF) &&
                  !(cp >= 0x3000 && cp <= 0x303F) && !(cp >= 0xFE00 && cp <= 0xFE0F) &&
                  cp < 0x1F000;
    return letter ? n : 0;
}

// Lower case, with the typographic apostrophe as the plain one; false when it does not fit.
static bool fold(Str word, char *out, usize cap, usize *len) {
    usize n = 0;
    for (usize i = 0; i < word.len; i++) {
        usize a;
        if (is_apostrophe_at(word, i, &a)) {
            if (n >= cap) return false; // mutate: ignore (lengths are checked first)
            out[n++] = '\'';
            i += a - 1;
            continue;
        }
        u8 c = (u8)word.ptr[i];
        if (n >= cap) return false; // mutate: ignore, see above
        out[n++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    *len = n;
    return true;
}

// FNV-1a. Any hash finds the words; a worse one only makes the probes longer.
static u64 hash(Str s) {
    u64 h = 14695981039346656037ull;                                             // mutate: ignore
    for (usize i = 0; i < s.len; i++) h = (h ^ (u8)s.ptr[i]) * 1099511628211ull; // mutate: ignore
    return h;                                                                    // mutate: ignore
}

static bool has(const SpellDict *d, Str w) {
    u32 mask = d->capacity - 1;
    for (u32 i = (u32)hash(w) & mask;; i = (i + 1) & mask) {
        u32 slot = d->slots[i];
        if (!slot) return false;
        if (str_eq(d->words.items[slot - 1], w)) return true;
    }
}

static void grow(SpellDict *d) {
    u32 cap = d->capacity * 2;
    u32 *slots = calloc(cap, sizeof *slots);
    ASSERT(slots);
    for (usize k = 0; k < d->words.len; k++) {
        u32 i = (u32)hash(d->words.items[k]) & (cap - 1);
        while (slots[i]) i = (i + 1) & (cap - 1);
        slots[i] = (u32)k + 1;
    }
    free(d->slots);
    d->slots = slots;
    d->capacity = cap;
}

bool spell_add_word(SpellDict *d, Str word) {
    char buf[MAX_WORD];
    usize n;
    if (!word.len || word.len > MAX_WORD || !fold(word, buf, sizeof buf, &n)) return false;
    Str w = {buf, n};
    bool letter = false;
    for (usize i = 0; i < w.len; i++) {
        u8 c = (u8)w.ptr[i];
        if (c <= ' ' || c == 0x7F) return false;
        letter |= is_ascii_letter(c) || c >= 0x80; // mutate: ignore (0x7F was refused above)
    }
    if (!letter || has(d, w)) return false;
    // At most half full; a little fuller only makes probes longer.
    if ((d->words.len + 1) * 2 > d->capacity) grow(d); // mutate: ignore
    Str kept = str_dup(d->arena, w);
    array_push(&d->words, kept);
    u32 mask = d->capacity - 1, i = (u32)hash(kept) & mask;
    while (d->slots[i]) i = (i + 1) & mask;
    d->slots[i] = (u32)d->words.len;
    return true;
}

SpellDict *spell_new(void) {
    SpellDict *d = calloc(1, sizeof *d);
    ASSERT(d);
    d->arena = arena_new(0);
    d->capacity = 1024;
    d->slots = calloc(d->capacity, sizeof *d->slots);
    ASSERT(d->slots);
    for (usize i = 0; i < ARRAY_LEN(k_common); i++) spell_add_word(d, str_from_cstr(k_common[i]));
    return d;
}

void spell_free(SpellDict *d) {
    if (!d) return;
    arena_free(d->arena);
    array_free(&d->words);
    free(d->slots);
    free(d);
}

u32 spell_count(const SpellDict *d) {
    return (u32)d->words.len;
}

u32 spell_add_list(SpellDict *d, Str text) {
    u32 added = 0;
    while (text.len) {
        usize eol = str_find_char(text, '\n');
        Str line = str_sub(text, 0, eol == STR_NPOS ? text.len : eol);
        text = str_sub(text, eol == STR_NPOS ? text.len : eol + 1, text.len);
        // "word/FLAGS", "word\tmorphology", "word po:noun": the word only.
        usize end = 0;
        while (end < line.len && line.ptr[end] != '/' && line.ptr[end] != '\t' &&
               line.ptr[end] != ' ' && line.ptr[end] != '\r')
            end++;
        Str word = str_sub(line, 0, end);
        if (!word.len || word.ptr[0] == '#') continue;
        added += spell_add_word(d, word);
    }
    return added;
}

// --- known words --------------------------------------------------------------------------

static bool known_folded(const SpellDict *d, Str w, u32 depth);

// The word with `cut` bytes taken off its end and `add` put in their place.
static bool try_ending(const SpellDict *d, Str w, usize cut, const char *add, u32 depth) {
    usize extra = strlen(add);
    if (w.len <= cut || w.len - cut + extra < 3 || w.len - cut + extra > MAX_WORD) return false;
    char buf[MAX_WORD];
    memcpy(buf, w.ptr, w.len - cut);
    memcpy(buf + w.len - cut, add, extra);
    return known_folded(d, (Str){buf, w.len - cut + extra}, depth + 1);
}

static bool known_folded(const SpellDict *d, Str w, u32 depth) {
    if (has(d, w)) return true;
    if (depth >= 2) return false;
    static const struct {
        const char *ending, *instead;
    } k_endings[] = {
        {"'s", ""},     {"ies", "y"},  {"ied", "y"}, {"ier", "y"}, {"iest", "y"},
        {"ily", "y"},   {"es", ""},    {"s", ""},    {"ed", ""},   {"ed", "e"},
        {"ing", ""},    {"ing", "e"},  {"er", ""},   {"er", "e"},  {"est", ""},
        {"est", "e"},   {"ly", ""},    {"ness", ""}, {"ment", ""}, {"able", ""},
        {"able", "e"},  {"ity", "e"},  {"ize", ""},  {"ise", ""},  {"ization", "ize"},
        {"ation", "e"}, {"ation", ""}, {"ful", ""},  {"less", ""},
    };
    for (usize i = 0; i < ARRAY_LEN(k_endings); i++) {
        Str e = str_from_cstr(k_endings[i].ending);
        if (!str_ends_with(w, e)) continue;
        if (str_eq(e, S("s")) && str_ends_with(w, S("ss"))) continue; // "class" is no plural
        if (try_ending(d, w, e.len, k_endings[i].instead, depth)) return true;
        // "stopped", "running", "bigger": a doubled consonant.
        bool doubles =
            str_eq(e, S("ed")) || str_eq(e, S("ing")) || str_eq(e, S("er")) || str_eq(e, S("est"));
        if (doubles && w.len > e.len + 2 && w.ptr[w.len - e.len - 1] == w.ptr[w.len - e.len - 2] &&
            try_ending(d, w, e.len + 1, "", depth))
            return true;
    }
    static const char *const k_prefixes[] = {"un",  "re",   "non",   "pre",  "de",   "dis",
                                             "sub", "over", "multi", "auto", "inter"};
    for (usize i = 0; i < ARRAY_LEN(k_prefixes); i++) {
        Str p = str_from_cstr(k_prefixes[i]);
        if (w.len >= p.len + 3 && str_starts_with(w, p)) {
            Str rest = str_sub(w, p.len, w.len);
            if (rest.ptr[0] == '-') rest = str_sub(rest, 1, rest.len);
            if (rest.len >= 3 && known_folded(d, rest, depth + 1)) return true;
        }
    }
    return false;
}

bool spell_known(const SpellDict *d, Str word) {
    char buf[MAX_WORD];
    usize n;
    if (word.len > MAX_WORD || !fold(word, buf, sizeof buf, &n)) return true; // not checked
    return known_folded(d, (Str){buf, n}, 0);
}

// --- the words of a text --------------------------------------------------------------------

static bool is_blank(u8 c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static bool is_digit(u8 c) {
    return c >= '0' && c <= '9';
}

static bool is_upper(u8 c) {
    return c >= 'A' && c <= 'Z';
}

static bool is_lower(u8 c) {
    return c >= 'a' && c <= 'z';
}

// A run of non-blanks that is code or a name of something, not prose.
static bool looks_like_code(Str chunk) {
    for (usize i = 0; i < chunk.len; i++) {
        u8 c = (u8)chunk.ptr[i];
        if (strchr("/\\@_=<>{}[]#$%&|~`^*+", c) && c) return true;
        if (c == '(' && i + 1 < chunk.len && chunk.ptr[i + 1] == ')') return true;
        if (c == ':' && i + 1 < chunk.len && chunk.ptr[i + 1] == ':') return true;
        bool alnum_before =
            i > 0 && (is_ascii_letter((u8)chunk.ptr[i - 1]) || is_digit((u8)chunk.ptr[i - 1]));
        bool alnum_after = i + 1 < chunk.len && (is_ascii_letter((u8)chunk.ptr[i + 1]) ||
                                                 is_digit((u8)chunk.ptr[i + 1]));
        if (c == '.' && alnum_before && alnum_after) return true; // a file, a member, a version
        if (is_digit(c) && (alnum_before || alnum_after)) {
            // "h264", "utf8", "2nd" are names or numbers, not words to check.
            bool letter_near = (i > 0 && is_ascii_letter((u8)chunk.ptr[i - 1])) ||
                               (i + 1 < chunk.len && is_ascii_letter((u8)chunk.ptr[i + 1]));
            if (letter_near) return true;
        }
        // camelCase, and capitals running into a word: "HTTPServer".
        if (is_lower(c) && i + 1 < chunk.len && is_upper((u8)chunk.ptr[i + 1])) return true;
        if (is_upper(c) && i + 2 < chunk.len && is_upper((u8)chunk.ptr[i + 1]) &&
            is_lower((u8)chunk.ptr[i + 2]))
            return true;
    }
    return false;
}

static bool worth_checking(Str text, SpellWord w) {
    u32 letters = 0;
    bool lower = false;
    for (u32 i = w.start; i < w.end; i++) {
        u8 c = (u8)text.ptr[i];
        if (c == '\'') continue;
        if (c < 0x80) { // mutate: ignore (0x7F is no letter, 0x80 no first byte)
            letters++;
            lower |= is_lower(c);
        } else if (utf8_is_boundary(c)) {
            letters++;
            lower = true; // another script: no capitals to tell an acronym
        }
    }
    return letters >= 3 && lower;
}

static u32 push(Str text, SpellWord w, SpellWord *out, u32 n, u32 cap) {
    // An apostrophe at either end belongs to the quotation, not the word.
    while (w.end > w.start && text.ptr[w.end - 1] == '\'') w.end--;
    while (w.start < w.end && text.ptr[w.start] == '\'') w.start++;
    if (n < cap && w.end > w.start && worth_checking(text, w)) out[n++] = w;
    return n;
}

u32 spell_words(Str text, bool names, SpellWord *out, u32 cap) {
    u32 n = 0;
    if (text.len > UINT32_MAX / 2) return 0;
    usize i = 0;
    while (i < text.len && n < cap) {
        while (i < text.len && is_blank((u8)text.ptr[i])) i++;
        usize chunk_start = i;
        while (i < text.len && !is_blank((u8)text.ptr[i])) i++;
        Str chunk = str_sub(text, chunk_start, i);
        if (!chunk.len || (!names && looks_like_code(chunk))) continue;
        // The words of the chunk: runs of letters, apostrophes inside them.
        for (usize k = 0; k < chunk.len && n < cap;) {
            usize len = letter_at(chunk, k);
            if (!len) {
                k++;
                continue;
            }
            usize start = k;
            while (k < chunk.len) {
                usize a = 0, l = letter_at(chunk, k);
                if (l) {
                    // A name splits where lower case turns upper ("parseHeader"), and before
                    // the last capital of a run followed by lower case ("HTTPHeader").
                    if (names && k > start && is_upper((u8)chunk.ptr[k])) {
                        u8 prev = (u8)chunk.ptr[k - 1];
                        bool next_lower = k + 1 < chunk.len && is_lower((u8)chunk.ptr[k + 1]);
                        if (is_lower(prev) || (is_upper(prev) && next_lower)) break;
                    }
                    k += l;
                } else if (is_apostrophe_at(chunk, k, &a) && k + a < chunk.len &&
                           letter_at(chunk, k + a)) {
                    k += a;
                } else {
                    break;
                }
            }
            SpellWord w = {(u32)(chunk_start + start), (u32)(chunk_start + k)};
            // A typographic apostrophe stays inside; the plain one at an end is trimmed.
            n = push(text, w, out, n, cap);
        }
    }
    return n;
}

// --- suggestions ------------------------------------------------------------------------------

// Edits from a to b (insertions, deletions, changes, swaps of neighbours), or more than limit.
static u32 distance(Str a, Str b, u32 limit) {
    if (a.len > MAX_WORD || b.len > MAX_WORD) return limit + 1;
    usize la = a.len, lb = b.len;
    if ((la > lb ? la - lb : lb - la) > limit) return limit + 1;
    u32 rows[3][MAX_WORD + 1];
    u32 *two = rows[0], *one = rows[1], *now = rows[2];
    for (usize j = 0; j <= lb; j++) one[j] = (u32)j;
    for (usize i = 1; i <= la; i++) {
        now[0] = (u32)i;
        u32 best = now[0];
        for (usize j = 1; j <= lb; j++) {
            u32 cost = a.ptr[i - 1] != b.ptr[j - 1];
            u32 v = MIN(MIN(one[j] + 1, now[j - 1] + 1), one[j - 1] + cost);
            if (i > 1 && j > 1 && a.ptr[i - 1] == b.ptr[j - 2] && a.ptr[i - 2] == b.ptr[j - 1])
                v = MIN(v, two[j - 2] + 1);
            now[j] = v;
            best = MIN(best, v);
        }
        if (best > limit) return limit + 1;
        u32 *t = two;
        two = one;
        one = now;
        now = t;
    }
    return one[lb];
}

// Whether two words have the same letters, as a typo that swaps two of them leaves them.
static bool same_letters(Str a, Str b) {
    if (a.len != b.len) return false;
    i32 counts[256] = {0};
    for (usize i = 0; i < a.len; i++) counts[(u8)a.ptr[i]]++, counts[(u8)b.ptr[i]]--;
    for (int i = 0; i < 256; i++)
        if (counts[i]) return false;
    return true;
}

typedef struct Candidate {
    Str word;
    u32 score; // distance first, then other letters, a different first letter, then length
} Candidate;

static int candidate_cmp(const void *a_, const void *b_) {
    const Candidate *a = a_, *b = b_;
    if (a->score != b->score) return a->score < b->score ? -1 : 1;
    usize n = MIN(a->word.len, b->word.len);
    int c = memcmp(a->word.ptr, b->word.ptr, n);
    return c ? c : (a->word.len < b->word.len ? -1 : a->word.len > b->word.len);
}

u32 spell_suggest(const SpellDict *d, Str word, Arena *arena, Str *out, u32 max) {
    char buf[MAX_WORD];
    usize n;
    if (!max || !word.len || word.len > MAX_WORD || !fold(word, buf, sizeof buf, &n)) return 0;
    Str w = {buf, n};
    Candidate found[MAX_CANDIDATES];
    u32 count = 0;
    for (usize i = 0; i < d->words.len; i++) {
        Str c = d->words.items[i];
        if (c.len + MAX_DISTANCE < w.len || w.len + MAX_DISTANCE < c.len || str_eq(c, w)) continue;
        u32 dist = distance(w, c, MAX_DISTANCE);
        if (dist > MAX_DISTANCE) continue;
        u32 score = dist * 16 + !same_letters(c, w) * 8 + (c.ptr[0] != w.ptr[0]) * 4 +
                    (u32)(c.len > w.len ? c.len - w.len : w.len - c.len);
        Candidate cand = {c, score};
        if (count < MAX_CANDIDATES) {
            found[count++] = cand;
            continue;
        }
        // Full: the worst one goes if this one is better.
        u32 worst = 0;
        for (u32 k = 1; k < count; k++)
            if (candidate_cmp(&found[k], &found[worst]) > 0) worst = k;
        if (candidate_cmp(&cand, &found[worst]) < 0) found[worst] = cand;
    }
    qsort(found, count, sizeof *found, candidate_cmp);
    // In the case of the word: "TEH" gives "THE", "Teh" gives "The".
    bool all_caps = true, first_cap = is_upper((u8)word.ptr[0]);
    for (usize i = 0; i < word.len; i++) all_caps &= !is_lower((u8)word.ptr[i]);
    u32 m = MIN(count, max);
    for (u32 i = 0; i < m; i++) {
        Str s = str_dup(arena, found[i].word);
        char *p = (char *)s.ptr;
        for (usize k = 0; k < s.len; k++)
            if ((all_caps || (first_cap && k == 0)) && is_lower((u8)p[k])) p[k] = (char)(p[k] - 32);
        out[i] = s;
    }
    return m;
}
