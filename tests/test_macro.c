// Macros: steps added and joined, the limits, the file written and read back, files that
// are refused, names, and the list of a folder.
#include "test.h"

#include "base/arena.h"
#include "platform/os.h"
#include "workspace/macro.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool step_is(const Macro *m, usize i, MacroStepKind kind, const char *text) {
    if (i >= m->steps.len) return false;
    const MacroStep *step = &m->steps.items[i];
    bool ok = step->kind == kind && step->len == strlen(text) && !strcmp(step->text, text);
    if (!ok) fprintf(stderr, "    step %zu is \"%s\", expected \"%s\"\n", i, step->text, text);
    return ok;
}

static Str written(const Macro *m, Arena *arena) {
    ByteBuf out = {0};
    macro_write(m, &out);
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return s;
}

// Whether the text is refused, with a message that holds `why`.
static bool refused(const char *json, const char *why) {
    Arena *a = arena_new(0);
    Macro m = {0};
    macro_add_action(&m, S("left-over"));
    Str error = {0};
    bool ok = !macro_parse(&m, str_from_cstr(json), a, &error) && m.steps.len == 0 &&
              m.bytes == 0 && str_find(error, str_from_cstr(why)) != STR_NPOS;
    if (!ok) fprintf(stderr, "    \"%s\" gave \"%.*s\"\n", json, STR_ARG(error));
    macro_clear(&m);
    arena_free(a);
    return ok;
}

TEST(macro_steps_are_added_in_order) {
    Macro m = {0};
    CHECK(macro_add_action(&m, S("move-line-end")));
    CHECK(macro_add_text(&m, S(";")));
    CHECK(macro_add_action(&m, S("open-project:/a b")));
    CHECK_EQ(m.steps.len, 3);
    CHECK(step_is(&m, 0, MACRO_ACTION, "move-line-end"));
    CHECK(step_is(&m, 1, MACRO_TEXT, ";"));
    CHECK(step_is(&m, 2, MACRO_ACTION, "open-project:/a b"));
    CHECK_EQ(m.bytes, 13 + 1 + 17);
    macro_clear(&m);
    CHECK_EQ(m.steps.len, 0);
    CHECK_EQ(m.bytes, 0);
}

TEST(macro_text_typed_in_a_row_is_one_step) {
    Macro m = {0};
    CHECK(macro_add_text(&m, S("h")));
    CHECK(macro_add_text(&m, S("é")));
    CHECK(macro_add_text(&m, S("y\t")));
    CHECK_EQ(m.steps.len, 1);
    CHECK(step_is(&m, 0, MACRO_TEXT, "héy\t"));
    CHECK_EQ(m.bytes, 5);
    // An action ends the run; actions never join.
    CHECK(macro_add_action(&m, S("newline")));
    CHECK(macro_add_action(&m, S("newline")));
    CHECK(macro_add_text(&m, S("x")));
    CHECK_EQ(m.steps.len, 4);
    CHECK(step_is(&m, 3, MACRO_TEXT, "x"));
    macro_clear(&m);
}

TEST(macro_refuses_steps_that_cannot_run) {
    Macro m = {0};
    CHECK(!macro_add_action(&m, S("")));
    CHECK(!macro_add_text(&m, S("")));
    CHECK(!macro_add_action(&m, S("two\nlines")));
    CHECK(!macro_add_action(&m, S("tab\there")));
    CHECK(!macro_add_action(&m, S("\tfirst")));
    CHECK(!macro_add_action(&m, S("unit\x1fseparator")));
    CHECK(!macro_add_text(&m, (Str){"\0first", 6}));
    CHECK(!macro_add_action(&m, (Str){"nul\0here", 8}));
    CHECK(!macro_add_text(&m, (Str){"nul\0here", 8}));
    CHECK(!macro_add_action(&m, S("\xff")));
    CHECK(!macro_add_text(&m, S("\xc3")));
    CHECK_EQ(m.steps.len, 0);
    CHECK_EQ(m.bytes, 0);
    // A space is the lowest byte of an action; text takes what is below it too.
    CHECK(macro_add_action(&m, S("a b")));
    CHECK(macro_add_text(&m, S("\x01\n")));
    CHECK_EQ(m.steps.len, 2);
    macro_clear(&m);
}

