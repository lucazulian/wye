#include "base/str.h"

#include <stdarg.h>
#include <stdio.h>

Str str_from_cstr(const char *cstr) {
    return (Str){cstr, cstr ? strlen(cstr) : 0};
}

bool str_eq(Str a, Str b) {
    return a.len == b.len && (a.len == 0 || memcmp(a.ptr, b.ptr, a.len) == 0);
}

int str_cmp(Str a, Str b) {
    usize n = MIN(a.len, b.len);
    int c = n ? memcmp(a.ptr, b.ptr, n) : 0;
    if (c != 0) return c;
    return a.len < b.len ? -1 : a.len > b.len ? 1 : 0;
}

Str str_sub(Str s, usize start, usize end) {
    if (end > s.len) end = s.len;
    if (start > end) start = end;
    // An empty Str may have a null pointer, and null + 0 is undefined in C.
    if (!s.ptr) return (Str){0};
    return (Str){s.ptr + start, end - start};
}

usize str_find(Str h, Str n) {
    if (n.len == 0) return 0;
    if (n.len > h.len) return STR_NPOS;
    for (usize i = 0; i + n.len <= h.len; i++) {
        if (h.ptr[i] == n.ptr[0] && memcmp(h.ptr + i, n.ptr, n.len) == 0) return i;
    }
    return STR_NPOS;
}

usize str_find_char(Str s, char c) {
    const char *p = s.len ? memchr(s.ptr, c, s.len) : NULL;
    return p ? (usize)(p - s.ptr) : STR_NPOS;
}

bool str_starts_with(Str s, Str prefix) {
    return s.len >= prefix.len && str_eq(str_sub(s, 0, prefix.len), prefix);
}

bool str_ends_with(Str s, Str suffix) {
    return s.len >= suffix.len && str_eq(str_sub(s, s.len - suffix.len, s.len), suffix);
}

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

Str str_trim(Str s) {
    while (s.len && is_space(s.ptr[0])) s.ptr++, s.len--;
    while (s.len && is_space(s.ptr[s.len - 1])) s.len--;
    return s;
}

bool str_to_u32(Str s, u32 *out) {
    if (!s.len) return false;
    u64 value = 0;
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        value = value * 10 + (u64)(s.ptr[i] - '0');
        if (value > UINT32_MAX) return false;
    }
    *out = (u32)value;
    return true;
}

u64 str_hash(Str s) {
    u64 h = 0xcbf29ce484222325ull; // FNV-1a
    for (usize i = 0; i < s.len; i++) {
        h ^= (u8)s.ptr[i];
        h *= 0x100000001b3ull;
    }
    return hash_u64(h);
}

u64 hash_u64(u64 x) {
    // splitmix64 finaliser
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebull;
    x ^= x >> 31;
    return x;
}

Str str_dup(Arena *arena, Str s) {
    char *p = arena_push(arena, s.len + 1, 1);
    if (s.len) memcpy(p, s.ptr, s.len);
    p[s.len] = 0;
    return (Str){p, s.len};
}

char *str_cstr(Arena *arena, Str s) {
    return (char *)str_dup(arena, s).ptr;
}

Str str_fmt(Arena *arena, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    ASSERT(n >= 0);
    char *p = arena_push(arena, (usize)n + 1, 1);
    vsnprintf(p, (usize)n + 1, fmt, ap2);
    va_end(ap2);
    return (Str){p, (usize)n};
}

Str str_concat(Arena *arena, Str a, Str b) {
    char *p = arena_push(arena, a.len + b.len + 1, 1);
    if (a.len) memcpy(p, a.ptr, a.len);
    if (b.len) memcpy(p + a.len, b.ptr, b.len);
    p[a.len + b.len] = 0;
    return (Str){p, a.len + b.len};
}
