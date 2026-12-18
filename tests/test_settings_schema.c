#include "test.h"

#include "ai/provider.h"
#include "base/array.h"
#include "base/json.h"
#include "predict/predict.h"
#include "voice/voice.h"
#include "workspace/config.h"
#include "workspace/settings_schema.h"

#include <string.h>

// An object of one module's keys, as its writer gives them, under `key` when not NULL.
typedef void (*Writer)(JsonWriter *w, const void *settings);

static JsonValue *written(Arena *a, const char *key, Writer write, const void *settings) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    if (key) {
        json_key(&w, key);
        json_begin_object(&w);
    }
    write(&w, settings);
    if (key) json_end_object(&w);
    json_end_object(&w);
    JsonValue *v = json_parse(a, (Str){(const char *)out.items, out.len}, NULL);
    array_free(&out);
    return v;
}

static void write_settings(JsonWriter *w, const void *s) {
    settings_write(w, s);
}
static void write_predict(JsonWriter *w, const void *s) {
    predict_settings_write(w, s);
}
static void write_voice(JsonWriter *w, const void *s) {
    voice_settings_write(w, s);
}
static void write_ai(JsonWriter *w, const void *s) {
    ai_config_write(w, s);
}

// Every key the module writes has a row, and every row is a key it writes in one of the docs.
static void check_table(Arena *a, const SettingRow *rows, u32 count, JsonValue *const *docs,
                        u32 doc_count) {
    const SettingRow *tables[] = {rows};
    u32 counts[] = {count};
    for (u32 d = 0; d < doc_count; d++) {
        Str unlisted = settings_schema_unlisted(a, docs[d], tables, counts, 1);
        if (unlisted.len) fprintf(stderr, "keys without a row:\n%.*s", STR_ARG(unlisted));
        CHECK_STR(unlisted, S(""));
    }
    Str absent = settings_schema_absent(a, (const JsonValue *const *)docs, doc_count, rows, count);
    if (absent.len) fprintf(stderr, "rows that are no key:\n%.*s", STR_ARG(absent));
    CHECK_STR(absent, S(""));
}

TEST(settings_schema_has_a_row_for_every_key_settings_write_writes) {
    Arena *a = arena_new(0);
    Settings first, other;
    settings_default(&first);
    // The keys that take another shape with other values: the autosave delay, the theme of
    // each mode, a yes or no for quitting.
    settings_default(&other);
    other.autosave = AUTOSAVE_AFTER_DELAY;
    other.theme_mode = THEME_MODE_SYSTEM;
    other.windows.quit_when_last_window_closes = WINDOWS_QUIT_YES;
    JsonValue *docs[] = {written(a, NULL, write_settings, &first),
                         written(a, NULL, write_settings, &other)};
    u32 count;
    const SettingRow *rows = settings_schema(&count);
    CHECK_EQ(count, SETTING_COUNT);
    check_table(a, rows, count, docs, 2);
    arena_free(a);
}

TEST(settings_schema_of_the_modules_above_has_a_row_for_every_key) {
    Arena *a = arena_new(0);
    // The table is asked for before the call: the order arguments are worked out in is not
    // fixed, and gcc reads `count` first.
    const SettingRow *rows;
    u32 count;
    PredictSettings predict;
    predict_settings_parse(NULL, &predict);
    JsonValue *p[] = {written(a, "edit_predictions", write_predict, &predict)};
    rows = predict_settings_schema(&count);
    check_table(a, rows, count, p, 1);
    predict_settings_free(&predict);
    VoiceSettings voice;
    voice_settings_parse(NULL, &voice);
    JsonValue *v[] = {written(a, "voice", write_voice, &voice)};
    rows = voice_settings_schema(&count);
    check_table(a, rows, count, v, 1);
    voice_settings_free(&voice);
    AiConfig ai = {0};
    ai_config_load(&ai, NULL);
    JsonValue *c[] = {written(a, "ai", write_ai, &ai)};
    rows = ai_settings_schema(&count);
    check_table(a, rows, count, c, 1);
    ai_config_free(&ai);
    arena_free(a);
}

TEST(settings_schema_rows_are_well_formed) {
    u32 counts[4], groups;
    const SettingRow *tables[] = {settings_schema(&counts[0]), predict_settings_schema(&counts[1]),
                                  voice_settings_schema(&counts[2]),
                                  ai_settings_schema(&counts[3])};
    const char *const *names = settings_groups(&groups);
    for (u32 t = 0; t < 4; t++)
        for (u32 i = 0; i < counts[t]; i++) {
            const SettingRow *r = &tables[t][i];
            bool known = false;
            for (u32 g = 0; g < groups; g++) known = known || !strcmp(names[g], r->group);
            if (!known) fprintf(stderr, "%s: no group \"%s\"\n", r->key, r->group);
            CHECK(known);
            CHECK(r->description && r->description[0]);
            if (r->kind == SETTING_ENUM) CHECK(r->values != NULL);
            if (r->kind == SETTING_NUMBER || r->kind == SETTING_NUMBERS) CHECK(r->min <= r->max);
            // One row a key, over every table.
            CHECK_EQ(settings_schema_find(tables, counts, 4, str_from_cstr(r->key)), r);
        }
}

