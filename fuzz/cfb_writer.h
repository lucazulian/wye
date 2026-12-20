// A small writer of compound files ([MS-CFB], version 3: 512-byte sectors) for the tests and
// the fuzz target of the Office 97-2003 readers: named streams in the root storage, those under
// 4096 bytes in the mini stream as the format wants, the others in sectors of their own.
#ifndef WYE_CFB_WRITER_H
#define WYE_CFB_WRITER_H

#include "base/array.h"
#include "base/str.h"

#include <stdlib.h>
#include <string.h>

#define CFBW_MAX 8
#define CFBW_END 0xfffffffeu
#define CFBW_FREE 0xffffffffu
#define CFBW_FATSECT 0xfffffffdu

typedef struct CfbWriter {
    const char *names[CFBW_MAX];
    Str data[CFBW_MAX];
    u32 count;
    ByteBuf out;
} CfbWriter;

static inline void cfbw_add(CfbWriter *w, const char *name, Str data) {
    if (w->count < CFBW_MAX) w->names[w->count] = name, w->data[w->count++] = data;
}

static inline void cfbw_put32(u8 *p, u32 v) {
    p[0] = (u8)v, p[1] = (u8)(v >> 8), p[2] = (u8)(v >> 16), p[3] = (u8)(v >> 24);
}

static inline void cfbw_entry(u8 *e, const char *name, u8 type, u32 child, u32 right, u32 start,
                              u32 size) {
    memset(e, 0, 128);
    usize n = strlen(name);
    for (usize i = 0; i < n && i < 31; i++) e[i * 2] = (u8)name[i];
    e[0x40] = (u8)((MIN(n, 31u) + 1) * 2);
    e[0x42] = type;
    e[0x43] = 1; // black
    cfbw_put32(e + 0x44, CFBW_FREE);
    cfbw_put32(e + 0x48, right);
    cfbw_put32(e + 0x4c, child);
    cfbw_put32(e + 0x74, start);
    cfbw_put32(e + 0x78, size);
}

// Bytes in sectors of their own, chained in the FAT; the first sector, or none.
static inline u32 cfbw_chain(U32Array *fat, ByteBuf *body, const u8 *bytes, usize n) {
    u32 count = (u32)((n + 511) / 512), first = count ? (u32)fat->len : CFBW_END;
    for (u32 k = 0; k < count; k++) {
        u32 next = k + 1 < count ? (u32)fat->len + 1 : CFBW_END;
        array_push(fat, next);
    }
    array_append(body, bytes, n);
    while (body->len % 512) array_push(body, 0);
    return first;
}

// The file, in w->out. Free it with cfbw_free.
static inline Str cfbw_finish(CfbWriter *w) {
    // The small streams, one after another in the mini stream, 64 bytes a mini sector.
    ByteBuf mini = {0};
    U32Array mini_fat = {0};
    u32 start[CFBW_MAX];
    for (u32 i = 0; i < w->count; i++) {
        start[i] = CFBW_END;
        if (w->data[i].len >= 4096 || !w->data[i].len) continue;
        u32 first = (u32)mini_fat.len, n = (u32)((w->data[i].len + 63) / 64);
        start[i] = first;
        for (u32 k = 0; k < n; k++) array_push(&mini_fat, k + 1 < n ? first + k + 1 : CFBW_END);
        array_append(&mini, (const u8 *)w->data[i].ptr, w->data[i].len);
        while (mini.len % 64) array_push(&mini, 0);
    }
    // The sectors, in order: directory, mini FAT, mini stream, the large streams, the FAT.
    U32Array fat = {0};
    ByteBuf body = {0};
    u32 dir_entries = w->count + 1;
    u8 *dir = calloc(1, ((dir_entries * 128 + 511) / 512) * 512);
    usize dir_len = ((dir_entries * 128 + 511) / 512) * 512;
    u32 dir_start, mini_fat_start, mini_start;
    // The directory's place first; its content is written once the starts are known.
    dir_start = cfbw_chain(&fat, &body, dir, dir_len);
    ByteBuf mf = {0};
    for (usize i = 0; i < mini_fat.len; i++) {
        u8 b[4];
        cfbw_put32(b, mini_fat.items[i]);
        array_append(&mf, b, 4);
    }
    while (mf.len % 512) array_push(&mf, 0xff);
    mini_fat_start = cfbw_chain(&fat, &body, mf.items, mf.len);
    mini_start = cfbw_chain(&fat, &body, mini.items, mini.len);
    for (u32 i = 0; i < w->count; i++)
        if (w->data[i].len >= 4096)
            start[i] = cfbw_chain(&fat, &body, (const u8 *)w->data[i].ptr, w->data[i].len);
    // The FAT's own sectors at the end: as many as it takes to hold every entry, theirs too.
    u32 fat_sectors = 1;
    while ((fat.len + fat_sectors) > fat_sectors * 128u) fat_sectors++;
    u32 fat_first = (u32)fat.len;
    for (u32 i = 0; i < fat_sectors; i++) array_push(&fat, CFBW_FATSECT);
    while (fat.len % 128) array_push(&fat, CFBW_FREE);
    // The directory: the root, then each stream as the right sibling of the one before.
    cfbw_entry(dir, "Root Entry", 5, w->count ? 1 : CFBW_FREE, CFBW_FREE,
               mini.len ? mini_start : CFBW_END, (u32)mini.len);
    for (u32 i = 0; i < w->count; i++)
        cfbw_entry(dir + (i + 1) * 128, w->names[i], 2, CFBW_FREE,
                   i + 1 < w->count ? i + 2 : CFBW_FREE, start[i], (u32)w->data[i].len);
    memcpy(body.items + (usize)dir_start * 512, dir, dir_len);
    u8 h[512];
    memset(h, 0, sizeof h);
    memcpy(h, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8);
    h[0x18] = 0x3e, h[0x1a] = 3, h[0x1c] = 0xfe, h[0x1d] = 0xff, h[0x1e] = 9, h[0x20] = 6;
    cfbw_put32(h + 0x2c, fat_sectors);
    cfbw_put32(h + 0x30, dir_start);
    cfbw_put32(h + 0x38, 4096);
    cfbw_put32(h + 0x3c, mini_fat.len ? mini_fat_start : CFBW_END);
    cfbw_put32(h + 0x40, (u32)(mf.len / 512));
    cfbw_put32(h + 0x44, CFBW_END);
    for (u32 i = 0; i < 109; i++)
        cfbw_put32(h + 0x4c + i * 4, i < fat_sectors ? fat_first + i : CFBW_FREE);
    array_append(&w->out, h, 512);
    array_append(&w->out, body.items, body.len);
    for (usize i = 0; i < fat.len; i++) {
        u8 b[4];
        cfbw_put32(b, fat.items[i]);
        array_append(&w->out, b, 4);
    }
    free(dir);
    array_free(&mini);
    array_free(&mini_fat);
    array_free(&fat);
    array_free(&body);
    array_free(&mf);
    return (Str){(const char *)w->out.items, w->out.len};
}

static inline void cfbw_free(CfbWriter *w) {
    array_free(&w->out);
}

#endif
