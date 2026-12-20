// A small ZIP writer for the tests of base/zip and of what reads documents made of one: entries
// stored, or deflated by an encoder of its own (fixed Huffman codes and a plain search for
// repeats, or DEFLATE's own stored blocks), and the ZIP64 forms of the records on request.
// It is a second, independent implementation of the format, so a test that reads back what it
// wrote checks the reader against something other than itself.
#ifndef WYE_ZIP_WRITER_H
#define WYE_ZIP_WRITER_H

#include "base/array.h"
#include "base/str.h"
#include "base/zip.h"

#include <string.h>

typedef struct ZipWriter {
    ByteBuf out, central;
    u32 count;
    bool zip64;         // ZIP64 end records, and sizes and offsets in ZIP64 extra fields
    u32 block_len;      // bytes of input per DEFLATE block (0: one block)
    bool stored_blocks; // DEFLATE's stored blocks rather than fixed Huffman codes
} ZipWriter;

typedef struct ZipBits {
    ByteBuf *out;
    u32 bits, count;
} ZipBits;

static inline void zw_bits(ZipBits *b, u32 value, u32 n) {
    for (u32 i = 0; i < n; i++) {
        b->bits |= ((value >> i) & 1u) << b->count;
        if (++b->count == 8) {
            array_push(b->out, (u8)b->bits);
            b->bits = b->count = 0;
        }
    }
}

// A Huffman code goes most significant bit first.
static inline void zw_code(ZipBits *b, u32 code, u32 n) {
    for (u32 i = n; i-- > 0;) zw_bits(b, (code >> i) & 1u, 1);
}

static inline void zw_flush(ZipBits *b) {
    if (b->count) zw_bits(b, 0, 8 - b->count);
}

static inline void zw_literal(ZipBits *b, u32 v) {
    if (v < 144)
        zw_code(b, 0x30 + v, 8);
    else if (v < 256)
        zw_code(b, 0x190 + v - 144, 9);
    else if (v < 280)
        zw_code(b, v - 256, 7);
    else
        zw_code(b, 0xc0 + v - 280, 8);
}

static inline void zw_match(ZipBits *b, u32 len, u32 dist) {
    static const u16 len_base[] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                   31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const u8 len_extra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                   2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const u16 dist_base[] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                    33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                    1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const u8 dist_extra[] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    u32 l = 28;
    while (len_base[l] > len) l--;
    zw_literal(b, 257 + l);
    zw_bits(b, len - len_base[l], len_extra[l]);
    u32 d = 29;
    while (dist_base[d] > dist) d--;
    zw_code(b, d, 5);
    zw_bits(b, dist - dist_base[d], dist_extra[d]);
}

static inline void zw_deflate(ByteBuf *out, Str data, u32 block_len, bool stored_blocks) {
    ZipBits b = {.out = out};
    usize step = block_len ? block_len : (data.len ? data.len : 1);
    if (stored_blocks && step > 0xffff) step = 0xffff;
    usize at = 0;
    do {
        usize end = data.len - at > step ? at + step : data.len;
        zw_bits(&b, end == data.len, 1);
        if (stored_blocks) {
            zw_bits(&b, 0, 2);
            zw_flush(&b);
            u16 n = (u16)(end - at);
            zw_bits(&b, n, 16);
            zw_bits(&b, (u16)~n, 16);
            array_append(out, (const u8 *)data.ptr + at, n);
            at = end;
            continue;
        }
        zw_bits(&b, 1, 2);
        for (usize i = at; i < end;) {
            // The longest repeat that starts in the last 4 KB, found by looking at each.
            u32 best = 0, dist = 0;
            for (usize back = 1; back <= i && back <= 4096; back++) {
                u32 n = 0;
                while (n < 258 && i + n < end && data.ptr[i + n] == data.ptr[i + n - back]) n++;
                if (n > best) best = n, dist = (u32)back;
            }
            if (best >= 3) {
                zw_match(&b, best, dist);
                i += best;
            } else {
                zw_literal(&b, (u8)data.ptr[i++]);
            }
        }
        zw_literal(&b, 256);
        at = end;
    } while (at < data.len);
    zw_flush(&b);
}

static inline void zw_u16(ByteBuf *b, u32 v) {
    array_push(b, (u8)v);
    array_push(b, (u8)(v >> 8));
}

static inline void zw_u32(ByteBuf *b, u32 v) {
    zw_u16(b, v & 0xffff);
    zw_u16(b, v >> 16);
}

static inline void zw_u64(ByteBuf *b, u64 v) {
    zw_u32(b, (u32)v);
    zw_u32(b, (u32)(v >> 32));
}

