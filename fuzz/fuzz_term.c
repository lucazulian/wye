// Terminal emulator on arbitrary bytes, fed in pieces with resizes in between.
#include "base/array.h"
#include "term/term.h"

#include <string.h>

static u64 g_replies;

static void on_write(void *user, const u8 *data, usize len) {
    UNUSED(user);
    ASSERT(data && len > 0 && len < 128);
    g_replies++;
}

static void on_title(void *user, Str title) {
    UNUSED(user);
    ASSERT(title.len <= 4096);
    for (usize i = 0; i < title.len; i++) ASSERT((u8)title.ptr[i] >= 0x20);
}

static void on_bell(void *user) {
    UNUSED(user);
}

static void check(const Term *t, ByteBuf *text) {
    u32 cols = term_cols(t), rows = term_rows(t);
    ASSERT(cols >= 1 && rows >= 1);
    u32 cx, cy;
    bool visible;
    term_cursor(t, &cx, &cy, &visible);
    ASSERT(cx < cols && cy < rows);
    ASSERT(term_cursor_shape(t) <= 6);
    u32 mouse = term_mouse_mode(t);
    ASSERT(mouse == 0 || mouse == 1000 || mouse == 1002 || mouse == 1003);
    i32 history = (i32)term_scrollback_count(t);
    if (term_alt_screen(t)) ASSERT(history == 0);
    ASSERT(term_row(t, -history - 1) == NULL);
    ASSERT(term_row(t, (i32)rows) == NULL);
    for (i32 r = -history; r < (i32)rows; r++) {
        const TermCell *row = term_row(t, r);
        ASSERT(row);
        for (u32 x = 0; x < cols; x++) {
            const TermCell *c = &row[x];
            ASSERT(c->cp <= 0x10FFFF && (c->cp < 0xD800 || c->cp > 0xDFFF));
            ASSERT(c->cp == 0 || c->cp >= 0x20);
            ASSERT(c->fg.kind <= 2 && c->bg.kind <= 2);
            // Wide cells come in pairs: head then tail, never alone.
            bool head = c->attrs & TERM_WIDE, tail = c->attrs & TERM_WIDE_TAIL;
            ASSERT(!(head && tail));
            if (head) ASSERT(c->cp && x + 1 < cols && (row[x + 1].attrs & TERM_WIDE_TAIL));
            if (tail) ASSERT(c->cp == 0 && x > 0 && (row[x - 1].attrs & TERM_WIDE));
            if (c->combining[1]) ASSERT(c->combining[0]);
            if (c->combining[0]) ASSERT(c->cp && !tail);
            // A cell a picture lies over names one the terminal still holds, at a cell of it.
            TermImage im;
            if (c->image) {
                ASSERT(term_image(t, c->image, &im));
                ASSERT(im.rgba && im.width >= 1 && im.height >= 1);
                ASSERT(c->image_col < im.cols + 1 && c->image_row < im.rows + 1);
            }
        }
    }
    // Every match of a search is inside what the terminal holds, and in order.
    TermMatches found = {0};
    static const char *const k_needles[] = {"a", "x.", "[a-z]+", "\xe4\xb8\xad", "(", " "};
    static u32 next;
    const char *needle = k_needles[next++ % ARRAY_LEN(k_needles)];
    bool ok = term_search(t, str_from_cstr(needle), next & 7, 50, &found, NULL);
    ASSERT(ok || (next & 4));
    ASSERT(found.len <= 50);
    for (usize i = 0; i < found.len; i++) {
        TermMatch m = found.items[i];
        ASSERT(m.row >= -history && m.end_row < (i32)rows && m.col < cols && m.end_col < cols);
        ASSERT(m.row < m.end_row || (m.row == m.end_row && m.col <= m.end_col));
        if (i) {
            TermMatch prev = found.items[i - 1];
            ASSERT(prev.row < m.row || (prev.row == m.row && prev.col < m.col));
        }
    }
    array_free(&found);
    array_clear(text);
    term_copy_text(t, -history, 0, (i32)rows - 1, cols - 1, text);
    // At most 3 code points of 4 bytes per cell, plus a newline per row.
    ASSERT(text->len <= ((usize)history + rows) * ((usize)cols * 12 + 1));
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size < 3) return 0;
    TermCallbacks cb = {NULL, on_write, on_title, on_bell};
    Term *t = term_new(1 + data[0] % 24, 1 + data[1] % 10, data[2] % 12, cb);
    ByteBuf text = {0};
    usize off = 3;
    u64 gen = term_generation(t);
    while (off < size) {
        u8 op = data[off++];
        // Pieces of picture sequences, which random bytes would almost never spell.
        static const char *const k_pieces[] = {"\x1bPq",
                                               "\x1bP0;1q",
                                               "\x1bP;;9q\"1;1;30;20",
                                               "#1;2;50;0;100",
                                               "#2;1;120;50;100",
                                               "!12~",
                                               "~~@?$-",
                                               "\x1b\\",
                                               "\x1b_Ga=T,f=24,s=2,v=2;AAAAAAAAAAAAAAAA",
                                               "\x1b_Ga=t,i=3,f=32,s=1,v=1,m=1;",
                                               "AAAAAA==",
                                               "\x1b_Gm=0;",
                                               "\x1b_Ga=p,i=3,c=3,r=2,C=1",
                                               "\x1b_Ga=d,d=A",
                                               "\x1b_Ga=q,i=9,s=1,v=1;AAAA",
                                               "\x1b_Ga=T,f=100,o=z;eJw="};
        if (op >= 0xE0 && op < 0xF0) {
            const char *piece = k_pieces[op & 15];
            term_feed(t, (const u8 *)piece, strlen(piece));
            if ((op & 7) == 7) term_set_cell_size(t, 1 + op, 2 + op / 4);
            continue;
        }
        if (op >= 0xF0 && size - off >= 2) {
            term_resize(t, data[off] % 28, data[off + 1] % 12);
            off += 2;
            check(t, &text);
        }
        // Piece sizes from 0 to 62, skewed small so sequences get split a lot.
        usize len = (op & 3) == 0 ? (usize)(op >> 2) : (usize)(op & 7);
        len = MIN(len, size - off);
        term_feed(t, data + off, len);
        off += len;
        ASSERT(term_generation(t) >= gen);
        gen = term_generation(t);
    }
    check(t, &text);
    // A hard reset from any state must give back a blank, usable terminal.
    term_feed(t,
              (const u8 *)"\x18\x1b\\\x1b"
                          "c",
              5);
    check(t, &text);
    ASSERT(text.len + 1 == term_rows(t));
    array_free(&text);
    term_free(t);
    return 0;
}
