// Voice input: settings, WAV files, the listener, commands, dictation, the request and the
// server, against tests/fake_whisper.c.
#include "test.h"

#include "base/arena.h"
#include "platform/os.h"
#include "platform/process.h"
#include "predict/server.h"
#include "voice/server.h"
#include "voice/voice.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static VoiceSettings parse_settings(const char *json) {
    ArenaMark scratch = scratch_begin(NULL);
    VoiceSettings s;
    voice_settings_parse(json ? json_parse(scratch.arena, str_from_cstr(json), NULL) : NULL, &s);
    scratch_end(scratch);
    return s;
}

TEST(voice_settings_defaults) {
    VoiceSettings s = parse_settings(NULL);
    CHECK(!s.enabled);
    CHECK_EQ(s.engine, VOICE_ENGINE_WHISPER);
    CHECK_STR(str_from_cstr(s.model), S("base"));
    CHECK_STR(str_from_cstr(s.language), S("auto"));
    CHECK(s.download);
    CHECK_EQ(s.silence_ms, 1200);
    CHECK_EQ(s.max_seconds, 60);
    CHECK_EQ(s.fallback, VOICE_FALLBACK_PALETTE);
    CHECK(s.vocabulary);
    CHECK_STR(str_from_cstr(s.api_model), S("whisper-1"));
    CHECK_STR(str_from_cstr(s.microphone), S(""));
    CHECK(!s.error[0]);
    voice_settings_free(&s);
}

TEST(voice_settings_models_by_language) {
    VoiceSettings s = parse_settings("{\"enabled\": true, \"model\": \"base\", \"models\": "
                                     "{\"it\": \"large-v3-turbo-q5_0\", \"en\": \"base.en\"}}");
    CHECK(s.enabled && !s.error[0]);
    CHECK_EQ(s.language_model_count, 2);
    CHECK_STR(str_from_cstr(voice_model_for(&s, "it")), S("large-v3-turbo-q5_0"));
    CHECK_STR(str_from_cstr(voice_model_for(&s, "en")), S("base.en"));
    // A language without its own model, and "auto", take "model".
    CHECK_STR(str_from_cstr(voice_model_for(&s, "fr")), S("base"));
    CHECK_STR(str_from_cstr(voice_model_for(&s, "auto")), S("base"));
    VoiceSettings t = parse_settings("{\"enabled\": true, \"model\": \"base\"}");
    CHECK(!voice_settings_same_server(&s, &t)); // other models: another server
    CHECK_STR(str_from_cstr(voice_model_for(&t, "it")), S("base"));
    voice_settings_free(&s);
    voice_settings_free(&t);
    // Mistakes: an unknown model, "auto" or no language as a key, not an object.
    const char *const wrong[] = {
        "{\"enabled\": true, \"models\": {\"it\": \"huge\"}}",
        "{\"enabled\": true, \"models\": {\"auto\": \"small\"}}",
        "{\"enabled\": true, \"models\": {\"Italian\": \"small\"}}",
        "{\"enabled\": true, \"models\": [\"small\"]}",
    };
    for (usize i = 0; i < ARRAY_LEN(wrong); i++) {
        s = parse_settings(wrong[i]);
        CHECK(s.error[0] && !s.enabled);
        voice_settings_free(&s);
    }
}

TEST(voice_settings_microphone) {
    VoiceSettings s = parse_settings("{\"enabled\": true, \"microphone\": \"USB Audio Device\"}");
    CHECK_STR(str_from_cstr(s.microphone), S("USB Audio Device"));
    CHECK(s.enabled && !s.error[0]);
    VoiceSettings t = parse_settings("{\"enabled\": true}");
    // Another device is chosen without restarting the server.
    CHECK(voice_settings_same_server(&s, &t));
    voice_settings_free(&s);
    voice_settings_free(&t);
    char json[400];
    snprintf(json, sizeof json, "{\"enabled\": true, \"microphone\": \"%0200d\"}", 0);
    s = parse_settings(json);
    CHECK(s.error[0] && !s.enabled);
    CHECK_STR(str_from_cstr(s.microphone), S(""));
    voice_settings_free(&s);
}

TEST(voice_settings_values_and_clamping) {
    VoiceSettings s = parse_settings("{\"enabled\": true, \"model\": \"small\", \"language\": "
                                     "\"it\", \"silence_ms\": 99999, \"max_seconds\": 1, "
                                     "\"fallback\": \"agent\", \"vocabulary\": false, "
                                     "\"download\": false}");
    CHECK(s.enabled);
    CHECK_STR(str_from_cstr(s.model), S("small"));
    CHECK_STR(str_from_cstr(s.language), S("it"));
    CHECK_EQ(s.silence_ms, 10000);
    CHECK_EQ(s.max_seconds, 5);
    CHECK_EQ(s.fallback, VOICE_FALLBACK_AGENT);
    CHECK(!s.vocabulary);
    CHECK(!s.download);
    CHECK(!s.error[0]);
    voice_settings_free(&s);

    s = parse_settings("{\"enabled\": true, \"max_seconds\": 100000}");
    CHECK_EQ(s.max_seconds, VOICE_MAX_SECONDS);
    voice_settings_free(&s);
}

