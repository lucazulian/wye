// text/hex: a file's bytes edited one at a time, as a hex editor shows them: a cursor on a
// byte, in the column of hexadecimal digits or in the column of characters; typing overwrites
// (two digits make a byte, a character is its own byte); undo and redo go byte by byte. Bytes
// are neither inserted nor removed: the file keeps its length.
//
// The bytes are whatever a file holds: nothing here interprets them.
#ifndef WYE_HEX_H
#define WYE_HEX_H

#include "base/array.h"
#include "base/str.h"

// One byte changed: what it was and what it became.
typedef struct HexEdit {
    u64 at;
    u8 before, after;
} HexEdit;

typedef struct HexDoc {
    ByteBuf bytes;
    Array(HexEdit) undo, redo;
    i64 saved;  // undo.len when the bytes were last saved; -1 when that state is gone
    u64 cursor; // the byte the cursor is on; 0 in an empty file
    bool low;   // in the digits: the next one is the byte's second
    bool text;  // the cursor is in the column of characters
} HexDoc;

// Starts with a copy of `bytes`, saved as they are.
void hex_init(HexDoc *h, Str bytes);
void hex_free(HexDoc *h);

// Whether the bytes differ from those last saved, by the edits made since.
bool hex_modified(const HexDoc *h);
void hex_mark_saved(HexDoc *h);

// The cursor on a byte (clamped to the last one), at its first digit.
void hex_move_to(HexDoc *h, u64 at);
// The cursor `delta` bytes on (negative: back), clamped to the file.
void hex_move(HexDoc *h, i64 delta);
// The column the cursor is in, and typing goes to.
void hex_set_text_column(HexDoc *h, bool text);

// What a typed character does: in the digits, a hexadecimal digit sets half of the byte (the
// cursor moves on after the second); in the characters, a printable ASCII character becomes
// the byte, and the cursor moves on. False when it changes nothing (another character, or an
// empty file).
bool hex_type(HexDoc *h, u32 codepoint);

// Takes back the last change, or brings it back; the cursor goes to its byte. False when there
// is none.
bool hex_undo(HexDoc *h);
bool hex_redo(HexDoc *h);

// An offset as a person writes it: decimal ("4096"), or hexadecimal with 0x ("0x1000") or an
// h after it ("1000h"). False for anything else, or past 2^63.
bool hex_parse_offset(Str text, u64 *out);

// How a byte shows in the column of characters: itself when it is printable ASCII, else '.'.
char hex_shown_char(u8 byte);

#endif