TEST(macro_stops_at_its_number_of_steps) {
    Macro m = {0};
    for (u32 i = 0; i < MACRO_MAX_STEPS; i++) CHECK(macro_add_action(&m, S("x")));
    CHECK(!macro_add_action(&m, S("x")));
    CHECK(!macro_add_text(&m, S("x")));
    CHECK_EQ(m.steps.len, MACRO_MAX_STEPS);
    CHECK_EQ(m.bytes, MACRO_MAX_STEPS);
    macro_clear(&m);
    // Text that joins the last step is not one more step.
    for (u32 i = 0; i + 1 < MACRO_MAX_STEPS; i++) CHECK(macro_add_action(&m, S("x")));
    CHECK(macro_add_text(&m, S("a")));
    CHECK(macro_add_text(&m, S("b")));
    CHECK_EQ(m.steps.len, MACRO_MAX_STEPS);
    CHECK(step_is(&m, MACRO_MAX_STEPS - 1, MACRO_TEXT, "ab"));
    macro_clear(&m);
}

TEST(macro_stops_at_its_number_of_bytes) {
    Macro m = {0};
    char *big = malloc(MACRO_MAX_BYTES);
    memset(big, 'a', MACRO_MAX_BYTES);
    CHECK(macro_add_text(&m, (Str){big, MACRO_MAX_BYTES - 2}));
    CHECK(!macro_add_action(&m, S("abc")));
    CHECK(!macro_add_text(&m, S("abc")));
    CHECK_EQ(m.steps.len, 1);
    CHECK_EQ(m.bytes, MACRO_MAX_BYTES - 2);
    // Exactly full is allowed, by joining or as a step.
    CHECK(macro_add_text(&m, S("b")));
    CHECK(macro_add_action(&m, S("c")));
    CHECK_EQ(m.bytes, MACRO_MAX_BYTES);
    CHECK(!macro_add_action(&m, S("d")));
    CHECK(!macro_add_text(&m, S("d")));
    CHECK_EQ(m.steps.len, 2);
    macro_clear(&m);
    CHECK(macro_add_action(&m, (Str){big, MACRO_MAX_BYTES}));
    macro_clear(&m);
    free(big);
}

TEST(macro_file_is_written_as_a_list_of_steps) {
    Arena *a = arena_new(0);
    Macro m = {0};
    macro_add_action(&m, S("move-line-end"));
    macro_add_text(&m, S("; \"q\"\n"));
    CHECK_STR(written(&m, a), S("[\n"
                                "  {\n"
                                "    \"action\": \"move-line-end\"\n"
                                "  },\n"
                                "  {\n"
                                "    \"text\": \"; \\\"q\\\"\\n\"\n"
                                "  }\n"
                                "]\n"));
    macro_clear(&m);
    CHECK_STR(written(&m, a), S("[]\n"));
    arena_free(a);
}

TEST(macro_file_is_read) {
    Arena *a = arena_new(0);
    Macro m = {0};
    Str error = S("old");
    // Comments, other members and a trailing comma are let through, as in the other files.
    CHECK(macro_parse(
        &m,
        S("// mine\n[{\"action\": \"move-line-end\", \"note\": 1},\n"
          " {\"text\": \"a\"}, {\"text\": \"b\\u00e9\"}, {\"action\": \"macro-run:x\"},]"),
        a, &error));
    CHECK_EQ(error.len, 0);
    CHECK_EQ(m.steps.len, 3);
    CHECK(step_is(&m, 0, MACRO_ACTION, "move-line-end"));
    CHECK(step_is(&m, 1, MACRO_TEXT, "abé"));
    CHECK(step_is(&m, 2, MACRO_ACTION, "macro-run:x"));
    CHECK_EQ(m.bytes, 13 + 4 + 11);
    // Reading replaces what the macro held, and no error is fine too.
    CHECK(macro_parse(&m, S("[]"), a, NULL));
    CHECK_EQ(m.steps.len, 0);
    CHECK_EQ(m.bytes, 0);
    macro_clear(&m);
    arena_free(a);
}

TEST(macro_file_that_is_not_a_macro_is_refused) {
    CHECK(refused("", "line 1"));
    CHECK(refused("[", "line 1"));
    CHECK(refused("{\"action\": \"x\"}", "a macro is a list of steps"));
    CHECK(refused("\"x\"", "a macro is a list of steps"));
    CHECK(refused("[{\"action\": \"x\"}, 3]", "step 2: expected"));
    CHECK(refused("[{}]", "step 1: expected"));
    CHECK(refused("[{\"action\": 1}]", "step 1: expected"));
    CHECK(refused("[{\"text\": null}]", "step 1: expected"));
    CHECK(refused("[{\"action\": \"x\", \"text\": \"y\"}]", "step 1: expected"));
    CHECK(refused("[{\"action\": \"\"}]", "step 1: not the name of an action"));
    CHECK(refused("[{\"action\": \"a\\nb\"}]", "step 1: not the name of an action"));
    CHECK(refused("[{\"text\": \"a\"}, {\"text\": \"\"}]", "step 2: not text that can be typed"));
    CHECK(refused("[{\"text\": \"a\\u0000b\"}]", "step 1: not text that can be typed"));
    // With no room for the message, it is still refused.
    Macro m = {0};
    Arena *a = arena_new(0);
    CHECK(!macro_parse(&m, S("3"), a, NULL));
    CHECK_EQ(m.steps.len, 0);
    arena_free(a);
}

