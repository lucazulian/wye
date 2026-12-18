// A kept text (workspace/hot_exit) from arbitrary bytes: decoding never crashes, what decodes
// is what a document may hold, and it is read back the same once written again.
#include "base/utf8.h"
#include "workspace/hot_exit.h"

#include <string.h>

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *arena = arena_new(0);
    Str bytes = {(const char *)data, size};

    HotExitBackup b;
    if (hot_exit_decode(arena, bytes, &b)) {
        ASSERT(utf8_valid(b.text) && b.text.len <= HOT_EXIT_MAX_BYTES);
        ASSERT(!b.path.len || b.path.ptr[0] == '/');
        ASSERT(utf8_valid(b.path) && (!b.path.len || !memchr(b.path.ptr, 0, b.path.len)));
        ASSERT(hot_exit_can_keep(b.path, b.text.len));
        ASSERT(b.language.len <= 63);
        ASSERT(b.encoding < ENCODING_COUNT && (!b.bom || encoding_bom(b.encoding).len));
        ByteBuf out = {0};
        hot_exit_encode(&b, &out);
        HotExitBackup again;
        ASSERT(hot_exit_decode(arena, (Str){(const char *)out.items, out.len}, &again));
        ASSERT(str_eq(again.path, b.path) && str_eq(again.text, b.text));
        ASSERT(str_eq(again.language, b.language) && again.on_disk == b.on_disk);
        ASSERT(again.encoding == b.encoding && again.bom == b.bom);
        ASSERT(again.disk_size == b.disk_size && again.disk_mtime_ns == b.disk_mtime_ns);
        array_free(&out);
    }

    // A name is a number, a digest, or refused; one that is accepted says which.
    if (hot_exit_name_ok(bytes)) {
        u32 id = hot_exit_untitled_id(bytes);
        ASSERT(id <= HOT_EXIT_MAX_UNTITLED && !memchr(bytes.ptr, '/', bytes.len));
        if (id) ASSERT(str_eq(hot_exit_untitled_name(arena, id), bytes));
    } else {
        ASSERT(hot_exit_untitled_id(bytes) == 0);
    }
    arena_free(arena);
    return 0;
}
