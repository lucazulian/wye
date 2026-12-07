// Binary format for operations. All integers are unsigned LEB128 varints.
//
//   operation  := kind:u8 id version body
//   id         := replica value
//   version    := count value*            (index = replica id)
//   edit body  := start end text_len text-bytes
//   undo body  := count (id undo_count)*
//   selections := count (anchor anchor reversed:u8)*
//   anchor     := id offset bias:u8
#include "text/buffer.h"

#include <stdlib.h>

static void put_u8(ByteBuf *out, u8 v) {
    array_push(out, v);
}

static void put_var(ByteBuf *out, u32 v) {
    while (v >= 0x80) {
        put_u8(out, (u8)(v | 0x80));
        v >>= 7;
    }
    put_u8(out, (u8)v);
}

static void put_anchor(ByteBuf *out, Anchor a) {
    put_var(out, a.ins.replica);
    put_var(out, a.ins.value);
    put_var(out, a.offset);
    put_u8(out, (u8)a.bias);
}

void op_encode(const Operation *op, ByteBuf *out) {
    put_u8(out, (u8)op->kind);
    put_var(out, op->id.replica);
    put_var(out, op->id.value);
    put_var(out, op->version.len);
    for (u32 i = 0; i < op->version.len; i++) put_var(out, op->version.values[i]);
    switch (op->kind) {
    case OP_EDIT:
        put_var(out, op->start);
        put_var(out, op->end);
        put_var(out, op->text_len);
        array_append(out, (const u8 *)op->text, op->text_len);
        break;
    case OP_UNDO:
        put_var(out, op->count_len);
        for (u32 i = 0; i < op->count_len; i++) {
            put_var(out, op->counts[i].edit.replica);
            put_var(out, op->counts[i].edit.value);
            put_var(out, op->counts[i].count);
        }
        break;
    case OP_SELECTIONS:
        put_var(out, op->selection_len);
        for (u32 i = 0; i < op->selection_len; i++) {
            put_anchor(out, op->selections[i].start);
            put_anchor(out, op->selections[i].end);
            put_u8(out, op->selections[i].reversed ? 1 : 0);
        }
        break;
    }
}

typedef struct Reader {
    const u8 *p;
    usize len;
    usize pos;
    bool ok;
} Reader;

static u8 get_u8(Reader *r) {
    if (r->pos >= r->len) {
        r->ok = false;
        return 0;
    }
    return r->p[r->pos++];
}

static u32 get_var(Reader *r) {
    u32 v = 0;
    for (u32 shift = 0; shift < 35; shift += 7) {
        u8 b = get_u8(r);
        if (!r->ok) return 0;
        if (shift == 28 && (b & 0xF0)) break; // would overflow 32 bits
        v |= (u32)(b & 0x7F) << shift;
        if (!(b & 0x80)) return v;
    }
    r->ok = false;
    return 0;
}

static Anchor get_anchor(Reader *r) {
    Anchor a;
    a.ins.replica = get_var(r);
    a.ins.value = get_var(r);
    a.offset = get_var(r);
    a.bias = get_u8(r);
    if (a.bias > BIAS_RIGHT) r->ok = false;
    return a;
}

// A count of items that each take at least `min_size` bytes cannot exceed
// what is left of the input; checking that bounds every allocation.
static u32 get_count(Reader *r, usize min_size) {
    u32 n = get_var(r);
    if (r->ok && (usize)n * min_size > r->len - r->pos) r->ok = false;
    return r->ok ? n : 0;
}

Operation *op_decode(const u8 *data, usize len, usize *consumed) {
    Reader r = {data, len, 0, true};
    Operation *op = calloc(1, sizeof *op);
    ASSERT(op);
    u8 kind = get_u8(&r);
    op->kind = (OpKind)kind;
    op->id.replica = get_var(&r);
    op->id.value = get_var(&r);
    u32 vlen = get_count(&r, 1);
    if (vlen > REPLICA_MAX + 1) r.ok = false;
    if (r.ok && vlen) {
        op->version.values = malloc(vlen * sizeof(u32));
        ASSERT(op->version.values);
        op->version.len = op->version.cap = vlen;
        for (u32 i = 0; i < vlen; i++) op->version.values[i] = get_var(&r);
    }
    if (r.ok) {
        switch (kind) {
        case OP_EDIT: {
            op->start = get_var(&r);
            op->end = get_var(&r);
            u32 n = get_count(&r, 1);
            if (r.ok && n) {
                op->text = malloc(n);
                ASSERT(op->text);
                memcpy(op->text, r.p + r.pos, n);
                op->text_len = n;
                r.pos += n;
            }
            break;
        }
        case OP_UNDO: {
            u32 n = get_count(&r, 3);
            if (r.ok && n) {
                op->counts = malloc(n * sizeof(UndoCount));
                ASSERT(op->counts);
                op->count_len = n;
                for (u32 i = 0; i < n; i++) {
                    op->counts[i].edit.replica = get_var(&r);
                    op->counts[i].edit.value = get_var(&r);
                    op->counts[i].count = get_var(&r);
                }
            }
            break;
        }
        case OP_SELECTIONS: {
            u32 n = get_count(&r, 9);
            if (r.ok && n) {
                op->selections = calloc(n, sizeof(Selection));
                ASSERT(op->selections);
                op->selection_len = n;
                for (u32 i = 0; i < n; i++) {
                    op->selections[i].start = get_anchor(&r);
                    op->selections[i].end = get_anchor(&r);
                    op->selections[i].reversed = get_u8(&r) != 0;
                }
            }
            break;
        }
        default:
            r.ok = false;
        }
    }
    if (!r.ok) {
        op_free(op);
        return NULL;
    }
    if (consumed) *consumed = r.pos;
    return op;
}
