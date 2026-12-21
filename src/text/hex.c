#include "text/hex.h"

void hex_init(HexDoc *h, Str bytes) {
    *h = (HexDoc){0};
    array_append(&h->bytes, (const u8 *)bytes.ptr, bytes.len);
}

void hex_free(HexDoc *h) {
    array_free(&h->bytes); // mutate: ignore (a leak: LeakSanitizer sees it on Linux, not on macOS)
    array_free(&h->undo);  // mutate: ignore (the same)
    array_free(&h->redo);  // mutate: ignore (the same)
    *h = (HexDoc){0};
}

bool hex_modified(const HexDoc *h) {
    return h->saved != (i64)h->undo.len;
}

void hex_mark_saved(HexDoc *h) {
    h->saved = (i64)h->undo.len;
}

void hex_move_to(HexDoc *h, u64 at) {
    h->cursor = h->bytes.len ? MIN(at, (u64)h->bytes.len - 1) : 0;
    h->low = false;
}

void hex_move(HexDoc *h, i64 delta) {
    // In unsigned arithmetic 0 - delta is how far back a negative delta goes, INT64_MIN too.
    // With a delta of 0 either way leaves the cursor where it is.
    bool back = delta < 0; // mutate: ignore (0 moves by nothing either way)
    u64 by = back ? 0 - (u64)delta : (u64)delta;
    hex_move_to(h, back ? h->cursor - MIN(by, h->cursor)
                        : h->cursor + MIN(by, UINT64_MAX - h->cursor));
}

void hex_set_text_column(HexDoc *h, bool text) {
    h->text = text;
    h->low = false;
}

static int digit_value(u32 c) {
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
    return -1;
}

// Sets the byte at the cursor; a second digit of the same byte is part of the first's change.
static void set_byte(HexDoc *h, u8 value, bool same_change) {
    u8 *b = &h->bytes.items[h->cursor];
    // Not into a change that is part of what was saved: that one stays as it was saved.
    if (same_change && h->undo.len && h->undo.items[h->undo.len - 1].at == h->cursor &&
        h->saved != (i64)h->undo.len) {
        h->undo.items[h->undo.len - 1].after = value;
    } else {
        // A new change: what was undone can no longer come back, nor a saved state past it.
        if (h->saved > (i64)h->undo.len) h->saved = -1;
        HexEdit e = {h->cursor, *b, value};
        array_push(&h->undo, e);
    }
    array_clear(&h->redo);
    *b = value;
}

bool hex_type(HexDoc *h, u32 codepoint) {
    if (!h->bytes.len) return false;
    if (h->text) {
        if (codepoint < 0x20 || codepoint > 0x7e) return false;
        set_byte(h, (u8)codepoint, false);
        hex_move(h, 1);
        return true;
    }
    int d = digit_value(codepoint);
    if (d < 0) return false;
    u8 old = h->bytes.items[h->cursor];
    if (!h->low) {
        set_byte(h, (u8)((d << 4) | (old & 0x0f)), false);
        h->low = true;
        return true;
    }
    set_byte(h, (u8)((old & 0xf0) | d), true);
    hex_move(h, 1); // on the last byte it stays, at the byte's first digit
    return true;
}

bool hex_undo(HexDoc *h) {
    if (!h->undo.len) return false;
    HexEdit e = h->undo.items[--h->undo.len];
    h->bytes.items[e.at] = e.before;
    array_push(&h->redo, e);
    hex_move_to(h, e.at);
    return true;
}

bool hex_redo(HexDoc *h) {
    if (!h->redo.len) return false;
    HexEdit e = h->redo.items[--h->redo.len];
    h->bytes.items[e.at] = e.after;
    array_push(&h->undo, e);
    hex_move_to(h, e.at);
    return true;
}

bool hex_parse_offset(Str text, u64 *out) {
    text = str_trim(text);
    bool hex = false;
    if (str_starts_with(text, S("0x")) || str_starts_with(text, S("0X"))) {
        hex = true;
        text = str_sub(text, 2, text.len);
    } else if (str_ends_with(text, S("h")) || str_ends_with(text, S("H"))) {
        hex = true;
        text.len--;
    }
    if (!text.len || text.len > (hex ? 16u : 19u)) return false;
    u64 v = 0;
    for (usize i = 0; i < text.len; i++) {
        int d = digit_value((u8)text.ptr[i]);
        if (d < 0 || (!hex && d > 9)) return false;
        v = v * (hex ? 16 : 10) + (u64)d;
    }
    if (v > (u64)INT64_MAX) return false;
    *out = v;
    return true;
}

char hex_shown_char(u8 byte) {
    return byte >= 0x20 && byte <= 0x7e ? (char)byte : '.';
}
