// Edit predictions: the history of edits, the prompts and the answers, the engine against
// a scripted server, and the setup of the server.
#include "test.h"

#include "net/http.h"
#include "display/display_map.h"
#include "platform/os.h"
#include "platform/process.h"
#include "predict/history.h"
#include "predict/predict.h"
#include "predict/prompt.h"
#include "predict/server.h"

#include <dirent.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static Str data_file(Arena *a, const char *name) {
    Str out = {0};
    CHECK(os_read_file(a, str_cstr(a, str_fmt(a, "%s/predict/%s", WYE_TEST_DATA_DIR, name)), &out));
    return out;
}

// --- history ----------------------------------------------------------------------------

static void type_at(History *h, Rope *text, const char *path, u32 offset, const char *s, u64 ms) {
    Rope before = rope_clone(text);
    rope_replace(text, offset, offset, str_from_cstr(s));
    u32 first = rope_offset_to_point(text, offset).row;
    u32 last = rope_offset_to_point(text, offset + (u32)strlen(s)).row;
    history_edit(h, str_from_cstr(path), &before, text, first, last, ms);
    rope_free(&before);
}

TEST(predict_history_groups_typing_into_bursts) {
    ArenaMark scratch = scratch_begin(NULL);
    History *h = history_new();
    Rope text = rope_from_str(S("one\ntwo\nthree\nfour\nfive\nsix\n"));
    HistoryEdit e[HISTORY_MAX];
    CHECK_EQ(history_edits(h, scratch.arena, e, HISTORY_MAX), 0);
    // Three keys in a row are one burst, with two lines around it.
    type_at(h, &text, "a.txt", 13, "X", 0);
    type_at(h, &text, "a.txt", 14, "Y", 100);
    type_at(h, &text, "a.txt", 15, "Z", 200);
    CHECK_EQ(history_edits(h, scratch.arena, e, HISTORY_MAX), 1);
    CHECK_STR(e[0].path, S("a.txt"));
    CHECK_STR(e[0].before, S("one\ntwo\nthree\nfour\nfive"));
    CHECK_STR(e[0].after, S("one\ntwo\nthreeXYZ\nfour\nfive"));
    CHECK_EQ(e[0].row, 0);
    CHECK(history_before(h, S("a.txt")) != NULL);
    CHECK(history_before(h, S("b.txt")) == NULL);
    // A pause ends it; the next key starts another.
    history_tick(h, 200 + HISTORY_IDLE_MS);
    CHECK(history_before(h, S("a.txt")) == NULL);
    type_at(h, &text, "a.txt", 0, "#", 5000);
    CHECK_EQ(history_edits(h, scratch.arena, e, HISTORY_MAX), 2);
    CHECK_STR(e[1].before, S("one\ntwo\nthreeXYZ"));
    CHECK_STR(e[1].after, S("#one\ntwo\nthreeXYZ"));
    // Typing that is taken back leaves nothing.
    history_break(h);
    type_at(h, &text, "a.txt", 1, "q", 9000);
    Rope before = rope_clone(&text);
    rope_replace(&text, 1, 2, S(""));
    history_edit(h, S("a.txt"), &before, &text, 0, 0, 9100);
    rope_free(&before);
    history_break(h);
    CHECK_EQ(history_edits(h, scratch.arena, e, HISTORY_MAX), 2);
    rope_free(&text);
    history_free(h);
    scratch_end(scratch);
}

TEST(predict_history_far_edits_files_and_limits) {
    ArenaMark scratch = scratch_begin(NULL);
    History *h = history_new();
    ByteBuf big = {0};
    for (int i = 0; i < 40; i++) array_append(&big, (const u8 *)"line of text\n", 13);
    Rope text = rope_from_str((Str){(const char *)big.items, big.len});
    HistoryEdit e[HISTORY_MAX];
    // More than eight lines away is another burst, and so is another file.
    type_at(h, &text, "a.txt", 0, "A", 0);
    type_at(h, &text, "a.txt", rope_line_start(&text, 20), "B", 50);
    type_at(h, &text, "b.txt", rope_line_start(&text, 21), "C", 100);
    CHECK_EQ(history_edits(h, scratch.arena, e, HISTORY_MAX), 3);
    CHECK_EQ(e[1].row, 18);
    CHECK_STR(e[2].path, S("b.txt"));
    // Only the last eight are kept, the oldest going first.
    for (u32 i = 0; i < 12; i++) {
        history_break(h);
        type_at(h, &text, "a.txt", rope_line_start(&text, 30), i % 2 ? "x" : "y", 1000 + i);
    }
    CHECK_EQ(history_edits(h, scratch.arena, e, HISTORY_MAX), HISTORY_MAX);
    CHECK_EQ(e[0].row, 28);
    // A burst that is too long to be of use is left out.
    history_break(h);
    u32 n = history_edits(h, scratch.arena, e, HISTORY_MAX);
    char *wide = malloc(HISTORY_MAX_BYTES + 2);
    memset(wide, 'w', HISTORY_MAX_BYTES + 1);
    wide[HISTORY_MAX_BYTES + 1] = 0;
    type_at(h, &text, "a.txt", 0, wide, 50000);
    history_break(h);
    CHECK_EQ(history_edits(h, scratch.arena, e, HISTORY_MAX), n);
    // A file that was closed takes its unfinished burst with it.
    type_at(h, &text, "c.txt", 0, "k", 90000);
    history_forget(h, S("c.txt"));
    CHECK(history_before(h, S("c.txt")) == NULL);
    free(wide);
    array_free(&big);
    rope_free(&text);
    history_free(h);
    scratch_end(scratch);
}

// --- prompts ----------------------------------------------------------------------------

#define SHAPES_BEFORE                                                                              \
    "struct Shape {\n    int w;\n    int h;\n};\n\nint area(struct Shape s) {\n"                   \
    "    return s.w * s.h;\n}"
#define SHAPES_NOW                                                                                 \
    "struct Shape {\n    int w;\n    int h;\n    int depth;\n};\n\nint area(struct Shape s) {\n"   \
    "    return s.w * s.h;\n}"

TEST(predict_prompt_sweep_matches_stored_file) {
    ArenaMark scratch = scratch_begin(NULL);
    HistoryEdit edits[2] = {
        {S("src/shapes.h"), S("#define SHAPES 2"), S("#define SHAPES 3"), 0},
        {S("src/shapes.c"), S("    int w;\n    int h;"),
         S("    int w;\n    int h;\n    int depth;"), 1},
    };
    PredictInput in = {.format = PREDICT_SWEEP,
                       .path = S("src/shapes.c"),
                       .window = S(SHAPES_NOW),
                       .cursor = 40,
                       .original = S(SHAPES_BEFORE),
                       .excerpt = S(SHAPES_BEFORE),
                       .edits = edits,
                       .edit_count = 2,
                       .max_tokens = 2000};
    PredictPrompt p;
    CHECK(predict_prompt(scratch.arena, &in, &p));
    CHECK_STR(p.text, data_file(scratch.arena, "sweep.prompt"));
    CHECK_EQ(p.stop_count, 3);
    CHECK(!strcmp(p.stops[0], "<|file_sep|>"));
    // A small budget drops the oldest edit first, then cuts the excerpt at a line.
    in.max_tokens = 180;
    CHECK(predict_prompt(scratch.arena, &in, &p));
    CHECK(p.text.len <= 180 * 3);
    CHECK(str_find(p.text, S("SHAPES 3")) == STR_NPOS);
    CHECK(str_find(p.text, S("src/shapes.c.diff")) != STR_NPOS);
    CHECK(str_find(p.text, S("<|file_sep|>current/src/shapes.c\n" SHAPES_NOW "\n")) != STR_NPOS);
    // Too small for the window itself: no prompt.
    in.max_tokens = 40;
    CHECK(!predict_prompt(scratch.arena, &in, &p));
    // A file holding one of the format's tokens gets no prediction.
    in.max_tokens = 2000;
    in.window = S("char *sep = \"<|file_sep|>\";");
    CHECK(!predict_prompt(scratch.arena, &in, &p));
    scratch_end(scratch);
}

#define ZETA_WINDOW                                                                                \
    "struct Shape {\n    int w;\n    int h;\n    int depth;\n};\n\nint area(struct Shape s) {\n"   \
    "    return s.w * s.h;\n}\n\nint volume(struct Shape s) {\n    return 0;\n}"

