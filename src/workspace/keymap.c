#include "workspace/keymap.h"

#include "base/array.h"
#include "base/json.h"
#include "base/jsonc_edit.h"
#include "base/keys.h"
#include "platform/os.h"

#include <stdio.h>
#include <string.h>

// --- keys ------------------------------------------------------------------------------------

static const struct {
    const char *name;
    u32 mod;
} k_mods[] = {{"ctrl", MOD_CTRL}, {"alt", MOD_ALT}, {"shift", MOD_SHIFT}, {"cmd", 0}};

// One press, "alt-cmd-left": the last part is the key, and a key may itself be "-".
static bool parse_press(Str text, KeyPress *out) {
    *out = (KeyPress){0};
    for (;;) {
        usize dash = MIN(str_find_char(text, '-'), text.len);
        if (dash == 0 || dash + 1 >= text.len) break; // mutate: ignore (no such key either way)
        Str word = str_sub(text, 0, dash);
        u32 mod = 0;
        for (usize i = 0; i < ARRAY_LEN(k_mods); i++)
            if (str_eq(word, str_from_cstr(k_mods[i].name)))
                mod = k_mods[i].mod ? k_mods[i].mod : OS_CMD_MOD;
        if (!mod) return false;
        out->mods |= mod;
        text = str_sub(text, dash + 1, text.len);
    }
    out->key = key_from_name(text);
    return out->key != KEY_UNKNOWN;
}

u32 keymap_parse_keys(Str keys, KeyPress *out) {
    u32 count = 0;
    for (;;) {
        usize space = MIN(str_find_char(keys, ' '), keys.len);
        if (count == KEY_SEQUENCE_MAX || !parse_press(str_sub(keys, 0, space), &out[count]))
            return 0;
        count++;
        if (space == keys.len) return count;
        keys = str_sub(keys, space + 1, keys.len);
    }
}

bool keymap_keys_text(const KeyPress *presses, u32 count, char *out, usize cap) {
    usize n = 0;
    if (!cap) return false;
    out[0] = 0;
    for (u32 i = 0; i < count; i++) {
        u32 mods = presses[i].mods;
        char name[32];
        if (!key_to_name(presses[i].key, name, sizeof name)) return false;
        // Where "cmd" is Control there is no other key to call "ctrl".
        bool cmd = (mods & OS_CMD_MOD) != 0, ctrl = (mods & MOD_CTRL) && OS_CMD_MOD != MOD_CTRL;
        int wrote = snprintf(out + n, cap - n, "%s%s%s%s%s%s", i ? " " : "", ctrl ? "ctrl-" : "",
                             mods & MOD_ALT ? "alt-" : "", mods & MOD_SHIFT ? "shift-" : "",
                             cmd ? "cmd-" : "", name);
        if (wrote < 0 || (usize)wrote >= cap - n) return false;
        n += (usize)wrote;
    }
    return count > 0;
}

// --- the keymaps of other editors --------------------------------------------------------------
//
// Each table gives the keys its editor has for what Wye also does, as that editor's own
// default keymap of the system has them. "cmd" is Command on macOS and Control elsewhere, so
// a row serves both where the editor only swaps the two.

