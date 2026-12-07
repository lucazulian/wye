// Decoding untrusted operations and applying them to a buffer: nothing a
// peer sends may crash or corrupt a replica.
#include "base/array.h"
#include "text/buffer.h"

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Buffer *buf = buf_new(1, S("hello\nworld\n"));
    buf_edit(buf, 5, 5, S(", there"));
    buf_edit(buf, 0, 1, S("H"));
    usize pos = 0;
    int applied = 0;
    while (pos < size && applied < 64) {
        usize used = 0;
        Operation *op = op_decode(data + pos, size - pos, &used);
        if (!op) break;
        ASSERT(used > 0 && used <= size - pos);
        // Whatever decodes must survive a round trip.
        ByteBuf enc = {0};
        op_encode(op, &enc);
        Operation *again = op_decode(enc.items, enc.len, NULL);
        ASSERT(again && op_eq(op, again));
        op_free(again);
        array_free(&enc);

        buf_apply(buf, op);
        op_free(op);
        pos += used;
        applied++;
    }
    buf_check(buf);
    buf_undo(buf);
    buf_edit(buf, 0, 0, S("x"));
    buf_check(buf);
    buf_free(buf);
    return 0;
}
