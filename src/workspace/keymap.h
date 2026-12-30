// workspace/keymap: what a key binding's keys are, the keymaps of other editors, and
// keymap.json changed in its text.
//
// A binding's keys are one press or a sequence of them, "cmd-k cmd-s": keymap_parse_keys reads
// them and keymap_keys_text writes them back the one way Wye writes them. A base keymap is a
// table of bindings that follow another editor's keys, put between the person's own and Wye's
// defaults by the setting "base_keymap". keymap_set writes one binding into the text of a
// keymap.json and leaves every other byte as the person wrote it.
#ifndef WYE_KEYMAP_H
#define WYE_KEYMAP_H

#include "workspace/config.h"

#define KEY_SEQUENCE_MAX 4

typedef struct KeyPress {
    u32 mods, key;
} KeyPress;

// Reads "cmd-shift-p", or presses separated by one space, into `out`, which holds
// KEY_SEQUENCE_MAX of them. Returns how many, or 0 when the text is not keys: an unknown
// modifier or key, an empty press, more presses than a sequence holds.
u32 keymap_parse_keys(Str keys, KeyPress *out);

// The presses as keymap.json writes them: modifiers as ctrl, alt, shift, cmd, in that order,
// then the key's name. False when a key has no name or the text does not fit.
bool keymap_keys_text(const KeyPress *presses, u32 count, char *out, usize cap);

// The base keymaps "base_keymap" can name, besides "wye" for none.
u32 keymap_base_count(void);
const char *keymap_base_name(u32 index);
// The bindings of one, in the order they are looked up; NULL for a name that is none.
const KeyBinding *keymap_base(const char *name, u32 *count);

// Writes a binding into the text of a keymap.json: in the group of `context` ("" for the
// groups without one), `keys` runs `action`. An empty action writes null, which unbinds the
// keys; `remove` takes the keys out of that group instead. A group is added at the end of
// the file when none has the context, and an empty text becomes a file with one. Returns
// false with *error when the text does not parse or is not an array.
bool keymap_set(Str text, Str context, Str keys, Str action, bool remove, Arena *arena, Str *out,
                Str *error);

#endif
