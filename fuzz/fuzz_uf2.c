// UF2 files and what a bootloader drive says of itself, on arbitrary bytes. A file is tried as
// it comes and again with the marks of every block put right, so that the checks behind
// them are reached; what is accepted must add up.
#include "base/arena.h"
#include "base/array.h"
#include "device/uf2.h"

#include <string.h>

static void put32(u8 *p, u32 v) {
    p[0] = (u8)v, p[1] = (u8)(v >> 8), p[2] = (u8)(v >> 16), p[3] = (u8)(v >> 24);
}

static void check(Str file) {
    Uf2Info info;
    const char *why = NULL;
    if (!uf2_check(file, &info, &why)) {
        ASSERT(why && *why);
        return;
    }
    ASSERT(info.blocks == file.len / UF2_BLOCK && file.len % UF2_BLOCK == 0);
    ASSERT(info.flash >= 1 && info.flash <= info.blocks);
    ASSERT(info.bytes <= (u64)info.flash * UF2_MAX_PAYLOAD);
    ASSERT(info.first <= info.last);
    ASSERT((u64)info.last - info.first <= UINT32_MAX);
    if (info.has_family) uf2_family_name(info.family);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    check((Str){(const char *)data, size});

    usize blocks = size / UF2_BLOCK;
    if (blocks) {
        u8 *fixed = malloc(blocks * UF2_BLOCK);
        ASSERT(fixed);
        memcpy(fixed, data, blocks * UF2_BLOCK);
        for (usize i = 0; i < blocks; i++) {
            u8 *b = fixed + i * UF2_BLOCK;
            put32(b, 0x0A324655);
            put32(b + 4, 0x9E5D5157);
            put32(b + UF2_BLOCK - 4, 0x0AB16F30);
        }
        check((Str){(const char *)fixed, blocks * UF2_BLOCK});
        free(fixed);
    }

    Uf2Volume v;
    memset(&v, 0xff, sizeof v);
    uf2_read_info((Str){(const char *)data, size}, &v);
    const char *texts[] = {v.board, v.model};
    for (usize i = 0; i < 2; i++) {
        usize len = strnlen(texts[i], sizeof v.board);
        ASSERT(len < sizeof v.board);
        for (usize k = 0; k < len; k++) ASSERT(texts[i][k] >= 0x20 && texts[i][k] < 0x7f);
    }
    return 0;
}
