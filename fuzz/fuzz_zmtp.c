// The ZMTP reader on arbitrary bytes, as a kernel's side of a connection: fed whole and in
// pieces it says the same things, never more than it was given, and after a failure nothing.
// The bytes are also sent after a real handshake, so frames are reached and not only the
// greeting, and what the writer makes is read back as it was.
#include "base/arena.h"
#include "net/zmtp.h"

#include <string.h>

// Reads everything; a digest of what was said, so two ways of feeding can be compared.
static u64 drain(ZmtpReader *r, Arena *a, usize given, u64 digest, bool *failed) {
    for (;;) {
        Str *parts;
        u32 count;
        ZmtpEvent ev = zmtp_next(r, a, &parts, &count);
        if (ev == ZMTP_WAIT) break;
        digest = digest * 1099511628211ull + (u64)ev;
        if (ev == ZMTP_FAILED) {
            ASSERT(zmtp_error(r)[0] != 0);
            ASSERT(zmtp_next(r, a, &parts, &count) == ZMTP_FAILED);
            *failed = true;
            break;
        }
        if (ev == ZMTP_READY) ASSERT(zmtp_peer_type(r)[0] != 0);
        if (ev == ZMTP_MESSAGE || ev == ZMTP_COMMAND) {
            ASSERT(count >= 1 && count <= ZMTP_MAX_PARTS && parts);
            usize total = 0;
            for (u32 i = 0; i < count; i++) {
                total += parts[i].len;
                for (usize k = 0; k < parts[i].len; k++)
                    digest = digest * 1099511628211ull + (u8)parts[i].ptr[k];
                digest = digest * 31 + parts[i].len;
            }
            ASSERT(total <= given);
        } else {
            ASSERT(count == 0 && parts == NULL);
        }
    }
    return digest;
}

static u64 run(const u8 *head, usize head_len, const u8 *data, usize size, usize piece) {
    Arena *a = arena_new(0);
    ZmtpReader r = {0};
    bool failed = false;
    u64 digest = 14695981039346656037ull;
    zmtp_feed(&r, head, head_len);
    digest = drain(&r, a, head_len + size, digest, &failed);
    for (usize at = 0; at < size && !failed; at += piece) {
        zmtp_feed(&r, data + at, MIN(piece, size - at));
        digest = drain(&r, a, head_len + size, digest, &failed);
    }
    zmtp_reader_free(&r);
    arena_free(a);
    return digest;
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    // The bytes alone, then after a handshake.
    ByteBuf hello = {0};
    zmtp_greeting(&hello);
    zmtp_ready(&hello, "ROUTER", (Str){0});
    usize piece = size ? 1 + data[0] % 7 : 1;
    ASSERT(run(NULL, 0, data, size, size ? size : 1) == run(NULL, 0, data, size, piece));
    ASSERT(run(hello.items, hello.len, data, size, size ? size : 1) ==
           run(hello.items, hello.len, data, size, piece));

    // A message made of the bytes is read back, whatever is in them.
    Arena *a = arena_new(0);
    Str parts[ZMTP_MAX_PARTS];
    u32 count = 0;
    for (usize at = 0; at < size && count < ZMTP_MAX_PARTS;) {
        usize len = MIN((usize)data[at] * (data[at] & 1 ? 1 : 3), size - at - 1);
        parts[count++] = (Str){(const char *)data + at + 1, len};
        at += 1 + len;
    }
    if (count) {
        ByteBuf b = {0};
        array_append(&b, hello.items, hello.len);
        zmtp_message(&b, parts, count);
        ZmtpReader r = {0};
        zmtp_feed(&r, b.items, b.len);
        Str *got;
        u32 n;
        ASSERT(zmtp_next(&r, a, &got, &n) == ZMTP_PEER);
        ASSERT(zmtp_next(&r, a, &got, &n) == ZMTP_READY);
        ASSERT(zmtp_next(&r, a, &got, &n) == ZMTP_MESSAGE);
        ASSERT(n == count);
        for (u32 i = 0; i < n; i++) ASSERT(str_eq(got[i], parts[i]));
        ASSERT(zmtp_next(&r, a, &got, &n) == ZMTP_WAIT);
        zmtp_reader_free(&r);
        array_free(&b);
    }
    arena_free(a);
    array_free(&hello);
    return 0;
}
