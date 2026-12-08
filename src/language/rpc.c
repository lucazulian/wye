#include "language/rpc.h"

#include <stdio.h>

static bool header_is(Str line, const char *name) {
    usize n = strlen(name);
    if (line.len < n) return false;
    for (usize i = 0; i < n; i++) {
        char c = line.ptr[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != name[i]) return false;
    }
    return true;
}

int rpc_next(const ByteBuf *in, usize *pos, Str *body) {
    if (*pos >= in->len) return 0;
    Str s = {(const char *)in->items + *pos, in->len - *pos};
    usize head = str_find(str_sub(s, 0, 4096), S("\r\n\r\n"));
    if (head == STR_NPOS) return s.len >= 4096 ? -1 : 0;
    i64 length = -1;
    Str headers = str_sub(s, 0, head + 2);
    while (headers.len) {
        usize eol = str_find(headers, S("\r\n"));
        Str line = str_sub(headers, 0, eol);
        headers = str_sub(headers, eol + 2, headers.len);
        if (!header_is(line, "content-length:")) continue;
        Str digits = str_trim(str_sub(line, 15, line.len));
        if (!digits.len || digits.len > 10) return -1;
        length = 0;
        for (usize i = 0; i < digits.len; i++) {
            if (digits.ptr[i] < '0' || digits.ptr[i] > '9') return -1;
            length = length * 10 + (digits.ptr[i] - '0');
        }
    }
    if (length < 0 || length > (i64)RPC_MAX_MESSAGE) return -1;
    if (s.len - head - 4 < (usize)length) return 0;
    *body = str_sub(s, head + 4, head + 4 + (usize)length);
    *pos += head + 4 + (usize)length;
    return 1;
}

void rpc_frame(ByteBuf *out, Str body) {
    char head[64];
    int n = snprintf(head, sizeof head, "Content-Length: %zu\r\n\r\n", body.len);
    array_append(out, (const u8 *)head, (usize)n);
    array_append(out, (const u8 *)body.ptr, body.len);
}