TEST(predict_prompt_zeta_matches_stored_file) {
    ArenaMark scratch = scratch_begin(NULL);
    HistoryEdit edits[1] = {
        {S("src/shapes.c"), S("    int w;\n    int h;"),
         S("    int w;\n    int h;\n    int depth;"), 1},
    };
    PredictInput in = {.format = PREDICT_ZETA2_1,
                       .path = S("src/shapes.c"),
                       .window = S(ZETA_WINDOW),
                       .cursor =
                           (u32)strlen("struct Shape {\n    int w;\n    int h;\n    int depth;"),
                       .original = S(ZETA_WINDOW),
                       .before = S("#include \"shapes.h\"\n\n"),
                       .after = S("\nint main(void) {\n    return 0;\n}\n"),
                       .edits = edits,
                       .edit_count = 1,
                       .max_tokens = 1000};
    PredictPrompt p;
    CHECK(predict_prompt(scratch.arena, &in, &p));
    CHECK_STR(p.text, data_file(scratch.arena, "zeta.prompt"));
    CHECK_EQ(p.marker_count, 3);
    CHECK_EQ(p.markers[0], 0);
    CHECK_EQ(p.markers[2], (u32)strlen(ZETA_WINDOW));
    in.window = S("a <|user_cursor|> b");
    CHECK(!predict_prompt(scratch.arena, &in, &p));
    scratch_end(scratch);
}

// --- answers ----------------------------------------------------------------------------

static Str apply(Arena *a, Str text, const Replacement *edits, u32 count) {
    Str out = text;
    for (u32 i = count; i-- > 0;)
        out = str_concat(a, str_concat(a, str_sub(out, 0, edits[i].start), edits[i].text),
                         str_sub(out, edits[i].end, out.len));
    return out;
}

TEST(predict_diff_cuts_changes_down) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Replacement *e;
    u32 n;
    // Inside a line: only what differs.
    predict_diff(a, S("int a;\nint count = 1;\nint c;"), S("int a;\nint total = 1;\nint c;"), &e,
                 &n);
    CHECK_EQ(n, 1);
    CHECK_EQ(e[0].start, 11);
    CHECK_EQ(e[0].end, 16);
    CHECK_STR(e[0].text, S("total"));
    // An insertion at the end of a line.
    predict_diff(a, S("foo(\nbar"), S("foo(1, 2)\nbar"), &e, &n);
    CHECK_EQ(n, 1);
    CHECK_EQ(e[0].start, 4);
    CHECK_EQ(e[0].end, 4);
    CHECK_STR(e[0].text, S("1, 2)"));
    // Two lines that follow each other, each changed: two changes, not one across both.
    predict_diff(a, S("use(old);\nmore(old);\nz"), S("use(fresh);\nmore(fresh);\nz"), &e, &n);
    CHECK_EQ(n, 2);
    CHECK_EQ(e[0].start, 4);
    CHECK_EQ(e[0].end, 7);
    CHECK_STR(e[0].text, S("fresh"));
    CHECK_EQ(e[1].start, 15);
    CHECK_EQ(e[1].end, 18);
    CHECK_STR(e[1].text, S("fresh"));
    CHECK_STR(apply(a, S("use(old);\nmore(old);\nz"), e, n), S("use(fresh);\nmore(fresh);\nz"));
    // Whole lines added in the middle, at the end, removed at the end and at the start.
    static const char *const pairs[][2] = {{"a\nb\nc", "a\nb\nnew\nc"},
                                           {"a\nb", "a\nb\nc\nd"},
                                           {"a\nb\nc", "a"},
                                           {"a\nb\nc", "c"},
                                           {"a\nb\n", "a\nb\nc\n"},
                                           {"", "x"},
                                           {"x", ""},
                                           {"a\n\n", "a\n"},
                                           {"a", "a\n"},
                                           {"héllo wörld", "héllo würld"},
                                           {"x\ny", "y\nx"},
                                           {"a\nb\nc\nd", "a\nB\nc\nD"}};
    for (usize i = 0; i < ARRAY_LEN(pairs); i++) {
        Str old = str_from_cstr(pairs[i][0]), new = str_from_cstr(pairs[i][1]);
        predict_diff(a, old, new, &e, &n);
        CHECK(n > 0);
        for (u32 k = 0; k < n; k++) {
            CHECK(e[k].start <= e[k].end && e[k].end <= old.len);
            CHECK(k == 0 || e[k - 1].end <= e[k].start);
        }
        CHECK_STR(apply(a, old, e, n), new);
    }
    predict_diff(a, S("a\nb\nc\nd"), S("a\nB\nc\nD"), &e, &n);
    CHECK_EQ(n, 2);
    // A changed character is replaced whole, never cut inside its bytes.
    predict_diff(a, S("caf\xc3\xa9"), S("caf\xc3\xa8"), &e, &n);
    CHECK_EQ(n, 1);
    CHECK_EQ(e[0].start, 3);
    CHECK_EQ(e[0].end, 5);
    predict_diff(a, S("same\ntext"), S("same\ntext"), &e, &n);
    CHECK_EQ(n, 0);
    scratch_end(scratch);
}

TEST(predict_parse_sweep_answers) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    PredictInput in = {.format = PREDICT_SWEEP,
                       .path = S("m.c"),
                       .window = S("int count = 0;\nuse(count);\nreturn total;"),
                       .original = S("int total = 0;\nuse(count);\nreturn total;"),
                       .max_tokens = 2000};
    PredictPrompt p;
    PredictResult r;
    CHECK(predict_prompt(a, &in, &p));
    // The rest of a rename, with the line end the model writes before stopping.
    CHECK_EQ(
        predict_parse(a, &in, &p, S("int count = 0;\nuse(count);\nreturn count;\n"), false, &r),
        PREDICT_OK);
    CHECK_EQ(r.count, 1);
    CHECK_STR(r.edits[0].text, S("count"));
    CHECK_STR(apply(a, in.window, r.edits, r.count),
              S("int count = 0;\nuse(count);\nreturn count;"));
    CHECK_EQ(r.cursor, PREDICT_NO_CURSOR);
    CHECK_EQ(predict_parse(a, &in, &p, in.window, false, &r), PREDICT_SAME);
    CHECK_EQ(predict_parse(a, &in, &p, S("int count = 0;\nuse(count);   \nreturn total;\n\n"),
                           false, &r),
             PREDICT_BLANKS);
    CHECK_EQ(predict_parse(a, &in, &p, in.original, false, &r), PREDICT_UNDO);
    CHECK_EQ(predict_parse(a, &in, &p, S("int count = 0;\nuse(co"), true, &r), PREDICT_CUT);
    CHECK_EQ(predict_parse(a, &in, &p, S("int count = 0;\n\xff\xfe"), false, &r), PREDICT_UTF8);
    CHECK_EQ(predict_parse(a, &in, &p, S("int count<|im_start|> = 0;"), false, &r), PREDICT_TOKEN);
    ByteBuf many = {0};
    array_append(&many, (const u8 *)in.window.ptr, in.window.len);
    for (int i = 0; i < PREDICT_MAX_ADDED_ROWS + 1; i++)
        array_append(&many, (const u8 *)"\nmore", 5);
    CHECK_EQ(predict_parse(a, &in, &p, (Str){(const char *)many.items, many.len}, false, &r),
             PREDICT_LONG);
    array_free(&many);
    scratch_end(scratch);
}

TEST(predict_parse_zeta_answers) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    PredictInput in = {.format = PREDICT_ZETA2_1,
                       .path = S("src/shapes.c"),
                       .window = S(ZETA_WINDOW),
                       .cursor = 10,
                       .original = S(ZETA_WINDOW),
                       .max_tokens = 1000};
    PredictPrompt p;
    PredictResult r;
    CHECK(predict_prompt(a, &in, &p));
    CHECK_EQ(p.marker_count, 3);
    // Only the part between two markers is written; the cursor's mark is taken out.
    Str answer = S("<|marker_2|>}\n\nint volume(struct Shape s) {\n    return s.w * s.h * "
                   "s.depth;<|user_cursor|>\n}<|marker_3|>\n");
    CHECK_EQ(predict_parse(a, &in, &p, answer, false, &r), PREDICT_OK);
    CHECK_EQ(r.count, 1);
    CHECK_STR(r.edits[0].text, S("s.w * s.h * s.depth"));
    CHECK(str_find(r.window, S("user_cursor")) == STR_NPOS);
    CHECK_EQ(r.cursor, (u32)(str_find(r.window, S("s.depth;")) + 8));
    // Across both parts.
    CHECK_EQ(predict_parse(a, &in, &p, S("<|marker_1|>struct Shape;<|marker_3|>"), false, &r),
             PREDICT_OK);
    CHECK_STR(r.window, S("struct Shape;"));
    // The same text again is no change.
    Str same = str_concat(a, str_concat(a, S("<|marker_1|>"), str_sub(in.window, 0, p.markers[1])),
                          S("<|marker_2|>"));
    CHECK_EQ(predict_parse(a, &in, &p, same, false, &r), PREDICT_SAME);
    static const char *const bad[] = {"struct Shape;",
                                      "<|marker_1|>struct Shape;",
                                      "<|marker_2|>x<|marker_1|>",
                                      "<|marker_1|>x<|marker_9|>",
                                      "<|marker_1|>x<|marker_1|>",
                                      "<|marker_|>x<|marker_2|>",
                                      "<|marker_1|>x<|marker_2|> and more",
                                      ""};
    for (usize i = 0; i < ARRAY_LEN(bad); i++)
        CHECK_EQ(predict_parse(a, &in, &p, str_from_cstr(bad[i]), false, &r), PREDICT_FORMAT);
    CHECK_EQ(predict_parse(a, &in, &p, S("<|marker_1|>a<[fim-suffix]>b<|marker_2|>"), false, &r),
             PREDICT_TOKEN);
    CHECK_EQ(predict_parse(a, &in, &p, S("<|marker_1|>a<|marker_2|>b<|marker_3|>"), false, &r),
             PREDICT_TOKEN);
    scratch_end(scratch);
}

