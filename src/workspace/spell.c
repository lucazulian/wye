#include "workspace/spell.h"

#include "base/array.h"
#include "base/utf8.h"

#include <stdlib.h>
#include <string.h>

#define MAX_WORD 64    // bytes; longer words are not checked, and not stored
#define MAX_DISTANCE 2 // edits a suggestion may be away
#define MAX_CANDIDATES 64
#define MAX_ELIDED 7       // bytes before the apostrophe of an elision: "lorsqu'", "quell'"
#define MAX_AFFIXES 200000 // rules of all the .aff files together
#define MAX_FLAGS 256      // flags of one word
#define MAX_CONDITION 128  // bytes of an affix's condition
#define MAX_ALPHABET 128   // letters tried when suggesting forms made by affixes
#define MAX_SETS 255       // .aff files: a flag is its file's number and its value
#define LONG_FLAG_BASE 256 // two bytes, one flag. mutate: ignore (any base keeps them apart)
#define SET_SHIFT 24       // where a flag keeps its file's number. mutate: ignore (any apart)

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
typedef Array(u32) Flags;

typedef struct WordInfo {
    u32 flags;  // the first of its affix flags in SpellDict.flags
    u32 nflags; // how many
    bool alone; // a word by itself, not only the stem of others (NEEDAFFIX)
} WordInfo;
typedef Array(WordInfo) Infos;

// One rule of an .aff: a word with `flag` loses `strip` and gains `add`, at its end for a
// suffix, at its start for a prefix, when the word matches `cond` there.
typedef struct Affix {
    u32 flag;
    bool cross;           // combines with a rule of the other kind
    Str strip, add, cond; // lower case; cond is empty for any word
} Affix;
typedef Array(Affix) Affixes;