// clang-format off
static const KeyBinding k_vscode[] = {
    {"cmd-shift-p", "", "command-palette"},
    {"f1", "", "command-palette"},
    {"cmd-p", "", "find-file"},
    {"cmd-shift-n", "", "new-window"},
    {"cmd-k cmd-s", "", "edit-key-bindings"},
    {"cmd-k cmd-t", "", "choose-theme"},
    {"cmd-k m", "", "choose-language"},
    {"cmd-k z", "", "toggle-zen-mode"},
    {"cmd-k cmd-w", "", "close-all-tabs"},
    {"cmd-k cmd-o", "", "open-folder"},
    {"cmd-k v", "", "markdown-preview-to-the-side"},
    {"cmd-shift-v", "", "markdown-preview"},
    {"cmd-b", "", "toggle-sidebar"},
    {"cmd-shift-e", "", "focus-file-tree"},
    {"cmd-shift-f", "", "find-in-project"},
    {"cmd-shift-h", "", "replace-in-project"},
    {"ctrl-shift-g", "", "git-panel"},
    {"cmd-shift-d", "", "debugger-panel"},
    {"cmd-shift-x", "", "extensions"},
    {"cmd-shift-m", "", "problems"},
    {"ctrl-`", "", "toggle-terminal"},
    {"ctrl-shift-`", "", "new-terminal"},
    {"cmd-\\", "", "split-right"},
    {"ctrl-tab", "", "tab-switcher"},
    {"f5", "", "debug-start"},
    {"shift-f5", "", "debug-stop"},
    {"f9", "", "debug-toggle-breakpoint"},
    {"f10", "", "debug-step-over"},
    {"f11", "", "debug-step-into"},
    {"shift-f11", "", "debug-step-out"},
    {"cmd-shift-k", "editor", "delete-line"},
    {"alt-up", "editor", "move-line-up"},
    {"alt-down", "editor", "move-line-down"},
    {"alt-shift-up", "editor", "duplicate-line-up"},
    {"alt-shift-down", "editor", "duplicate-line-down"},
    {"cmd-enter", "editor", "insert-line-below"},
    {"cmd-shift-enter", "editor", "insert-line-above"},
    {"cmd-/", "editor", "toggle-comment"},
    {"alt-shift-a", "editor", "toggle-block-comment"},
    {"cmd-]", "editor", "indent"},
    {"cmd-[", "editor", "outdent"},
    {"cmd-d", "editor", "select-next-occurrence"},
    {"cmd-k cmd-d", "editor", "skip-occurrence"},
    {"cmd-shift-l", "editor", "select-all-occurrences"},
    {"cmd-l", "editor", "expand-selection-to-line"},
    {"cmd-shift-\\", "editor", "jump-to-bracket"},
    {"ctrl-g", "editor", "go-to-line"},
    {"cmd-shift-o", "editor", "go-to-symbol"},
    {"cmd-t", "editor", "go-to-project-symbol"},
    {"f12", "editor", "go-to-definition"},
    {"cmd-f12", "editor", "go-to-implementation"},
    {"shift-f12", "editor", "find-references"},
    {"f2", "editor", "rename"},
    {"cmd-.", "editor", "code-actions"},
    {"alt-shift-f", "editor", "format-document"},
    {"cmd-k cmd-f", "editor", "format-selection"},
    {"cmd-k cmd-i", "editor", "hover"},
    {"cmd-shift-space", "editor", "signature-help"},
    {"ctrl-space", "editor", "complete"},
    {"f8", "editor", "next-problem"},
    {"shift-f8", "editor", "previous-problem"},
    {"alt-z", "editor", "toggle-wrap"},
    {"cmd-k cmd-l", "editor", "toggle-fold"},
    {"cmd-k cmd-x", "editor", "trim-trailing-whitespace"},
#if OS_MACOS
    {"alt-cmd-s", "", "save-all"},
    {"alt-cmd-right", "", "next-tab"},
    {"alt-cmd-left", "", "previous-tab"},
    {"ctrl--", "", "go-back"},
    {"ctrl-shift--", "", "go-forward"},
    {"alt-cmd-up", "editor", "add-cursor-above"},
    {"alt-cmd-down", "editor", "add-cursor-below"},
    {"ctrl-shift-cmd-right", "editor", "select-larger-syntax-node"},
    {"ctrl-shift-cmd-left", "editor", "select-smaller-syntax-node"},
    {"alt-cmd-[", "editor", "toggle-fold"},
    {"alt-cmd-f", "editor", "replace"},
#else
    {"cmd-k s", "", "save-all"},
    {"cmd-pagedown", "", "next-tab"},
    {"cmd-pageup", "", "previous-tab"},
    {"alt-left", "", "go-back"},
    {"alt-right", "", "go-forward"},
    {"cmd-y", "editor", "redo"},
    {"cmd-h", "editor", "replace"},
    {"alt-shift-right", "editor", "select-larger-syntax-node"},
    {"alt-shift-left", "editor", "select-smaller-syntax-node"},
    {"cmd-shift-[", "editor", "toggle-fold"},
#endif
};