TEST(predict_window_and_excerpt) {
    ByteBuf b = {0};
    for (int i = 0; i < 300; i++) array_append(&b, (const u8 *)"0123456789\n", 11);
    Rope text = rope_from_str((Str){(const char *)b.items, b.len});
    PredictWindow w;
    CHECK(predict_window(&text, 11 * 100 + 3, &w));
    CHECK_EQ(w.first_row, 90);
    CHECK_EQ(w.rows, 21);
    CHECK_EQ(w.start, 11 * 90);
    CHECK_EQ(w.end, 11 * 110 + 10);
    CHECK(predict_window(&text, 0, &w));
    CHECK_EQ(w.first_row, 0);
    CHECK_EQ(w.rows, 11);
    CHECK(predict_window(&text, rope_len(&text), &w));
    CHECK_EQ(w.first_row, 290);
    CHECK_EQ(w.end, rope_len(&text));
    // Long lines: fewer of them; a line longer than a window: none.
    Rope wide = rope_new();
    for (int i = 0; i < 9; i++) {
        for (int k = 0; k < 50; k++) rope_append(&wide, S("0123456789"));
        rope_append(&wide, S("\n"));
    }
    CHECK(predict_window(&wide, 501 * 4 + 7, &w));
    CHECK(w.end - w.start <= PREDICT_WINDOW_BYTES);
    CHECK(w.first_row <= 4 && w.first_row + w.rows > 4);
    CHECK_EQ(w.rows, 4);
    Rope huge = rope_new();
    for (int k = 0; k < 300; k++) rope_append(&huge, S("0123456789"));
    CHECK(!predict_window(&huge, 5, &w));
    // An excerpt starts at a multiple of forty lines and holds the window.
    CHECK_EQ(predict_excerpt_start(0), 0);
    CHECK_EQ(predict_excerpt_start(79), 0);
    CHECK_EQ(predict_excerpt_start(125), 40);
    for (u32 row = 0; row < 1000; row += 7) {
        u32 start = predict_excerpt_start(row);
        CHECK_EQ(start % PREDICT_EXCERPT_STEP, 0);
        CHECK(start + PREDICT_WINDOW_ROWS <= row + PREDICT_WINDOW_ROWS);
        CHECK(row + PREDICT_WINDOW_ROWS < start + PREDICT_EXCERPT_ROWS);
    }
    rope_free(&text);
    rope_free(&wide);
    rope_free(&huge);
    array_free(&b);
}

// --- settings ---------------------------------------------------------------------------

TEST(predict_settings_and_globs) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    PredictSettings s;
    predict_settings_parse(NULL, &s);
    CHECK(!s.enabled && s.download && !s.subtle && !s.error[0]);
    CHECK(!strcmp(s.model, "zeta-2.1"));
    CHECK_EQ(s.glob_count, 3);
    CHECK(predict_settings_allow(&s, S("c"), S("src/main.c")));
    CHECK(!predict_settings_allow(&s, S(""), S(".env")));
    CHECK(!predict_settings_allow(&s, S(""), S("deploy/.env.local")));
    CHECK(!predict_settings_allow(&s, S(""), S("keys/server.pem")));
    predict_settings_free(&s);

    const JsonValue *v = json_parse(a,
                                    S("{\"enabled\": true, \"mode\": \"subtle\", \"model\": "
                                      "\"sweep-1.5b\", \"download\": false, \"server_path\": "
                                      "\"/opt/llama-server\", \"disabled_languages\": "
                                      "[\"markdown\", 7], \"disabled_globs\": [\"secret/**\"]}"),
                                    NULL);
    PredictSettings t;
    predict_settings_parse(v, &t);
    CHECK(t.enabled && t.subtle && !t.download && !t.error[0]);
    CHECK(!strcmp(t.model, "sweep-1.5b") && !strcmp(t.server_path, "/opt/llama-server"));
    CHECK_EQ(t.language_count, 1);
    CHECK(!predict_settings_allow(&t, S("markdown"), S("notes.md")));
    CHECK(!predict_settings_allow(&t, S("c"), S("secret/deep/a.c")));
    CHECK(predict_settings_allow(&t, S("c"), S(".env")));
    PredictSettings same;
    predict_settings_parse(v, &same);
    CHECK(predict_settings_same(&t, &same));
    CHECK(!predict_settings_same(&t, &s));
    predict_settings_free(&same);
    predict_settings_free(&t);

    // Mistakes turn predictions off and say why.
    static const char *const wrong[] = {
        "{\"enabled\": true, \"model\": \"gpt\"}",
        "{\"enabled\": true, \"mode\": \"loud\"}",
        "{\"enabled\": true, \"model\": \"custom\"}",
        "{\"enabled\": true, \"model\": \"custom\", \"custom\": {}}",
        "{\"enabled\": true, \"model\": \"custom\", \"custom\": {\"api_url\": "
        "\"http://example.com:8012\"}}",
        "{\"enabled\": true, \"model\": \"custom\", \"custom\": {\"api_url\": "
        "\"https://127.0.0.1:8012\"}}",
        "{\"enabled\": true, \"model\": \"custom\", \"custom\": {\"api_url\": "
        "\"http://127.0.0.1:8012\", \"model_path\": \"/m.gguf\"}}",
        "{\"enabled\": true, \"model\": \"custom\", \"custom\": {\"model_path\": \"/m.gguf\", "
        "\"prompt_format\": \"chat\"}}"};
    for (usize i = 0; i < ARRAY_LEN(wrong); i++) {
        PredictSettings w;
        predict_settings_parse(json_parse(a, str_from_cstr(wrong[i]), NULL), &w);
        CHECK(!w.enabled);
        CHECK(w.error[0] != 0);
        predict_settings_free(&w);
    }
    PredictSettings c;
    predict_settings_parse(
        json_parse(a,
                   S("{\"enabled\": true, \"model\": \"custom\", \"custom\": {\"api_url\": "
                     "\"http://localhost:8012/\", \"model\": \"mine\", \"prompt_format\": "
                     "\"zeta2_1\", \"max_prompt_tokens\": 99999, \"debounce_ms\": 20}}"),
                   NULL),
        &c);
    CHECK(c.enabled && !c.error[0]);
    CHECK(!strcmp(c.custom_api_url, "http://localhost:8012") && !strcmp(c.custom_model, "mine"));
    CHECK_EQ(c.custom_format, PREDICT_ZETA2_1);
    CHECK_EQ(c.custom_max_prompt_tokens, 16000);
    CHECK_EQ(c.custom_debounce_ms, 20);
    predict_settings_free(&c);

    CHECK(predict_glob_match(S("**/.env*"), S(".env")));
    CHECK(predict_glob_match(S("**/.env*"), S("a/b/.env.production")));
    CHECK(!predict_glob_match(S("**/.env*"), S("a/env")));
    CHECK(predict_glob_match(S("*.key"), S("id.key")));
    CHECK(!predict_glob_match(S("*.key"), S("a/id.key")));
    CHECK(predict_glob_match(S("src/?.c"), S("src/a.c")));
    CHECK(!predict_glob_match(S("src/?.c"), S("src/ab.c")));
    CHECK(predict_glob_match(S("docs/**"), S("docs/a/b.md")));
    CHECK(predict_url_is_loopback(S("http://127.0.0.1:8012")));
    CHECK(predict_url_is_loopback(S("http://localhost")));
    CHECK(!predict_url_is_loopback(S("http://127.0.0.1.example.com")));
    CHECK(!predict_url_is_loopback(S("http://10.0.0.2:8012")));
    CHECK(!predict_url_is_loopback(S("http://127.0.0.1:8012/v1")));
    CHECK(predict_model_find(S("zeta-2.1")) != NULL && predict_model_find(S("sweep-1.5b")) != NULL);
    CHECK(predict_model_find(S("custom")) == NULL);
    CHECK(predict_server_build("Darwin", "arm64") != NULL);
    CHECK(predict_server_build("Plan9", "mips") == NULL);
    scratch_end(scratch);
}

