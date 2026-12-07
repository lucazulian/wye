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
