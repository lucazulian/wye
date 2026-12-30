// keymap_parse_keys, keymap_keys_text and keymap_set on arbitrary text: they never crash,
// keys written are read back as the same presses, and a keymap.json that was changed still
// parses, with the keys bound to the action for their context, or gone from it.
#include "base/arena.h"
#include "base/array.h"
#include "workspace/keymap.h"

#include <string.h>

static const char *const CONTEXTS[] = {"", "editor", "tree"};
static const char *const KEYS[] = {"cmd-d",       "f5",          "cmd-k cmd-s",
                                   "shift-cmd-p", "cmd-shift-p", "a b c d"};
static const char *const ACTIONS[] = {"", "delete-line", "a\"b"};

// Pieces of a hand-written keymap.json, so that most inputs parse.
static const char *const TOKENS[] = {
    "[",
    "]",
    "{",
    "}",
    ",",
    "\"context\": ",
    "\"editor\"",
    "\"tree\"",
    "\"bindings\": ",
    ":",
    "\"cmd-d\"",
    "\"shift-cmd-p\"",
    "\"cmd-shift-p\"",
    "\"f5\"",
    "\"x\"",
    "null",
    "7",
    " ",
    "\n",
    "    ",
    "// c\n",
    "/* d */",
    "{\"bindings\": {",
    "}}",
    "\"cmd-k cmd-s\": \"y\"",
    "\"a b c d\": null",
    ",\n",
    "\"]\"",
};

static bool same_keys(const char *a, const KeyPress *want, u32 count) {
    KeyPress got[KEY_SEQUENCE_MAX];
    return keymap_parse_keys(str_from_cstr(a), got) == count &&
           !memcmp(got, want, count * sizeof *want);
}

static void check_set(Str text, const u8 *data, usize size) {
    Arena *arena = arena_new(0);
    Str context = str_from_cstr(CONTEXTS[(size > 0 ? data[0] : 0) % ARRAY_LEN(CONTEXTS)]);
    const char *keys = KEYS[(size > 1 ? data[1] : 0) % ARRAY_LEN(KEYS)];
    Str action = str_from_cstr(ACTIONS[(size > 2 ? data[2] : 0) % ARRAY_LEN(ACTIONS)]);
    bool remove = size > 3 && data[3] % 4 == 0;
    KeyPress want[KEY_SEQUENCE_MAX];
    u32 count = keymap_parse_keys(str_from_cstr(keys), want);
    Str out = {0}, error = {0};
    if (!keymap_set(text, context, str_from_cstr(keys), action, remove, arena, &out, &error)) {
        ASSERT(error.len);
        ASSERT(!out.len);
        arena_free(arena);
        return;
    }
    Keymap km = {0};
    Str why = {0};
    // What had nothing but comments and loses nothing stays as it was, not a keymap yet.
    bool loads = keymap_load(&km, out, arena, &why);
    ASSERT(loads || (remove && str_eq(out, text)));
    // The first binding of the keys in the context is the one written; removed, there is none.
    const KeyBinding *first = NULL;
    for (usize i = 0; i < km.len && !first; i++)
        if (str_eq(str_from_cstr(km.items[i].context), context) &&
            same_keys(km.items[i].keys, want, count))
            first = &km.items[i];
    if (remove)
        ASSERT(!first);
    else
        ASSERT(first && str_eq(str_from_cstr(first->action), action));
    array_free(&km);
    arena_free(arena);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    // Any bytes as keys: read, and when they are keys, written and read back the same.
    KeyPress presses[KEY_SEQUENCE_MAX], again[KEY_SEQUENCE_MAX];
    u32 count = keymap_parse_keys((Str){(const char *)data, size}, presses);
    char written[160];
    if (count && keymap_keys_text(presses, count, written, sizeof written)) {
        ASSERT(keymap_parse_keys(str_from_cstr(written), again) == count);
        ASSERT(!memcmp(presses, again, count * sizeof *presses));
    }
    check_set((Str){(const char *)data, size}, data, size);
    ByteBuf text = {0};
    for (usize i = 4; i < size; i++) {
        const char *token = TOKENS[data[i] % ARRAY_LEN(TOKENS)];
        array_append(&text, (const u8 *)token, strlen(token));
    }
    check_set((Str){(const char *)text.items, text.len}, data, size);
    array_free(&text);
    return 0;
}