TEST(voice_settings_mistakes_turn_it_off) {
    static const char *const bad[] = {
        "{\"enabled\": true, \"engine\": \"cloud\"}",
        "{\"enabled\": true, \"model\": \"huge\"}",
        "{\"enabled\": true, \"language\": \"italian\"}",
        "{\"enabled\": true, \"fallback\": \"shrug\"}",
        "{\"enabled\": true, \"engine\": \"api\"}",
        "{\"enabled\": true, \"engine\": \"api\", \"api_url\": \"http://example.com/v1\"}",
        ("{\"enabled\": true, \"engine\": \"api\", \"api_url\": \"https://x.test/v1\", "
         "\"api_key_env\": \"MY KEY\"}"),
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        VoiceSettings s = parse_settings(bad[i]);
        if (!s.error[0] || s.enabled) test_fail(__FILE__, __LINE__, "accepted: %s", bad[i]);
        voice_settings_free(&s);
    }
    // Allowed: https anywhere, http on this machine, a model file of one's own.
    static const char *const good[] = {
        ("{\"enabled\": true, \"engine\": \"api\", \"api_url\": "
         "\"https://api.openai.com/v1/audio/transcriptions\", \"api_key_env\": "
         "\"OPENAI_API_KEY\"}"),
        "{\"enabled\": true, \"engine\": \"api\", \"api_url\": \"http://127.0.0.1:8000/v1/x\"}",
        "{\"enabled\": true, \"engine\": \"api\", \"api_url\": \"http://localhost:8000/x\"}",
        "{\"enabled\": true, \"model\": \"mine\", \"model_path\": \"/models/ggml-mine.bin\"}",
    };
    for (usize i = 0; i < ARRAY_LEN(good); i++) {
        VoiceSettings s = parse_settings(good[i]);
        if (s.error[0] || !s.enabled)
            test_fail(__FILE__, __LINE__, "refused: %s (%s)", good[i], s.error);
        voice_settings_free(&s);
    }
}

TEST(voice_settings_phrases) {
    VoiceSettings s = parse_settings("{\"commands\": {\"Build it!\": \"run-task\", "
                                     "\"note {text}\": \"agent-panel\", \"empty\": \"\"}}");
    CHECK_EQ(s.phrase_count, 2);
    if (s.phrase_count == 2) {
        CHECK_STR(str_from_cstr(s.phrases[0].phrase), S("build it"));
        CHECK_STR(str_from_cstr(s.phrases[0].action), S("run-task"));
        CHECK(!s.phrases[0].has_text);
        CHECK_STR(str_from_cstr(s.phrases[1].phrase), S("note"));
        CHECK(s.phrases[1].has_text);
    }
    VoiceSettings t = parse_settings("{\"commands\": {}}");
    CHECK(voice_settings_same_server(&s, &t)); // phrases do not restart the server
    t.language[0] = 'x';
    CHECK(!voice_settings_same_server(&s, &t));
    voice_settings_free(&s);
    voice_settings_free(&t);
}

TEST(voice_models_table) {
    CHECK(voice_model_count() >= 5);
    for (u32 i = 0; i < voice_model_count(); i++) {
        const VoiceModel *m = voice_model_at(i);
        CHECK(m->bytes > 0);
        CHECK_EQ(strlen(m->sha256), 64);
        CHECK(!strncmp(m->url, "https://huggingface.co/", 23));
        CHECK(voice_model_find(str_from_cstr(m->name)) == m);
    }
    CHECK(voice_model_find(S("nope")) == NULL);
}

// --- audio --------------------------------------------------------------------------------

static void tone(i16 *out, usize n, f64 amplitude) {
    for (usize i = 0; i < n; i++)
        out[i] = (i16)(amplitude * sin(2 * 3.14159265358979 * 220 * (f64)i / VOICE_RATE));
}

TEST(voice_wav_round_trip) {
    i16 in[1000];
    tone(in, 1000, 8000);
    ByteBuf wav = {0};
    voice_wav_encode(in, 1000, VOICE_RATE, &wav);
    CHECK_EQ(wav.len, 44 + 2000);
    i16 *out;
    usize n;
    const char *error = NULL;
    CHECK(voice_wav_decode((Str){(const char *)wav.items, wav.len}, &out, &n, &error));
    CHECK_EQ(n, 1000);
    CHECK(n == 1000 && !memcmp(in, out, sizeof in));
    free(out);
    array_free(&wav);
}

static void wav_header(ByteBuf *b, u16 channels, u32 rate, u16 bits, u32 data_bytes) {
    u8 h[44] = "RIFF....WAVEfmt ";
    u32 v[] = {36 + data_bytes};
    memcpy(h + 4, v, 4);
    h[16] = 16;
    h[20] = 1;
    h[22] = (u8)channels;
    memcpy(h + 24, &rate, 4);
    u32 byte_rate = rate * channels * bits / 8;
    memcpy(h + 28, &byte_rate, 4);
    h[32] = (u8)(channels * bits / 8);
    h[34] = (u8)bits;
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data_bytes, 4);
    array_append(b, h, 44);
}

TEST(voice_wav_converts_stereo_48k) {
    // A second of 48 kHz stereo: 16 kHz mono after, both channels averaged.
    ByteBuf b = {0};
    wav_header(&b, 2, 48000, 16, 48000 * 4);
    for (u32 i = 0; i < 48000; i++) {
        i16 l = 1000, r = 3000;
        array_append(&b, (u8 *)&l, 2);
        array_append(&b, (u8 *)&r, 2);
    }
    i16 *out;
    usize n;
    const char *error;
    CHECK(voice_wav_decode((Str){(const char *)b.items, b.len}, &out, &n, &error));
    CHECK_EQ(n, VOICE_RATE);
    CHECK(n && out[0] == 2000 && out[n / 2] == 2000);
    free(out);
    array_free(&b);
}

TEST(voice_wav_refuses_what_it_cannot_read) {
    static const char *const bad[] = {"", "RIFF", "RIFF\x04\0\0\0WAVE", "OggS....WAVE"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        i16 *out;
        usize n;
        const char *error = NULL;
        CHECK(!voice_wav_decode(str_from_cstr(bad[i]), &out, &n, &error));
        CHECK(error != NULL);
    }
    ByteBuf b = {0};
    wav_header(&b, 1, 16000, 24, 6); // 24-bit
    array_append(&b, (const u8 *)"\0\0\0\0\0\0", 6);
    i16 *out;
    usize n;
    const char *error = NULL;
    CHECK(!voice_wav_decode((Str){(const char *)b.items, b.len}, &out, &n, &error));
    array_free(&b);
    // A data chunk that claims more than there is is read as far as it goes.
    b = (ByteBuf){0};
    wav_header(&b, 1, 16000, 16, 1000000);
    array_append(&b, (const u8 *)"\1\0\2\0", 4);
    CHECK(voice_wav_decode((Str){(const char *)b.items, b.len}, &out, &n, &error));
    CHECK_EQ(n, 2);
    free(out);
    array_free(&b);
}