// --- the engine, against the scripted server ------------------------------------------------

typedef struct Scene {
    Process *server;
    int port;
    Buffer *buf;
    Predictor *p;
    PredictDoc doc;
    PredictConfig config;
} Scene;

static u64 now_ms(void) {
    return os_now_ns() / 1000000;
}

static void scene_start(Scene *s, const char *text, PredictFormat format) {
    *s = (Scene){0};
    char *argv[] = {WYE_FAKE_MODEL, NULL};
    s->server = process_start(argv, NULL, NULL, NULL, NULL);
    CHECK(s->server != NULL);
    ByteBuf out = {0};
    for (int i = 0;
         s->server && i < 5000 && !memchr(out.items ? out.items : (u8 *)"", '\n', out.len); i++) {
        channel_receive(process_channel(s->server), &out);
        os_sleep_ms(1);
    }
    array_push(&out, 0);
    if (out.len > 5) s->port = atoi((const char *)out.items + 5);
    CHECK(s->port > 0);
    array_free(&out);
    s->buf = buf_new(1, str_from_cstr(text));
    s->p = predictor_new(NULL, NULL);
    s->doc = (PredictDoc){.id = s->buf, .path = S("src/shapes.c"), .buf = s->buf};
    s->config = (PredictConfig){.format = format, .max_prompt_tokens = 2000, .debounce_ms = 10};
    snprintf(s->config.name, sizeof s->config.name, "fake");
    snprintf(s->config.url, sizeof s->config.url, "http://127.0.0.1:%d", s->port);
    predictor_configure(s->p, &s->config);
}

static void scene_end(Scene *s) {
    predictor_free(s->p);
    buf_free(s->buf);
    process_stop(s->server, 500);
}

// A key of the person: the edit, and the engine told of it.
static void type(Scene *s, u32 start, u32 end, const char *text) {
    Rope before = rope_clone(buf_text(s->buf));
    buf_edit(s->buf, start, end, str_from_cstr(text));
    const Rope *now = buf_text(s->buf);
    s->doc.cursor = start + (u32)strlen(text);
    predictor_edited(s->p, &s->doc, &before, rope_offset_to_point(now, start).row,
                     rope_offset_to_point(now, s->doc.cursor).row, now_ms());
    rope_free(&before);
}

static u32 find_in(const Scene *s, const char *what) {
    ArenaMark scratch = scratch_begin(NULL);
    usize at = str_find(rope_to_str(buf_text(s->buf), scratch.arena), str_from_cstr(what));
    scratch_end(scratch);
    CHECK(at != STR_NPOS);
    return at == STR_NPOS ? 0 : (u32)at;
}

static Str text_of(const Scene *s, Arena *a) {
    return rope_to_str(buf_text(s->buf), a);
}

// Polls until the request that was due has come and gone.
static void settle(Scene *s) {
    u64 until = now_ms() + 8000;
    bool asked = false;
    PredictStats st;
    predictor_stats(s->p, &st);
    u32 before = st.requests;
    while (now_ms() < until) {
        predictor_poll(s->p, &s->doc, now_ms());
        predictor_stats(s->p, &st);
        if (st.requests > before) asked = true;
        if (asked && !predictor_busy(s->p)) break;
        if (!asked && !predictor_next_ms(s->p) && !predictor_busy(s->p)) break;
        os_sleep_ms(1);
    }
}

static void collect(void *user, Str bytes) {
    array_append((ByteBuf *)user, (const u8 *)bytes.ptr, bytes.len);
}

// What the scripted server says it was asked: "completions" or "warmups".
static int server_count(const Scene *s, const char *key) {
    ArenaMark scratch = scratch_begin(NULL);
    HttpRequest req = {.method = "GET",
                       .url = str_fmt(scratch.arena, "http://127.0.0.1:%d/stats", s->port)};
    ByteBuf body = {0};
    HttpCall *c = http_start(&req, NULL, NULL);
    while (http_poll(c, collect, &body)) os_sleep_ms(1);
    const JsonValue *v = json_parse(scratch.arena, (Str){(const char *)body.items, body.len}, NULL);
    int n = v ? (int)json_int(json_get(v, key), -1) : -1;
    http_free(c);
    array_free(&body);
    scratch_end(scratch);
    return n;
}

#define SHAPES_FILE                                                                                \
    "#include <stdio.h>\n\nstruct Shape {\n    int w;\n    int h;\n};\n\n"                         \
    "int area(struct Shape s) {\n    return s.w * s.h;\n}\n"

TEST(predict_engine_field_added_then_accepted_and_undone) {
    for (int format = 0; format < 2; format++) {
        ArenaMark scratch = scratch_begin(NULL);
        Scene s;
        scene_start(&s, SHAPES_FILE, format ? PREDICT_ZETA2_1 : PREDICT_SWEEP);
        PredictShown shown;
        CHECK(!predictor_shown(s.p, &s.doc, &shown));
        // A field is typed into the struct; the function below is offered its change.
        type(&s, find_in(&s, "};"), find_in(&s, "};"), "    int depth;\n");
        settle(&s);
        CHECK(predictor_shown(s.p, &s.doc, &shown));
        CHECK_STR(shown.text, S(" * s.depth"));
        CHECK_EQ(shown.start, shown.end);
        CHECK_EQ(shown.start, find_in(&s, "s.h;") + 3);
        CHECK_EQ(shown.remaining, 1);
        // Nothing of it is in the buffer until it is accepted.
        CHECK(str_find(text_of(&s, scratch.arena), S("s.depth")) == STR_NPOS);
        u64 undo_before = buf_undo_id(s.buf);
        predictor_accept(s.p, &s.doc);
        Str text = str_dup(scratch.arena, shown.text);
        type(&s, shown.start, shown.end, str_cstr(scratch.arena, text));
        CHECK(str_find(text_of(&s, scratch.arena), S("return s.w * s.h * s.depth;")) != STR_NPOS);
        CHECK(!predictor_shown(s.p, &s.doc, &shown));
        // One step takes it back.
        CHECK(buf_undo_id(s.buf) != undo_before);
        buf_undo(s.buf);
        CHECK(str_find(text_of(&s, scratch.arena), S("s.depth")) == STR_NPOS);
        CHECK(str_find(text_of(&s, scratch.arena), S("int depth;")) != STR_NPOS);
        PredictStats st;
        predictor_stats(s.p, &st);
        CHECK_EQ(st.accepted, 1);
        CHECK(st.requests >= 1 && st.tokens_in > 0 && st.tokens_out > 0);
        scene_end(&s);
        scratch_end(scratch);
    }
}

TEST(predict_engine_typing_along_asks_nothing) {
    Scene s;
    scene_start(&s, "void hello(const char *name) {\n    greet\n}\n", PREDICT_SWEEP);
    PredictShown shown;
    u32 at = find_in(&s, "greet") + 5;
    type(&s, at, at, "(");
    settle(&s);
    CHECK(predictor_shown(s.p, &s.doc, &shown));
    CHECK_STR(shown.text, S("name);"));
    PredictStats st;
    predictor_stats(s.p, &st);
    u32 asked = st.requests;
    int served = server_count(&s, "completions");
    // Typing what it says shortens it, and nothing is asked.
    type(&s, at + 1, at + 1, "n");
    CHECK(predictor_shown(s.p, &s.doc, &shown));
    CHECK_STR(shown.text, S("ame);"));
    CHECK_EQ(shown.start, at + 2);
    type(&s, at + 2, at + 2, "a");
    for (int i = 0; i < 60; i++) {
        predictor_poll(s.p, &s.doc, now_ms());
        os_sleep_ms(2);
    }
    CHECK(predictor_shown(s.p, &s.doc, &shown));
    CHECK_STR(shown.text, S("me);"));
    predictor_stats(s.p, &st);
    CHECK_EQ(st.requests, asked);
    CHECK_EQ(server_count(&s, "completions"), served);
    // Typing something else drops it and asks again.
    type(&s, at + 3, at + 3, "X");
    CHECK(!predictor_shown(s.p, &s.doc, &shown));
    settle(&s);
    predictor_stats(s.p, &st);
    CHECK_EQ(st.requests, asked + 1);
    CHECK_EQ(st.dismissed, 1);
    scene_end(&s);
}

