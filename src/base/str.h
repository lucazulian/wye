// base/str: strings are a pointer and a length. They are not NUL-terminated
// and never own their bytes; the arena or buffer they came from does.
#ifndef WYE_STR_H
#define WYE_STR_H

#include "base/arena.h"
#include "base/base.h"

typedef struct Str {
    const char *ptr;
    usize len;
} Str;

#define S(lit) ((Str){(lit), sizeof(lit) - 1})
#define STR_NPOS ((usize) - 1)
// For printf("%.*s", STR_ARG(s)).
#define STR_ARG(s) (int)(s).len, (s).ptr

Str str_from_cstr(const char *cstr);
bool str_eq(Str a, Str b);
int str_cmp(Str a, Str b);
// Clamped sub-string [start, end).
Str str_sub(Str s, usize start, usize end);
usize str_find(Str haystack, Str needle);
usize str_find_char(Str s, char c);
bool str_starts_with(Str s, Str prefix);
bool str_ends_with(Str s, Str suffix);
Str str_trim(Str s);
// A whole number as text: decimal digits and nothing else, no sign and no spaces. False, with
// *out as it was, for any other text and for a number that does not fit. For numbers that
// come from outside: an argument, a file, what a program printed.
bool str_to_u32(Str s, u32 *out);
u64 str_hash(Str s);

Str str_dup(Arena *arena, Str s);
// NUL-terminated copy.
char *str_cstr(Arena *arena, Str s);
Str str_fmt(Arena *arena, const char *fmt, ...) WYE_PRINTF(2, 3);
Str str_concat(Arena *arena, Str a, Str b);

u64 hash_u64(u64 x);

#endif