static VoiceListen feed_ms(VoiceListener *l, u32 ms, f64 amplitude) {
    usize n = (usize)ms * VOICE_RATE / 1000;
    i16 *s = calloc(n, sizeof(i16));
    tone(s, n, amplitude);
    VoiceListen r = voice_listener_feed(l, s, n);
    free(s);
    return r;
}

TEST(voice_listener_ends_after_speech_and_silence) {
    VoiceListener l;
    voice_listener_init(&l, 1000, 60);
    CHECK_EQ(feed_ms(&l, 500, 30), VOICE_LISTEN_GOING);   // a quiet room
    CHECK_EQ(feed_ms(&l, 800, 6000), VOICE_LISTEN_GOING); // speech
    CHECK(voice_listener_heard(&l));
    CHECK_EQ(feed_ms(&l, 900, 30), VOICE_LISTEN_GOING);
    CHECK_EQ(feed_ms(&l, 200, 30), VOICE_LISTEN_DONE);
    usize start, count;
    voice_listener_speech(&l, &start, &count);
    // 300 ms of padding on either side of the speech.
    CHECK_EQ(start, (500 - 300) * VOICE_RATE / 1000);
    CHECK_EQ(count, (800 + 600) * VOICE_RATE / 1000);
    voice_listener_free(&l);
}

TEST(voice_listener_speech_from_the_first_frame) {
    // Push-to-talk: the person speaks at once, there is no quiet room to learn first.
    VoiceListener l;
    voice_listener_init(&l, 500, 60);
    CHECK_EQ(feed_ms(&l, 1000, 4000), VOICE_LISTEN_GOING);
    CHECK(voice_listener_heard(&l));
    CHECK_EQ(feed_ms(&l, 600, 0), VOICE_LISTEN_DONE);
    voice_listener_free(&l);
}

TEST(voice_listener_steady_noise_is_not_speech) {
    VoiceListener l;
    voice_listener_init(&l, 1000, 60);
    // A fan: loud, and always the same. It becomes the background and the speech over it
    // is still heard.
    CHECK_EQ(feed_ms(&l, 4000, 1200), VOICE_LISTEN_GOING);
    CHECK_EQ(feed_ms(&l, 500, 9000), VOICE_LISTEN_GOING);
    CHECK(voice_listener_heard(&l));
    CHECK_EQ(feed_ms(&l, 1100, 1200), VOICE_LISTEN_DONE);
    voice_listener_free(&l);
}

TEST(voice_listener_nothing_and_full) {
    VoiceListener l;
    voice_listener_init(&l, 1000, 60);
    CHECK_EQ(feed_ms(&l, VOICE_NO_SPEECH_MS - 100, 20), VOICE_LISTEN_GOING);
    CHECK_EQ(feed_ms(&l, 200, 20), VOICE_LISTEN_NOTHING);
    CHECK(!voice_listener_heard(&l));
    voice_listener_free(&l);

    // Without silence_ms only the length ends it.
    voice_listener_init(&l, 0, 5);
    CHECK_EQ(feed_ms(&l, 4900, 20), VOICE_LISTEN_GOING);
    CHECK_EQ(feed_ms(&l, 200, 20), VOICE_LISTEN_FULL);
    CHECK_EQ(voice_listener_ms(&l), 5000);
    voice_listener_free(&l);
}

// --- commands -------------------------------------------------------------------------------

static bool fake_exists(const char *name) {
    return !strcmp(name, "toggle-soft-wrap") || !strcmp(name, "save");
}

static VoiceCommand command(const char *said, const VoiceSettings *s) {
    VoiceCommand c;
    voice_command_parse(str_from_cstr(said), s, fake_exists, &c);
    return c;
}

#define CHECK_COMMAND(said, kind_, action_, text_, then_)                                          \
    do {                                                                                           \
        VoiceCommand c_ = command(said, NULL);                                                     \
        if (c_.kind != (kind_) || strcmp(c_.action, action_) || strcmp(c_.text, text_) ||          \
            strcmp(c_.then, then_))                                                                \
            test_fail(__FILE__, __LINE__, "\"%s\": %d \"%s\" \"%s\" \"%s\"", said, c_.kind,        \
                      c_.action, c_.text, c_.then);                                                \
    } while (0)

TEST(voice_command_builtin_phrases) {
    CHECK_COMMAND("Save.", VOICE_CMD_ACTION, "save", "", "");
    CHECK_COMMAND("Salva", VOICE_CMD_ACTION, "save", "", "");
    CHECK_COMMAND("Salva tutto!", VOICE_CMD_ACTION, "save-all", "", "");
    CHECK_COMMAND("Please undo", VOICE_CMD_ACTION, "undo", "", "");
    CHECK_COMMAND("annulla, per favore", VOICE_CMD_ACTION, "undo", "", "");
    CHECK_COMMAND("Go to line 42.", VOICE_CMD_ACTION, "go-to-line", "42", "picker-confirm");
    CHECK_COMMAND("go to line forty-two", VOICE_CMD_ACTION, "go-to-line", "42", "picker-confirm");
    CHECK_COMMAND("Vai alla riga centoventitré", VOICE_CMD_ACTION, "go-to-line", "123",
                  "picker-confirm");
    // The words after "open" as they were said: case and dots kept, the full stop gone.
    CHECK_COMMAND("Open main.c.", VOICE_CMD_ACTION, "find-file", "main.c", "picker-confirm");
    CHECK_COMMAND("Open file README.md", VOICE_CMD_ACTION, "find-file", "README.md",
                  "picker-confirm");
    CHECK_COMMAND("Apri il file \"config.h\"", VOICE_CMD_ACTION, "find-file", "config.h",
                  "picker-confirm");
    CHECK_COMMAND("Find in project buf_insert", VOICE_CMD_ACTION, "find-in-project", "buf_insert",
                  "project-search");
    CHECK_COMMAND("Cerca nel progetto TODO.", VOICE_CMD_ACTION, "find-in-project", "TODO",
                  "project-search");
    CHECK_COMMAND("Find anchor", VOICE_CMD_ACTION, "find", "anchor", "");
    CHECK_COMMAND("Type Hello, World!", VOICE_CMD_TYPE, "", "Hello, World", "");
    CHECK_COMMAND("Ask the agent why this test fails?", VOICE_CMD_AGENT, "", "why this test fails",
                  "");
    CHECK_COMMAND("Chiedi all'agente di aggiungere un test.", VOICE_CMD_AGENT, "",
                  "di aggiungere un test", "");
    CHECK_COMMAND("Run command toggle minimap", VOICE_CMD_ACTION, "command-palette",
                  "toggle minimap", "picker-confirm");
}