TEST(predict_engine_late_answers_and_remote_edits) {
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf file = {0};
    array_append(&file, (const u8 *)"// FAKE_SLOW\nint renamed_value = 1;\nuse(old_value);\n", 52);
    for (int i = 0; i < 60; i++) array_append(&file, (const u8 *)"int filler;\n", 12);
    array_push(&file, 0);
    PredictShown shown;
    PredictStats st;
    // A change by someone else inside the window while the answer is on its way: dropped.
    Scene s;
    scene_start(&s, (const char *)file.items, PREDICT_SWEEP);
    type(&s, find_in(&s, " = 1"), find_in(&s, " = 1"), "");
    type(&s, 0, 0, " ");
    u64 until = now_ms() + 3000;
    while (!predictor_busy(s.p) && now_ms() < until) {
        predictor_poll(s.p, &s.doc, now_ms());
        os_sleep_ms(1);
    }
    CHECK(predictor_busy(s.p));
    buf_edit(s.buf, find_in(&s, "use("), find_in(&s, "use("), S("remote "));
    predictor_interrupted(s.p);
    settle(&s);
    CHECK(!predictor_shown(s.p, &s.doc, &shown));
    predictor_stats(s.p, &st);
    CHECK_EQ(st.late, 1);
    CHECK_EQ(st.shown, 0);
    scene_end(&s);

    // The same far from the window: the answer still fits, where the text now is.
    scene_start(&s, (const char *)file.items, PREDICT_SWEEP);
    type(&s, 0, 0, " ");
    until = now_ms() + 3000;
    while (!predictor_busy(s.p) && now_ms() < until) {
        predictor_poll(s.p, &s.doc, now_ms());
        os_sleep_ms(1);
    }
    u32 end = buf_len(s.buf);
    buf_edit(s.buf, end, end, S("int remote_line;\n"));
    predictor_interrupted(s.p);
    settle(&s);
    CHECK(predictor_shown(s.p, &s.doc, &shown));
    // "old" becomes "renamed": the "d" they share is left alone.
    CHECK_STR(shown.text, S("rename"));
    CHECK_EQ(shown.start, find_in(&s, "old_value"));
    CHECK_EQ(shown.end, shown.start + 2);
    // While it is shown: an edit elsewhere leaves it, one inside it drops it.
    buf_edit(s.buf, buf_len(s.buf), buf_len(s.buf), S("int another;\n"));
    CHECK(predictor_shown(s.p, &s.doc, &shown));
    CHECK_EQ(shown.start, find_in(&s, "old_value"));
    u32 inside = find_in(&s, "old_value") + 1;
    buf_edit(s.buf, inside, inside, S("!"));
    CHECK(!predictor_shown(s.p, &s.doc, &shown));
    predictor_stats(s.p, &st);
    CHECK_EQ(st.dismissed, 1);
    scene_end(&s);

    // A key while the answer is on its way: the request is given up for a new one.
    scene_start(&s, (const char *)file.items, PREDICT_SWEEP);
    type(&s, 0, 0, " ");
    until = now_ms() + 3000;
    while (!predictor_busy(s.p) && now_ms() < until) {
        predictor_poll(s.p, &s.doc, now_ms());
        os_sleep_ms(1);
    }
    type(&s, 1, 1, " ");
    CHECK(!predictor_busy(s.p));
    predictor_stats(s.p, &st);
    CHECK_EQ(st.cancelled, 1);
    settle(&s);
    CHECK(predictor_shown(s.p, &s.doc, &shown));
    scene_end(&s);
    array_free(&file);
    scratch_end(scratch);
}

TEST(predict_engine_changes_one_at_a_time) {
    ArenaMark scratch = scratch_begin(NULL);
    Scene s;
    scene_start(&s, "int first_todo;\nint keep;\nint second_todo;\n// add a line here\nint z;\n",
                PREDICT_SWEEP);
    PredictShown shown;
    PredictStats st;
    u32 at = find_in(&s, "int z;") + 6;
    type(&s, at, at, " ");
    settle(&s);
    // The nearest to the cursor first; accepting it shows the next without asking.
    CHECK(predictor_shown(s.p, &s.doc, &shown));
    CHECK_EQ(shown.remaining, 3);
    CHECK_STR(shown.text, S("int added_line;\n"));
    predictor_stats(s.p, &st);
    u32 asked = st.requests;
    for (int i = 0; i < 3; i++) {
        CHECK(predictor_shown(s.p, &s.doc, &shown));
        CHECK_EQ(shown.remaining, (u32)(3 - i));
        predictor_accept(s.p, &s.doc);
        char *text = str_cstr(scratch.arena, shown.text);
        u32 start = shown.start, end = shown.end;
        type(&s, start, end, text);
        predictor_stats(s.p, &st);
        if (i < 2) CHECK_EQ(st.requests, asked);
    }
    CHECK_STR(text_of(&s, scratch.arena),
              S("int first_done;\nint keep;\nint second_done;\n// add a line here\nint "
                "added_line;\nint z; \n"));
    predictor_stats(s.p, &st);
    CHECK_EQ(st.accepted, 1);
    // Dismissed: gone, and counted.
    scene_end(&s);
    scene_start(&s, "int first_todo;\n", PREDICT_SWEEP);
    type(&s, 0, 0, " ");
    settle(&s);
    CHECK(predictor_shown(s.p, &s.doc, &shown));
    predictor_dismiss(s.p);
    CHECK(!predictor_shown(s.p, &s.doc, &shown));
    predictor_stats(s.p, &st);
    CHECK_EQ(st.dismissed, 1);
    scene_end(&s);
    scratch_end(scratch);
}

TEST(predict_engine_bad_answers_and_dead_servers) {
    static const struct {
        const char *text;
        PredictVerdict verdict;
        bool failed;
    } cases[] = {
        {"// FAKE_CUT\nint first_todo;\n", PREDICT_CUT, false},
        {"// FAKE_CLOSE\nint first_todo;\n", PREDICT_OK, true},
        {"// FAKE_GARBAGE\nint first_todo;\n", PREDICT_OK, true},
        {"// FAKE_STATUS\nint first_todo;\n", PREDICT_OK, true},
        {"// nothing to do here\nint done;\n", PREDICT_SAME, false},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Scene s;
        scene_start(&s, cases[i].text, PREDICT_SWEEP);
        type(&s, 0, 0, " ");
        settle(&s);
        PredictShown shown;
        PredictStats st;
        CHECK(!predictor_shown(s.p, &s.doc, &shown));
        predictor_stats(s.p, &st);
        char why[160] = "";
        if (cases[i].failed) {
            CHECK_EQ(st.failed, 1);
            CHECK(predictor_take_unreachable(s.p, why, sizeof why));
            CHECK(why[0] != 0);
            CHECK(!predictor_take_unreachable(s.p, why, sizeof why));
            // It tries again later, by itself.
            CHECK(predictor_next_ms(s.p) >= now_ms() + 500);
        } else {
            CHECK_EQ(st.rejected, 1);
            CHECK_EQ(st.last_verdict, cases[i].verdict);
            CHECK(!predictor_take_unreachable(s.p, why, sizeof why));
        }
        scene_end(&s);
    }
    // Nobody listening at all.
    Scene s;
    scene_start(&s, "int first_todo;\n", PREDICT_SWEEP);
    process_stop(s.server, 500);
    type(&s, 0, 0, " ");
    settle(&s);
    char why[160] = "";
    CHECK(predictor_take_unreachable(s.p, why, sizeof why));
    PredictStats st;
    predictor_stats(s.p, &st);
    CHECK_EQ(st.failed, 1);
    predictor_free(s.p);
    buf_free(s.buf);
}

