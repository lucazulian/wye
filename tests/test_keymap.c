// workspace/keymap: keys read and written, the keymaps of other editors, keymap.json changed.
#include "test.h"

#include "base/keys.h"
#include "platform/os.h"
#include "workspace/keymap.h"

#include <string.h>

static u32 parse(const char *keys, KeyPress *out) {
    return keymap_parse_keys(str_from_cstr(keys), out);
}

TEST(keymap_keys_one_press) {
    KeyPress p[KEY_SEQUENCE_MAX];
    CHECK_EQ(parse("cmd-shift-p", p), 1);
    CHECK_EQ(p[0].mods, (u32)(OS_CMD_MOD | MOD_SHIFT));
    CHECK_EQ(p[0].key, 'p');
    CHECK_EQ(parse("escape", p), 1);
    CHECK_EQ(p[0].mods, 0);
    CHECK_EQ(p[0].key, KEY_ESCAPE);
    // The key may be the dash itself.
    CHECK_EQ(parse("cmd--", p), 1);
    CHECK_EQ(p[0].mods, (u32)OS_CMD_MOD);
    CHECK_EQ(p[0].key, '-');
    CHECK_EQ(parse("-", p), 1);
    CHECK_EQ(p[0].key, '-');
    CHECK_EQ(parse("ctrl-alt-f12", p), 1);
    CHECK_EQ(p[0].mods, (u32)(MOD_CTRL | MOD_ALT));
    CHECK_EQ(p[0].key, KEY_F12);
}

TEST(keymap_keys_sequences_of_up_to_four) {
    KeyPress p[KEY_SEQUENCE_MAX];
    CHECK_EQ(parse("cmd-k cmd-s", p), 2);
    CHECK_EQ(p[0].key, 'k');
    CHECK_EQ(p[1].key, 's');
    CHECK_EQ(p[1].mods, (u32)OS_CMD_MOD);
    CHECK_EQ(parse("cmd-k g b", p), 3);
    CHECK_EQ(p[1].mods, 0);
    CHECK_EQ(p[2].key, 'b');
    CHECK_EQ(parse("ctrl-x 4 shift-f enter", p), 4);
    CHECK_EQ(p[3].key, KEY_ENTER);
    CHECK_EQ(p[2].mods, (u32)MOD_SHIFT);
    CHECK_EQ(parse("a b c d e", p), 0);
}

TEST(keymap_keys_that_are_not_keys) {
    KeyPress p[KEY_SEQUENCE_MAX];
    CHECK_EQ(parse("", p), 0);
    CHECK_EQ(parse("hyper-p", p), 0);
    CHECK_EQ(parse("cmd-nokey", p), 0);
    CHECK_EQ(parse("cmd-k  cmd-s", p), 0);
    CHECK_EQ(parse(" cmd-k", p), 0);
    CHECK_EQ(parse("cmd-k ", p), 0);
}

TEST(keymap_keys_written_one_way) {
    KeyPress p[KEY_SEQUENCE_MAX];
    char text[64];
    CHECK_EQ(parse("shift-cmd-alt-p escape", p), 2);
    CHECK(keymap_keys_text(p, 2, text, sizeof text));
    CHECK_STR(str_from_cstr(text), S("alt-shift-cmd-p escape"));
    CHECK_EQ(parse("f5", p), 1);
    CHECK(keymap_keys_text(p, 1, text, sizeof text));
    CHECK_STR(str_from_cstr(text), S("f5"));
    // No room, no keys, and a key without a name.
    char small[6];
    CHECK_EQ(parse("cmd-shift-p", p), 1);
    CHECK(!keymap_keys_text(p, 1, small, sizeof small));
    CHECK(!keymap_keys_text(p, 0, text, sizeof text));
    CHECK_STR(str_from_cstr(text), S(""));
    CHECK(!keymap_keys_text(p, 1, text, 0));
    // The text and its end fit exactly, or not at all.
    char two[6], one[3];
    CHECK_EQ(parse("f1 f2", p), 2);
    CHECK(keymap_keys_text(p, 2, two, sizeof two));
    CHECK_STR(str_from_cstr(two), S("f1 f2"));
    CHECK(!keymap_keys_text(p, 2, two, sizeof two - 1));
    CHECK(keymap_keys_text(p, 1, one, sizeof one));
    CHECK(!keymap_keys_text(p, 1, one, sizeof one - 1));
    p[0] = (KeyPress){0, KEY_UNKNOWN};
    CHECK(!keymap_keys_text(p, 1, text, sizeof text));
}

