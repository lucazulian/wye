// ZIP archives and raw DEFLATE streams on arbitrary bytes: zip_open and zip_read never crash,
// stay within the caps they are given, and an entry read is the size its directory says. Half
// the inputs are read as they are; the other half change bytes of a valid archive (stored and
// deflated entries, ZIP64 records), which random bytes alone would seldom reach.
#include "zip_writer.h"

#include "base/inflate.h"
#include "base/zip.h"

int LLVMFuzzerTestOneInput(const u8 *data, usize size);

static void read_all(Arena *a, Str bytes) {
    Zip z;
    Str error;
    if (!zip_open(&z, a, bytes, &error)) {
        ASSERT(error.len);
        return;
    }
    ASSERT(z.count <= ZIP_MAX_ENTRIES);
    for (u32 i = 0; i < z.count; i++) {
        Str out;
        u64 before = z.inflated;
        if (zip_read(&z, &z.entries[i], a, KB(256), &out, &error)) {
            ASSERT(out.len == z.entries[i].size && out.len <= KB(256));
            ASSERT(z.inflated == before + out.len);
        } else {
            ASSERT(error.len && z.inflated == before);
        }
        (void)zip_entry_time(a, &z.entries[i]);
        (void)zip_find(&z, z.entries[i].name);
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (!size) return 0;
    Arena *a = arena_new(0);
    Str in = {(const char *)data + 1, size - 1};
    if (data[0] & 1) {
        read_all(a, in);
        u8 out[512];
        (void)inflate_raw(in, out, data[0] % sizeof out);
        (void)zlib_inflate(in, out, sizeof out);
    } else {
        ZipWriter w = {
            .zip64 = data[0] & 2, .block_len = data[0] & 4 ? 7 : 0, .stored_blocks = data[0] & 8};
        zw_add(&w, "a.txt", S("hello hello hello hello"), true);
        zw_add(&w, "dir/", S(""), false);
        zw_add(&w, "b.bin", S("\x01\x02\x03\x04\x05"), false);
        zw_finish_with_comment(&w, S("note"));
        // Each pair of input bytes: a place in the archive, and what to XOR there.
        for (usize i = 0; i + 1 < in.len; i += 2)
            w.out.items[((u8)in.ptr[i] * 7u + i) % w.out.len] ^= (u8)in.ptr[i + 1];
        read_all(a, (Str){(const char *)w.out.items, w.out.len});
        zw_free(&w);
    }
    arena_free(a);
    return 0;
}