TEST(predict_engine_warms_up_and_reports_numbers) {
    Scene s;
    scene_start(&s, "int first_todo;\n", PREDICT_SWEEP);
    PredictSetup setup = {.state = PREDICT_SETUP_READY, .sleeps = true};
    snprintf(setup.name, sizeof setup.name, "fake");
    char text[200];
    CHECK_EQ(predict_status(s.p, &setup, now_ms(), false, text, sizeof text), PREDICT_TONE_NORMAL);
    CHECK(!strcmp(text, "fake: ready"));
    // The cursor rests in a file: the server is made to read the prompt, and nothing shows.
    u64 until = now_ms() + 3000;
    while (server_count(&s, "warmups") < 1 && now_ms() < until) {
        predictor_poll(s.p, &s.doc, now_ms());
        os_sleep_ms(5);
    }
    CHECK_EQ(server_count(&s, "warmups"), 1);
    CHECK_EQ(server_count(&s, "completions"), 0);
    PredictShown shown;
    PredictStats st;
    settle(&s);
    CHECK(!predictor_shown(s.p, &s.doc, &shown));
    predictor_stats(s.p, &st);
    CHECK_EQ(st.requests, 0);
    CHECK(!strcmp(text, "fake: ready"));
    // A prediction, with the server's own numbers.
    type(&s, 0, 0, " ");
    settle(&s);
    CHECK(predictor_shown(s.p, &s.doc, &shown));
    predict_status(s.p, &setup, now_ms(), false, text, sizeof text);
    CHECK(!strncmp(text, "fake  in ", 9));
    CHECK(strstr(text, " new)  out ") != NULL);
    CHECK(strstr(text, "45 tok/s") != NULL);
    CHECK(text[strlen(text) - 1] == 's');
    predict_status(s.p, &setup, now_ms(), true, text, sizeof text);
    CHECK(!strncmp(text, "fake  ", 6) && !strstr(text, "tok/s"));
    // Long without a request: the server has let the model go.
    predict_status(s.p, &setup, now_ms() + PREDICT_SLEEP_MS + 1, false, text, sizeof text);
    CHECK(!strcmp(text, "fake: asleep"));
    predictor_stats(s.p, &st);
    CHECK(st.median_ms <= st.p90_ms && st.median_first_ms <= st.median_ms);
    scene_end(&s);

    // A server that only counts tokens, and one that says nothing.
    scene_start(&s, "// FAKE_USAGE\nint first_todo;\n", PREDICT_SWEEP);
    type(&s, 0, 0, " ");
    settle(&s);
    predict_status(s.p, &setup, now_ms(), false, text, sizeof text);
    CHECK(!strncmp(text, "fake  in ", 9) && strstr(text, "  out ") && !strstr(text, "new"));
    scene_end(&s);
    scene_start(&s, "// FAKE_BARE\nint first_todo;\n", PREDICT_SWEEP);
    type(&s, 0, 0, " ");
    settle(&s);
    CHECK_EQ(predict_status(s.p, &setup, now_ms(), false, text, sizeof text), PREDICT_TONE_NORMAL);
    CHECK(!strncmp(text, "fake  ", 6) && !strstr(text, " in "));
    scene_end(&s);

    // The states before there is a server.
    setup = (PredictSetup){.state = PREDICT_SETUP_OFF};
    snprintf(setup.name, sizeof setup.name, "zeta-2.1");
    predict_status(NULL, &setup, 0, false, text, sizeof text);
    CHECK(!strcmp(text, ""));
    setup.state = PREDICT_SETUP_DOWNLOADING;
    setup.percent = 42;
    setup.total_bytes = 5071410080ull;
    predict_status(NULL, &setup, 0, false, text, sizeof text);
    CHECK(!strcmp(text, "zeta-2.1: downloading 42% of 5.1 GB"));
    predict_status(NULL, &setup, 0, true, text, sizeof text);
    CHECK(!strcmp(text, "zeta-2.1  42%"));
    setup.state = PREDICT_SETUP_STARTING;
    predict_status(NULL, &setup, 0, false, text, sizeof text);
    CHECK(!strcmp(text, "zeta-2.1: starting"));
    setup.state = PREDICT_SETUP_READY;
    predict_status(NULL, &setup, 0, false, text, sizeof text);
    CHECK(!strcmp(text, "zeta-2.1: ready"));
    setup.state = PREDICT_SETUP_FAILED;
    snprintf(setup.message, sizeof setup.message, "not enough disk space");
    CHECK_EQ(predict_status(NULL, &setup, 0, false, text, sizeof text), PREDICT_TONE_BAD);
    CHECK(!strcmp(text, "zeta-2.1: not enough disk space"));
}

TEST(predict_accepted_edit_converges_on_two_replicas) {
    ArenaMark scratch = scratch_begin(NULL);
    Scene s;
    scene_start(&s, SHAPES_FILE, PREDICT_SWEEP);
    Buffer *other = buf_new(2, S(SHAPES_FILE));
    type(&s, find_in(&s, "};"), find_in(&s, "};"), "    int depth;\n");
    settle(&s);
    PredictShown shown;
    CHECK(predictor_shown(s.p, &s.doc, &shown));
    // Meanwhile the other replica writes elsewhere.
    buf_edit(other, 0, 0, S("// theirs\n"));
    predictor_accept(s.p, &s.doc);
    type(&s, shown.start, shown.end, str_cstr(scratch.arena, shown.text));
    // The accepted prediction is an operation like any other.
    for (usize i = 0; i < buf_op_count(s.buf); i++) buf_apply(other, buf_op(s.buf, i));
    for (usize i = 0; i < buf_op_count(other); i++) buf_apply(s.buf, buf_op(other, i));
    CHECK(rope_eq(buf_text(s.buf), buf_text(other)));
    CHECK(str_find(text_of(&s, scratch.arena), S("// theirs\n")) == 0);
    CHECK(str_find(text_of(&s, scratch.arena), S("s.w * s.h * s.depth;")) != STR_NPOS);
    buf_free(other);
    scene_end(&s);
    scratch_end(scratch);
}

static Str shown_row(const DisplayMap *dm, Arena *a) {
    DisplayRow r;
    if (!dmap_row(dm, 0, a, &r)) return S("<none>");
    ByteBuf out = {0};
    for (u32 i = 0; i < r.count; i++)
        array_append(&out, (const u8 *)r.clusters[i].text.ptr, r.clusters[i].text.len);
    Str text = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}

TEST(predict_inlays_of_hints_and_predictions_coexist) {
    Buffer *buf = buf_new(1, S("foo(1, 2)\nbar\n"));
    DisplayMap *dm = dmap_new(buf);
    InlaySpec hints[2] = {{4, S("a: ")}, {7, S("b: ")}};
    InlaySpec ghost = {4, S("ghost")};
    dmap_set_inlays(dm, hints, 2);
    dmap_set_inlays_of(dm, DMAP_INLAYS_PREDICTION, &ghost, 1);
    ArenaMark scratch = scratch_begin(NULL);
    CHECK_STR(shown_row(dm, scratch.arena), S("foo(a: ghost1, b: 2)"));
    // Each set is replaced on its own.
    dmap_set_inlays(dm, hints, 1);
    CHECK_STR(shown_row(dm, scratch.arena), S("foo(a: ghost1, 2)"));
    dmap_set_inlays_of(dm, DMAP_INLAYS_PREDICTION, NULL, 0);
    CHECK_STR(shown_row(dm, scratch.arena), S("foo(a: 1, 2)"));
    dmap_set_inlays_of(dm, DMAP_INLAYS_PREDICTION, &ghost, 1);
    dmap_set_inlays(dm, NULL, 0);
    CHECK_STR(shown_row(dm, scratch.arena), S("foo(ghost1, 2)"));
    dmap_check(dm);
    scratch_end(scratch);
    dmap_free(dm);
    buf_free(buf);
}

static PredictLayout layout_of(const char *text, u32 start, u32 end, const char *with) {
    Rope rope = rope_from_str(str_from_cstr(text));
    PredictLayout out = predict_layout(&rope, start, end, str_from_cstr(with));
    rope_free(&rope);
    return out;
}

TEST(predict_layout_ghost_text_on_the_line) {
    PredictLayout l = layout_of("int a;\nint b;\n", 5, 5, " = 1");
    CHECK(l.ghost);
    CHECK_STR(l.on_line, S(" = 1"));
    CHECK_EQ(l.line_count, 0);
    CHECK_EQ(l.lines.len, 0);
}

TEST(predict_layout_lines_below_the_end_of_a_line) {
    // After "int a;": the rest of the line, then two lines of their own.
    PredictLayout l = layout_of("int a;\nint b;\n", 6, 6, " // one\nint c;\nint d;");
    CHECK(l.ghost);
    CHECK(!l.above);
    CHECK_STR(l.on_line, S(" // one"));
    CHECK_STR(l.lines, S("int c;\nint d;"));
    CHECK_EQ(l.line_count, 2);
    // Nothing for the line itself, and an empty line at the end is a line.
    l = layout_of("int a;\nint b;\n", 6, 6, "\nint c;\n");
    CHECK(l.ghost);
    CHECK(!l.above);
    CHECK_EQ(l.on_line.len, 0);
    CHECK_STR(l.lines, S("int c;\n"));
    CHECK_EQ(l.line_count, 2);
    // The end of the text is the end of a line.
    l = layout_of("int a;", 6, 6, "\nint b;");
    CHECK(l.ghost);
    CHECK_STR(l.lines, S("int b;"));
    CHECK_EQ(l.line_count, 1);
}

TEST(predict_layout_whole_lines_above_a_line) {
    PredictLayout l = layout_of("int a;\nint b;\n", 7, 7, "int x;\nint y;\n");
    CHECK(l.ghost);
    CHECK(l.above);
    CHECK_EQ(l.on_line.len, 0);
    CHECK_STR(l.lines, S("int x;\nint y;"));
    CHECK_EQ(l.line_count, 2);
    // On an empty line the same holds: the line stays where it is, under them.
    l = layout_of("a\n\nb\n", 2, 2, "x\n");
    CHECK(l.ghost);
    CHECK(l.above);
    CHECK_STR(l.lines, S("x"));
    CHECK_EQ(l.line_count, 1);
    // Without a newline at its end the text joins the empty line: that line, and below.
    l = layout_of("a\n\nb\n", 2, 2, "x\ny");
    CHECK(l.ghost);
    CHECK(!l.above);
    CHECK_STR(l.on_line, S("x"));
    CHECK_STR(l.lines, S("y"));
}