TEST(keymap_base_keymaps_are_named_and_readable) {
    CHECK_EQ(keymap_base_count(), 3);
    u32 count = 7;
    CHECK(keymap_base("wye", &count) == NULL);
    CHECK_EQ(count, 0);
    for (u32 i = 0; i < keymap_base_count(); i++) {
        const KeyBinding *b = keymap_base(keymap_base_name(i), &count);
        CHECK(b != NULL);
        CHECK(count > 30);
        for (u32 k = 0; k < count; k++) {
            KeyPress p[KEY_SEQUENCE_MAX];
            if (!parse(b[k].keys, p))
                test_fail(__FILE__, __LINE__, "%s in %s", b[k].keys, keymap_base_name(i));
            CHECK(b[k].action[0] != 0);
            // No key twice in one context: the second would never be reached.
            for (u32 j = 0; j < k; j++) {
                KeyPress q[KEY_SEQUENCE_MAX];
                u32 n = parse(b[j].keys, q), m = parse(b[k].keys, p);
                if (n == m && !memcmp(p, q, n * sizeof *p) && !strcmp(b[j].context, b[k].context))
                    test_fail(__FILE__, __LINE__, "%s in %s", b[k].keys, keymap_base_name(i));
            }
        }
    }
    CHECK_STR(str_from_cstr(keymap_base_name(0)), S("vscode"));
    CHECK_STR(str_from_cstr(keymap_base_name(keymap_base_count())), S(""));
}

static Str set(Arena *a, const char *text, const char *context, const char *keys,
               const char *action, bool remove) {
    Str out = S("(failed)"), error = {0};
    if (!keymap_set(str_from_cstr(text), str_from_cstr(context), str_from_cstr(keys),
                    str_from_cstr(action), remove, a, &out, &error))
        return str_fmt(a, "error: %.*s", STR_ARG(error));
    return out;
}

TEST(keymap_set_makes_the_file) {
    Arena *a = arena_new(0);
    CHECK_STR(set(a, "", "editor", "cmd-d", "delete-line", false),
              S("[\n    {\n        \"context\": \"editor\",\n        \"bindings\": {\n"
                "            \"cmd-d\": \"delete-line\"\n        }\n    }\n]\n"));
    // Comments stay, and a binding for anywhere has no context.
    CHECK_STR(set(a, "// mine", "", "cmd-k cmd-b", "toggle-sidebar", false),
              S("// mine\n[\n    {\n        \"bindings\": {\n"
                "            \"cmd-k cmd-b\": \"toggle-sidebar\"\n        }\n    }\n]\n"));
    CHECK_STR(set(a, "// mine\n", "", "cmd-b", "", true), S("// mine\n"));
    arena_free(a);
}

