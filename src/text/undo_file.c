// Format. Integers are unsigned LEB128 varints, as in op_codec.c.
//
//   file  := magic:8 text_hash:32 base ops steps(undo) steps(redo)
//   magic := "WYEUNDO" 0x01
//   base  := len bytes                      the buffer's base text
//   ops   := count operation*               op_encode, in the order they were applied
//   steps := count (len (replica value)*)*  from the bottom of the stack
#include "text/undo_file.h"

#include "base/sha256.h"
#include "base/utf8.h"
#include "text/rope.h"

#include <stdlib.h>

static const u8 k_magic[8] = {'W', 'Y', 'E', 'U', 'N', 'D', 'O', 1};

static void put_var(ByteBuf *out, u32 v) {
    while (v >= 0x80) {
        array_push(out, (u8)(v | 0x80));
        v >>= 7;
    }
    array_push(out, (u8)v);
}

static void text_hash(const Rope *text, u8 out[32]) {
    Sha256 h;
    sha256_init(&h);
    RopeIter it;
    rope_iter_init(&it, text, 0, rope_len(text));
    Str chunk;
    while (rope_iter_next(&it, &chunk)) sha256_update(&h, chunk.ptr, chunk.len);
    sha256_final(&h, out);
}

static void put_steps(const Buffer *buf, bool redo, ByteBuf *out) {
    u32 n = buf_history_steps(buf, redo);
    put_var(out, n);
    for (u32 i = 0; i < n; i++) {
        u32 len;
        const OpId *edits = buf_history_step(buf, redo, i, &len);
        put_var(out, len);
        for (u32 k = 0; k < len; k++) {
            put_var(out, edits[k].replica);
            put_var(out, edits[k].value);
        }
    }
}

void undo_file_encode(const Buffer *buf, ByteBuf *out) {
    array_append(out, k_magic, sizeof k_magic);
    u8 hash[32];
    text_hash(buf_text(buf), hash);
    array_append(out, hash, sizeof hash);
    Str base = buf_base_text(buf);
    put_var(out, (u32)base.len);
    array_append(out, (const u8 *)base.ptr, base.len);
    usize n = buf_op_count(buf);
    put_var(out, (u32)n);
    for (usize i = 0; i < n; i++) op_encode(buf_op(buf, i), out);
    put_steps(buf, false, out);
    put_steps(buf, true, out);
}

typedef struct Reader {
    const u8 *p, *end;
} Reader;

static bool get_var(Reader *r, u32 *out) {
    u64 v = 0;
    *out = 0; // mutate: ignore (callers read it only when it is read whole)
    for (u32 i = 0; i < 5 && r->p < r->end; i++) {
        u8 byte = *r->p++;
        v |= (u64)(byte & 0x7F) << (7 * i);
        if (!(byte & 0x80)) {
            *out = (u32)v;
            return v <= UINT32_MAX; // mutate: ignore (no length, count or id here is UINT32_MAX)
        }
    }
    return false;
}

static usize left(const Reader *r) {
    return (usize)(r->end - r->p);
}

static bool read_steps(Reader *r, Buffer *buf, bool redo) {
    u32 n;
    if (!get_var(r, &n)) return false;
    // Each step takes at least three bytes: no loop runs longer than the file.
    if (n > left(r) / 3) return false; // mutate: ignore (a guard: more steps fail to read)
    for (u32 i = 0; i < n; i++) {
        u32 len;
        if (!get_var(r, &len)) return false;
        // Each id takes at least two bytes: nothing bigger than the file is allocated. An empty
        // step buf_history_push refuses too.
        if (len == 0 || len > left(r) / 2) return false; // mutate: ignore (guards, see above)
        OpId *edits = malloc(len * sizeof *edits);
        ASSERT(edits);
        bool ok = true;
        for (u32 k = 0; k < len && ok; k++)
            ok = get_var(r, &edits[k].replica) && get_var(r, &edits[k].value);
        ok = ok && buf_history_push(buf, redo, edits, len);
        free(edits); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
        if (!ok) return false;
    }
    return true;
}

Buffer *undo_file_decode(u32 replica, const u8 *data, usize len, Str text) {
    // The hash of the text is checked first: a history kept for another text is refused before
    // any of it is replayed.
    u8 want[32];
    Sha256 h;
    sha256_init(&h);
    sha256_update(&h, text.ptr, text.len);
    sha256_final(&h, want);
    // A file of the header alone has no base text, and is refused below.
    if (len < sizeof k_magic + sizeof want) return NULL; // mutate: ignore (see above)
    if (memcmp(data, k_magic, sizeof k_magic) != 0 ||
        memcmp(data + sizeof k_magic, want, sizeof want) != 0)
        return NULL;
    Reader r = {data + sizeof k_magic + sizeof want, data + len};
    u32 base_len, count;
    if (!get_var(&r, &base_len)) return NULL;
    // A base that takes the rest of the file leaves no count, refused below.
    if (base_len > left(&r)) return NULL; // mutate: ignore (see above)
    Str base = {(const char *)r.p, base_len};
    r.p += base_len;
    if (!utf8_valid(base) || !get_var(&r, &count)) return NULL;
    if (count > left(&r)) return NULL; // mutate: ignore (a guard: more operations fail to decode)

    Buffer *buf = buf_new(replica, base);
    bool ok = true;
    for (u32 i = 0; i < count && ok; i++) {
        usize used = 0; // mutate: ignore (op_decode sets it whenever it is used)
        Operation *op = op_decode(r.p, left(&r), &used);
        // Selections are never kept; every other operation must apply at once, in order.
        ok = op && op->kind != OP_SELECTIONS && op->id.value < UNDO_FILE_MAX_VALUE &&
             buf_apply(buf, op) == APPLY_OK;
        r.p += used;
        op_free(op); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    }
    ok = ok && read_steps(&r, buf, false) && read_steps(&r, buf, true) && r.p == r.end;
    if (ok) {
        ArenaMark scratch = scratch_begin(NULL);
        ok = str_eq(rope_to_str(buf_text(buf), scratch.arena), text);
        scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
    }
    if (ok) return buf;
    buf_free(buf); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return NULL;
}

bool undo_file_restore(Document *doc, const u8 *data, usize len) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(doc->buf), scratch.arena);
    Buffer *buf = undo_file_decode(buf_replica(doc->buf), data, len, text);
    scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
    if (!buf) return false;
    buf_free(doc->buf); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    doc->buf = buf;
    // A leak, which LeakSanitizer does not see on macOS.
    version_free(&doc->saved_version); // mutate: ignore (see above)
    doc->saved_version = version_clone(buf_edit_version(buf));
    return true;
}
