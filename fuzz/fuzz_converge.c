// The test that matters: replicas that received the same operations, in any
// order, must end up identical.
#include "converge.h"

#include "base/array.h"
#include "text/buffer.h"

#include <stdlib.h>

typedef struct Input {
    const u8 *p;
    usize len, pos;
} Input;

static u32 in_u8(Input *in) {
    return in->pos < in->len ? in->p[in->pos++] : 0;
}

static u32 in_u16(Input *in) {
    u32 hi = in_u8(in);
    return (hi << 8) | in_u8(in);
}

typedef struct Message {
    u8 *data;
    usize len;
} Message;

typedef Array(Message) Inbox;

#define MAX_REPLICAS 8

typedef struct Net {
    Buffer *bufs[MAX_REPLICAS];
    Inbox inbox[MAX_REPLICAS];
    u32 n;
} Net;

static const char *k_base[] = {
    "",
    "hello world\n",
    "first line\nsecond line\nthird line\n",
    "caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xF0\x9F\x99\x82 e\xCC\x81\n",
};

static const char *k_text[] = {
    "a",
    "b",
    "xyz",
    "\n",
    " ",
    "\xC3\xA9",
    "\xE6\x97\xA5\xE6\x9C\xAC",
    "\xF0\x9F\x99\x82",
    "e\xCC\x81",
    "hello ",
    "{\n    \n}",
    "0123456789",
    "the quick brown fox jumps over ",
    "",
    "",
    "",
};

// Sends an operation from `src` to everyone else, through the wire format.
static void broadcast(Net *net, u32 src, const Operation *op) {
    if (!op) return;
    ByteBuf enc = {0};
    op_encode(op, &enc);
    usize used = 0;
    Operation *back = op_decode(enc.items, enc.len, &used);
    ASSERT(back && used == enc.len && op_eq(op, back));
    op_free(back);
    for (u32 i = 0; i < net->n; i++) {
        if (i == src) continue;
        Message m = {malloc(enc.len), enc.len};
        ASSERT(m.data);
        memcpy(m.data, enc.items, enc.len);
        array_push(&net->inbox[i], m);
    }
    array_free(&enc);
}

static void deliver(Net *net, u32 dst, u32 index, bool keep) {
    Inbox *inbox = &net->inbox[dst];
    Message m = inbox->items[index];
    Operation *op = op_decode(m.data, m.len, NULL);
    ASSERT(op != NULL);
    ApplyResult res = buf_apply(net->bufs[dst], op);
    ASSERT(res != APPLY_INVALID);
    op_free(op);
    if (!keep) {
        free(m.data);
        inbox->items[index] = array_last(inbox);
        inbox->len--;
    }
}

static void random_edit(Net *net, u32 r, Input *in) {
    Buffer *b = net->bufs[r];
    u32 len = buf_len(b);
    u32 start = in_u16(in) % (len + 1);
    u32 kind = in_u8(in);
    u32 del = 0;
    if (kind % 3 == 0) del = in_u8(in) % 6;
    if (kind % 31 == 0) del = in_u8(in);
    Str text = str_from_cstr(k_text[in_u8(in) % ARRAY_LEN(k_text)]);
    broadcast(net, r, buf_edit(b, start, MIN(len, start + del), text));
}

static void random_selections(Net *net, u32 r, Input *in) {
    Buffer *b = net->bufs[r];
    Selection sels[3];
    u32 count = 1 + in_u8(in) % 3;
    for (u32 i = 0; i < count; i++) {
        u32 len = buf_len(b);
        u32 a = in_u16(in) % (len + 1), z = in_u16(in) % (len + 1);
        sels[i].start = buf_anchor_at(b, MIN(a, z), BIAS_RIGHT);
        sels[i].end = buf_anchor_at(b, MAX(a, z), BIAS_LEFT);
        sels[i].reversed = a > z;
    }
    broadcast(net, r, buf_set_selections(b, sels, count));
}

