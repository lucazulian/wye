#include "base/keys.h"

#include <stdio.h>

static const struct {
    const char *name;
    u32 key;
} k_names[] = {
    {"left", KEY_LEFT},
    {"right", KEY_RIGHT},
    {"up", KEY_UP},
    {"down", KEY_DOWN},
    {"home", KEY_HOME},
    {"end", KEY_END},
    {"pageup", KEY_PAGE_UP},
    {"pagedown", KEY_PAGE_DOWN},
    {"enter", KEY_ENTER},
    {"tab", KEY_TAB},
    {"backspace", KEY_BACKSPACE},
    {"delete", KEY_DELETE},
    {"escape", KEY_ESCAPE},
    {"space", ' '},
};

u32 key_from_name(Str name) {
    for (usize i = 0; i < ARRAY_LEN(k_names); i++)
        if (str_eq(name, str_from_cstr(k_names[i].name))) return k_names[i].key;
    // "f1" to "f12", with no zero in front.
    if (name.len >= 2 && name.len <= 3 && name.ptr[0] == 'f' && name.ptr[1] >= '1' &&
        name.ptr[1] <= '9') {
        u32 n = (u32)(name.ptr[1] - '0');
        if (name.len == 3) {
            if (name.ptr[2] < '0' || name.ptr[2] > '9') return KEY_UNKNOWN;
            n = n * 10 + (u32)(name.ptr[2] - '0');
        }
        return n <= 12 ? KEY_F1 + n - 1 : KEY_UNKNOWN;
    }
    return name.len == 1 ? (u8)name.ptr[0] : KEY_UNKNOWN;
}

bool key_to_name(u32 key, char *out, usize cap) {
    for (usize i = 0; i < ARRAY_LEN(k_names); i++)
        if (k_names[i].key == key) return snprintf(out, cap, "%s", k_names[i].name) > 0;
    if (key >= KEY_F1 && key <= KEY_F12) return snprintf(out, cap, "f%u", key - KEY_F1 + 1) > 0;
    if (key > ' ' && key < 127) return snprintf(out, cap, "%c", (char)key) > 0;
    return false;
}