static const KeyBinding k_jetbrains[] = {
    {"cmd-shift-a", "", "command-palette"},
    {"cmd-e", "", "tab-switcher"},
    {"cmd-shift-f", "", "find-in-project"},
    {"cmd-shift-r", "", "replace-in-project"},
    {"alt-f12", "", "toggle-terminal"},
    {"cmd-shift-k", "", "git-push"},
    {"cmd-t", "", "git-pull"},
    {"cmd-k", "", "git-panel"},
    {"f8", "", "debug-step-over"},
    {"f7", "", "debug-step-into"},
    {"shift-f8", "", "debug-step-out"},
    {"cmd-f8", "", "debug-toggle-breakpoint"},
    {"cmd-f2", "", "debug-stop"},
    {"alt-f9", "", "debug-run-to-cursor"},
    {"cmd-d", "editor", "duplicate-line-down"},
    {"alt-shift-up", "editor", "move-line-up"},
    {"alt-shift-down", "editor", "move-line-down"},
    {"cmd-/", "editor", "toggle-comment"},
    {"shift-enter", "editor", "insert-line-below"},
    {"alt-cmd-enter", "editor", "insert-line-above"},
    {"ctrl-shift-j", "editor", "join-lines"},
    {"cmd-shift-u", "editor", "swap-case"},
    {"cmd-r", "editor", "replace"},
    {"cmd-f12", "editor", "go-to-symbol"},
    {"cmd-b", "editor", "go-to-definition"},
    {"alt-cmd-b", "editor", "go-to-implementation"},
    {"cmd-shift-b", "editor", "go-to-type-definition"},
    {"alt-f7", "editor", "find-references"},
    {"shift-f6", "editor", "rename"},
    {"f6", "editor", "move-definition"},
    {"cmd-f6", "editor", "change-signature"},
    {"alt-enter", "editor", "code-actions"},
    {"alt-cmd-l", "editor", "format-document"},
    {"f2", "editor", "next-problem"},
    {"shift-f2", "editor", "previous-problem"},
    {"cmd-p", "editor", "signature-help"},
    {"ctrl-space", "editor", "complete"},
    {"cmd-j", "editor", "insert-template"},
    {"alt-cmd-t", "editor", "surround-with-template"},
    {"alt-cmd-m", "editor", "extract-method"},
    {"cmd-.", "editor", "toggle-fold"},
    {"f3", "editor", "bookmark-toggle"},
    {"cmd-f3", "editor", "bookmark-list"},
#if OS_MACOS
    {"cmd-shift-o", "", "find-file"},
    {"alt-cmd-o", "", "go-to-project-symbol"},
    {"cmd-1", "", "focus-file-tree"},
    {"cmd-9", "", "git-panel"},
    {"cmd-5", "", "debugger-panel"},
    {"cmd-6", "", "problems"},
    {"cmd-shift-]", "", "next-tab"},
    {"cmd-shift-[", "", "previous-tab"},
    {"cmd-[", "", "go-back"},
    {"cmd-]", "", "go-forward"},
    {"ctrl-d", "", "debug-start"},
    {"alt-cmd-r", "", "debug-continue"},
    {"cmd-backspace", "editor", "delete-line"},
    {"alt-cmd-/", "editor", "toggle-block-comment"},
    {"alt-up", "editor", "select-larger-syntax-node"},
    {"alt-down", "editor", "select-smaller-syntax-node"},
    {"ctrl-g", "editor", "select-next-occurrence"},
    {"ctrl-cmd-g", "editor", "select-all-occurrences"},
    {"cmd-l", "editor", "go-to-line"},
    {"ctrl-j", "editor", "hover"},
#else
    {"cmd-shift-n", "", "find-file"},
    {"cmd-alt-shift-n", "", "go-to-project-symbol"},
    {"alt-1", "", "focus-file-tree"},
    {"alt-9", "", "git-panel"},
    {"alt-5", "", "debugger-panel"},
    {"alt-6", "", "problems"},
    {"alt-right", "", "next-tab"},
    {"alt-left", "", "previous-tab"},
    {"cmd-alt-left", "", "go-back"},
    {"cmd-alt-right", "", "go-forward"},
    {"shift-f9", "", "debug-start"},
    {"f9", "", "debug-continue"},
    {"cmd-y", "editor", "delete-line"},
    {"cmd-shift-/", "editor", "toggle-block-comment"},
    {"cmd-w", "editor", "select-larger-syntax-node"},
    {"cmd-shift-w", "editor", "select-smaller-syntax-node"},
    {"alt-j", "editor", "select-next-occurrence"},
    {"cmd-alt-shift-j", "editor", "select-all-occurrences"},
    {"cmd-g", "editor", "go-to-line"},
    {"cmd-q", "editor", "hover"},
    {"cmd-shift-z", "editor", "redo"},
#endif
};