void converge_run(const u8 *data, usize len, u32 replicas) {
    Input in = {data, len, 0};
    Net net = {0};
    u32 header = in_u8(&in);
    net.n = replicas ? MIN(replicas, MAX_REPLICAS) : 2 + header % 4;
    Str base = str_from_cstr(k_base[(header >> 2) % ARRAY_LEN(k_base)]);
    u32 small_locators = in_u8(&in);
    for (u32 i = 0; i < net.n; i++) {
        net.bufs[i] = buf_new(i + 1, base);
        // Some replicas get a tiny locator space so relabelling is exercised.
        if (small_locators & (1u << i)) buf_debug_set_locator_space(net.bufs[i], 1ull << 40, 256);
    }

    while (in.pos < in.len) {
        u32 r = in_u8(&in) % net.n;
        Buffer *b = net.bufs[r];
        u32 action = in_u8(&in) % 20;
        if (action < 8) {
            random_edit(&net, r, &in);
        } else if (action < 13) {
            if (net.inbox[r].len) deliver(&net, r, in_u16(&in) % (u32)net.inbox[r].len, false);
        } else if (action == 13) { // deliver a message twice
            if (net.inbox[r].len) deliver(&net, r, in_u16(&in) % (u32)net.inbox[r].len, true);
        } else if (action == 14 || action == 15) {
            broadcast(&net, r, buf_undo(b));
        } else if (action == 16) {
            broadcast(&net, r, buf_redo(b));
        } else if (action == 17) { // several edits as one undo step
            buf_transaction_begin(b);
            u32 edits = 2 + in_u8(&in) % 3;
            for (u32 i = 0; i < edits; i++) random_edit(&net, r, &in);
            buf_transaction_end(b);
        } else if (action == 18) {
            random_selections(&net, r, &in);
        } else {
            buf_check(b);
        }
    }

    // Drain the network in a pseudo-random order.
    u32 lcg = (u32)len * 2654435761u + header;
    for (;;) {
        u32 pending = 0;
        for (u32 i = 0; i < net.n; i++) pending += (u32)net.inbox[i].len;
        if (pending == 0) break;
        lcg = lcg * 1664525u + 1013904223u;
        u32 r = (lcg >> 16) % net.n;
        if (net.inbox[r].len == 0) continue;
        lcg = lcg * 1664525u + 1013904223u;
        deliver(&net, r, (lcg >> 8) % (u32)net.inbox[r].len, false);
    }

    // Everyone has seen everything: the replicas must be indistinguishable.
    Buffer *first = net.bufs[0];
    for (u32 i = 0; i < net.n; i++) {
        Buffer *b = net.bufs[i];
        buf_check(b);
        ASSERT(buf_deferred_count(b) == 0);
        ASSERT(version_eq(buf_version(b), buf_version(first)));
        ASSERT(rope_eq(buf_text(b), buf_text(first)));
    }
    // Anchors made on one replica resolve to the same place on all of them.
    u32 text_len = buf_len(first);
    for (u32 k = 0; k <= 8; k++) {
        u32 offset = text_len * k / 8;
        offset = rope_clip(buf_text(first), offset, false);
        for (u32 bias = 0; bias < 2; bias++) {
            Anchor a = buf_anchor_at(first, offset, (Bias)bias);
            for (u32 i = 0; i < net.n; i++) ASSERT(buf_anchor_offset(net.bufs[i], a) == offset);
        }
    }
    // ... and so do every replica's published selections.
    for (u32 owner = 1; owner <= net.n; owner++) {
        u32 count = 0;
        const Selection *want = buf_selections(first, owner, &count);
        for (u32 i = 1; i < net.n; i++) {
            u32 n = 0;
            const Selection *got = buf_selections(net.bufs[i], owner, &n);
            ASSERT(n == count);
            for (u32 s = 0; s < count; s++) {
                ASSERT(buf_anchor_offset(net.bufs[i], got[s].start) ==
                       buf_anchor_offset(first, want[s].start));
                ASSERT(buf_anchor_offset(net.bufs[i], got[s].end) ==
                       buf_anchor_offset(first, want[s].end));
            }
        }
    }

    for (u32 i = 0; i < net.n; i++) {
        buf_free(net.bufs[i]);
        array_free(&net.inbox[i]);
    }
}

#ifndef WYE_NO_FUZZ_ENTRY
int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    static int replicas = -1;
    if (replicas < 0) {
        const char *env = getenv("WYE_FUZZ_REPLICAS");
        replicas = env ? atoi(env) : 0;
    }
    converge_run(data, size, (u32)replicas);
    return 0;
}
#endif
