// Records of a receipt of the Agenzia delle Entrate (office/receipt.h), for the tests: a
// protocol, a type and blank fields to column 160, then each line after its mark in a piece of
// 80 characters, and the end mark F. Padded, the record is 2000 characters long, as the
// Agenzia writes it; not padded, it stops after the F, as some copies of it do.
#ifndef WYE_RECEIPT_WRITER_H
#define WYE_RECEIPT_WRITER_H

#include "base/arena.h"
#include "base/str.h"

#include <string.h>

static Str receipt_record(Arena *a, char type, char mark, const char *const *lines, usize count,
                          bool padded) {
    usize len = 160 + (count + 1) * 80;
    if (padded && len < 2000) len = 2000;
    char *r = arena_push(a, len, 1);
    memset(r, ' ', len);
    memcpy(r, "26011523410211165", 17);
    r[17] = type;
    for (usize i = 0; i < count; i++) {
        char *piece = r + 160 + i * 80;
        piece[0] = mark;
        memcpy(piece + 1, lines[i], strlen(lines[i])); // at most 79 bytes, as the caller writes
    }
    r[160 + count * 80] = 'F';
    return (Str){r, padded ? len : 160 + count * 80 + 1};
}

#endif
