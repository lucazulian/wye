#include "base/base64.h"

Str base64_encode(Arena *arena, Str data) {
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    usize len = (data.len + 2) / 3 * 4;
    char *out = arena_push(arena, len + 1, 1);
    const u8 *in = (const u8 *)data.ptr;
    usize o = 0, i = 0;
    for (; i + 3 <= data.len; i += 3) {
        u32 v = (u32)in[i] << 16 | (u32)in[i + 1] << 8 | in[i + 2];
        out[o++] = k[v >> 18];
        out[o++] = k[(v >> 12) & 63];
        out[o++] = k[(v >> 6) & 63];
        out[o++] = k[v & 63];
    }
    if (i < data.len) {
        u32 v = (u32)in[i] << 16 | (i + 1 < data.len ? (u32)in[i + 1] << 8 : 0);
        out[o++] = k[v >> 18];
        out[o++] = k[(v >> 12) & 63];
        out[o++] = i + 1 < data.len ? k[(v >> 6) & 63] : '=';
        out[o++] = '=';
    }
    out[o] = 0;
    return (Str){out, o};
}

static int b64_value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

bool base64_decode(Arena *arena, Str text, Str *out) {
    if (text.len % 4) return false;
    usize pad = 0;
    if (text.len && text.ptr[text.len - 1] == '=') pad++;
    if (text.len > 1 && text.ptr[text.len - 2] == '=') pad++;
    usize len = text.len / 4 * 3 - pad;
    u8 *bytes = arena_push(arena, len + 1, 1);
    usize o = 0;
    for (usize i = 0; i < text.len; i += 4) {
        int v[4];
        bool last = i + 4 == text.len;
        for (int k = 0; k < 4; k++) {
            char c = text.ptr[i + k];
            // Padding only at the very end, and only in the last two places.
            v[k] = c == '=' && last && k >= 4 - (int)pad ? 0 : b64_value(c);
            if (v[k] < 0) return false;
        }
        u32 n = (u32)v[0] << 18 | (u32)v[1] << 12 | (u32)v[2] << 6 | (u32)v[3];
        // Canonical only: the bits padding leaves over must be zero, or two texts would decode
        // to the same bytes.
        if (last && (n & (pad == 2 ? 0xFFFFu : pad == 1 ? 0xFFu : 0u))) return false;
        bytes[o++] = (u8)(n >> 16);
        if (o < len) bytes[o++] = (u8)(n >> 8);
        if (o < len) bytes[o++] = (u8)n;
    }
    bytes[len] = 0;
    *out = (Str){(const char *)bytes, len};
    return true;
}
