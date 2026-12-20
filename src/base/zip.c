#include "base/zip.h"

#include "base/inflate.h"

#include <string.h>

#define SIG_LOCAL 0x04034b50u
#define SIG_CENTRAL 0x02014b50u
#define SIG_END 0x06054b50u
#define SIG_END64 0x06064b50u
#define SIG_LOCATOR64 0x07064b50u

#define END_LEN 22
#define LOCATOR64_LEN 20
#define END64_LEN 56
#define CENTRAL_LEN 46
#define LOCAL_LEN 30
#define COMMENT_MAX 0xffff

static u16 le16(const u8 *p) {
    return (u16)(p[0] | p[1] << 8);
}

static u32 le32(const u8 *p) {
    return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static u64 le64(const u8 *p) {
    return (u64)le32(p) | (u64)le32(p + 4) << 32;
}

static bool fail(Str *error, const char *why) {
    *error = str_from_cstr(why);
    return false;
}

bool zip_is(Str data) {
    return data.len >= 4 && (le32((const u8 *)data.ptr) == SIG_LOCAL ||
                             (data.len >= END_LEN && le32((const u8 *)data.ptr) == SIG_END));
}

// The end of central directory record: the last one whose comment fits in what follows it.
static bool find_end(Str data, usize *at) {
    if (data.len < END_LEN) return false;
    const u8 *d = (const u8 *)data.ptr;
    usize last = data.len - END_LEN;
    usize first = last > COMMENT_MAX ? last - COMMENT_MAX : 0;
    for (usize i = last + 1; i-- > first;) {
        if (le32(d + i) != SIG_END) continue;
        if (le16(d + i + 20) <= data.len - i - END_LEN) {
            *at = i;
            return true;
        }
    }
    return false;
}

// Where the central directory is and how many entries it holds, from the end record and, for
// a ZIP64 archive, the ZIP64 end record its locator points to.
static bool read_end(Str data, u64 *entries, u64 *cd_offset, u64 *cd_size, Str *error) {
    usize end;
    if (!find_end(data, &end)) return fail(error, "it has no end of central directory");
    const u8 *d = (const u8 *)data.ptr, *e = d + end;
    if (le16(e + 4) != 0 || le16(e + 6) != 0) return fail(error, "it spans several disks");
    *entries = le16(e + 10);
    *cd_size = le32(e + 12);
    *cd_offset = le32(e + 16);
    if (end < LOCATOR64_LEN || le32(e - LOCATOR64_LEN) != SIG_LOCATOR64) return true;
    const u8 *loc = e - LOCATOR64_LEN;
    u64 at = le64(loc + 8);
    if (le32(loc + 16) > 1) return fail(error, "it spans several disks");
    if (at > end - LOCATOR64_LEN || end - LOCATOR64_LEN - at < END64_LEN ||
        le32(d + at) != SIG_END64)
        return fail(error, "its ZIP64 end record is missing");
    const u8 *e64 = d + at;
    if (le32(e64 + 16) != 0 || le32(e64 + 20) != 0) return fail(error, "it spans several disks");
    *entries = le64(e64 + 32);
    *cd_size = le64(e64 + 40);
    *cd_offset = le64(e64 + 48);
    return true;
}

// The ZIP64 extended information extra field gives, in this order, the values the entry's own
// fields could not hold: those written as all ones.
static bool read_zip64_extra(const u8 *x, usize len, ZipEntry *e, bool wide_size, bool wide_packed,
                             bool wide_offset) {
    while (len >= 4) {
        u16 id = le16(x), n = le16(x + 2);
        if (n > len - 4) return false;
        if (id == 1) {
            const u8 *v = x + 4;
            usize left = n;
            u64 *fields[3] = {wide_size ? &e->size : NULL, wide_packed ? &e->packed : NULL,
                              wide_offset ? &e->offset : NULL};
            for (int i = 0; i < 3; i++) {
                if (!fields[i]) continue;
                if (left < 8) return false;
                *fields[i] = le64(v);
                v += 8;
                left -= 8;
            }
            return true;
        }
        x += 4 + n;
        len -= 4 + n;
    }
    return !wide_size && !wide_packed && !wide_offset;
}

bool zip_open(Zip *zip, Arena *arena, Str data, Str *error) {
    *zip = (Zip){.data = data};
    u64 count, cd_offset, cd_size;
    if (!read_end(data, &count, &cd_offset, &cd_size, error)) return false;
    if (cd_offset > data.len || cd_size > data.len - cd_offset)
        return fail(error, "its central directory is outside the file");
    if (count > ZIP_MAX_ENTRIES) return fail(error, "it has too many entries");
    if (count > cd_size / CENTRAL_LEN) return fail(error, "its central directory is cut short");
    const u8 *p = (const u8 *)data.ptr + cd_offset;
    usize left = (usize)cd_size;
    zip->entries = arena_alloc_n(arena, ZipEntry, count ? count : 1);
    for (u64 i = 0; i < count; i++) {
        if (left < CENTRAL_LEN || le32(p) != SIG_CENTRAL)
            return fail(error, "its central directory is malformed");
        usize name_len = le16(p + 28), extra_len = le16(p + 30), comment_len = le16(p + 32);
        usize len = CENTRAL_LEN + name_len + extra_len + comment_len;
        if (len > left) return fail(error, "its central directory is cut short");
        if (le16(p + 34) != 0 && le16(p + 34) != 0xffff)
            return fail(error, "it spans several disks");
        ZipEntry e = {
            .name = {(const char *)p + CENTRAL_LEN, name_len},
            .flags = le16(p + 8),
            .method = le16(p + 10),
            .time = le16(p + 12),
            .date = le16(p + 14),
            .crc = le32(p + 16),
            .packed = le32(p + 20),
            .size = le32(p + 24),
            .offset = le32(p + 42),
        };
        if (!read_zip64_extra(p + CENTRAL_LEN + name_len, extra_len, &e, e.size == 0xffffffffu,
                              e.packed == 0xffffffffu, e.offset == 0xffffffffu))
            return fail(error, "an entry's ZIP64 sizes are missing");
        zip->entries[zip->count++] = e;
        p += len;
        left -= len;
    }
    return true;
}

const ZipEntry *zip_find(const Zip *zip, Str name) {
    for (u32 i = 0; i < zip->count; i++)
        if (str_eq(zip->entries[i].name, name)) return &zip->entries[i];
    return NULL;
}

bool zip_entry_is_dir(const ZipEntry *e) {
    return e->name.len && e->name.ptr[e->name.len - 1] == '/';
}

bool zip_entry_encrypted(const ZipEntry *e) {
    return e->flags & 1;
}

Str zip_entry_time(Arena *arena, const ZipEntry *e) {
    return str_fmt(arena, "%04u-%02u-%02u %02u:%02u", 1980u + (e->date >> 9), (e->date >> 5) & 15u,
                   e->date & 31u, e->time >> 11, (e->time >> 5) & 63u);
}

bool zip_read(Zip *zip, const ZipEntry *e, Arena *arena, u64 max, Str *out, Str *error) {
    *out = S("");
    if (zip_entry_encrypted(e)) return fail(error, "it is encrypted");
    if (e->method != 0 && e->method != 8)
        return fail(error, "it is compressed in a way other than DEFLATE");
    if (e->size > max) return fail(error, "it is too large");
    if (e->size > ZIP_MAX_TOTAL - zip->inflated)
        return fail(error, "the archive inflates to too much");
    if (e->method == 0 ? e->size != e->packed : e->size / ZIP_MAX_RATIO > e->packed)
        return fail(error, "its sizes do not agree");
    const u8 *d = (const u8 *)zip->data.ptr;
    usize len = zip->data.len;
    if (e->offset > len || len - e->offset < LOCAL_LEN || le32(d + e->offset) != SIG_LOCAL)
        return fail(error, "its local header is missing");
    u64 start = e->offset + LOCAL_LEN + le16(d + e->offset + 26) + le16(d + e->offset + 28);
    if (start > len || e->packed > len - start) return fail(error, "its data is cut short");
    u8 *bytes = arena_push(arena, e->size ? (usize)e->size : 1, 1);
    Str packed = {(const char *)d + start, (usize)e->packed};
    if (e->method == 0)
        memcpy(bytes, packed.ptr, (usize)e->size);
    else if (!inflate_raw(packed, bytes, (usize)e->size))
        return fail(error, "its compressed data is malformed");
    if (zip_crc32(0, bytes, (usize)e->size) != e->crc) return fail(error, "its CRC does not match");
    zip->inflated += e->size;
    *out = (Str){(const char *)bytes, (usize)e->size};
    return true;
}

u32 zip_crc32(u32 crc, const void *data, usize n) {
    // A nibble at a time: a table of 16 is fast enough and needs no setup.
    static const u32 k_crc[16] = {0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
                                  0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
                                  0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
                                  0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c};
    const u8 *p = data;
    crc = ~crc;
    for (usize i = 0; i < n; i++) {
        crc = (crc >> 4) ^ k_crc[(crc ^ p[i]) & 15];
        crc = (crc >> 4) ^ k_crc[(crc ^ (p[i] >> 4)) & 15];
    }
    return ~crc;
}
