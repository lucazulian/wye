#include "base/utf8.h"

u32 utf8_decode(const u8 *p, usize n, u32 *cp, bool *valid) {
    if (n == 0) {
        *cp = 0;
        if (valid) *valid = false;
        return 0;
    }
    u8 b0 = p[0];
    if (valid) *valid = true;
    if (b0 < 0x80) {
        *cp = b0;
        return 1;
    }
    u32 len, min, c;
    if (b0 >= 0xC2 && b0 <= 0xDF) {
        len = 2, min = 0x80, c = b0 & 0x1F;
    } else if (b0 >= 0xE0 && b0 <= 0xEF) {
        len = 3, min = 0x800, c = b0 & 0x0F;
    } else if (b0 >= 0xF0 && b0 <= 0xF4) {
        len = 4, min = 0x10000, c = b0 & 0x07;
    } else {
        goto invalid;
    }
    if (n < len) goto invalid;
    for (u32 i = 1; i < len; i++) {
        if ((p[i] & 0xC0) != 0x80) goto invalid;
        c = (c << 6) | (p[i] & 0x3F);
    }
    if (c < min || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) goto invalid;
    *cp = c;
    return len;
invalid:
    *cp = UTF8_REPLACEMENT;
    if (valid) *valid = false;
    return 1;
}

u32 utf8_encode(u32 cp, u8 *out) {
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = UTF8_REPLACEMENT;
    if (cp < 0x80) {
        out[0] = (u8)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (u8)(0xC0 | (cp >> 6));
        out[1] = (u8)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (u8)(0xE0 | (cp >> 12));
        out[1] = (u8)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (u8)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (u8)(0xF0 | (cp >> 18));
    out[1] = (u8)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (u8)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (u8)(0x80 | (cp & 0x3F));
    return 4;
}

usize utf8_valid_prefix(Str s) {
    const u8 *p = (const u8 *)s.ptr;
    usize i = 0;
    while (i < s.len) {
        if (p[i] < 0x80) {
            i++;
            continue;
        }
        u32 cp;
        bool ok;
        u32 n = utf8_decode(p + i, s.len - i, &cp, &ok);
        if (!ok) break;
        i += n;
    }
    return i;
}

bool utf8_valid(Str s) {
    return utf8_valid_prefix(s) == s.len;
}

Str utf8_clean_line(Arena *arena, Str s, usize max) {
    usize n = MIN(s.len, max);
    // Cut on a character boundary: back off over continuation bytes.
    if (n < s.len)
        while (n > 0 && ((u8)s.ptr[n] & 0xC0) == 0x80) n--;
    char *out = arena_push(arena, n + 1, 1);
    usize o = 0;
    for (usize i = 0; i < n; i++) {
        u8 c = (u8)s.ptr[i];
        if (c == '\t' || c == '\n' || c == '\r') {
            out[o++] = ' ';
        } else if (c < 0x20 || c == 0x7f) {
            continue;
        } else if (c == 0xC2 && i + 1 < n && (u8)s.ptr[i + 1] >= 0x80 && (u8)s.ptr[i + 1] <= 0x9f) {
            i++; // a C1 control, U+0080 to U+009F
        } else {
            out[o++] = (char)c;
        }
    }
    out[o] = 0;
    return (Str){out, o};
}

Str utf8_sanitize(Arena *arena, Str s) {
    // Worst case every byte becomes the 3-byte U+FFFD.
    u8 *out = arena_push(arena, s.len * 3 + 1, 1);
    const u8 *p = (const u8 *)s.ptr;
    usize i = 0, o = 0;
    while (i < s.len) {
        u32 cp;
        bool ok;
        u32 n = utf8_decode(p + i, s.len - i, &cp, &ok);
        if (ok) {
            memcpy(out + o, p + i, n);
            o += n;
        } else {
            o += utf8_encode(UTF8_REPLACEMENT, out + o);
        }
        i += n;
    }
    out[o] = 0;
    return (Str){(const char *)out, o};
}

usize utf8_count(Str s) {
    usize n = 0;
    for (usize i = 0; i < s.len; i++) n += utf8_is_boundary((u8)s.ptr[i]);
    return n;
}

usize utf8_utf16_len(Str s) {
    usize n = 0;
    for (usize i = 0; i < s.len; i++) {
        u8 b = (u8)s.ptr[i];
        n += utf8_is_boundary(b) + (b >= 0xF0);
    }
    return n;
}

// In Latin Extended-A most letters come in pairs, the capital first; in these two runs the
// capital is the odd one.
static bool latin_a_odd_capital(u32 c) {
    return (c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E);
}

u32 unicode_to_upper(u32 c) {
    if (c < 0x80) return c >= 'a' && c <= 'z' ? c - 32 : c;
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 32;
    if (c == 0xFF) return 0x178;
    if (c >= 0x100 && c <= 0x17F) {
        if (c == 0x131) return 'I';
        if (c == 0x17F) return 'S';
        if (c == 0x130 || c == 0x138 || c == 0x149 || c == 0x178) return c;
        bool lower = latin_a_odd_capital(c) ? (c & 1) == 0 : (c & 1) == 1;
        return lower ? c - 1 : c;
    }
    if (c == 0x3C2) return 0x3A3; // final sigma
    if (c >= 0x3B1 && c <= 0x3CB) return c - 32;
    if (c >= 0x430 && c <= 0x44F) return c - 32;
    if (c >= 0x450 && c <= 0x45F) return c - 80;
    return c;
}

u32 unicode_to_lower(u32 c) {
    // A fast path: the table gives the same for ASCII.
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c; // mutate: ignore (see above)
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    if (c == 0x178) return 0xFF;
    if (c >= 0x100 && c <= 0x17F) {
        if (c == 0x130) return 'i';
        if (c == 0x131 || c == 0x138 || c == 0x149 || c == 0x17F) return c;
        bool upper = latin_a_odd_capital(c) ? (c & 1) == 1 : (c & 1) == 0;
        return upper ? c + 1 : c;
    }
    if (c >= 0x391 && c <= 0x3AB && c != 0x3A2) return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    return c;
}

typedef struct FoldRun {
    u32 first, count;
    i32 delta;
    u32 step;
} FoldRun;

#include "base/case_fold_table.inc"

u32 unicode_fold(u32 c) {
    // A fast path: the table gives the same for ASCII.
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c; // mutate: ignore (see above)
    // The last run that starts at or before c; runs do not overlap.
    // The first run is A to Z: past ASCII, lo never stays 0.
    u32 lo = 0, hi = ARRAY_LEN(k_fold_runs); // mutate: ignore (see above)
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (k_fold_runs[mid].first <= c)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == 0) return c; // mutate: ignore (see above)
    const FoldRun *r = &k_fold_runs[lo - 1];
    u32 k = c - r->first;
    if (k % r->step || k / r->step >= r->count) return c;
    return (u32)((i64)c + r->delta);
}

u32 unicode_fold_sources(u32 folded, u32 *out, u32 max) {
    u32 lo = 0, hi = ARRAY_LEN(k_fold_sources);
    while (lo < hi) { // the first entry for folded
        u32 mid = (lo + hi) / 2;
        if (k_fold_sources[mid][0] < folded)
            lo = mid + 1;
        else
            hi = mid;
    }
    u32 n = 0;
    for (u32 i = lo; i < ARRAY_LEN(k_fold_sources) && k_fold_sources[i][0] == folded; i++, n++)
        if (n < max) out[n] = k_fold_sources[i][1];
    return n;
}