static const KeyBinding k_sublime[] = {
    {"cmd-shift-p", "", "command-palette"},
    {"cmd-p", "", "find-file"},
    {"cmd-k cmd-b", "", "toggle-sidebar"},
    {"cmd-shift-f", "", "find-in-project"},
    {"ctrl-`", "", "toggle-terminal"},
    {"cmd-b", "", "run-last-task"},
    {"cmd-shift-b", "", "spawn-task"},
    {"cmd-r", "editor", "go-to-symbol"},
    {"cmd-shift-r", "editor", "go-to-project-symbol"},
    {"ctrl-g", "editor", "go-to-line"},
    {"cmd-d", "editor", "select-next-occurrence"},
    {"cmd-k cmd-d", "editor", "skip-occurrence"},
    {"cmd-l", "editor", "expand-selection-to-line"},
    {"cmd-shift-d", "editor", "duplicate-line-down"},
    {"cmd-j", "editor", "join-lines"},
    {"cmd-enter", "editor", "insert-line-below"},
    {"cmd-shift-enter", "editor", "insert-line-above"},
    {"cmd-/", "editor", "toggle-comment"},
    {"cmd-]", "editor", "indent"},
    {"cmd-[", "editor", "outdent"},
    {"ctrl-m", "editor", "jump-to-bracket"},
    {"ctrl-shift-m", "editor", "expand-selection-to-brackets"},
    {"cmd-shift-j", "editor", "expand-selection-to-indentation"},
    {"cmd-shift-a", "editor", "expand-selection-to-tag"},
    {"cmd-shift-space", "editor", "select-larger-syntax-node"},
    {"cmd-k cmd-u", "editor", "convert-to-uppercase"},
    {"cmd-k cmd-l", "editor", "convert-to-lowercase"},
    {"cmd-k cmd-k", "editor", "delete-line-end"},
    {"cmd-k cmd-backspace", "editor", "delete-line-start"},
    {"f9", "editor", "sort-lines"},
    {"f6", "editor", "toggle-spell-check"},
    {"f12", "editor", "go-to-definition"},
    {"shift-f12", "editor", "find-references"},
    {"cmd-f2", "editor", "bookmark-toggle"},
    {"f2", "editor", "bookmark-next"},
    {"shift-f2", "editor", "bookmark-previous"},
    {"cmd-shift-f2", "editor", "bookmark-clear-file"},
    {"ctrl-space", "editor", "complete"},
#if OS_MACOS
    {"alt-cmd-right", "", "next-tab"},
    {"alt-cmd-left", "", "previous-tab"},
    {"alt-cmd-2", "", "split-right"},
    {"ctrl-shift-k", "editor", "delete-line"},
    {"ctrl-cmd-up", "editor", "move-line-up"},
    {"ctrl-cmd-down", "editor", "move-line-down"},
    {"ctrl-shift-up", "editor", "add-cursor-above"},
    {"ctrl-shift-down", "editor", "add-cursor-below"},
    {"ctrl-cmd-g", "editor", "select-all-occurrences"},
    {"alt-cmd-/", "editor", "toggle-block-comment"},
    {"alt-cmd-f", "editor", "replace"},
    {"alt-cmd-[", "editor", "toggle-fold"},
    {"alt-cmd-q", "editor", "wrap-paragraph"},
    {"ctrl-t", "editor", "transpose"},
#else
    {"cmd-pagedown", "", "next-tab"},
    {"cmd-pageup", "", "previous-tab"},
    {"alt-shift-2", "", "split-right"},
    {"cmd-shift-k", "editor", "delete-line"},
    {"cmd-shift-up", "editor", "move-line-up"},
    {"cmd-shift-down", "editor", "move-line-down"},
    {"cmd-alt-up", "editor", "add-cursor-above"},
    {"cmd-alt-down", "editor", "add-cursor-below"},
    {"alt-f3", "editor", "select-all-occurrences"},
    {"cmd-shift-/", "editor", "toggle-block-comment"},
    {"cmd-h", "editor", "replace"},
    {"cmd-shift-[", "editor", "toggle-fold"},
    {"alt-q", "editor", "wrap-paragraph"},
    {"cmd-t", "editor", "transpose"},
    {"cmd-y", "editor", "redo"},
#endif
};
// clang-format on

static const struct {
    const char *name;
    const KeyBinding *bindings;
    u32 count;
} k_bases[] = {
    {"vscode", k_vscode, ARRAY_LEN(k_vscode)},
    {"jetbrains", k_jetbrains, ARRAY_LEN(k_jetbrains)},
    {"sublime", k_sublime, ARRAY_LEN(k_sublime)},
};