TEST(voice_command_other_readings) {
    // "line" with no number is not a line.
    CHECK_COMMAND("Line by line", VOICE_CMD_UNKNOWN, "", "Line by line", "");
    // An action's name said as words.
    CHECK_COMMAND("Toggle soft wrap.", VOICE_CMD_ACTION, "toggle-soft-wrap", "", "");
    CHECK_COMMAND("Make it faster.", VOICE_CMD_UNKNOWN, "", "Make it faster", "");
    CHECK_COMMAND("", VOICE_CMD_NONE, "", "", "");
    CHECK_COMMAND(" ... ", VOICE_CMD_NONE, "", "", "");
    // The person's phrases come first.
    VoiceSettings s = parse_settings("{\"commands\": {\"save\": \"save-all\", "
                                     "\"note {text}\": \"agent-panel\"}}");
    VoiceCommand c = command("Save!", &s);
    CHECK_EQ(c.kind, VOICE_CMD_ACTION);
    CHECK_STR(str_from_cstr(c.action), S("save-all"));
    c = command("Note: Check the Anchor code.", &s);
    CHECK_STR(str_from_cstr(c.action), S("agent-panel"));
    CHECK_STR(str_from_cstr(c.text), S("Check the Anchor code"));
    voice_settings_free(&s);
}

TEST(voice_numbers) {
    static const struct {
        const char *said;
        u32 n;
    } cases[] = {{"7", 7},
                 {"1200", 1200},
                 {"seven", 7},
                 {"forty two", 42},
                 {"two hundred and five", 205},
                 {"one thousand twenty", 1020},
                 {"tre", 3},
                 {"ventuno", 21},
                 {"trentotto", 38},
                 {"quarantadue", 42},
                 {"cento", 100},
                 {"duecentoquindici", 215},
                 {"mille", 1000},
                 {"duemila", 2000},
                 {"cento e due", 102}};
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        u32 n = 0;
        if (!voice_parse_number(str_from_cstr(cases[i].said), &n) || n != cases[i].n)
            test_fail(__FILE__, __LINE__, "\"%s\": %u", cases[i].said, n);
    }
    static const char *const bad[] = {"", "line", "forty banana", "12345678", "e"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        u32 n;
        if (voice_parse_number(str_from_cstr(bad[i]), &n))
            test_fail(__FILE__, __LINE__, "\"%s\" read as %u", bad[i], n);
    }
}

TEST(voice_normalize_maps_back) {
    ArenaMark scratch = scratch_begin(NULL);
    u32 *map;
    Str s = S("  Go, to LINE 4!");
    Str n = voice_normalize(scratch.arena, s, &map);
    CHECK_STR(n, S("go to line 4"));
    CHECK_EQ(map[0], 2);
    CHECK_EQ(map[3], 6); // "to"
    CHECK_EQ(map[n.len], s.len);
    CHECK_STR(voice_normalize(scratch.arena, S("Perché È così"), NULL), S("perché È così"));
    scratch_end(scratch);
}

// --- dictation ------------------------------------------------------------------------------

TEST(voice_dictation_text) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    CHECK_STR(voice_dictation(a, S(" Hello world. "), 0), S("Hello world."));
    // A space before, unless the text starts a line, follows a space or an opening bracket, or
    // starts with punctuation.
    CHECK_STR(voice_dictation(a, S("world"), 'o'), S(" world"));
    CHECK_STR(voice_dictation(a, S("world"), ' '), S("world"));
    CHECK_STR(voice_dictation(a, S("world"), '\n'), S("world"));
    CHECK_STR(voice_dictation(a, S("world"), '('), S("world"));
    CHECK_STR(voice_dictation(a, S(", then"), 'o'), S(", then"));
    CHECK_STR(voice_dictation(a, S("world"), 0x4e16), S("world"));
    // Line breaks said as words.
    CHECK_STR(voice_dictation(a, S("First line. New line. Second line."), 0),
              S("First line.\nSecond line."));
    CHECK_STR(voice_dictation(a, S("Prima riga, a capo, seconda riga"), 0),
              S("Prima riga\nseconda riga"));
    CHECK_STR(voice_dictation(a, S("One. New paragraph. Two."), 0), S("One.\n\nTwo."));
    CHECK_STR(voice_dictation(a, S("a capitale"), 0), S("a capitale"));
    // What the recogniser writes for what is not speech.
    CHECK_STR(voice_dictation(a, S("[BLANK_AUDIO]"), 0), S(""));
    CHECK_STR(voice_dictation(a, S("Hello (music) there [Music]"), 0), S("Hello there"));
    CHECK_STR(voice_dictation(a, S("call f(x) and a[i]"), 0), S("call f(x) and a[i]"));
    scratch_end(scratch);
}