TEST(keymap_set_changes_one_binding_and_nothing_else) {
    Arena *a = arena_new(0);
    const char *file = "// my keys\n[\n    {\n        \"context\": \"editor\",\n"
                       "        \"bindings\": {\n            // comment\n"
                       "            \"cmd-d\": \"delete-line\"\n        }\n    }\n]\n";
    // Replaced where it is.
    CHECK_STR(set(a, file, "editor", "cmd-d", "duplicate-line-down", false),
              S("// my keys\n[\n    {\n        \"context\": \"editor\",\n"
                "        \"bindings\": {\n            // comment\n"
                "            \"cmd-d\": \"duplicate-line-down\"\n        }\n    }\n]\n"));
    // Added to the group of its context.
    CHECK_STR(set(a, file, "editor", "f5", "sort-lines", false),
              S("// my keys\n[\n    {\n        \"context\": \"editor\",\n"
                "        \"bindings\": {\n            // comment\n"
                "            \"cmd-d\": \"delete-line\",\n            \"f5\": \"sort-lines\"\n"
                "        }\n    }\n]\n"));
    // Unbound, and taken out.
    CHECK_STR(set(a, file, "editor", "cmd-d", "", false),
              S("// my keys\n[\n    {\n        \"context\": \"editor\",\n"
                "        \"bindings\": {\n            // comment\n"
                "            \"cmd-d\": null\n        }\n    }\n]\n"));
    CHECK_STR(set(a, file, "editor", "cmd-d", "", true),
              S("// my keys\n[\n    {\n        \"context\": \"editor\",\n"
                "        \"bindings\": {\n            // comment\n        }\n    }\n]\n"));
    // Another context gets a group of its own, after the last.
    CHECK_STR(set(a, file, "tree", "f5", "tree-open", false),
              S("// my keys\n[\n    {\n        \"context\": \"editor\",\n"
                "        \"bindings\": {\n            // comment\n"
                "            \"cmd-d\": \"delete-line\"\n        }\n    },\n    {\n"
                "        \"context\": \"tree\",\n        \"bindings\": {\n"
                "            \"f5\": \"tree-open\"\n        }\n    }\n]\n"));
    arena_free(a);
}

TEST(keymap_set_finds_the_keys_however_they_are_spelled) {
    Arena *a = arena_new(0);
    const char *file = "[{\"bindings\": {\"shift-cmd-p\": \"a\"}}, 7, "
                       "{\"bindings\": {\"cmd-shift-p\": \"b\", \"f1\": \"c\"}},]";
    // Both spellings go; the binding is written once, in the first group.
    Str out = set(a, file, "", "cmd-shift-p", "command-palette", false);
    Keymap km = {0};
    CHECK(keymap_load(&km, out, a, NULL));
    CHECK_EQ(km.len, 2);
    if (km.len == 2) {
        CHECK_STR(str_from_cstr(km.items[0].keys), S("cmd-shift-p"));
        CHECK_STR(str_from_cstr(km.items[0].action), S("command-palette"));
        CHECK_STR(str_from_cstr(km.items[1].keys), S("f1"));
    }
    array_free(&km);
    // A new group after a trailing comma, and in an array written on one line.
    out = set(a, file, "tree", "f2", "tree-rename", false);
    CHECK(keymap_load(&km, out, a, NULL));
    CHECK_EQ(km.len, 4);
    if (km.len == 4) CHECK_STR(str_from_cstr(km.items[3].context), S("tree"));
    array_free(&km);
    CHECK_STR(
        set(a, "[]", "", "f2", "x", false),
        S("[\n    {\n        \"bindings\": {\n            \"f2\": \"x\"\n        }\n    }\n]"));
    arena_free(a);
}

// A file as a person leaves it: comments of both kinds, items that are not groups, values
// inside values, and brackets, commas and quotes inside strings.
static const char *k_untidy =
    "/* keys */ [\n"
    "  /* one */ {\"bindings\": {\"f1\": \"a\"}, \"note\": \"q\\\"]\\\\\",\n"
    "    \"list\": [1, [2, /* ] */ 3], {\"x\": \"]\"}, // }\n ]} /* after */ , // tail\n"
    "  true, 12 /* n */, null,\n"
    "  \"s],\" ,[[1],{\"a\":[]}],\n"
    "  {\"context\": \"tree\", \"bindings\": {\"f3\": \"c\"}} // last\n"
    "]\n";