TEST(settings_schema_lists_every_model) {
    u32 count;
    const SettingRow *rows = predict_settings_schema(&count);
    const SettingRow *model = NULL;
    for (u32 i = 0; i < count; i++)
        if (!strcmp(rows[i].key, "edit_predictions.model")) model = &rows[i];
    CHECK(model != NULL);
    for (u32 m = 0; model && m < predict_model_count(); m++) {
        Str value, want = str_from_cstr(predict_model_at(m)->name);
        bool found = false;
        for (u32 i = 0; setting_value_at(model, i, &value); i++)
            found = found || str_eq(value, want);
        CHECK(found);
    }
    rows = voice_settings_schema(&count);
    model = NULL;
    for (u32 i = 0; i < count; i++)
        if (!strcmp(rows[i].key, "voice.model")) model = &rows[i];
    CHECK(model != NULL);
    for (u32 m = 0; model && m < voice_model_count(); m++) {
        Str value, want = str_from_cstr(voice_model_at(m)->name);
        bool found = false;
        for (u32 i = 0; setting_value_at(model, i, &value); i++)
            found = found || str_eq(value, want);
        CHECK(found);
    }
}

TEST(settings_schema_clamp_follows_the_flags) {
    const SettingRow *size = setting_row(SETTING_font_size);
    CHECK(setting_clamp(size, 100, NULL) == 72);
    CHECK(setting_clamp(size, 2, NULL) == 6);
    CHECK(setting_clamp(size, 13.5, NULL) == 13.5);
    bool in;
    // Whole numbers are cut, not rounded.
    CHECK(setting_clamp(setting_row(SETTING_tab_width), 3.9, &in) == 3 && in);
    // 0 and below follow something else.
    const SettingRow *ui = setting_row(SETTING_ui_font_size);
    CHECK(setting_clamp(ui, -4, &in) == 0 && in);
    CHECK(setting_clamp(ui, 3, &in) == 6 && !in);
    CHECK(setting_clamp(setting_row(SETTING_telemetry_hang), 50, NULL) == 100);
    // Out of range and ignored: the value comes back, said to be outside.
    CHECK(setting_clamp(setting_row(SETTING_wrap_guides), 2000, &in) == 2000 && !in);
}

TEST(settings_schema_read_keeps_what_is_not_a_number) {
    Arena *a = arena_new(0);
    JsonValue *v = json_parse(a, S("\"x\""), NULL);
    CHECK(setting_read(SETTING_font_size, v, 15) == 15);
    CHECK(setting_read(SETTING_font_size, NULL, 15) == 15);
    CHECK(setting_read(SETTING_font_size, json_parse(a, S("99"), NULL), 15) == 72);
    arena_free(a);
}

TEST(settings_schema_values_and_their_json) {
    Arena *a = arena_new(0);
    const SettingRow *quit = setting_row(SETTING_windows_quit);
    Str v;
    CHECK(setting_value_at(quit, 0, &v) && str_eq(v, S("auto")));
    CHECK(setting_value_at(quit, 2, &v) && str_eq(v, S("false")));
    CHECK(!setting_value_at(quit, 3, &v));
    CHECK(!setting_value_at(setting_row(SETTING_font_size), 0, &v));
    CHECK_STR(setting_value_json(a, S("auto")), S("\"auto\""));
    CHECK_STR(setting_value_json(a, S("true")), S("true"));
    CHECK_STR(setting_value_json(a, S("115200")), S("115200"));
    CHECK_STR(setting_value_json(a, S("-")), S("\"-\""));
    CHECK_STR(setting_value_json(a, S("")), S("\"\""));
    arena_free(a);
}

static Str encoded(Arena *a, SettingId id, const char *typed, Str *note) {
    Str json = S("<refused>");
    if (!setting_encode(a, setting_row(id), str_from_cstr(typed), &json, note)) return json;
    return json;
}