TEST(voice_vocabulary_hint) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text = S("int far_away_name;\n"
                 "/* plenty of plain words here */\n"
                 "void buf_insert(Buffer *buf, AnchorSet *set) { return; }\n");
    u32 cursor = (u32)str_find(text, S("AnchorSet"));
    Str v = voice_vocabulary(scratch.arena, text, cursor);
    CHECK_STR(v, S("Names: AnchorSet, buf_insert, far_away_name."));
    CHECK_STR(voice_vocabulary(scratch.arena, S("only plain words"), 3), S(""));
    CHECK_STR(voice_vocabulary(scratch.arena, S(""), 0), S(""));
    scratch_end(scratch);
}

// --- requests -------------------------------------------------------------------------------

TEST(voice_response_parsing) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text, error;
    CHECK(voice_parse_response(200, S("{\"text\": \" Hello there. \"}"), scratch.arena, &text,
                               &error));
    CHECK_STR(text, S("Hello there."));
    CHECK(!voice_parse_response(200, S("{\"txt\": 1}"), scratch.arena, &text, &error));
    CHECK(error.len > 0);
    CHECK(
        !voice_parse_response(400, S("{\"error\": \"bad audio\"}"), scratch.arena, &text, &error));
    CHECK_STR(error, S("400: bad audio"));
    CHECK(!voice_parse_response(401, S("{\"error\": {\"message\": \"Incorrect API key\"}}"),
                                scratch.arena, &text, &error));
    CHECK_STR(error, S("401: Incorrect API key"));
    CHECK(!voice_parse_response(502, S("<html>"), scratch.arena, &text, &error));
    CHECK_STR(error, S("the server answered 502"));
    scratch_end(scratch);
}

TEST(voice_request_body) {
    ArenaMark scratch = scratch_begin(NULL);
    VoiceRequest req = {.engine = VOICE_ENGINE_WHISPER,
                        .language = S("auto"),
                        .prompt = S("Names: buf_insert."),
                        .wav = S("RIFFdata")};
    Str body, type;
    voice_build_body(&req, scratch.arena, &body, &type);
    CHECK(str_starts_with(type, S("multipart/form-data; boundary=")));
    Str boundary = str_sub(type, 30, type.len);
    CHECK(str_find(body, S("name=\"language\"\r\n\r\nauto\r\n")) != STR_NPOS);
    CHECK(str_find(body, S("name=\"prompt\"\r\n\r\nNames: buf_insert.\r\n")) != STR_NPOS);
    CHECK(str_find(body, S("name=\"model\"")) == STR_NPOS);
    CHECK(str_find(body,
                   S("filename=\"audio.wav\"\r\nContent-Type: audio/wav\r\n\r\nRIFFdata\r\n")) !=
          STR_NPOS);
    CHECK(str_ends_with(body, str_fmt(scratch.arena, "--%.*s--\r\n", STR_ARG(boundary))));
    // OpenAI's: a model, and no language for "auto".
    req.engine = VOICE_ENGINE_API;
    req.model = S("whisper-1");
    req.prompt = S("");
    voice_build_body(&req, scratch.arena, &body, &type);
    CHECK(str_find(body, S("name=\"model\"\r\n\r\nwhisper-1\r\n")) != STR_NPOS);
    CHECK(str_find(body, S("name=\"language\"")) == STR_NPOS);
    CHECK(str_find(body, S("name=\"prompt\"")) == STR_NPOS);
    // A boundary that happens to be in the audio is not used.
    req.wav = str_sub(type, 30, type.len);
    Str type2;
    voice_build_body(&req, scratch.arena, &body, &type2);
    CHECK(!str_eq(type, type2));
    scratch_end(scratch);
}

// --- the server -------------------------------------------------------------------------------