TEST(predict_layout_box_for_what_does_not_fit_around_the_lines) {
    // Text that goes away.
    CHECK(!layout_of("int a;\n", 4, 5, "b").ghost);
    CHECK(!layout_of("int a;\n", 4, 5, "b\nc\n").ghost);
    // New lines in the middle of a line: its end would move down.
    CHECK(!layout_of("int a;\n", 3, 3, "x\ny").ghost);
    // At the start of a line that has text, without a newline at the end.
    CHECK(!layout_of("int a;\n", 0, 0, "x\ny").ghost);
    // Nothing to show, and an offset past the text.
    CHECK(!layout_of("int a;\n", 3, 3, "").ghost);
    CHECK(!layout_of("int a;\n", 9, 9, "x").ghost);
}

// --- getting and running the server -------------------------------------------------------

// A folder of the test's own, short enough for a socket's path, and its removal.
static void work_dir(char *out, usize cap) {
    snprintf(out, cap, "/tmp/wyep-XXXXXX");
    CHECK(test_temp_dir(out) != NULL);
}

static void remove_tree(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        struct stat st;
        if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode))
            remove_tree(path);
        else
            unlink(path);
    }
    closedir(d);
    rmdir(dir);
}

static void write_text(const char *path, const char *text) {
    CHECK(os_write_file(path, str_from_cstr(text)));
}

TEST(predict_fetch_checks_resumes_and_refuses) {
    char dir[64], src[128], dest[128], part[140], url[160], good[65], error[160];
    work_dir(dir, sizeof dir);
    snprintf(src, sizeof src, "%s/remote.bin", dir);
    snprintf(dest, sizeof dest, "%s/local.bin", dir);
    snprintf(part, sizeof part, "%s.part", dest);
    snprintf(url, sizeof url, "file://%s", src);
    char *content = malloc(60001);
    for (int i = 0; i < 60000; i++) content[i] = (char)('a' + i % 23);
    content[60000] = 0;
    write_text(src, content);
    CHECK(predict_sha256_file(src, good));
    const char *bad = "0000000000000000000000000000000000000000000000000000000000000000";

    // What does not match its checksum is thrown away, never kept under either name.
    error[0] = 0;
    CHECK(!predict_fetch(url, dest, bad, 60000, 0, 0, NULL, NULL, error, sizeof error));
    CHECK(strstr(error, "checksum") != NULL);
    CHECK(!os_file_info(dest).exists);
    CHECK(!os_file_info(part).exists);

    // Too little room: nothing is fetched.
    CHECK(!predict_fetch(url, dest, good, 60000, 70000, 1000, NULL, NULL, error, sizeof error));
    CHECK(strstr(error, "disk space") != NULL);
    CHECK(!os_file_info(part).exists);

    // An interrupted download goes on from where it stopped.
    content[20000] = 0;
    write_text(part, content);
    atomic_uint percent = 0;
    CHECK(predict_fetch(url, dest, good, 60000, 70000, 50000, NULL, &percent, error, sizeof error));
    CHECK_EQ(atomic_load(&percent), 100);
    char got[65];
    CHECK(predict_sha256_file(dest, got));
    CHECK(!strcmp(got, good));
    CHECK(!os_file_info(part).exists);

    // A file that is not there.
    snprintf(url, sizeof url, "file://%s/missing.bin", dir);
    unlink(dest);
    CHECK(!predict_fetch(url, dest, good, 60000, 0, 0, NULL, NULL, error, sizeof error));
    CHECK(!os_file_info(dest).exists);
    free(content);
    remove_tree(dir);
}

typedef struct Setup {
    char dir[64], data[96], mirror[128], remote[128];
    char hash[65];
    PredictSettings settings;
    PredictModel model;
    char name[48], file[64];
} Setup;

// A data folder, a "network" folder holding one model whose text tells the scripted server
// how to behave, and settings that name the scripted server as llama-server.
static void setup_start(Setup *t, const char *name, const char *model_text) {
    memset(t, 0, sizeof *t);
    work_dir(t->dir, sizeof t->dir);
    snprintf(t->data, sizeof t->data, "%s/data", t->dir);
    snprintf(t->remote, sizeof t->remote, "%s/net", t->dir);
    snprintf(t->mirror, sizeof t->mirror, "file://%s", t->remote);
    CHECK(os_make_dir(t->data));
    CHECK(os_make_dir(t->remote));
    snprintf(t->name, sizeof t->name, "%s", name);
    snprintf(t->file, sizeof t->file, "%s.gguf", name);
    char path[256];
    snprintf(path, sizeof path, "%s/%s", t->remote, t->file);
    write_text(path, model_text);
    CHECK(predict_sha256_file(path, t->hash));
    t->model = (PredictModel){.name = t->name,
                              .file = t->file,
                              .url = "https://example.invalid/model.gguf",
                              .sha256 = t->hash,
                              .bytes = strlen(model_text),
                              .format = PREDICT_SWEEP,
                              .max_prompt_tokens = 2000,
                              .debounce_ms = 10};
    t->settings.enabled = true;
    t->settings.download = true;
    snprintf(t->settings.model, sizeof t->settings.model, "%s", name);
    snprintf(t->settings.server_path, sizeof t->settings.server_path, "%s", WYE_FAKE_MODEL);
}

static PredictServer *setup_server(Setup *t) {
    PredictServerOptions o = {
        .data_dir = t->data, .settings = &t->settings, .mirror = t->mirror, .model = &t->model};
    return predict_server_start(&o);
}

static PredictSetupState setup_wait(PredictServer *s, PredictSetupState want, PredictSetup *setup,
                                    PredictConfig *config, u32 ms) {
    u64 until = now_ms() + ms;
    for (;;) {
        predict_server_poll(s, setup, config);
        if (setup->state == want || setup->state == PREDICT_SETUP_FAILED || now_ms() > until)
            return setup->state;
        os_sleep_ms(5);
    }
}

// Asks the server on its socket: whether it answered with a body holding `word`.
static bool socket_says(Arena *a, const PredictConfig *config, const char *path, const char *word) {
    HttpRequest req = {.method = "GET",
                       .url = str_fmt(a, "%s%s", config->url, path),
                       .unix_socket = config->unix_socket};
    ByteBuf body = {0};
    HttpCall *c = http_start(&req, NULL, NULL);
    u64 until = now_ms() + 3000;
    while (http_poll(c, collect, &body) && now_ms() < until) os_sleep_ms(1);
    array_push(&body, 0);
    bool said = http_status(c) == 200 && strstr((const char *)body.items, word) != NULL;
    http_free(c);
    array_free(&body);
    return said;
}

static long pid_in(const char *data, const char *name) {
    char path[256];
    snprintf(path, sizeof path, "%s/run/%s.pid", data, name);
    FILE *f = fopen(path, "r");
    long pid = 0;
    if (f) {
        if (fscanf(f, "%ld", &pid) != 1) pid = 0;
        fclose(f);
    }
    return pid;
}

static bool gone(long pid) {
    for (int i = 0; i < 300 && kill((pid_t)pid, 0) == 0; i++) os_sleep_ms(10);
    return kill((pid_t)pid, 0) != 0;
}

TEST(predict_server_is_downloaded_started_shared_and_stopped) {
    ArenaMark scratch = scratch_begin(NULL);
    Setup t;
    setup_start(&t, "shared", "load-ms 150\n");
    // A socket left by a server that died is in the way.
    char path[256];
    snprintf(path, sizeof path, "%s/run", t.data);
    CHECK(os_make_dir(path));
    snprintf(path, sizeof path, "%s/run/shared.sock", t.data);
    write_text(path, "stale");

    PredictSetup setup;
    PredictConfig config, other;
    PredictServer *a = setup_server(&t);
    CHECK_EQ(setup_wait(a, PREDICT_SETUP_READY, &setup, &config, 15000), PREDICT_SETUP_READY);
    CHECK(!strcmp(setup.name, "shared"));
    CHECK(setup.sleeps);
    CHECK_EQ(config.format, PREDICT_SWEEP);
    CHECK(strstr(config.unix_socket, "/run/shared.sock") != NULL);
    CHECK(predict_model_present(t.data, &t.model));
    CHECK(socket_says(scratch.arena, &config, "/stats", "completions"));
    // Only the user may enter the folder of the socket.
    snprintf(path, sizeof path, "%s/run", t.data);
    struct stat st;
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0700);
    long pid = pid_in(t.data, "shared");
    CHECK(pid > 1);

    // A second window finds the server and does not start another.
    PredictServer *b = setup_server(&t);
    CHECK_EQ(setup_wait(b, PREDICT_SETUP_READY, &setup, &other, 15000), PREDICT_SETUP_READY);
    CHECK(!strcmp(other.unix_socket, config.unix_socket));
    CHECK_EQ(pid_in(t.data, "shared"), pid);

    // The first leaves: the server stays for the second. The last one stops it.
    predict_server_stop(a);
    CHECK(kill((pid_t)pid, 0) == 0);
    CHECK(socket_says(scratch.arena, &other, "/stats", "completions"));
    predict_server_stop(b);
    CHECK(gone(pid));
    CHECK(!os_file_info(config.unix_socket).exists);

    // The model is there now: no network is needed, and deleting says what it freed.
    t.settings.download = false;
    snprintf(t.mirror, sizeof t.mirror, "file://%s/nowhere", t.dir);
    PredictServer *c = setup_server(&t);
    CHECK_EQ(setup_wait(c, PREDICT_SETUP_READY, &setup, &config, 15000), PREDICT_SETUP_READY);
    predict_server_stop(c);
    CHECK_EQ(predict_delete_models(t.data), strlen("load-ms 150\n"));
    CHECK(!predict_model_present(t.data, &t.model));
    PredictServer *d = setup_server(&t);
    CHECK_EQ(setup_wait(d, PREDICT_SETUP_READY, &setup, &config, 15000), PREDICT_SETUP_FAILED);
    CHECK(strstr(setup.message, "download") != NULL);
    predict_server_stop(d);
    remove_tree(t.dir);
    scratch_end(scratch);
}

