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