static u64 now_ms(void) {
    return os_now_ns() / 1000000;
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

typedef struct Fixture {
    char dir[64], model[128], log[128];
    VoiceSettings settings;
} Fixture;

static void fixture(Fixture *f, const char *model_text) {
    snprintf(f->dir, sizeof f->dir, "/tmp/wyev-XXXXXX");
    CHECK(test_temp_dir(f->dir) != NULL);
    snprintf(f->model, sizeof f->model, "%s/model.txt", f->dir);
    snprintf(f->log, sizeof f->log, "%s/requests.log", f->dir);
    FILE *file = fopen(f->model, "w");
    CHECK(file != NULL);
    if (file) {
        fprintf(file, "log %s\n%s", f->log, model_text);
        fclose(file);
    }
    f->settings = parse_settings(NULL);
    f->settings.enabled = true;
    snprintf(f->settings.server_path, sizeof f->settings.server_path, "%s", WYE_FAKE_WHISPER);
    snprintf(f->settings.model_path, sizeof f->settings.model_path, "%s", f->model);
}

static VoiceSetupState wait_setup(VoiceServer *s, VoiceSetup *setup, char *url, usize cap) {
    u64 until = now_ms() + 15000;
    for (;;) {
        voice_server_poll(s, setup, url, cap);
        if (setup->state == VOICE_SETUP_READY || setup->state == VOICE_SETUP_FAILED ||
            now_ms() > until)
            return setup->state;
        os_sleep_ms(5);
    }
}

// Sends a little audio; the transcript, or the error prefixed with "error: ".
static Str transcribe(Arena *a, VoiceRequest req) {
    i16 samples[1600];
    tone(samples, ARRAY_LEN(samples), 5000);
    ByteBuf wav = {0};
    voice_wav_encode(samples, ARRAY_LEN(samples), VOICE_RATE, &wav);
    req.wav = (Str){(const char *)wav.items, wav.len};
    VoiceCall *c = voice_call_start(&req, NULL, NULL);
    Str text = {0}, error = {0};
    u64 until = now_ms() + 10000;
    while (!voice_call_poll(c, a, &text, &error) && now_ms() < until) os_sleep_ms(2);
    voice_call_free(c);
    array_free(&wav);
    return error.len ? str_fmt(a, "error: %.*s", STR_ARG(error)) : text;
}

static Str read_log(Arena *a, const char *path) {
    Str s = {0};
    if (!os_read_file(a, path, &s)) return S("");
    return s;
}

TEST(voice_server_runs_whisper_server) {
    Fixture f;
    fixture(&f, "load-ms 300\nreply Go to line 12.\nreply Ciao.\n");
    VoiceServerOptions o = {.data_dir = f.dir, .settings = &f.settings};
    VoiceServer *s = voice_server_start(&o);
    VoiceSetup setup;
    char url[256];
    CHECK_EQ(wait_setup(s, &setup, url, sizeof url), VOICE_SETUP_READY);
    CHECK(str_starts_with(str_from_cstr(url), S("http://127.0.0.1:")));
    CHECK(str_ends_with(str_from_cstr(url), S("/inference")));
    ArenaMark scratch = scratch_begin(NULL);
    VoiceRequest req = {.engine = VOICE_ENGINE_WHISPER,
                        .url = str_from_cstr(url),
                        .language = S("it"),
                        .prompt = S("Names: buf_insert.")};
    CHECK_STR(transcribe(scratch.arena, req), S("Go to line 12."));
    CHECK_STR(transcribe(scratch.arena, req), S("Ciao."));
    CHECK_STR(transcribe(scratch.arena, req), S("Ciao.")); // the last one repeats
    Str log = read_log(scratch.arena, f.log);
    CHECK(str_find(log, S("inference language=it response_format=json temperature=0 "
                          "prompt=Names: buf_insert. auth=no samples=1600")) != STR_NPOS);
    // The server started with the model, on the port of the URL, in the language asked for.
    CHECK(str_find(read_log(scratch.arena, voice_server_log(s)), S("listening on 127.0.0.1:")) !=
          STR_NPOS);
    scratch_end(scratch);
    voice_server_stop(s);
    remove_tree(f.dir);
    voice_settings_free(&f.settings);
}

TEST(voice_server_api_and_errors) {
    Fixture f;
    fixture(&f, "key sk-test\nreply From the API.\n");
    VoiceServerOptions o = {.data_dir = f.dir, .settings = &f.settings};
    VoiceServer *s = voice_server_start(&o);
    VoiceSetup setup;
    char url[256];
    CHECK_EQ(wait_setup(s, &setup, url, sizeof url), VOICE_SETUP_READY);
    ArenaMark scratch = scratch_begin(NULL);
    // The same fake speaks OpenAI's API at its other address.
    Str api = str_fmt(scratch.arena, "%.*s/v1/audio/transcriptions",
                      (int)(strlen(url) - strlen("/inference")), url);
    VoiceRequest req = {.engine = VOICE_ENGINE_API,
                        .url = api,
                        .model = S("whisper-1"),
                        .api_key = S("sk-test"),
                        .language = S("auto")};
    CHECK_STR(transcribe(scratch.arena, req), S("From the API."));
    req.api_key = S("sk-wrong");
    CHECK_STR(transcribe(scratch.arena, req), S("error: 401: Incorrect API key provided"));
    Str log = read_log(scratch.arena, f.log);
    CHECK(str_find(log, S("transcriptions model=whisper-1 response_format=json temperature=0 "
                          "auth=yes samples=1600")) != STR_NPOS);
    scratch_end(scratch);
    voice_server_stop(s);
    remove_tree(f.dir);
    voice_settings_free(&f.settings);
}

TEST(voice_server_failures) {
    Fixture f;
    fixture(&f, "");
    VoiceSetup setup;
    char url[256];
    // Not a program.
    snprintf(f.settings.server_path, sizeof f.settings.server_path, "%s/none", f.dir);
    VoiceServerOptions o = {.data_dir = f.dir, .settings = &f.settings};
    VoiceServer *s = voice_server_start(&o);
    CHECK_EQ(wait_setup(s, &setup, url, sizeof url), VOICE_SETUP_FAILED);
    CHECK_STR(str_from_cstr(setup.message), S("\"server_path\" is not a program"));
    CHECK(!url[0]);
    voice_server_stop(s);
    // No model file.
    snprintf(f.settings.server_path, sizeof f.settings.server_path, "%s", WYE_FAKE_WHISPER);
    snprintf(f.settings.model_path, sizeof f.settings.model_path, "%s/missing.bin", f.dir);
    s = voice_server_start(&o);
    CHECK_EQ(wait_setup(s, &setup, url, sizeof url), VOICE_SETUP_FAILED);
    CHECK_STR(str_from_cstr(setup.message), S("\"model_path\" is not a file"));
    voice_server_stop(s);
    // A model of the table not downloaded, with downloads off.
    f.settings.model_path[0] = 0;
    f.settings.download = false;
    s = voice_server_start(&o);
    CHECK_EQ(wait_setup(s, &setup, url, sizeof url), VOICE_SETUP_FAILED);
    CHECK_STR(str_from_cstr(setup.message),
              S("the model is not downloaded and \"download\" is off"));
    voice_server_stop(s);
    // A server that answers every request with an error.
    FILE *file = fopen(f.model, "w");
    if (file) {
        fprintf(file, "status 500\n");
        fclose(file);
    }
    snprintf(f.settings.model_path, sizeof f.settings.model_path, "%s", f.model);
    s = voice_server_start(&o);
    CHECK_EQ(wait_setup(s, &setup, url, sizeof url), VOICE_SETUP_READY);
    ArenaMark scratch = scratch_begin(NULL);
    VoiceRequest req = {.engine = VOICE_ENGINE_WHISPER, .url = str_from_cstr(url)};
    CHECK_STR(transcribe(scratch.arena, req), S("error: 500: scripted failure"));
    scratch_end(scratch);
    voice_server_stop(s);
    remove_tree(f.dir);
    voice_settings_free(&f.settings);
}

TEST(voice_delete_models_only_models) {
    char dir[64];
    snprintf(dir, sizeof dir, "/tmp/wyev-XXXXXX");
    CHECK(test_temp_dir(dir) != NULL);
    ArenaMark scratch = scratch_begin(NULL);
    char *models = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/voice", dir));
    os_make_dir(models);
    models = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/voice/models", dir));
    os_make_dir(models);
    os_write_file(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/ggml-base.bin", models)),
                  S("12345"));
    os_write_file(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/ggml-small.bin.part", models)),
                  S("123"));
    os_write_file(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/notes.txt", models)), S("1"));
    CHECK(voice_model_present(dir, voice_model_find(S("base"))));
    CHECK_EQ(voice_delete_models(dir), 8);
    CHECK(!voice_model_present(dir, voice_model_find(S("base"))));
    CHECK(os_file_info(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/notes.txt", models)))
              .exists);
    scratch_end(scratch);
    remove_tree(dir);
}

// --- getting whisper-server ------------------------------------------------------------------

static bool run_tool(char *const argv[]) {
    char out[4096], err[512];
    usize len;
    return process_capture(argv, out, sizeof out, &len, err, sizeof err, 60000) == 0;
}

// An archive in `dir` holding `top`/`name` (a copy of fake_whisper, or a CMake project that
// makes one), and a build entry that names it, with its sum.
typedef struct Archive {
    char file[64], top[64], hash[65];
    VoiceServerBuild build;
} Archive;

static void make_archive(Archive *a, const char *dir, const char *file, const char *top,
                         const char *name, const char *text) {
    snprintf(a->file, sizeof a->file, "%s", file);
    snprintf(a->top, sizeof a->top, "%s", top);
    char stage[256], folder[300], path[400], archive[300];
    snprintf(stage, sizeof stage, "%s/stage-%s", dir, top);
    snprintf(folder, sizeof folder, "%s/%s", stage, top);
    os_make_dir(stage);
    os_make_dir(folder);
    snprintf(path, sizeof path, "%s/%s", folder, name);
    if (text) {
        os_write_file(path, str_from_cstr(text));
    } else {
        char *cp[] = {"cp", WYE_FAKE_WHISPER, path, NULL};
        CHECK(run_tool(cp));
    }
    snprintf(archive, sizeof archive, "%s/%s", dir, file);
    char *tar[] = {"tar", "-czf", archive, "-C", stage, (char *)top, NULL};
    CHECK(run_tool(tar));
    CHECK(predict_sha256_file(archive, a->hash));
    a->build = (VoiceServerBuild){.file = a->file,
                                  .url = "https://example.invalid/archive.tar.gz",
                                  .sha256 = a->hash,
                                  .bytes = (u64)os_file_info(archive).size,
                                  .top = a->top};
}

TEST(voice_server_plan_ways) {
    Fixture f;
    fixture(&f, "");
    ArenaMark scratch = scratch_begin(NULL);
    VoicePlan plan;
    VoiceServerOptions o = {.data_dir = f.dir, .settings = &f.settings, .no_path = true};
    voice_server_plan(&o, &plan);
    CHECK_EQ(plan.way, VOICE_WAY_GIVEN);
    CHECK_EQ(plan.model_bytes, 0); // a model file of one's own
    f.settings.server_path[0] = 0;
    f.settings.model_path[0] = 0;
    // A release build for this machine is downloaded.
    VoiceServerBuild release = {.file = "x.tar.gz", .bytes = 1234, .top = "x"};
    o.build = &release;
    voice_server_plan(&o, &plan);
    CHECK_EQ(plan.way, VOICE_WAY_DOWNLOAD);
    CHECK_EQ(plan.server_bytes, 1234);
    CHECK_EQ(plan.model_bytes, voice_model_find(S("base"))->bytes);
    // Without one, the source is built when there is cmake, and nothing can be done without.
    o.build = NULL;
    o.no_release = true;
    o.cmake = "cmake";
    voice_server_plan(&o, &plan);
    CHECK_EQ(plan.way, VOICE_WAY_BUILD);
    CHECK_EQ(plan.server_bytes, voice_server_source()->bytes);
    o.cmake = "no-such-cmake-here";
    voice_server_plan(&o, &plan);
    CHECK_EQ(plan.way, VOICE_WAY_NONE);
    f.settings.download = false;
    o.cmake = "cmake";
    voice_server_plan(&o, &plan);
    CHECK_EQ(plan.way, VOICE_WAY_NONE);
    // One that Wye got before is used, whatever else there is.
    char *dir = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/voice", f.dir));
    os_make_dir(dir);
    dir = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/whisper-" VOICE_SERVER_VERSION, dir));
    os_make_dir(dir);
    char *cp[] = {"cp", WYE_FAKE_WHISPER,
                  str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/whisper-server", dir)), NULL};
    CHECK(run_tool(cp));
    voice_server_plan(&o, &plan);
    CHECK_EQ(plan.way, VOICE_WAY_INSTALLED);
    scratch_end(scratch);
    remove_tree(f.dir);
    voice_settings_free(&f.settings);
}

TEST(voice_server_downloads_the_release_build) {
    Fixture f;
    fixture(&f, "reply From a download.\n");
    f.settings.server_path[0] = 0;
    Archive a;
    make_archive(&a, f.dir, "whisper-bin-test.tar.gz", "whisper-bin-test", "whisper-server", NULL);
    ArenaMark scratch = scratch_begin(NULL);
    char *mirror = str_cstr(scratch.arena, str_fmt(scratch.arena, "file://%s", f.dir));
    VoiceServerOptions o = {.data_dir = f.dir,
                            .settings = &f.settings,
                            .mirror = mirror,
                            .build = &a.build,
                            .no_path = true};
    VoiceServer *s = voice_server_start(&o);
    VoiceSetup setup;
    char url[256];
    CHECK_EQ(wait_setup(s, &setup, url, sizeof url), VOICE_SETUP_READY);
    VoiceRequest req = {.engine = VOICE_ENGINE_WHISPER, .url = str_from_cstr(url)};
    CHECK_STR(transcribe(scratch.arena, req), S("From a download."));
    voice_server_stop(s);
    // Kept, unpacked, and the archive gone; the next start uses it.
    CHECK(os_file_info(str_cstr(scratch.arena, str_fmt(scratch.arena,
                                                       "%s/voice/whisper-" VOICE_SERVER_VERSION
                                                       "/whisper-bin-test/whisper-server",
                                                       f.dir)))
              .exists);
    CHECK(!os_file_info(str_cstr(scratch.arena,
                                 str_fmt(scratch.arena, "%s/voice/whisper-bin-test.tar.gz", f.dir)))
               .exists);
    VoicePlan plan;
    voice_server_plan(&o, &plan);
    CHECK_EQ(plan.way, VOICE_WAY_INSTALLED);
    // A download that does not match its sum is never unpacked.
    remove_tree(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/voice", f.dir)));
    a.hash[0] = a.hash[0] == '0' ? '1' : '0';
    s = voice_server_start(&o);
    CHECK_EQ(wait_setup(s, &setup, url, sizeof url), VOICE_SETUP_FAILED);
    CHECK_STR(str_from_cstr(setup.message),
              S("whisper-server: the download does not match its checksum"));
    voice_server_stop(s);
    scratch_end(scratch);
    remove_tree(f.dir);
    voice_settings_free(&f.settings);
}

TEST(voice_server_builds_from_source) {
    Fixture f;
    fixture(&f, "reply Built here.\n");
    f.settings.server_path[0] = 0;
    // A project that "builds" whisper-server by copying the fake, without a compiler.
    ArenaMark scratch = scratch_begin(NULL);
    Str cmake = str_fmt(scratch.arena,
                        "cmake_minimum_required(VERSION 3.20)\nproject(fake NONE)\n"
                        "add_custom_target(whisper-server COMMAND ${CMAKE_COMMAND} -E copy "
                        "%s ${CMAKE_BINARY_DIR}/bin/whisper-server)\n",
                        WYE_FAKE_WHISPER);
    Archive a;
    make_archive(&a, f.dir, "whisper.cpp-test.tar.gz", "whisper.cpp-test", "CMakeLists.txt",
                 str_cstr(scratch.arena, cmake));
    char *mirror = str_cstr(scratch.arena, str_fmt(scratch.arena, "file://%s", f.dir));
    VoiceServerOptions o = {.data_dir = f.dir,
                            .settings = &f.settings,
                            .mirror = mirror,
                            .source = &a.build,
                            .no_release = true,
                            .no_path = true,
                            .cmake = "cmake"};
    VoiceServer *s = voice_server_start(&o);
    VoiceSetup setup;
    char url[256];
    u64 until = now_ms() + 60000;
    while (wait_setup(s, &setup, url, sizeof url) != VOICE_SETUP_READY &&
           setup.state != VOICE_SETUP_FAILED && now_ms() < until);
    CHECK_EQ(setup.state, VOICE_SETUP_READY);
    if (setup.state == VOICE_SETUP_FAILED) fprintf(stderr, "    %s\n", setup.message);
    VoiceRequest req = {.engine = VOICE_ENGINE_WHISPER, .url = str_from_cstr(url)};
    CHECK_STR(transcribe(scratch.arena, req), S("Built here."));
    voice_server_stop(s);
    // The program is kept; the source and the build folder are not.
    CHECK(os_file_info(
              str_cstr(scratch.arena,
                       str_fmt(scratch.arena,
                               "%s/voice/whisper-" VOICE_SERVER_VERSION "/whisper-server", f.dir)))
              .exists);
    CHECK(!os_file_info(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/voice/source", f.dir)))
               .exists);
    CHECK(!os_file_info(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/voice/build", f.dir)))
               .exists);
    // A project that does not build says where its log is.
    remove_tree(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/voice", f.dir)));
    make_archive(&a, f.dir, "whisper.cpp-test.tar.gz", "whisper.cpp-test", "CMakeLists.txt",
                 "this is not cmake(\n");
    s = voice_server_start(&o);
    CHECK_EQ(wait_setup(s, &setup, url, sizeof url), VOICE_SETUP_FAILED);
    CHECK(str_starts_with(str_from_cstr(setup.message), S("whisper-server did not build: see ")));
    voice_server_stop(s);
    scratch_end(scratch);
    remove_tree(f.dir);
    voice_settings_free(&f.settings);
}

static Str voice_written(Arena *a, const VoiceSettings *s) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    voice_settings_write(&w, s);
    json_end_object(&w);
    Str text = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}

TEST(voice_settings_write_reads_back) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    const char *const cases[] = {
        NULL,
        "{\"enabled\": true, \"model\": \"small\", \"language\": \"it\", \"models\": {\"en\": "
        "\"base.en\"}, \"download\": false, \"silence_ms\": 0, \"max_seconds\": 120, "
        "\"fallback\": \"agent\", \"vocabulary\": false, \"microphone\": \"USB\", \"commands\": "
        "{\"Build it!\": \"run-last-task\", \"note {text}\": \"agent-panel\"}}",
        "{\"engine\": \"api\", \"api_url\": \"https://api.example.com/v1/audio\", \"api_model\": "
        "\"whisper-2\", \"api_key_env\": \"VOICE_KEY\", \"fallback\": \"none\"}",
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        VoiceSettings first = parse_settings(cases[i]), second;
        CHECK(!first.error[0]);
        Str text = voice_written(a, &first);
        voice_settings_parse(json_parse(a, text, NULL), &second);
        CHECK(!second.error[0]);
        CHECK(voice_settings_same_server(&first, &second));
        CHECK_STR(voice_written(a, &second), text);
        CHECK_EQ(second.phrase_count, first.phrase_count);
        voice_settings_free(&first);
        voice_settings_free(&second);
    }
    scratch_end(scratch);
}