TEST(predict_server_refuses_a_model_with_the_wrong_hash) {
    Setup t;
    setup_start(&t, "wrong", "load-ms 0\n");
    t.hash[0] = t.hash[0] == '0' ? '1' : '0';
    PredictSetup setup;
    PredictServer *s = setup_server(&t);
    CHECK_EQ(setup_wait(s, PREDICT_SETUP_READY, &setup, NULL, 15000), PREDICT_SETUP_FAILED);
    CHECK(strstr(setup.message, "checksum") != NULL);
    CHECK(!predict_model_present(t.data, &t.model));
    CHECK_EQ(pid_in(t.data, "wrong"), 0);
    predict_server_stop(s);
    remove_tree(t.dir);
}

TEST(predict_server_is_started_again_when_it_dies) {
    ArenaMark scratch = scratch_begin(NULL);
    Setup t;
    setup_start(&t, "dies", "load-ms 0\n");
    PredictSetup setup;
    PredictConfig config;
    PredictServer *s = setup_server(&t);
    CHECK_EQ(setup_wait(s, PREDICT_SETUP_READY, &setup, &config, 15000), PREDICT_SETUP_READY);
    long pid = pid_in(t.data, "dies");
    CHECK(pid > 1);
    // Saying that it does not answer while it does changes nothing.
    predict_server_unreachable(s);
    os_sleep_ms(100);
    predict_server_poll(s, &setup, NULL);
    CHECK_EQ(setup.state, PREDICT_SETUP_READY);
    CHECK_EQ(pid_in(t.data, "dies"), pid);

    // Not when the server never started: 0 would be this process's whole group.
    if (pid > 1) kill((pid_t)pid, SIGKILL);
    CHECK(gone(pid));
    predict_server_unreachable(s);
    CHECK_EQ(setup_wait(s, PREDICT_SETUP_STARTING, &setup, NULL, 3000), PREDICT_SETUP_STARTING);
    CHECK_EQ(setup_wait(s, PREDICT_SETUP_READY, &setup, &config, 15000), PREDICT_SETUP_READY);
    long again = pid_in(t.data, "dies");
    CHECK(again > 1 && again != pid);
    CHECK(socket_says(scratch.arena, &config, "/stats", "completions"));
    predict_server_stop(s);
    CHECK(gone(again));
    remove_tree(t.dir);
    scratch_end(scratch);
}

// How many processes were started with this model. The pattern is written so that it
// does not match itself: the shell that runs this line has it among its own arguments,
// and pgrep leaves its ancestors out only on some systems.
static int servers_of(const char *model_path) {
    char command[400], line[64] = "";
    if (model_path[0] != '/') return -1;
    snprintf(command, sizeof command, "pgrep -f -- '-m [/]%s' | wc -l", model_path + 1);
    FILE *f = popen(command, "r");
    if (!f) return -1;
    if (!fgets(line, sizeof line, f)) line[0] = 0;
    pclose(f);
    return atoi(line);
}

// A program that was just downloaded takes seconds to start: all that time the process
// does not have the server's name and does not listen. It is still the one server.
TEST(predict_server_slow_to_start_is_not_started_twice) {
    Setup t;
    setup_start(&t, "slow", "load-ms 0\n");
    char script[256], body[512], model[256];
    snprintf(script, sizeof script, "%s/llama-server", t.dir);
    snprintf(body, sizeof body, "#!/bin/sh\nsleep 4\nexec %s \"$@\"\n", WYE_FAKE_MODEL);
    write_text(script, body);
    CHECK(chmod(script, 0755) == 0);
    snprintf(t.settings.server_path, sizeof t.settings.server_path, "%s", script);
    snprintf(model, sizeof model, "%s/predict/models/%s", t.data, t.file);
    PredictSetup setup;
    PredictConfig config;
    PredictServer *a = setup_server(&t);
    // A second window arrives while the first one's server is still on its way.
    os_sleep_ms(1500);
    PredictServer *b = setup_server(&t);
    CHECK_EQ(setup_wait(a, PREDICT_SETUP_READY, &setup, &config, 20000), PREDICT_SETUP_READY);
    CHECK_EQ(setup_wait(b, PREDICT_SETUP_READY, &setup, &config, 20000), PREDICT_SETUP_READY);
    CHECK_EQ(servers_of(model), 1);
    long pid = pid_in(t.data, "slow");
    predict_server_stop(a);
    predict_server_stop(b);
    CHECK(gone(pid));
    CHECK_EQ(servers_of(model), 0);

    // Quitting while it is still on its way stops it all the same.
    PredictServer *c = setup_server(&t);
    os_sleep_ms(1000);
    pid = pid_in(t.data, "slow");
    CHECK(pid > 1);
    predict_server_stop(c);
    CHECK(gone(pid));
    os_sleep_ms(4500); // past the moment it would have become the server
    CHECK_EQ(servers_of(model), 0);
    remove_tree(t.dir);
}

TEST(predict_server_of_the_persons_own_needs_nothing) {
    PredictSettings settings = {.enabled = true,
                                .custom_format = PREDICT_ZETA2_1,
                                .custom_max_prompt_tokens = 900,
                                .custom_debounce_ms = 40};
    snprintf(settings.model, sizeof settings.model, "custom");
    snprintf(settings.custom_api_url, sizeof settings.custom_api_url, "http://127.0.0.1:9");
    snprintf(settings.custom_model, sizeof settings.custom_model, "mine");
    PredictServerOptions o = {.data_dir = "", .settings = &settings};
    PredictServer *s = predict_server_start(&o);
    PredictSetup setup;
    PredictConfig config;
    CHECK_EQ(setup_wait(s, PREDICT_SETUP_READY, &setup, &config, 5000), PREDICT_SETUP_READY);
    CHECK(!strcmp(config.url, "http://127.0.0.1:9"));
    CHECK(!strcmp(config.model, "mine"));
    CHECK_EQ(config.format, PREDICT_ZETA2_1);
    CHECK_EQ(config.max_prompt_tokens, 900);
    CHECK(!config.unix_socket[0]);
    CHECK(!setup.sleeps);
    predict_server_stop(s);
}

static Str predict_written(Arena *a, const PredictSettings *s) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    predict_settings_write(&w, s);
    json_end_object(&w);
    Str text = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}

TEST(predict_settings_write_reads_back) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    const char *const cases[] = {
        NULL,
        "{\"enabled\": true, \"mode\": \"subtle\", \"model\": \"sweep-1.5b\", \"download\": "
        "false, \"server_path\": \"/opt/llama-server\", \"disabled_languages\": [\"markdown\"], "
        "\"disabled_globs\": []}",
        "{\"model\": \"custom\", \"custom\": {\"prompt_format\": \"zeta2_1\", "
        "\"max_prompt_tokens\": 4000, \"debounce_ms\": 0, \"api_url\": "
        "\"http://127.0.0.1:8080/\", \"model\": \"mine\"}}",
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        PredictSettings first, second;
        predict_settings_parse(cases[i] ? json_parse(a, str_from_cstr(cases[i]), NULL) : NULL,
                               &first);
        CHECK(!first.error[0]);
        Str text = predict_written(a, &first);
        predict_settings_parse(json_parse(a, text, NULL), &second);
        CHECK(predict_settings_same(&first, &second));
        CHECK_STR(predict_written(a, &second), text);
        predict_settings_free(&first);
        predict_settings_free(&second);
    }
    scratch_end(scratch);
}
