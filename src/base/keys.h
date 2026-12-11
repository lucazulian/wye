// base/keys: the codes of keys and modifiers, and the names keymap.json and scripts give them.
// Plain numbers: the window makes them from what the system reports, and the keymap, the
// terminal's encoder and the keystrokes overlay read them without knowing a window exists.
#ifndef WYE_KEYS_H
#define WYE_KEYS_H

#include "base/str.h"

// Printable keys use their lowercase ASCII code; the rest are listed here.
typedef enum Key {
    KEY_UNKNOWN = 0,
    KEY_BACKSPACE = 8,
    KEY_TAB = 9,
    KEY_ENTER = 13,
    KEY_ESCAPE = 27,
    KEY_DELETE = 127,
    KEY_LEFT = 256,
    KEY_RIGHT,
    KEY_UP,
    KEY_DOWN,
    KEY_PAGE_UP,
    KEY_PAGE_DOWN,
    KEY_HOME,
    KEY_END,
    KEY_F1,
    KEY_F2,
    KEY_F3,
    KEY_F4,
    KEY_F5,
    KEY_F6,
    KEY_F7,
    KEY_F8,
    KEY_F9,
    KEY_F10,
    KEY_F11,
    KEY_F12,
} Key;

enum { MOD_SHIFT = 1, MOD_CTRL = 2, MOD_ALT = 4, MOD_SUPER = 8 };

// The key a name stands for: "left", "pageup", "f5", "space", or one character for the key
// that types it. KEY_UNKNOWN when it names none.
u32 key_from_name(Str name);
// The name of a key, terminated, into `out`. False when the key has none.
bool key_to_name(u32 key, char *out, usize cap);

#endif