TEST(keymap_set_reads_past_comments_and_nested_values) {
    Arena *a = arena_new(0);
    Str file = str_from_cstr(k_untidy);
    // Into the group of its context, the last item: what is around the group stays as it is.
    Str out = set(a, k_untidy, "tree", "f3", "tree-open", false);
    usize at = str_find(file, S("{\"context\""));
    Str tail = S(" // last\n]\n");
    CHECK(str_starts_with(out, str_sub(file, 0, at)));
    CHECK(str_ends_with(out, tail));
    CHECK(str_find(out, S("\"f3\": \"tree-open\"")) > at);
    CHECK(str_find(out, S("\"c\"")) >= out.len);
    // Into the first group, past the comment before it and up to the one after it.
    out = set(a, k_untidy, "", "f1", "b", false);
    at = str_find(file, S(", \"note\""));
    CHECK(str_starts_with(out, S("/* keys */ [\n  /* one */ {\"bindings\": {")));
    CHECK(str_ends_with(out, str_sub(file, at, file.len)));
    CHECK(str_find(out, S("\"f1\": \"b\"")) < out.len);
    CHECK(str_find(out, S("\"a\"")) == str_find(out, S("\"a\":[]")));
    // A new group goes after the last item, before the comment that follows it.
    out = set(a, k_untidy, "find", "f4", "x", false);
    at = str_find(file, S(" // last"));
    CHECK_STR(out,
              str_fmt(a,
                      "%.*s,\n    {\n        \"context\": \"find\",\n"
                      "        \"bindings\": {\n            \"f4\": \"x\"\n        }\n    }%.*s",
                      STR_ARG(str_sub(file, 0, at)), STR_ARG(str_sub(file, at, file.len))));
    // Items that end at a blank, a comma or a comment, with no bracket of their own.
    CHECK_STR(set(a, "[1 ,2/* c */,\ttrue\n,null\r\n, 3// c\n]", "", "f2", "x", true),
              S("[1 ,2/* c */,\ttrue\n,null\r\n, 3// c\n]"));
    CHECK_STR(
        set(a, "[7]", "", "f2", "x", false),
        S("[7,\n    {\n        \"bindings\": {\n            \"f2\": \"x\"\n        }\n    }]"));
    // An empty array that keeps its bracket on a line of its own, after a comment.
    CHECK_STR(set(a, "/* [ */ [ // none\n]\n", "", "f2", "x", false),
              S("/* [ */ [\n    {\n        \"bindings\": {\n            \"f2\": \"x\"\n"
                "        }\n    } // none\n]\n"));
    arena_free(a);
}

// Found by fuzz_keymap: a NUL in a comment ended the text for one reader and not the other.
TEST(keymap_set_with_a_nul_in_a_comment) {
    Arena *a = arena_new(0);
    Str out = {0}, error = {0};
    Str text = {"//\0\n[]", 6};
    bool set = keymap_set(text, S(""), S("f2"), S("x"), false, a, &out, &error);
    Keymap km = {0};
    if (set) {
        CHECK(keymap_load(&km, out, a, &error));
        CHECK_EQ(km.len, 1);
    } else {
        CHECK(error.len > 0);
    }
    array_free(&km);
    arena_free(a);
}

// Found by fuzz_keymap: the byte order mark was taken for the array's bracket.
TEST(keymap_set_in_a_file_that_begins_with_a_byte_order_mark) {
    Arena *a = arena_new(0);
    CHECK_STR(set(a, "\xEF\xBB\xBF[9]\t", "", "f2", "x", false),
              S("\xEF\xBB\xBF[9,\n    {\n        \"bindings\": {\n            \"f2\": \"x\"\n"
                "        }\n    }]\t"));
    CHECK_STR(set(a, "\xEF\xBB\xBF[]", "", "f2", "x", false),
              S("\xEF\xBB\xBF[\n    {\n        \"bindings\": {\n            \"f2\": \"x\"\n"
                "        }\n    }\n]"));
    arena_free(a);
}

TEST(keymap_set_refuses_what_it_cannot_read) {
    Arena *a = arena_new(0);
    Str out = S("untouched"), error = {0};
    CHECK(!keymap_set(S("{}"), S(""), S("f2"), S("x"), false, a, &out, &error));
    CHECK(error.len > 0);
    error = (Str){0};
    CHECK(!keymap_set(S("[{"), S(""), S("f2"), S("x"), false, a, &out, &error));
    CHECK(error.len > 0);
    CHECK(!keymap_set(S("[]"), S(""), S("not keys at all"), S("x"), false, a, &out, &error));
    CHECK(!keymap_set(S("[]"), S(""), S("f2"), S("x"), false, a, &out, NULL) == false);
    CHECK_STR(
        out,
        S("[\n    {\n        \"bindings\": {\n            \"f2\": \"x\"\n        }\n    }\n]"));
    arena_free(a);
}