TEST(macro_file_larger_than_a_macro_is_refused) {
    Arena *a = arena_new(0);
    Macro m = {0};
    Str error = {0};
    // One step more than a macro holds.
    ByteBuf many = {0};
    array_push(&many, '[');
    for (u32 i = 0; i <= MACRO_MAX_STEPS; i++) {
        const char *step = "{\"action\":\"x\"},";
        array_append(&many, (const u8 *)step, strlen(step));
        if (i == MACRO_MAX_STEPS - 1) {
            // Just as many is read.
            Str full = str_fmt(a, "%.*s]", (int)many.len, (const char *)many.items);
            CHECK(macro_parse(&m, full, a, &error));
            CHECK_EQ(m.steps.len, MACRO_MAX_STEPS);
        }
    }
    array_push(&many, ']');
    CHECK(!macro_parse(&m, (Str){(const char *)many.items, many.len}, a, &error));
    CHECK(str_find(error, S("step 10001: more than a macro may hold")) != STR_NPOS);
    CHECK_EQ(m.steps.len, 0);
    array_free(&many);
    // A file of more bytes than a macro's steps may have is not parsed at all.
    usize len = MACRO_MAX_BYTES + 1;
    char *big = malloc(len);
    memset(big, ' ', len);
    big[0] = '[', big[len - 1] = ']';
    CHECK(!macro_parse(&m, (Str){big, len}, a, &error));
    CHECK_STR(error, S("the file is too large"));
    big[1] = '[';
    CHECK(macro_parse(&m, (Str){big + 1, len - 1}, a, &error)); // exactly as large as allowed
    free(big);
    macro_clear(&m);
    arena_free(a);
}

TEST(macro_names) {
    CHECK(macro_name_valid(S("a")));
    CHECK(macro_name_valid(S("semicolon_at-END.2")));
    CHECK(macro_name_valid(S("azAZ09")));
    CHECK(!macro_name_valid(S("")));
    CHECK(!macro_name_valid(S(".hidden")));
    CHECK(!macro_name_valid(S("..")));
    CHECK(!macro_name_valid(S("a/b")));
    CHECK(!macro_name_valid(S("a b")));
    CHECK(!macro_name_valid(S("a:b")));
    CHECK(!macro_name_valid(S("é")));
    CHECK(!macro_name_valid(S("a`")));
    CHECK(!macro_name_valid(S("a{")));
    CHECK(!macro_name_valid(S("a@")));
    CHECK(!macro_name_valid(S("a[")));
    CHECK(!macro_name_valid(S("a/")));
    CHECK(!macro_name_valid(S("a:")));
    CHECK(!macro_name_valid((Str){"a\0b", 3}));
    // "macro-run:" and the longest name are the 47 bytes of a binding's action.
    char name[MACRO_MAX_NAME + 2];
    memset(name, 'n', sizeof name);
    CHECK(macro_name_valid((Str){name, MACRO_MAX_NAME}));
    CHECK(!macro_name_valid((Str){name, MACRO_MAX_NAME + 1}));
    CHECK_EQ(strlen("macro-run:") + MACRO_MAX_NAME, 47);
}

TEST(macro_list_of_a_folder) {
    Arena *a = arena_new(0);
    char dir[] = "/tmp/wye-macro-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    Str marker = S("left from before");
    Str *names = &marker;
    CHECK_EQ(macro_list(a, dir, &names), 0);
    CHECK(names == NULL);
    static const char *const files[] = {"zeta.json", "alpha.json",   ".hidden.json", "notes.txt",
                                        "b c.json",  "Alpha.json.x", "m.json",       ".json"};
    for (usize i = 0; i < ARRAY_LEN(files); i++)
        CHECK(os_write_file(str_cstr(a, str_fmt(a, "%s/%s", dir, files[i])), S("[]")));
    CHECK_EQ(macro_list(a, dir, &names), 3);
    CHECK_STR(names[0], S("alpha"));
    CHECK_STR(names[1], S("m"));
    CHECK_STR(names[2], S("zeta"));
    for (usize i = 0; i < ARRAY_LEN(files); i++)
        unlink(str_cstr(a, str_fmt(a, "%s/%s", dir, files[i])));
    rmdir(dir);
    names = &marker;
    CHECK_EQ(macro_list(a, dir, &names), 0); // no such folder
    CHECK(names == NULL);
    arena_free(a);
}