struct SpellDict {
    Arena *arena;
    Words words; // lower case, in the arena
    Infos info;  // one per word
    Flags flags;
    Affixes prefixes, suffixes; // sorted by add
    u32 *slots;                 // open addressing: index + 1 into words, 0 for none
    u32 capacity;               // a power of two
    u32 sets;                   // .aff files read
    bool english;               // the English endings are tried
    u32 alphabet[MAX_ALPHABET]; // the letters of the words, for suggestions
    u32 alphabet_len;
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

// Lower case in every script base/utf8 knows the capitals of, with the typographic
// apostrophe as the plain one; false when it does not fit. Bytes that are not UTF-8 stay.
static bool fold(Str word, char *out, usize cap, usize *len) {
    usize n = 0;
    for (usize i = 0; i < word.len;) {
        usize a;
        if (is_apostrophe_at(word, i, &a)) {
            if (n >= cap) return false; // mutate: ignore (lengths are checked first)
            out[n++] = '\'';
            i += a;
            continue;
        }
        u32 cp;
        bool valid;
        u32 k = utf8_decode((const u8 *)word.ptr + i, word.len - i, &cp, &valid);
        u8 enc[4];
        u32 m = 1; // an invalid sequence is one byte, as utf8_decode consumed it
        if (valid) {
            // The letters whose capital lowers to another letter fold with it: the final sigma,
            // the dotless i (capital I) and the long s.
            u32 low = unicode_to_lower(cp);
            low = low == 0x3C2 ? 0x3C3 : low == 0x131 ? 'i' : low == 0x17F ? 's' : low;
            m = utf8_encode(low, enc);
        } else {
            enc[0] = (u8)word.ptr[i];
        }
        if (n + m > cap) return false; // mutate: ignore, see above
        memcpy(out + n, enc, m);
        n += m;
        i += k;
    }
    *len = n;
    return true;
}

// The length of the character at i, and its code point. Its callers read words they checked
// to be UTF-8, or the text of a rule, which goes on in the dictionary's arena: a longer length
// would read nothing more.
static u32 char_at(Str s, usize i, u32 *cp) {
    return utf8_decode((const u8 *)s.ptr + i, s.len - i, cp, NULL); // mutate: ignore
}

// The code points of a word of at most MAX_WORD bytes, into cps; returns how many.
static u32 code_points(Str w, u32 *cps) {
    u32 n = 0;
    for (usize i = 0; i < w.len && n < MAX_WORD;) // mutate: ignore (a word has <= MAX_WORD)
        i += utf8_decode((const u8 *)w.ptr + i, w.len - i, &cps[n++], NULL);
    return n;
}

// FNV-1a. Any hash finds the words; a worse one only makes the probes longer.
static u64 hash(Str s) {
    u64 h = 14695981039346656037ull;                                             // mutate: ignore
    for (usize i = 0; i < s.len; i++) h = (h ^ (u8)s.ptr[i]) * 1099511628211ull; // mutate: ignore
    return h;                                                                    // mutate: ignore
}

// The index + 1 of a folded word, 0 when it is not there.
static u32 lookup(const SpellDict *d, Str w) {
    u32 mask = d->capacity - 1;
    for (u32 i = (u32)hash(w) & mask;; i = (i + 1) & mask) {
        u32 slot = d->slots[i];
        if (!slot) return 0;
        if (str_eq(d->words.items[slot - 1], w)) return slot;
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

static void learn_letters(SpellDict *d, Str w) {
    for (usize i = 0; i < w.len && d->alphabet_len < MAX_ALPHABET;) {
        u32 cp;
        i += char_at(w, i, &cp);
        bool seen = false;
        // Past the length the letters are zero; the first is found again from the second on
        // once it is added twice.
        for (u32 k = 0; k < d->alphabet_len && !seen; k++) // mutate: ignore
            seen = d->alphabet[k] == cp;
        if (!seen) d->alphabet[d->alphabet_len++] = cp;
    }
}

// Adds a word with its affix flags. True when the word is new, or was only a stem and is now
// a word by itself.
static bool add_entry(SpellDict *d, Str word, const u32 *flags, u32 nflags, bool alone) {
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
    // The words checked are always UTF-8: a list in another encoding could never match.
    if (!letter || !utf8_valid(w)) return false;
    u32 at = lookup(d, w);
    if (at) {
        WordInfo info = d->info.items[at - 1];
        bool became = alone && !info.alone;
        info.alone |= alone;
        if (nflags) {
            // A word listed twice ("riso/A" and "riso/B") has the flags of both.
            u32 start = (u32)d->flags.len;
            for (u32 k = 0; k < info.nflags; k++) {
                u32 f = d->flags.items[info.flags + k];
                array_push(&d->flags, f);
            }
            for (u32 k = 0; k < nflags; k++) // mutate: ignore (the flags past nflags are zero)
                array_push(&d->flags, flags[k]);
            info.flags = start;
            info.nflags += nflags;
        }
        d->info.items[at - 1] = info;
        return became;
    }
    // At most half full; a little fuller only makes probes longer.
    if ((d->words.len + 1) * 2 > d->capacity) grow(d); // mutate: ignore
    Str kept = str_dup(d->arena, w);
    array_push(&d->words, kept);
    WordInfo info = {(u32)d->flags.len, nflags, alone};
    array_push(&d->info, info);
    for (u32 k = 0; k < nflags; k++) array_push(&d->flags, flags[k]);
    u32 mask = d->capacity - 1, i = (u32)hash(kept) & mask;
    while (d->slots[i]) i = (i + 1) & mask;
    d->slots[i] = (u32)d->words.len;
    learn_letters(d, kept);
    return true;
}

bool spell_add_word(SpellDict *d, Str word) {
    return add_entry(d, word, NULL, 0, true);
}

SpellDict *spell_new(void) {
    SpellDict *d = calloc(1, sizeof *d);
    ASSERT(d);
    d->arena = arena_new(0);
    d->capacity = 1024;
    d->slots = calloc(d->capacity, sizeof *d->slots);
    ASSERT(d->slots);
    d->english = true;
    for (usize i = 0; i < ARRAY_LEN(k_common); i++) spell_add_word(d, str_from_cstr(k_common[i]));
    return d;
}

void spell_free(SpellDict *d) {
    if (!d) return;
    arena_free(d->arena);
    array_free(&d->words);
    array_free(&d->info);     // mutate: ignore (a leak: LeakSanitizer runs on Linux only)
    array_free(&d->flags);    // mutate: ignore (a leak: LeakSanitizer runs on Linux only)
    array_free(&d->prefixes); // mutate: ignore (a leak: LeakSanitizer runs on Linux only)
    array_free(&d->suffixes); // mutate: ignore (a leak: LeakSanitizer runs on Linux only)
    free(d->slots);
    free(d);
}

u32 spell_count(const SpellDict *d) {
    return (u32)d->words.len;
}

void spell_set_english_endings(SpellDict *d, bool on) {
    d->english = on;
}

// The next line of text, without its end.
static Str next_line(Str *text) {
    usize eol = str_find_char(*text, '\n');
    Str line = str_sub(*text, 0, eol == STR_NPOS ? text->len : eol);
    *text = str_sub(*text, eol == STR_NPOS ? text->len : eol + 1, text->len);
    if (line.len && line.ptr[line.len - 1] == '\r') line.len--;
    return line;
}

// Where a field of a .dic line that starts at `from` ends: at a blank, or at the slash that
// ends a word.
static usize field_end(Str line, usize from, bool word) {
    while (from < line.len && line.ptr[from] != '\t' && line.ptr[from] != ' ' &&
           line.ptr[from] != '\r' && !(word && line.ptr[from] == '/'))
        from++;
    return from;
}

// "word/FLAGS", "word\tmorphology", "word po:noun": the word, and its flags after the slash.
static Str dic_word(Str line, Str *flags) {
    usize end = field_end(line, 0, true);
    *flags = S("");
    if (end < line.len && line.ptr[end] == '/')
        // From the slash or after it, the flags end at the same blank.
        *flags = str_sub(line, end + 1, field_end(line, end + 1, false)); // mutate: ignore
    return str_sub(line, 0, end);
}

u32 spell_add_list(SpellDict *d, Str text) {
    u32 added = 0;
    while (text.len) {
        Str flags, word = dic_word(next_line(&text), &flags);
        if (!word.len || word.ptr[0] == '#') continue;
        added += spell_add_word(d, word);
    }
    return added;
}

// --- affix rules ------------------------------------------------------------------------------

enum { FLAG_CHAR, FLAG_LONG, FLAG_NUM };

typedef Array(Str) Aliases;

// What an .aff says about the flags of the .dic read with it.
typedef struct AffixFile {
    u32 set; // its number, in the top byte of each flag
    u8 mode;
    Aliases aliases; // AF lines, numbered from 1
    bool aliases_counted;
    u32 needaffix, forbidden, onlyincompound; // 0 when not given
} AffixFile;

// The flags written in s ("AB", "AaBb" long, "12,7" num); returns how many, at most cap.
static u32 decode_flags(const AffixFile *f, Str s, u32 *out, u32 cap) {
    u32 n = 0;
    for (usize i = 0; i < s.len && n < cap;) {
        u32 v = 0;
        if (f->mode == FLAG_NUM) {
            usize j = i;
            // A number stops growing past the largest flag, and is refused below.
            for (; j < s.len && s.ptr[j] >= '0' && s.ptr[j] <= '9'; j++)
                v = MIN(v * 10 + (u32)(s.ptr[j] - '0'), 0x10000); // mutate: ignore
            while (j < s.len && s.ptr[j] != ',') j++;
            i = j + 1;
            if (v >= 0x10000) v = 0;
        } else if (f->mode == FLAG_LONG) {
            if (i + 1 >= s.len) break;
            v = (u32)(u8)s.ptr[i] * LONG_FLAG_BASE + (u8)s.ptr[i + 1];
            i += 2;
        } else {
            // One character: a code point, or a byte that is not UTF-8.
            bool valid;
            u32 k = utf8_decode((const u8 *)s.ptr + i, s.len - i, &v, &valid);
            if (!valid) v = (u8)s.ptr[i], k = 1;
            i += k;
        }
        if (v) out[n++] = f->set << SET_SHIFT | (v & 0xFFFFFF);
    }
    return n;
}

static u32 decode_flag(const AffixFile *f, Str s) {
    u32 v = 0; // mutate: ignore (read only when decode_flags wrote it)
    // A flag of no file matches nothing.
    return decode_flags(f, s, &v, 1) ? v : 0; // mutate: ignore
}

// The flags of a word of the .dic: written out, or the number of an AF alias.
static u32 word_flags(const AffixFile *f, Str s, u32 *out, u32 cap) {
    if (f->aliases.len && s.len) {
        usize v = 0, i = 0;
        for (; i < s.len && s.ptr[i] >= '0' && s.ptr[i] <= '9'; i++)
            v = MIN(v * 10 + (usize)(s.ptr[i] - '0'), f->aliases.len + 1);
        if (i == s.len)
            return v >= 1 && v <= f->aliases.len
                       ? decode_flags(f, f->aliases.items[v - 1], out, cap)
                       : 0; // mutate: ignore (a flag of no file matches nothing)
    }
    return decode_flags(f, s, out, cap);
}

// Splits a line at blanks into at most cap fields; returns how many.
static u32 fields(Str line, Str *out, u32 cap) {
    u32 n = 0;
    usize i = 0;
    while (n < cap) {
        while (i < line.len && (line.ptr[i] == ' ' || line.ptr[i] == '\t')) i++;
        if (i >= line.len) break; // mutate: ignore (an empty last field is no field anywhere)
        usize start = i;
        while (i < line.len && line.ptr[i] != ' ' && line.ptr[i] != '\t') i++;
        out[n++] = str_sub(line, start, i);
    }
    return n;
}

// A field of a rule, folded into the dictionary's arena; "0" is nothing.
static bool rule_text(SpellDict *d, Str s, usize cap, Str *out) {
    if (str_eq(s, S("0"))) {
        *out = S("");
        return true;
    }
    char buf[MAX_CONDITION];
    usize n;
    if (!fold(s, buf, cap, &n)) return false; // a field longer than cap does not fit
    *out = str_dup(d->arena, (Str){buf, n});
    return true;
}

static void parse_aff(SpellDict *d, AffixFile *f, Str aff) {
    // The header of the rules being read ("SFX A Y 3"), and how many of its lines remain.
    u32 pending = 0, flag = 0; // mutate: ignore (the first rule line is a header either way)
    bool prefix = false, cross = false; // mutate: ignore (set by the first header)
    while (aff.len) {
        Str t[5] = {0};
        u32 n = fields(next_line(&aff), t, ARRAY_LEN(t));
        // Comments ("# ...") match no keyword; every keyword has a value.
        if (n < 2) continue; // mutate: ignore (the fields not read are empty)
        if (str_eq(t[0], S("FLAG"))) {
            f->mode = str_eq(t[1], S("long"))  ? FLAG_LONG
                      : str_eq(t[1], S("num")) ? FLAG_NUM
                                               : FLAG_CHAR; // "UTF-8" and the default
        } else if (str_eq(t[0], S("AF"))) {
            // The first AF line counts the aliases; the others are one each, up to a bound on
            // what a hostile file can make us keep.
            if (f->aliases_counted && f->aliases.len < 65536) // mutate: ignore (a bound)
                array_push(&f->aliases, t[1]);
            f->aliases_counted = true;
        } else if (str_eq(t[0], S("NEEDAFFIX")) || str_eq(t[0], S("PSEUDOROOT"))) {
            f->needaffix = decode_flag(f, t[1]);
        } else if (str_eq(t[0], S("FORBIDDENWORD"))) {
            f->forbidden = decode_flag(f, t[1]);
        } else if (str_eq(t[0], S("ONLYINCOMPOUND"))) {
            f->onlyincompound = decode_flag(f, t[1]);
        } else if (n >= 4 && (str_eq(t[0], S("PFX")) || str_eq(t[0], S("SFX")))) {
            bool is_prefix = t[0].ptr[0] == 'P';
            u32 this_flag = decode_flag(f, t[1]);
            if (!this_flag) continue;
            if (pending && is_prefix == prefix && this_flag == flag) {
                pending--;
                Affixes *list = prefix ? &d->prefixes : &d->suffixes;
                if (d->prefixes.len + d->suffixes.len >= MAX_AFFIXES) continue; // mutate: ignore
                // The add may carry flags of its own ("s/B"): rules made of rules are not
                // followed.
                Str add = t[3];
                usize slash = str_find_char(add, '/');
                if (slash != STR_NPOS) add = str_sub(add, 0, slash);
                // t is zero past n, and "." is any condition.
                Str cond = n >= 5 && !str_eq(t[4], S(".")) ? t[4] : S(""); // mutate: ignore
                Affix rule = {flag, cross, S(""), S(""), S("")};
                if (!rule_text(d, t[2], MAX_WORD, &rule.strip) ||
                    !rule_text(d, add, MAX_WORD, &rule.add) ||
                    !rule_text(d, cond, MAX_CONDITION, &rule.cond))
                    continue;
                array_push(list, rule);
            } else {
                // A header: "SFX A Y 81", cross products allowed, 81 rules.
                u32 count = 0;
                for (usize i = 0; i < t[3].len && t[3].ptr[i] >= '0' && t[3].ptr[i] <= '9' &&
                                  count < MAX_AFFIXES; // mutate: ignore (a bound)
                     i++)
                    count = count * 10 + (u32)(t[3].ptr[i] - '0');
                pending = count;
                flag = this_flag;
                prefix = is_prefix;
                cross = str_eq(t[2], S("Y"));
            }
        }
    }
}

static int affix_cmp(const void *a_, const void *b_) {
    const Affix *a = a_, *b = b_;
    usize n = MIN(a->add.len, b->add.len);
    int c = memcmp(a->add.ptr, b->add.ptr, n);
    return c ? c
             : (a->add.len < b->add.len
                    ? -1
                    : a->add.len > b->add.len); // mutate: ignore (equal adds sort either way)
}

// The first rule whose add is key, in a list sorted by add; list->len when there is none.
static usize first_rule(const Affixes *list, Str key) {
    usize lo = 0, hi = list->len;
    while (lo < hi) {
        usize mid = lo + (hi - lo) / 2; // mutate: ignore (any midpoint finds the first)
        Affix probe = {0, false, S(""), key, S("")}; // mutate: ignore (only the add is compared)
        if (affix_cmp(&list->items[mid], &probe) < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < list->len && str_eq(list->items[lo].add, key) ? lo : list->len;
}

// Whether the code point c is one the element of a condition allows: "x", "." or "[abc]",
// "[^abc]", given without its brackets in set.
static bool cond_allows(Str set, bool any, bool negated, u32 c) {
    if (any) return true;
    bool in = false;
    for (usize i = 0; i < set.len && !in;) {
        u32 cp;
        i += char_at(set, i, &cp);
        in = cp == c;
    }
    return in != negated;
}

// Whether a word matches a rule's condition at its end (suffix) or its start (prefix).
static bool cond_match(Str cond, Str word, bool at_end) {
    if (!cond.len) return true;
    u32 cps[MAX_WORD];
    u32 n = code_points(word, cps);
    // The elements of the condition, one code point each.
    struct {
        Str set;
        bool any, negated;
    } el[MAX_CONDITION];
    u32 k = 0;
    for (usize i = 0; i < cond.len;) {
        if (k == ARRAY_LEN(el)) return false; // mutate: ignore (a condition is shorter)
        el[k].any = el[k].negated = false;
        if (cond.ptr[i] == '[') {
            usize close = i + 1; // mutate: ignore (the bracket itself is no closing one)
            while (close < cond.len && cond.ptr[close] != ']') close++; // mutate: ignore
            if (close >= cond.len) return false; // no closing bracket: a broken rule
            usize from = i + 1;
            // A bracket or a caret in the set matches no letter.
            if (from < close && cond.ptr[from] == '^') { // mutate: ignore
                el[k].negated = true;
                from++; // mutate: ignore
            }
            el[k].set = str_sub(cond, from, close);
            i = close + 1;
        } else if (cond.ptr[i] == '.') {
            el[k].any = true;
            el[k].set = S(""); // mutate: ignore (not read when any)
            i++;
        } else {
            u32 len = char_at(cond, i, &(u32){0}); // mutate: ignore (the code point is unused)
            el[k].set = str_sub(cond, i, i + len);
            i += len;
        }
        k++;
    }
    if (k > n) return false;
    for (u32 j = 0; j < k; j++) {
        u32 c = at_end ? cps[n - k + j] : cps[j];
        if (!cond_allows(el[j].set, el[j].any, el[j].negated, c)) return false;
    }
    return true;
}

static bool has_flag(const SpellDict *d, Str stem, u32 flag, u32 also) {
    u32 at = lookup(d, stem);
    if (!at) return false;
    WordInfo info = d->info.items[at - 1];
    bool one = false, two = !also;
    for (u32 k = 0; k < info.nflags; k++) {
        u32 f = d->flags.items[info.flags + k];
        one |= f == flag;
        two |= f == also;
    }
    return one && two;
}

// The stem a rule makes w from, in buf: w less the rule's add, with its strip back.
static bool unaffix(const Affix *rule, Str w, bool prefix, char *buf, Str *stem) {
    // The callers leave at least one byte of w to the stem.
    usize base = w.len - rule->add.len;
    if (base + rule->strip.len > MAX_WORD) return false;
    if (prefix) {
        memcpy(buf, rule->strip.ptr, rule->strip.len);
        memcpy(buf + rule->strip.len, w.ptr + rule->add.len, base);
    } else {
        memcpy(buf, w.ptr, base);
        memcpy(buf + base, rule->strip.ptr, rule->strip.len);
    }
    *stem = (Str){buf, base + rule->strip.len};
    return cond_match(rule->cond, *stem, !prefix);
}

// Whether a prefix rule makes w from a stem with `flag` and, when also is not 0, `also`.
static bool prefixed(const SpellDict *d, Str w, u32 also) {
    for (usize len = 0; len < w.len; len++) {
        Str head = str_sub(w, 0, len);
        for (usize i = first_rule(&d->prefixes, head);
             i < d->prefixes.len && str_eq(d->prefixes.items[i].add, head); i++) {
            const Affix *rule = &d->prefixes.items[i];
            if (also && !rule->cross) continue;
            char buf[MAX_WORD];
            Str stem;
            if (unaffix(rule, w, true, buf, &stem) && has_flag(d, stem, rule->flag, also))
                return true;
        }
    }
    return false;
}

// Whether an affix rule, or a prefix and a suffix together, make w from a word of the .dic.
static bool affixed(const SpellDict *d, Str w) {
    for (usize len = 0; len < w.len; len++) {
        Str tail = str_sub(w, w.len - len, w.len);
        for (usize i = first_rule(&d->suffixes, tail);
             i < d->suffixes.len && str_eq(d->suffixes.items[i].add, tail); i++) {
            const Affix *rule = &d->suffixes.items[i];
            char buf[MAX_WORD];
            Str stem;
            if (!unaffix(rule, w, false, buf, &stem)) continue;
            if (has_flag(d, stem, rule->flag, 0)) return true;
            if (rule->cross && prefixed(d, stem, rule->flag)) return true;
        }
    }
    return d->prefixes.len && prefixed(d, w, 0);
}

// A word of the dictionary as it is, or made by its affix rules.
static bool form_known(const SpellDict *d, Str w) {
    u32 at = lookup(d, w);
    if (at && d->info.items[at - 1].alone) return true;
    return (d->prefixes.len || d->suffixes.len) && affixed(d, w);
}

// Latin-1 and Latin-9 (ISO8859-15) to UTF-8.
static Str latin_to_utf8(Arena *arena, Str s, bool latin9) {
    u8 *out = arena_push(arena, s.len * 3 + 1, 1); // mutate: ignore (room enough either way)
    usize n = 0;
    for (usize i = 0; i < s.len; i++) {
        u32 c = (u8)s.ptr[i];
        if (latin9) {
            // A capital and its small letter fold together: swapping them is not seen.
            static const struct {
                u8 latin9;
                u16 code_point;
            } k_latin9[] = {
                {0xA4, 0x20AC}, {0xA6, 0x160}, // mutate: ignore
                {0xA8, 0x161},                 // mutate: ignore
                {0xB4, 0x17D},                 // mutate: ignore
                {0xB8, 0x17E},                 // mutate: ignore
                {0xBC, 0x152},                 // mutate: ignore
                {0xBD, 0x153},                 // mutate: ignore
                {0xBE, 0x178},
            };
            for (usize k = 0; k < ARRAY_LEN(k_latin9); k++)
                if (k_latin9[k].latin9 == c) c = k_latin9[k].code_point;
        }
        n += utf8_encode(c, out + n);
    }
    return (Str){(const char *)out, n};
}

static Str without_bom(Str s) {
    return str_starts_with(s, S("\xEF\xBB\xBF")) ? str_sub(s, 3, s.len) : s;
}

u32 spell_add_hunspell(SpellDict *d, Str dic, Str aff) {
    ArenaMark scratch = scratch_begin(NULL);
    // SET is read before anything else: the whole of both files is in that encoding.
    for (Str rest = aff; rest.len;) {
        Str t[2];
        if (fields(next_line(&rest), t, 2) == 2 && str_eq(t[0], S("SET"))) {
            bool latin1 = str_eq(t[1], S("ISO8859-1")) || str_eq(t[1], S("ISO-8859-1"));
            bool latin9 = str_eq(t[1], S("ISO8859-15")) || str_eq(t[1], S("ISO-8859-15"));
            if (latin1 || latin9) {
                aff = latin_to_utf8(scratch.arena, aff, latin9);
                dic = latin_to_utf8(scratch.arena, dic, latin9);
            }
            break;
        }
    }
    aff = without_bom(aff);
    dic = without_bom(dic);
    AffixFile f = {0};                   // mutate: ignore (set is given below, or no flag is read)
    if (aff.len && d->sets < MAX_SETS) { // mutate: ignore (a bound; an empty aff makes no rule)
        f.set = ++d->sets;
        parse_aff(d, &f, aff);
    }
    u32 added = 0;
    u32 flags[MAX_FLAGS] = {0}; // mutate: ignore (only the n written are read)
    while (dic.len) {
        Str field, word = dic_word(next_line(&dic), &field);
        if (!word.len || word.ptr[0] == '#') continue;
        // Without rules a word's flags mean nothing.
        u32 n = f.set ? word_flags(&f, field, flags, MAX_FLAGS) : 0; // mutate: ignore (as zero)
        bool alone = true, skip = false;
        for (u32 k = 0; k < n; k++) { // mutate: ignore (flags past n are zero)
            if (f.needaffix && flags[k] == f.needaffix) alone = false;
            if ((f.forbidden && flags[k] == f.forbidden) ||
                (f.onlyincompound && flags[k] == f.onlyincompound))
                skip = true;
        }
        if (!skip) added += add_entry(d, word, flags, n, alone);
    }
    if (d->prefixes.len) qsort(d->prefixes.items, d->prefixes.len, sizeof(Affix), affix_cmp);
    if (d->suffixes.len) qsort(d->suffixes.items, d->suffixes.len, sizeof(Affix), affix_cmp);
    array_free(&f.aliases); // mutate: ignore (a leak: LeakSanitizer runs on Linux only)
    scratch_end(scratch);   // mutate: ignore (the scratch arena is reused, not leaked)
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
    if (form_known(d, w)) return true;
    if (depth >= 2 || !d->english) return false;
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

// Known, or a known word after an elided article, preposition or pronoun: "l'albero",
// "dell'anno", "c'è", "qu'il", "lorsqu'on". The elided part is not looked up: it is short
// and none of the dictionaries list it alone.
static bool known_elided(const SpellDict *d, Str w) {
    if (known_folded(d, w, 0)) return true;
    usize q = str_find_char(w, '\'');
    if (q == STR_NPOS || !q || q > MAX_ELIDED) return false; // nothing after it is no word
    return known_elided(d, str_sub(w, q + 1, w.len));
}

bool spell_known(const SpellDict *d, Str word) {
    char buf[MAX_WORD];
    usize n;
    if (word.len > MAX_WORD || !fold(word, buf, sizeof buf, &n)) return true; // not checked
    return known_elided(d, (Str){buf, n});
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

typedef struct Found {
    Candidate items[MAX_CANDIDATES];
    u32 count;
} Found;

// The parts of a candidate's score, each weight larger than all the parts after it can add up
// to, so that they order the candidates one after the other.
enum { W_DISTANCE = 16, W_LETTERS = 8, W_FIRST = 4 }; // mutate: ignore (any larger keeps the order)

static void consider(Found *found, Str w, Str c, u32 dist) {
    for (u32 k = 0; k < found->count; k++)
        if (str_eq(found->items[k].word, c)) return;
    u32 score = dist * W_DISTANCE + !same_letters(c, w) * W_LETTERS +
                (c.ptr[0] != w.ptr[0]) * W_FIRST + (u32)(MAX(c.len, w.len) - MIN(c.len, w.len));
    Candidate cand = {c, score};
    if (found->count < MAX_CANDIDATES) {
        found->items[found->count++] = cand;
        return;
    }
    // Full: the worst one goes if this one is better.
    // No two candidates are equal (the same word is never kept twice): which of equal ones is
    // compared first does not matter.
    u32 worst = 0;                         // mutate: ignore
    for (u32 k = 1; k < found->count; k++) // mutate: ignore
        if (candidate_cmp(&found->items[k], &found->items[worst]) > 0) worst = k;
    bool better = candidate_cmp(&cand, &found->items[worst]) < 0; // mutate: ignore
    if (better) found->items[worst] = cand;
}

// The forms one edit away that the affix rules make ("parlavamo" for "parlavamno"): the
// dictionary holds only their stems, so they are not among its words.
static void consider_edits(const SpellDict *d, Str w, Arena *arena, Found *found) {
    u32 cps[MAX_WORD], n = code_points(w, cps);
    u32 edit[MAX_WORD + 1];
    // kind 0 removes letter i, 1 swaps i and i + 1, 2 changes i to a, 3 puts a before i.
    for (u32 kind = 0; kind < 4; kind++) { // mutate: ignore (a fifth kind would be no edit)
        u32 letters = kind < 2 ? 1 : d->alphabet_len; // mutate: ignore (the same edits, repeated)
        for (u32 i = 0; i <= n; i++) {
            if (i == n && kind != 3) continue;
            if (kind == 1 && i + 1 >= n) continue; // mutate: ignore (a swap past the end: no word)
            for (u32 l = 0; l < letters; l++) {    // mutate: ignore, see above
                u32 m = 0;
                for (u32 k = 0; k < n; k++) {
                    if (k == i && kind == 3) edit[m++] = d->alphabet[l];
                    if (k == i && kind == 0) continue;
                    if (k == i && kind == 2) {
                        edit[m++] = d->alphabet[l];
                        continue;
                    }
                    edit[m++] = kind == 1 && k == i       ? cps[i + 1]
                                : kind == 1 && k == i + 1 ? cps[i]
                                                          : cps[k];
                }
                if (i == n && kind == 3) edit[m++] = d->alphabet[l];
                u8 buf[MAX_WORD + 4]; // mutate: ignore (room enough either way)
                usize len = 0;
                for (u32 k = 0; k < m && len <= MAX_WORD; k++) // mutate: ignore (too long anyway)
                    len += utf8_encode(edit[k], buf + len);
                Str c = {(const char *)buf, len};
                // Too long, or w itself, which is misspelled.
                bool fits = len && len <= MAX_WORD && !str_eq(c, w); // mutate: ignore
                if (!fits || !form_known(d, c)) continue;
                consider(found, w, str_dup(arena, c), 1);
            }
        }
    }
}

u32 spell_suggest(const SpellDict *d, Str word, Arena *arena, Str *out, u32 max) {
    char buf[MAX_WORD];
    usize n;
    if (!max || !word.len || word.len > MAX_WORD || !fold(word, buf, sizeof buf, &n)) return 0;
    Str w = {buf, n};
    ArenaMark scratch = scratch_begin(arena);
    Found found = {0};
    for (usize i = 0; i < d->words.len; i++) {
        Str c = d->words.items[i];
        if (str_eq(c, w) || !d->info.items[i].alone) continue;
        u32 dist = distance(w, c, MAX_DISTANCE);
        if (dist <= MAX_DISTANCE) consider(&found, w, c, dist);
    }
    if (d->prefixes.len || d->suffixes.len) consider_edits(d, w, scratch.arena, &found);
    qsort(found.items, found.count, sizeof *found.items, candidate_cmp);
    // In the case of the word: "TEH" gives "THE", "Teh" gives "The", "Citta" gives "Città".
    bool all_caps = true;
    bool first_cap = false; // mutate: ignore (set by the first letter)
    for (usize i = 0; i < word.len;) {
        u32 cp;
        u32 k = utf8_decode((const u8 *)word.ptr + i, word.len - i, &cp, NULL);
        if (!i) first_cap = unicode_to_lower(cp) != cp;
        all_caps &= unicode_to_upper(cp) == cp;
        i += k;
    }
    u32 m = MIN(found.count, max);
    for (u32 i = 0; i < m; i++) {
        Str s = found.items[i].word;
        u8 *p = arena_push(arena, s.len * 3 + 4, 1); // mutate: ignore (room enough either way)
        usize len = 0;
        for (usize k = 0; k < s.len;) {
            u32 cp;
            u32 step = char_at(s, k, &cp);
            if (all_caps || (first_cap && k == 0)) cp = unicode_to_upper(cp);
            len += utf8_encode(cp, p + len);
            k += step;
        }
        out[i] = (Str){(const char *)p, len};
    }
    scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
    return m;
}
