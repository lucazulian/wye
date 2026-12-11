// What local history reads back from disk (workspace/local_history, text/undo_file), from
// arbitrary bytes: nothing crashes, what parses is in range, and a kept undo history that a
// script of edits made comes back as the same text, the same undo and the same redo.
#include "base/array.h"
#include "base/sha256.h"
#include "text/rope.h"
#include "text/undo_file.h"
#include "workspace/local_history.h"

static const u8 k_magic[8] = {'W', 'Y', 'E', 'U', 'N', 'D', 'O', 1};

static bool same_text(const Buffer *a, const Buffer *b) {
    return rope_eq(buf_text(a), buf_text(b));
}

// A script of edits, undo and redo; the history is kept, restored, and both buffers must then
// undo and redo alike.
static void round_trip(const u8 *data, usize size) {
    Buffer *buf = buf_new(1, S("one\ntwo\n"));
    static const char *const words[] = {"a", "bc", "\n", "é", "xyz\n", ""};
    for (usize i = 0; i + 1 < size; i += 2) {
        u8 op = data[i] % 8, arg = data[i + 1];
        u32 len = buf_len(buf);
        u32 at = len ? arg % (len + 1) : 0;
        if (op < 4) {
            u32 end = MIN(len, at + arg % 4);
            buf_edit(buf, at, end, str_from_cstr(words[arg % ARRAY_LEN(words)]));
        } else if (op == 4) {
            buf_undo(buf);
        } else if (op == 5) {
            buf_redo(buf);
        } else {
            buf_merge_next_transaction(buf, op == 6);
        }
    }
    ByteBuf file = {0};
    undo_file_encode(buf, &file);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(buf), scratch.arena);
    Buffer *back = undo_file_decode(1, file.items, file.len, text);
    ASSERT(back && same_text(buf, back));
    ASSERT(buf_history_steps(buf, false) == buf_history_steps(back, false));
    ASSERT(buf_history_steps(buf, true) == buf_history_steps(back, true));
    // Every truncation is refused.
    for (usize cut = 0; cut < file.len; cut += 1 + file.len / 4)
        ASSERT(!undo_file_decode(1, file.items, cut, text));
    while (buf_can_undo(buf)) {
        ASSERT(buf_undo(buf) && buf_undo(back));
        ASSERT(same_text(buf, back));
    }
    ASSERT(!buf_can_undo(back));
    while (buf_can_redo(buf)) {
        ASSERT(buf_redo(buf) && buf_redo(back));
        ASSERT(same_text(buf, back));
    }
    ASSERT(!buf_can_redo(back));
    buf_check(back);
    scratch_end(scratch);
    buf_free(back);
    buf_free(buf);
    array_free(&file);
}

// Arbitrary bytes after a header that passes the check of the text, so that the operations and
// the steps are what is tried.
static void decode_body(const u8 *data, usize size) {
    ByteBuf file = {0};
    array_append(&file, k_magic, sizeof k_magic);
    Sha256 h;
    u8 hash[32];
    sha256_init(&h);
    sha256_final(&h, hash);
    array_append(&file, hash, sizeof hash);
    array_append(&file, data, size);
    Buffer *buf = undo_file_decode(1, file.items, file.len, S(""));
    if (buf) {
        ASSERT(buf_len(buf) == 0);
        buf_check(buf);
        buf_undo(buf);
        buf_redo(buf);
        buf_edit(buf, 0, 0, S("x"));
        buf_check(buf);
        buf_free(buf);
    }
    array_free(&file);
}

static void parse_files(const u8 *data, usize size) {
    Arena *arena = arena_new(0);
    Str text = {(const char *)data, size};
    LhistIndex index;
    if (lhist_parse_index(arena, text, &index)) {
        ASSERT(lhist_path_ok(index.path));
        for (u32 i = 0; i < index.count; i++) {
            ASSERT(strlen(index.items[i].sha) == 64);
            ASSERT(index.items[i].label.len <= LHIST_LABEL_MAX);
        }
    }
    LhistEntry *labels;
    u32 n = lhist_parse_labels(arena, text, &labels);
    for (u32 i = 0; i < n; i++) ASSERT(labels[i].label.len > 0);
    Str clean = lhist_clean_label(arena, text);
    ASSERT(clean.len <= LHIST_LABEL_MAX);
    lhist_path_ok(text);
    undo_file_decode(1, data, size, S("")); // the hash is almost never right: refused
    arena_free(arena);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size == 0) return 0;
    switch (data[0] % 3) {
    case 0:
        round_trip(data + 1, MIN(size - 1, 160));
        break;
    case 1:
        decode_body(data + 1, size - 1);
        break;
    default:
        parse_files(data + 1, size - 1);
        break;
    }
    return 0;
}