u32 keymap_base_count(void) {
    return ARRAY_LEN(k_bases);
}

const char *keymap_base_name(u32 index) {
    return index < ARRAY_LEN(k_bases) ? k_bases[index].name : "";
}

const KeyBinding *keymap_base(const char *name, u32 *count) {
    for (usize i = 0; i < ARRAY_LEN(k_bases); i++) {
        if (strcmp(k_bases[i].name, name) != 0) continue;
        *count = k_bases[i].count;
        return k_bases[i].bindings;
    }
    *count = 0;
    return NULL;
}

// --- keymap.json, changed in its text ----------------------------------------------------------

typedef struct Span {
    usize start, end;
} Span;

typedef Array(Span) Spans;

// Past blanks and comments.
static usize skip_blanks(Str t, usize i) {
    for (;;) {
        while (i < t.len &&
               (t.ptr[i] == ' ' || t.ptr[i] == '\t' || t.ptr[i] == '\n' || t.ptr[i] == '\r'))
            i++;
        if (i + 1 < t.len && t.ptr[i] == '/' && t.ptr[i + 1] == '/') {
            while (i < t.len && t.ptr[i] != '\n') i++;
        } else if (i + 1 < t.len && t.ptr[i] == '/' && t.ptr[i + 1] == '*') {
            i += 2;
            while (i + 1 < t.len && !(t.ptr[i] == '*' && t.ptr[i + 1] == '/')) i++;
            i = MIN(i + 2, t.len);
        } else {
            return i;
        }
    }
}

// Past one value that starts at i. The text has been parsed, so it is well formed.
static usize skip_value(Str t, usize i) {
    u32 depth = 0;
    while (i < t.len) {
        char c = t.ptr[i];
        bool whole = false; // a string or a closing bracket: at depth 0 the value ends with it
        if (c == '"') {
            i++;
            while (i < t.len && t.ptr[i] != '"') i += t.ptr[i] == '\\' ? 2 : 1;
            i = MIN(i + 1, t.len);
            whole = true;
        } else if (c == '{' || c == '[') {
            depth++;
            i++;
        } else if (c == '}' || c == ']') {
            if (!depth) return i;
            depth--;
            i++;
            whole = true;
        } else if (depth && c == '/') {
            usize next = skip_blanks(t, i);
            i = next > i ? next : i + 1;
        } else if (!depth &&
                   (c == ',' || c == '/' || c == ' ' || c == '\t' || c == '\n' || c == '\r')) {
            return i; // the end of a number or a word
        } else {
            i++;
        }
        if (whole && !depth) return i;
    }
    return i;
}

// The items of the array the text is, where each is written; *open is the bracket that
// starts it and *last_comma the comma after the last item, or 0 for none.
static void array_items(Str t, Spans *out, usize *open, usize *last_comma) {
    // The mark some editors begin a file with is skipped, as the parser skips it.
    usize i = skip_blanks(t, str_starts_with(t, S("\xEF\xBB\xBF")) ? 3 : 0);
    *open = i;
    *last_comma = 0;
    i = skip_blanks(t, i + 1);
    while (i < t.len && t.ptr[i] != ']') {
        Span s = {i, skip_value(t, i)};
        if (s.end == s.start) return;
        array_push(out, s);
        i = skip_blanks(t, s.end);
        *last_comma = 0;
        if (i < t.len && t.ptr[i] == ',') {
            *last_comma = i;
            i = skip_blanks(t, i + 1);
        }
    }
}

static Str quoted(Arena *arena, Str s) {
    ByteBuf buf = {0};
    JsonWriter w = json_writer(&buf);
    json_write_str(&w, s);
    Str out = str_dup(arena, (Str){(const char *)buf.items, buf.len});
    array_free(&buf); // mutate: ignore (a leak, which no test on macOS sees)
    return out;
}

static bool same_keys(Str a, const KeyPress *want, u32 count) {
    KeyPress got[KEY_SEQUENCE_MAX];
    return keymap_parse_keys(a, got) == count && !memcmp(got, want, count * sizeof *want);
}