// method: 0 stored, 8 deflated. flags: written as they are (1 says encrypted).
static inline void zw_add_with(ZipWriter *w, const char *name, Str data, u16 method, u16 flags) {
    ByteBuf packed = {0};
    if (method == 8)
        zw_deflate(&packed, data, w->block_len, w->stored_blocks);
    else
        array_append(&packed, (const u8 *)data.ptr, data.len);
    u32 crc = zip_crc32(0, data.ptr, data.len);
    u64 offset = w->out.len;
    usize name_len = strlen(name);
    u32 wide = w->zip64 ? 0xffffffffu : 0;
    // A local header.
    zw_u32(&w->out, 0x04034b50);
    zw_u16(&w->out, w->zip64 ? 45 : 20);
    zw_u16(&w->out, flags);
    zw_u16(&w->out, method);
    zw_u16(&w->out, 0x6000);                           // 12:00
    zw_u16(&w->out, (u16)((44 << 9) | (3 << 5) | 15)); // 2024-03-15
    zw_u32(&w->out, crc);
    zw_u32(&w->out, wide ? wide : (u32)packed.len);
    zw_u32(&w->out, wide ? wide : (u32)data.len);
    zw_u16(&w->out, (u32)name_len);
    zw_u16(&w->out, w->zip64 ? 20 : 0);
    array_append(&w->out, (const u8 *)name, name_len);
    if (w->zip64) {
        zw_u16(&w->out, 1);
        zw_u16(&w->out, 16);
        zw_u64(&w->out, data.len);
        zw_u64(&w->out, packed.len);
    }
    array_append(&w->out, packed.items, packed.len);
    // Its entry in the central directory.
    ByteBuf *c = &w->central;
    zw_u32(c, 0x02014b50);
    zw_u16(c, 45);
    zw_u16(c, w->zip64 ? 45 : 20);
    zw_u16(c, flags);
    zw_u16(c, method);
    zw_u16(c, 0x6000);
    zw_u16(c, (u16)((44 << 9) | (3 << 5) | 15));
    zw_u32(c, crc);
    zw_u32(c, wide ? wide : (u32)packed.len);
    zw_u32(c, wide ? wide : (u32)data.len);
    zw_u16(c, (u32)name_len);
    zw_u16(c, w->zip64 ? 28 : 0);
    zw_u16(c, 0);
    zw_u16(c, 0);
    zw_u16(c, 0);
    zw_u32(c, 0);
    zw_u32(c, wide ? wide : (u32)offset);
    array_append(c, (const u8 *)name, name_len);
    if (w->zip64) {
        zw_u16(c, 1);
        zw_u16(c, 24);
        zw_u64(c, data.len);
        zw_u64(c, packed.len);
        zw_u64(c, offset);
    }
    w->count++;
    array_free(&packed);
}

static inline void zw_add(ZipWriter *w, const char *name, Str data, bool deflate) {
    zw_add_with(w, name, data, deflate ? 8 : 0, 0);
}

// The archive, in w->out, with a comment after its end record. Free it with zw_free.
static inline Str zw_finish_with_comment(ZipWriter *w, Str comment) {
    u64 cd_offset = w->out.len, cd_size = w->central.len;
    array_append(&w->out, w->central.items, w->central.len);
    if (w->zip64) {
        u64 end64 = w->out.len;
        zw_u32(&w->out, 0x06064b50);
        zw_u64(&w->out, 44);
        zw_u16(&w->out, 45);
        zw_u16(&w->out, 45);
        zw_u32(&w->out, 0);
        zw_u32(&w->out, 0);
        zw_u64(&w->out, w->count);
        zw_u64(&w->out, w->count);
        zw_u64(&w->out, cd_size);
        zw_u64(&w->out, cd_offset);
        zw_u32(&w->out, 0x07064b50);
        zw_u32(&w->out, 0);
        zw_u64(&w->out, end64);
        zw_u32(&w->out, 1);
    }
    zw_u32(&w->out, 0x06054b50);
    zw_u16(&w->out, 0);
    zw_u16(&w->out, 0);
    zw_u16(&w->out, w->zip64 ? 0xffff : w->count);
    zw_u16(&w->out, w->zip64 ? 0xffff : w->count);
    zw_u32(&w->out, w->zip64 ? 0xffffffffu : (u32)cd_size);
    zw_u32(&w->out, w->zip64 ? 0xffffffffu : (u32)cd_offset);
    zw_u16(&w->out, (u32)comment.len);
    array_append(&w->out, (const u8 *)comment.ptr, comment.len);
    return (Str){(const char *)w->out.items, w->out.len};
}

static inline Str zw_finish(ZipWriter *w) {
    return zw_finish_with_comment(w, S(""));
}

static inline void zw_free(ZipWriter *w) {
    array_free(&w->out);
    array_free(&w->central);
}

#endif
