// term/keys: what a terminal sends for a key press.
#ifndef WYE_TERM_KEYS_H
#define WYE_TERM_KEYS_H

#include "base/base.h"

#define TERM_KEY_MAX 16

// Key codes and modifiers of base/keys.h. Returns the length, 0 when
// the key sends nothing by itself (its text follows as an input event).
// alt_is_meta: Alt with a printable key sends Escape and the key; false where Alt types
// characters of its own (os_alt_types_text), which then arrive as text.
u32 term_encode_key(u32 key, u32 mods, bool app_cursor_keys, bool alt_is_meta,
                    char out[TERM_KEY_MAX]);
// A mouse report. button: 0 left, 1 middle, 2 right, 64 and 65 the wheel;
// motion adds 32. Cells count from 0.
u32 term_encode_mouse(u32 button, bool press, u32 mods, u32 col, u32 row, bool sgr, char out[32]);

#endif