TEST(settings_schema_encode_what_is_typed) {
    Arena *a = arena_new(0);
    Str note;
    CHECK_STR(encoded(a, SETTING_soft_wrap, "true", &note), S("true"));
    CHECK_STR(encoded(a, SETTING_soft_wrap, "yes", &note), S("<refused>"));
    CHECK_STR(encoded(a, SETTING_cursor_shape, "block", &note), S("\"block\""));
    CHECK_STR(encoded(a, SETTING_cursor_shape, "round", &note), S("<refused>"));
    CHECK_STR(encoded(a, SETTING_windows_quit, "false", &note), S("false"));
    CHECK_STR(encoded(a, SETTING_serial_baud, "9600", &note), S("9600"));
    // Numbers: brought within range, and said so.
    CHECK_STR(encoded(a, SETTING_font_size, "14", &note), S("14"));
    CHECK_STR(note, S(""));
    CHECK_STR(encoded(a, SETTING_font_size, " 100 ", &note), S("72"));
    CHECK_STR(note, S("brought to 72"));
    CHECK_STR(encoded(a, SETTING_window_opacity, "0.85", &note), S("0.85"));
    CHECK_STR(encoded(a, SETTING_tab_width, "4.7", &note), S("4"));
    CHECK_STR(encoded(a, SETTING_font_size, "big", &note), S("<refused>"));
    CHECK_STR(note, S("not a number"));
    CHECK_STR(encoded(a, SETTING_font_size, "12abc", &note), S("<refused>"));
    CHECK_STR(encoded(a, SETTING_font_size, "nan", &note), S("<refused>"));
    // The words a number row takes.
    CHECK_STR(encoded(a, SETTING_line_height, "compact", &note), S("\"compact\""));
    CHECK_STR(encoded(a, SETTING_line_height, "1.4", &note), S("1.4"));
    // Strings, colors, lists.
    CHECK_STR(encoded(a, SETTING_font, "Fira \"Code\"", &note), S("\"Fira \\\"Code\\\"\""));
    CHECK_STR(encoded(a, SETTING_font, "a\nb", &note), S("<refused>"));
    CHECK_STR(encoded(a, SETTING_keys_text, "#ffcc00", &note), S("\"#ffcc00\""));
    CHECK_STR(encoded(a, SETTING_keys_text, "#ffcc0", &note), S("<refused>"));
    CHECK_STR(encoded(a, SETTING_keys_text, "red", &note), S("<refused>"));
    CHECK_STR(encoded(a, SETTING_font_fallbacks, "Noto\n\n Emoji \n", &note),
              S("[\"Noto\", \"Emoji\"]"));
    CHECK_STR(encoded(a, SETTING_font_fallbacks, "", &note), S("[]"));
    CHECK_STR(encoded(a, SETTING_font_fallbacks, "a\nb\nc\nd\ne", &note),
              S("[\"a\", \"b\", \"c\", \"d\", \"e\"]"));
    CHECK_STR(note, S("only the first 4 are used"));
    CHECK_STR(encoded(a, SETTING_wrap_guides, "80\n100", &note), S("[80, 100]"));
    CHECK_STR(encoded(a, SETTING_wrap_guides, "80\n5000", &note), S("<refused>"));
    CHECK_STR(note, S("5000: must be 1 to 1000"));
    arena_free(a);
}

TEST(settings_schema_text_of_values) {
    Arena *a = arena_new(0);
    CHECK_STR(setting_text(a, NULL), S(""));
    CHECK_STR(setting_text(a, json_parse(a, S("\"x\""), NULL)), S("x"));
    CHECK_STR(setting_text(a, json_parse(a, S("1.5"), NULL)), S("1.5"));
    CHECK_STR(setting_text(a, json_parse(a, S("0.3"), NULL)), S("0.3"));
    CHECK_STR(setting_text(a, json_parse(a, S("13"), NULL)), S("13"));
    CHECK_STR(setting_text(a, json_parse(a, S("false"), NULL)), S("false"));
    CHECK_STR(setting_text(a, json_parse(a, S("null"), NULL)), S("null"));
    CHECK_STR(setting_text(a, json_parse(a, S("[\"a\", 2]"), NULL)), S("a\n2"));
    CHECK_STR(setting_text(a, json_parse(a, S("{\"k\": [1]}"), NULL)), S("{\"k\":[1]}"));
    arena_free(a);
}

TEST(settings_schema_unlisted_stops_at_objects_and_finds_leaves) {
    Arena *a = arena_new(0);
    static const SettingRow rows[] = {
        {"a", "Fonts", NULL, "x", 0, 0, SETTING_OBJECT, 0},
        {"b.c", "Fonts", NULL, "x", 0, 0, SETTING_BOOL, 0},
    };
    const SettingRow *tables[] = {rows};
    u32 counts[] = {2};
    JsonValue *doc =
        json_parse(a, S("{\"a\": {\"deep\": 1}, \"b\": {\"c\": true, \"d\": {}}, \"e\": 2}"), NULL);
    CHECK_STR(settings_schema_unlisted(a, doc, tables, counts, 1), S("b.d\ne\n"));
    const JsonValue *docs[] = {doc};
    CHECK_STR(settings_schema_absent(a, docs, 1, rows, 2), S(""));
    JsonValue *other = json_parse(a, S("{\"b\": 1}"), NULL);
    const JsonValue *others[] = {other};
    CHECK_STR(settings_schema_absent(a, others, 1, rows, 2), S("a\nb.c\n"));
    arena_free(a);
}
