// What a browser writes on its pipe, on arbitrary bytes:
//  - fed in pieces of any size, the reader gives the same messages as fed at once, none of
//    them holding a NUL, and it keeps no more than a message's bound;
//  - a message read is an event with a method and params, or an answer with an id that is
//    not 0 and a result, never neither, and its texts lie inside the arena's copy;
//  - a request written is read back by the reader as one message that parses as JSON.
#include "base/json.h"
#include "browser/cdp.h"

#include <string.h>

static u32 drain(CdpReader *r, Arena *a, u64 *sum) {
    Str text;
    u32 count = 0;
    while (cdp_reader_next(r, &text)) {
        count++;
        ASSERT(!memchr(text.ptr, 0, text.len));
        for (usize i = 0; i < text.len; i++) *sum = *sum * 31 + (u8)text.ptr[i];
        *sum = *sum * 31 + 0x100;
        CdpMessage m;
        if (!cdp_parse(a, text, &m)) continue;
        if (m.event) {
            ASSERT(m.method.len && m.params && m.params->type == JSON_OBJECT);
        } else {
            ASSERT(m.id != 0 && m.result && m.result->type == JSON_OBJECT);
            ASSERT(m.failed || !m.error.len);
        }
    }
    return count;
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    CdpReader whole = {0}, pieces = {0};
    u64 sum_whole = 0, sum_pieces = 0;
    cdp_reader_feed(&whole, data, size);
    u32 n_whole = drain(&whole, a, &sum_whole);
    u32 n_pieces = 0;
    usize step = size ? 1 + data[0] % 7 : 1;
    for (usize at = 0; at < size; at += step) {
        cdp_reader_feed(&pieces, data + at, MIN(step, size - at));
        n_pieces += drain(&pieces, a, &sum_pieces);
    }
    ASSERT(n_whole == n_pieces && sum_whole == sum_pieces);
    ASSERT(!whole.broken && !pieces.broken);

    // The input as a session and as the name of a method: still one message of JSON.
    char method[64];
    usize n = MIN(size, sizeof method - 1);
    for (usize i = 0; i < n; i++) method[i] = data[i] ? (char)data[i] : ' ';
    method[n] = 0;
    ByteBuf out = {0};
    cdp_write(&out, 1 + (u32)size, (Str){(const char *)data, MIN(size, 40)}, method,
              S("{\"a\":[1,2]}"));
    CdpReader back = {0};
    cdp_reader_feed(&back, out.items, out.len);
    Str text;
    ASSERT(cdp_reader_next(&back, &text));
    const JsonValue *v = json_parse(a, str_dup(a, text), NULL);
    ASSERT(v && v->type == JSON_OBJECT);
    ASSERT((u32)json_num(json_get(v, "id"), 0) == 1 + (u32)size);
    ASSERT(json_get(v, "params") && json_get(v, "method"));
    ASSERT(!cdp_reader_next(&back, &text));
    cdp_reader_free(&back);
    array_free(&out);
    cdp_reader_free(&whole);
    cdp_reader_free(&pieces);
    arena_free(a);
    return 0;
}