static Str new_group(Arena *arena, Str context, Str keys, Str value) {
    Str head = context.len
                   ? str_fmt(arena, "        \"context\": %.*s,\n", STR_ARG(quoted(arena, context)))
                   : S("");
    return str_fmt(arena,
                   "    {\n%.*s        \"bindings\": {\n            %.*s: %.*s\n        }\n    }",
                   STR_ARG(head), STR_ARG(quoted(arena, keys)), STR_ARG(value));
}

// The file's text is joined as bytes: a format would stop at a NUL in it.
static Str join3(Arena *arena, Str a, Str b, Str c) {
    return str_concat(arena, str_concat(arena, a, b), c);
}

bool keymap_set(Str text, Str context, Str keys, Str action, bool remove, Arena *arena, Str *out,
                Str *error) {
    Str unused;
    if (!error) error = &unused;
    KeyPress want[KEY_SEQUENCE_MAX];
    u32 count = keymap_parse_keys(keys, want);
    if (!count) {
        *error = S("these are not keys");
        return false;
    }
    Str value = action.len ? quoted(arena, action) : S("null");
    JsonValue *root = json_parse(arena, text, error);
    if (!root) {
        // Nothing but blanks and comments: the file gets its array after them.
        JsonValue *blank = json_parse(arena, str_concat(arena, text, S("\n[]")), NULL);
        if (!blank || blank->type != JSON_ARRAY || blank->item_count) return false;
        if (remove) {
            *out = text;
            return true;
        }
        Str gap = text.len && text.ptr[text.len - 1] != '\n' ? S("\n[\n") : S("[\n");
        *out = join3(arena, text, gap,
                     str_concat(arena, new_group(arena, context, keys, value), S("\n]\n")));
        return true;
    }
    if (root->type != JSON_ARRAY) {
        *error = S("the keymap must be a JSON array of { context, bindings }");
        return false;
    }
    Spans items = {0};
    usize open, last_comma;
    array_items(text, &items, &open, &last_comma);
    if (items.len != root->item_count) {
        array_free(&items); // mutate: ignore (a leak, which no test on macOS sees)
        *error = S("the keymap could not be read item by item");
        return false;
    }
    // From the last group to the first, so that what is before a change stays where it is.
    // The keys go out of every group of the context, however they are spelled there, and
    // into the first one: the first binding of a key is the one that counts.
    i32 first = -1;
    for (u32 i = 0; i < root->item_count; i++) {
        const JsonValue *group = root->items[i], *bindings = json_get(group, "bindings");
        if (bindings && bindings->type == JSON_OBJECT &&
            str_eq(json_str(json_get(group, "context"), S("")), context)) {
            first = (i32)i;
            break;
        }
    }
    Str result = text;
    bool ok = true;
    for (u32 i = root->item_count; i-- > 0 && ok;) {
        const JsonValue *group = root->items[i], *bindings = json_get(group, "bindings");
        if (!bindings || bindings->type != JSON_OBJECT ||
            !str_eq(json_str(json_get(group, "context"), S("")), context))
            continue;
        Span at = items.items[i];
        Str part = str_sub(result, at.start, at.end);
        for (u32 k = 0; k < bindings->member_count && ok; k++) {
            if (!same_keys(bindings->members[k].key, want, count)) continue;
            Str path[2] = {S("bindings"), bindings->members[k].key};
            ok = jsonc_set(part, path, 2, S(""), arena, &part, error);
        }
        if (ok && !remove && (i32)i == first) {
            Str path[2] = {S("bindings"), keys};
            ok = jsonc_set(part, path, 2, value, arena, &part, error);
        }
        if (ok)
            result = join3(arena, str_sub(result, 0, at.start), part,
                           str_sub(result, at.end, result.len));
    }
    if (ok && !remove && first < 0) {
        Str group = new_group(arena, context, keys, value);
        if (items.len) {
            usize at = last_comma ? last_comma + 1 : items.items[items.len - 1].end;
            group = join3(arena, last_comma ? S("\n") : S(",\n"), group, S(""));
            result = join3(arena, str_sub(result, 0, at), group, str_sub(result, at, result.len));
        } else {
            Str rest = str_sub(result, open + 1, result.len);
            bool own_line = str_find_char(rest, '\n') < str_find_char(rest, ']');
            group = join3(arena, S("\n"), group, own_line ? S("") : S("\n"));
            result = join3(arena, str_sub(result, 0, open + 1), group, rest);
        }
    }
    array_free(&items); // mutate: ignore (a leak, which no test on macOS sees)
    if (ok) *out = result;
    return ok;
}
